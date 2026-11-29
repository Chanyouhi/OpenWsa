// OpenWSA Stage 1B — Open-Source Guest PID 1 Init (openwsa-init)
//
// Replaces Microsoft's closed-source WSL2 mini_init (wsainit) and proprietary
// LxInit/LxGns HvSocket RPC for direct Windows HCS virtualization.
//
// Build (static x86_64 Linux ELF):
//   gcc -O2 -static -Wall -Wextra -Werror -s -o openwsa-init openwsa_init.c

#define _GNU_SOURCE

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

typedef struct OpenWsaBootConfig {
    char ip_addr[32];
    int prefix_len;
    char gw_addr[32];
    char dns_addr[32];
    char iface[IFNAMSIZ];
    char root_dev[64];
    char target_init[128];
    bool smoke_mode;
} OpenWsaBootConfig;

static void log_msg(const char* fmt, ...) {
    char buf[512];
    int n = snprintf(buf, sizeof(buf), "[openwsa-init] ");
    if (n < 0 || (size_t)n >= sizeof(buf)) {
        return;
    }

    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(buf + n, sizeof(buf) - (size_t)n, fmt, ap);
    va_end(ap);
    if (m < 0) {
        return;
    }

    size_t total = (size_t)n + (size_t)m;
    if (total >= sizeof(buf) - 1) {
        total = sizeof(buf) - 2;
    }
    if (total == 0 || buf[total - 1] != '\n') {
        buf[total++] = '\n';
        buf[total] = '\0';
    }

    ssize_t unused = write(STDOUT_FILENO, buf, total);
    (void)unused;

    int kmsg = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (kmsg >= 0) {
        ssize_t k = write(kmsg, buf, total);
        (void)k;
        close(kmsg);
    }
}

static void sleep_ms(unsigned int ms) {
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    nanosleep(&ts, NULL);
}

static int ensure_dir(const char* path, mode_t mode) {
    if (mkdir(path, mode) == 0 || errno == EEXIST) {
        return 0;
    }
    return -1;
}

static int mount_if_needed(const char* src, const char* target, const char* fstype,
                           unsigned long flags, const void* data) {
    ensure_dir(target, 0755);
    if (mount(src, target, fstype, flags, data) == 0) {
        return 0;
    }
    if (errno == EBUSY) {
        return 0;
    }
    log_msg("WARN: mount(%s -> %s, %s) failed: errno=%d (%s)",
            src, target, fstype, errno, strerror(errno));
    return -1;
}

static uint32_t prefix_to_netmask_be(int prefix_len) {
    if (prefix_len <= 0) {
        return 0u;
    }
    if (prefix_len >= 32) {
        return 0xFFFFFFFFu;
    }
    uint32_t host_mask = 0xFFFFFFFFu << (32 - prefix_len);
    return htonl(host_mask);
}

static void copy_str(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strnlen(src, cap - 1);
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void init_default_config(OpenWsaBootConfig* cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->prefix_len = 20;
    copy_str(cfg->iface, sizeof(cfg->iface), "eth0");
    copy_str(cfg->root_dev, sizeof(cfg->root_dev), "/dev/sda");
    copy_str(cfg->target_init, sizeof(cfg->target_init), "/init");
}

static void parse_ip_cidr(const char* val, OpenWsaBootConfig* cfg) {
    const char* slash = strchr(val, '/');
    if (slash) {
        size_t ip_len = (size_t)(slash - val);
        if (ip_len >= sizeof(cfg->ip_addr)) {
            ip_len = sizeof(cfg->ip_addr) - 1;
        }
        memcpy(cfg->ip_addr, val, ip_len);
        cfg->ip_addr[ip_len] = '\0';
        int p = atoi(slash + 1);
        if (p >= 1 && p <= 32) {
            cfg->prefix_len = p;
        }
    } else {
        copy_str(cfg->ip_addr, sizeof(cfg->ip_addr), val);
    }
}

static void parse_cmdline_str(const char* cmdline, OpenWsaBootConfig* cfg) {
    init_default_config(cfg);
    if (!cmdline) {
        return;
    }

    const char* p = cmdline;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
            ++p;
        }
        if (!*p) {
            break;
        }
        const char* start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') {
            ++p;
        }
        size_t len = (size_t)(p - start);
        if (len == 0 || len >= 256) {
            continue;
        }

        char tok[256];
        memcpy(tok, start, len);
        tok[len] = '\0';

        if (strncmp(tok, "openwsa.ip=", 11) == 0) {
            parse_ip_cidr(tok + 11, cfg);
        } else if (strncmp(tok, "openwsa.gw=", 11) == 0) {
            copy_str(cfg->gw_addr, sizeof(cfg->gw_addr), tok + 11);
        } else if (strncmp(tok, "openwsa.dns=", 12) == 0) {
            copy_str(cfg->dns_addr, sizeof(cfg->dns_addr), tok + 12);
        } else if (strncmp(tok, "openwsa.iface=", 14) == 0) {
            copy_str(cfg->iface, sizeof(cfg->iface), tok + 14);
        } else if (strncmp(tok, "openwsa.root=", 13) == 0) {
            copy_str(cfg->root_dev, sizeof(cfg->root_dev), tok + 13);
        } else if (strncmp(tok, "openwsa.init=", 13) == 0) {
            copy_str(cfg->target_init, sizeof(cfg->target_init), tok + 13);
        } else if (strcmp(tok, "openwsa.smoke=1") == 0) {
            cfg->smoke_mode = true;
        }
    }
}

