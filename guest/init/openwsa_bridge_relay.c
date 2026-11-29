#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef AF_VSOCK
#define AF_VSOCK 40
#endif
#ifndef VMADDR_CID_ANY
#define VMADDR_CID_ANY ((uint32_t)-1)
#endif

struct sockaddr_vm_compat {
    uint16_t svm_family;
    uint16_t svm_reserved1;
    uint32_t svm_port;
    uint32_t svm_cid;
    uint8_t  svm_zero[4];
};

static const uint32_t kVsockPort = 58530u;
static const uint16_t kLocalTcpPort = 58528u;

static int write_all(int fd, const uint8_t* buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static int connect_local_bridge(void) {
    // Prefer IPv6 loopback (::1): in WSL2 Mirrored networking mode, IPv4 127.0.0.1 is
    // routed to Windows loopback0, whereas ::1 connects directly to WsaBridge's [::]:58528.
    int fd = socket(AF_INET6, SOCK_STREAM, 0);
    if (fd >= 0) {
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        struct sockaddr_in6 a6;
        memset(&a6, 0, sizeof(a6));
        a6.sin6_family = AF_INET6;
        a6.sin6_addr = in6addr_loopback;
        a6.sin6_port = htons(kLocalTcpPort);
        if (connect(fd, (struct sockaddr*)&a6, sizeof(a6)) == 0) {
            return fd;
        }
        close(fd);
    }

    // Fallback to IPv4 127.0.0.1 (NAT mode)
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd >= 0) {
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        struct sockaddr_in a4;
        memset(&a4, 0, sizeof(a4));
        a4.sin_family = AF_INET;
        a4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a4.sin_port = htons(kLocalTcpPort);
        if (connect(fd, (struct sockaddr*)&a4, sizeof(a4)) == 0) {
            return fd;
        }
        close(fd);
    }
    return -1;
}

static void* relay_worker(void* arg) {
    int vsock_fd = (int)(intptr_t)arg;

    int tcp_fd = connect_local_bridge();
    if (tcp_fd < 0) {
        close(vsock_fd);
        return NULL;
    }

    struct pollfd pfds[2];
    pfds[0].fd = vsock_fd;
    pfds[0].events = POLLIN;
    pfds[1].fd = tcp_fd;
    pfds[1].events = POLLIN;

    uint8_t buf[16384];
    int vsock_eof = 0;

    for (;;) {
        pfds[0].events = vsock_eof ? 0 : POLLIN;
        pfds[1].events = POLLIN;

        // If the host side already closed vsock, only drain remaining TCP reply bytes briefly (500ms).
        int timeout_ms = vsock_eof ? 500 : 60000;
        int rc = poll(pfds, 2, timeout_ms);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (rc == 0) {
            if (vsock_eof) break;
            continue;
        }

        if ((pfds[0].revents & POLLNVAL) || (pfds[1].revents & POLLNVAL)) {
            break;
        }

        if (!vsock_eof && (pfds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = recv(vsock_fd, buf, sizeof(buf), 0);
            if (n <= 0) {
                vsock_eof = 1;
                // Do not call shutdown(vsock_fd, ...): SELinux blocks { shutdown } on vsock_socket.
                // Signaling SHUT_WR on local TCP tells WsaBridge no more commands will arrive.
                shutdown(tcp_fd, SHUT_WR);
            } else if (write_all(tcp_fd, buf, (size_t)n) != 0) {
                break;
            }
        }

        if (pfds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t n = recv(tcp_fd, buf, sizeof(buf), 0);
            if (n <= 0) {
                // WsaBridge finished and closed TCP: exit immediately so close(vsock_fd)
                // delivers a clean EOF to Windows without calling shutdown(vsock_fd, SHUT_WR).
                break;
            }
            if (write_all(vsock_fd, buf, (size_t)n) != 0) {
                break;
            }
        }
    }

    close(tcp_fd);
    close(vsock_fd);
    return NULL;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);

    for (;;) {
        int srv = socket(AF_VSOCK, SOCK_STREAM, 0);
        if (srv < 0) {
            sleep(1);
            continue;
        }

        struct sockaddr_vm_compat sa;
        memset(&sa, 0, sizeof(sa));
        sa.svm_family = AF_VSOCK;
        sa.svm_cid = VMADDR_CID_ANY;
        sa.svm_port = kVsockPort;

        if (bind(srv, (struct sockaddr*)&sa, sizeof(sa)) != 0 || listen(srv, 64) != 0) {
            close(srv);
            sleep(1);
            continue;
        }

        for (;;) {
            int cli = accept(srv, NULL, NULL);
            if (cli < 0) {
                if (errno == EINTR) continue;
                break;
            }
            pthread_t th;
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            pthread_attr_setstacksize(&attr, 256 * 1024);
            if (pthread_create(&th, &attr, relay_worker, (void*)(intptr_t)cli) != 0) {
                close(cli);
            }
            pthread_attr_destroy(&attr);
        }

        close(srv);
        sleep(1);
    }
    return 0;
}