static void read_proc_cmdline(OpenWsaBootConfig* cfg) {
    char buf[4096];
    memset(buf, 0, sizeof(buf));
    int fd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        init_default_config(cfg);
        return;
    }
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n > 0) {
        buf[n] = '\0';
        parse_cmdline_str(buf, cfg);
    } else {
        init_default_config(cfg);
    }
}

static bool path_exists(const char* path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static int configure_ipv4_interface(int sock, const char* iface,
                                    const char* ip_str, int prefix_len, int mtu) {
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", iface);

    struct sockaddr_in* sin = (struct sockaddr_in*)&ifr.ifr_addr;
    sin->sin_family = AF_INET;
    if (inet_pton(AF_INET, ip_str, &sin->sin_addr) != 1) {
        log_msg("ERROR: invalid IPv4 address '%s' for %s", ip_str, iface);
        return -1;
    }
    if (ioctl(sock, SIOCSIFADDR, &ifr) != 0) {
        log_msg("ERROR: SIOCSIFADDR(%s=%s) failed: errno=%d", iface, ip_str, errno);
        return -1;
    }

    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", iface);
    sin = (struct sockaddr_in*)&ifr.ifr_netmask;
    sin->sin_family = AF_INET;
    sin->sin_addr.s_addr = prefix_to_netmask_be(prefix_len);
    if (ioctl(sock, SIOCSIFNETMASK, &ifr) != 0) {
        log_msg("WARN: SIOCSIFNETMASK(%s/%d) failed: errno=%d", iface, prefix_len, errno);
    }

    if (mtu > 0) {
        memset(&ifr, 0, sizeof(ifr));
        snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", iface);
        ifr.ifr_mtu = mtu;
        if (ioctl(sock, SIOCSIFMTU, &ifr) != 0) {
            log_msg("WARN: SIOCSIFMTU(%s=%d) failed: errno=%d", iface, mtu, errno);
        }
    }

    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", iface);
    if (ioctl(sock, SIOCGIFFLAGS, &ifr) == 0) {
        ifr.ifr_flags |= (IFF_UP | IFF_RUNNING);
        if (ioctl(sock, SIOCSIFFLAGS, &ifr) != 0) {
            log_msg("ERROR: SIOCSIFFLAGS(UP %s) failed: errno=%d", iface, errno);
            return -1;
        }
    }
    return 0;
}

static int add_default_route(int sock, const char* iface, const char* gw_str) {
    struct rtentry rt;
    memset(&rt, 0, sizeof(rt));

    struct sockaddr_in* dst = (struct sockaddr_in*)&rt.rt_dst;
    dst->sin_family = AF_INET;
    dst->sin_addr.s_addr = INADDR_ANY;

    struct sockaddr_in* mask = (struct sockaddr_in*)&rt.rt_genmask;
    mask->sin_family = AF_INET;
    mask->sin_addr.s_addr = INADDR_ANY;

    struct sockaddr_in* gw = (struct sockaddr_in*)&rt.rt_gateway;
    gw->sin_family = AF_INET;
    if (inet_pton(AF_INET, gw_str, &gw->sin_addr) != 1) {
        log_msg("ERROR: invalid gateway IPv4 '%s'", gw_str);
        return -1;
    }

    rt.rt_flags = RTF_UP | RTF_GATEWAY;
    rt.rt_dev = (char*)iface;
    if (ioctl(sock, SIOCADDRT, &rt) != 0 && errno != EEXIST) {
        log_msg("WARN: SIOCADDRT(via %s dev %s) failed: errno=%d", gw_str, iface, errno);
        return -1;
    }
    return 0;
}

static void setup_network(const OpenWsaBootConfig* cfg) {
    int sock = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (sock < 0) {
        log_msg("WARN: socket(AF_INET) failed: errno=%d", errno);
        return;
    }

    // Bring up loopback first
    (void)configure_ipv4_interface(sock, "lo", "127.0.0.1", 8, 65536);

    if (cfg->ip_addr[0] == '\0') {
        log_msg("No openwsa.ip in cmdline; skipping static %s setup", cfg->iface);
        close(sock);
        return;
    }

    char sys_if[128];
    snprintf(sys_if, sizeof(sys_if), "/sys/class/net/%s", cfg->iface);
    bool found = false;
    for (int i = 0; i < 100; ++i) {
        if (path_exists(sys_if)) {
            found = true;
            break;
        }
        sleep_ms(50);
    }

    if (!found) {
        log_msg("WARN: interface %s not present after 5s", cfg->iface);
        close(sock);
        return;
    }

    if (configure_ipv4_interface(sock, cfg->iface, cfg->ip_addr, cfg->prefix_len, 1500) == 0) {
        log_msg("Configured %s = %s/%d (MTU 1500, UP)", cfg->iface, cfg->ip_addr, cfg->prefix_len);
    }

    if (cfg->gw_addr[0] != '\0') {
        if (add_default_route(sock, cfg->iface, cfg->gw_addr) == 0) {
            log_msg("Added default route via %s dev %s", cfg->gw_addr, cfg->iface);
        }
    }

    if (cfg->dns_addr[0] != '\0') {
        ensure_dir("/etc", 0755);
        int fd = open("/etc/resolv.conf", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd >= 0) {
            char dns_line[128];
            int n = snprintf(dns_line, sizeof(dns_line), "nameserver %s\n", cfg->dns_addr);
            if (n > 0) {
                ssize_t w = write(fd, dns_line, (size_t)n);
                (void)w;
            }
            close(fd);
        }
    }

    close(sock);
}

static bool ensure_block_node_from_sysfs(const char* dev_name, const char* dev_path) {
    if (path_exists(dev_path)) {
        return true;
    }
    char sys_dev[128];
    snprintf(sys_dev, sizeof(sys_dev), "/sys/block/%s/dev", dev_name);
    int fd = open(sys_dev, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    char buf[32];
    memset(buf, 0, sizeof(buf));
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) {
        return false;
    }
    unsigned int maj = 0, min = 0;
    if (sscanf(buf, "%u:%u", &maj, &min) != 2) {
        return false;
    }
    if (mknod(dev_path, S_IFBLK | 0600, makedev(maj, min)) == 0 || errno == EEXIST) {
        return true;
    }
    return false;
}

static bool wait_for_root_device(const char* requested_dev, char* resolved_out, size_t out_cap) {
    const char* short_name = strrchr(requested_dev, '/');
    short_name = short_name ? (short_name + 1) : requested_dev;

    for (int attempt = 0; attempt < 200; ++attempt) {
        if (path_exists(requested_dev) || ensure_block_node_from_sysfs(short_name, requested_dev)) {
            snprintf(resolved_out, out_cap, "%s", requested_dev);
            return true;
        }

        // Also check SCSI LUN 0 (0:0:0:0) in sysfs in case kernel named it differently
        DIR* dir = opendir("/sys/class/scsi_disk/0:0:0:0/device/block");
        if (dir) {
            struct dirent* ent;
            while ((ent = readdir(dir)) != NULL) {
                if (ent->d_name[0] == '.') {
                    continue;
                }
                char candidate[64];
                snprintf(candidate, sizeof(candidate), "/dev/%.58s", ent->d_name);
                if (ensure_block_node_from_sysfs(ent->d_name, candidate)) {
                    copy_str(resolved_out, out_cap, candidate);
                    closedir(dir);
                    return true;
                }
            }
            closedir(dir);
        }

        sleep_ms(50);
    }
    return false;
}

static void log_smoke_inventory(const OpenWsaBootConfig* cfg) {
    char line[256];
    int fd = open("/proc/version", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        memset(line, 0, sizeof(line));
        ssize_t n = read(fd, line, sizeof(line) - 1);
        close(fd);
        if (n > 0) {
            char* nl = strchr(line, '\n');
            if (nl) *nl = '\0';
            log_msg("Kernel: %s", line);
        }
    }

    int block_count = 0;
    DIR* bd = opendir("/sys/block");
    if (bd) {
        struct dirent* ent;
        while ((ent = readdir(bd)) != NULL) {
            if (strncmp(ent->d_name, "sd", 2) == 0) {
                ++block_count;
            }
        }
        closedir(bd);
    }

    int net_count = 0;
    DIR* nd = opendir("/sys/class/net");
    if (nd) {
        struct dirent* ent;
        while ((ent = readdir(nd)) != NULL) {
            if (ent->d_name[0] != '.') {
                ++net_count;
            }
        }
        closedir(nd);
    }

    log_msg("Inventory: scsi_sd=%d net_ifaces=%d cfg_ip=%s/%d gw=%s",
            block_count, net_count,
            cfg->ip_addr[0] ? cfg->ip_addr : "(none)",
            cfg->prefix_len,
            cfg->gw_addr[0] ? cfg->gw_addr : "(none)");
    log_msg("SMOKE_OK");
}

static int switch_root_and_exec(const char* newroot, const char* target_init, char* const envp[]) {
    if (chdir(newroot) != 0) {
        log_msg("ERROR: chdir(%s) failed: errno=%d", newroot, errno);
        return -1;
    }

    // Unmount early initrd virtual filesystems (/dev is devtmpfs; Android 15 init MUST
    // mount its own SELinux-labeled tmpfs on /dev or enforcing=1 denies /dev/null & /dev/kmsg!).
    log_msg("Handing off PID 1 to %s", target_init);
    umount2("/run", MNT_DETACH);
    umount2("/dev", MNT_DETACH);
    umount2("/proc", MNT_DETACH);
    umount2("/sys", MNT_DETACH);

    if (mount(".", "/", NULL, MS_MOVE, NULL) != 0) {
        return -1;
    }
    if (chroot(".") != 0) {
        return -1;
    }
    if (chdir("/") != 0) {
        return -1;
    }

    const char* chosen_init = target_init;
    if (!path_exists(chosen_init)) {
        if (path_exists("/system/bin/init")) {
            chosen_init = "/system/bin/init";
        } else if (path_exists("/init")) {
            chosen_init = "/init";
        }
    }

    char* init_argv[2] = {(char*)chosen_init, NULL};
    execve(chosen_init, init_argv, envp);
    return -1;
}

static size_t append_be32(uint8_t* dst, size_t cap, size_t off, uint32_t v) {
    if (off + 4 > cap) return cap + 1;
    dst[off + 0] = (uint8_t)((v >> 24) & 0xFFu);
    dst[off + 1] = (uint8_t)((v >> 16) & 0xFFu);
    dst[off + 2] = (uint8_t)((v >> 8) & 0xFFu);
    dst[off + 3] = (uint8_t)(v & 0xFFu);
    return off + 4;
}

static size_t append_utf(uint8_t* dst, size_t cap, size_t off, const char* s) {
    const size_t n = strlen(s);
    if (n > 0xFFFFu || off + 2 + n > cap) return cap + 1;
    dst[off + 0] = (uint8_t)((n >> 8) & 0xFFu);
    dst[off + 1] = (uint8_t)(n & 0xFFu);
    memcpy(dst + off + 2, s, n);
    return off + 2 + n;
}

// Serializes Android IpConfigStore v3 binary format (matches AOSP IpConfigStore.java)
// so EthernetTracker applies the exact live Direct HCS HCN NAT IP/gateway/DNS on boot.
static size_t build_android_ipconfig_v3(const OpenWsaBootConfig* cfg, uint8_t* buf, size_t cap) {
    if (!cfg || !cfg->ip_addr[0] || !cfg->gw_addr[0]) return 0;
    const char* iface = cfg->iface[0] ? cfg->iface : "eth0";
    const char* dns1 = cfg->dns_addr[0] ? cfg->dns_addr : cfg->gw_addr;
    size_t off = 0;
    off = append_be32(buf, cap, off, 3u); // IPCONFIG_FILE_VERSION = 3
    off = append_utf(buf, cap, off, "ipAssignment");
    off = append_utf(buf, cap, off, "STATIC");
    off = append_utf(buf, cap, off, "linkAddress");
    off = append_utf(buf, cap, off, cfg->ip_addr);
    off = append_be32(buf, cap, off, (uint32_t)cfg->prefix_len);
    off = append_utf(buf, cap, off, "gateway");
    off = append_be32(buf, cap, off, 0u); // no dest
    off = append_be32(buf, cap, off, 1u); // has gateway
    off = append_utf(buf, cap, off, cfg->gw_addr);
    off = append_utf(buf, cap, off, "dns");
    off = append_utf(buf, cap, off, dns1);
    if (strcmp(dns1, "223.5.5.5") != 0) {
        off = append_utf(buf, cap, off, "dns");
        off = append_utf(buf, cap, off, "223.5.5.5");
    }
    if (strcmp(dns1, "8.8.8.8") != 0) {
        off = append_utf(buf, cap, off, "dns");
        off = append_utf(buf, cap, off, "8.8.8.8");
    }
    off = append_utf(buf, cap, off, "id");
    off = append_utf(buf, cap, off, iface);
    off = append_utf(buf, cap, off, "eos");
    return (off <= cap) ? off : 0;
}

static void sync_ethernet_ipconfig_on_userdata(const OpenWsaBootConfig* cfg) {
    if (!cfg || !cfg->ip_addr[0] || !cfg->gw_addr[0]) return;
    uint8_t payload[512];
    const size_t payload_len = build_android_ipconfig_v3(cfg, payload, sizeof(payload));
    if (payload_len == 0) return;

    // Wait briefly for /dev/sde (SCSI LUN 4 = userdata.vhdx) and mount r/w before SELinux loads.
    if (!path_exists("/dev/sde")) {
        return;
    }
    ensure_dir("/mnt_udata", 0755);
    if (mount("/dev/sde", "/mnt_udata", "ext4", MS_NOATIME, NULL) != 0) {
        log_msg("WARN: mount(/dev/sde -> /mnt_udata) failed errno=%d (skipping ipconfig sync)", errno);
        return;
    }

    const char* misc_dir = "/mnt_udata/misc/apexdata/com.android.tethering/misc";
    const char* eth_dir  = "/mnt_udata/misc/apexdata/com.android.tethering/misc/ethernet";
    const char* cfg_path = "/mnt_udata/misc/apexdata/com.android.tethering/misc/ethernet/ipconfig.txt";

    struct stat st_misc;
    if (stat(misc_dir, &st_misc) == 0 && S_ISDIR(st_misc.st_mode)) {
        struct stat st_eth;
        if (stat(eth_dir, &st_eth) != 0) {
            (void)mkdir(eth_dir, 0770);
            if (chown(eth_dir, 1000, 1000) != 0) {}
        }
        const bool existed = (access(cfg_path, F_OK) == 0);
        // In-place O_TRUNC preserves existing SELinux xattr & ownership on ipconfig.txt!
        const int fd = open(cfg_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (fd >= 0) {
            size_t sent = 0;
            while (sent < payload_len) {
                const ssize_t w = write(fd, payload + sent, payload_len - sent);
                if (w <= 0) break;
                sent += (size_t)w;
            }
            (void)fsync(fd);
            close(fd);
            if (!existed) {
                if (chown(cfg_path, 1000, 1000) != 0) {}
            }
            log_msg("Synced Android Ethernet ipconfig.txt -> %s/%d gw=%s (%zu B, existed=%d)",
                    cfg->ip_addr, cfg->prefix_len, cfg->gw_addr, sent, existed ? 1 : 0);
        } else {
            log_msg("WARN: failed to open %s (errno=%d)", cfg_path, errno);
        }
    }

    sync();
    if (umount("/mnt_udata") != 0) {
        (void)umount2("/mnt_udata", MNT_DETACH);
    }
    (void)rmdir("/mnt_udata");
}

static int run_self_test(void) {
    OpenWsaBootConfig cfg;
    parse_cmdline_str(
        "initrd=\\openwsa-initrd.img openwsa.ip=172.29.0.42/20 openwsa.gw=172.29.0.1 "
        "openwsa.dns=172.29.0.1 openwsa.smoke=1 console=hvc0 androidboot.fstab_suffix=2.windows",
        &cfg);

    if (strcmp(cfg.ip_addr, "172.29.0.42") != 0 ||
        cfg.prefix_len != 20 ||
        strcmp(cfg.gw_addr, "172.29.0.1") != 0 ||
        strcmp(cfg.dns_addr, "172.29.0.1") != 0 ||
        strcmp(cfg.iface, "eth0") != 0 ||
        strcmp(cfg.root_dev, "/dev/sda") != 0 ||
        !cfg.smoke_mode) {
        fprintf(stderr, "[openwsa-init] FAIL cmdline parser test\n");
        return 1;
    }

    const uint32_t mask20 = ntohl(prefix_to_netmask_be(20));
    const uint32_t mask24 = ntohl(prefix_to_netmask_be(24));
    if (mask20 != 0xFFFFF000u || mask24 != 0xFFFFFF00u) {
        fprintf(stderr, "[openwsa-init] FAIL netmask test: /20=0x%08x /24=0x%08x\n", mask20, mask24);
        return 2;
    }

    uint8_t ipcfg[512];
    const size_t ipcfg_len = build_android_ipconfig_v3(&cfg, ipcfg, sizeof(ipcfg));
    if (ipcfg_len < 64 || ipcfg[0] != 0 || ipcfg[1] != 0 || ipcfg[2] != 0 || ipcfg[3] != 3) {
        fprintf(stderr, "[openwsa-init] FAIL ipconfig v3 serializer test (len=%zu)\n", ipcfg_len);
        return 3;
    }

    printf("[openwsa-init] Self-test PASSED (ip=%s/%d gw=%s dns=%s mask20=0x%08x ipcfg=%zu B)\n",
           cfg.ip_addr, cfg.prefix_len, cfg.gw_addr, cfg.dns_addr, mask20, ipcfg_len);
    return 0;
}

int main(int argc, char* argv[], char* envp[]) {
    if (argc >= 2 && strcmp(argv[1], "--self-test") == 0) {
        return run_self_test();
    }
    if (getpid() != 1) {
        fprintf(stderr, "openwsa-init must run as PID 1 (or pass --self-test)\n");
        return 1;
    }

    // Redirect standard streams to /dev/console if available once devtmpfs is up
    (void)mount_if_needed("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, "mode=0755");
    (void)mount_if_needed("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
    (void)mount_if_needed("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
    (void)mount_if_needed("tmpfs", "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755");

    log_msg("OpenWSA Stage 1B Guest Init started (PID 1)");

    OpenWsaBootConfig cfg;
    read_proc_cmdline(&cfg);
    log_msg("Config: iface=%s ip=%s/%d gw=%s dns=%s root=%s smoke=%d",
            cfg.iface,
            cfg.ip_addr[0] ? cfg.ip_addr : "(none)",
            cfg.prefix_len,
            cfg.gw_addr[0] ? cfg.gw_addr : "(none)",
            cfg.dns_addr[0] ? cfg.dns_addr : "(none)",
            cfg.root_dev,
            cfg.smoke_mode ? 1 : 0);

    setup_network(&cfg);

    if (cfg.smoke_mode) {
        log_smoke_inventory(&cfg);
        sync();
        sleep_ms(150);
        reboot(RB_POWER_OFF);
        for (;;) {
            pause();
        }
    }

    char resolved_root[64];
    if (!wait_for_root_device(cfg.root_dev, resolved_root, sizeof(resolved_root))) {
        log_msg("FATAL: root block device %s not found after 10s", cfg.root_dev);
        sync();
        reboot(RB_POWER_OFF);
        for (;;) {
            pause();
        }
    }

    ensure_dir("/distro", 0755);
    if (mount(resolved_root, "/distro", "ext4", MS_RDONLY | MS_NOATIME, NULL) != 0) {
        int e1 = errno;
        if (mount(resolved_root, "/distro", "erofs", MS_RDONLY | MS_NOATIME, NULL) != 0) {
            log_msg("FATAL: mount(%s -> /distro) failed ext4=%d erofs=%d",
                    resolved_root, e1, errno);
            sync();
            reboot(RB_POWER_OFF);
            for (;;) {
                pause();
            }
        }
        log_msg("Mounted %s on /distro (erofs, ro)", resolved_root);
    } else {
        log_msg("Mounted %s on /distro (ext4, ro)", resolved_root);
    }

    sync_ethernet_ipconfig_on_userdata(&cfg);
    (void)switch_root_and_exec("/distro", cfg.target_init, envp);
    sync();
    reboot(RB_POWER_OFF);
    for (;;) {
        pause();
    }
}
