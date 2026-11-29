// OpenWSA Clean-Room Open-Source Virtio-Ports Symlink Helper (replaces virtio_ports_create_links)
// Build: gcc -O2 -static -Wall -Wextra -Werror -s -o openwsa_virtio_ports openwsa_virtio_ports.c
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int main(void) {
    mkdir("/dev/virtio-ports", 0755);
    DIR* dir = opendir("/sys/class/virtio-ports");
    if (!dir) {
        return 0;
    }
    struct dirent* ent;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char name_path[256];
        snprintf(name_path, sizeof(name_path), "/sys/class/virtio-ports/%.128s/name", ent->d_name);
        int fd = open(name_path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        char port_name[128];
        memset(port_name, 0, sizeof(port_name));
        ssize_t n = read(fd, port_name, sizeof(port_name) - 1);
        close(fd);
        if (n <= 0) continue;
        while (n > 0 && (port_name[n - 1] == '\n' || port_name[n - 1] == '\r' || port_name[n - 1] == ' ')) {
            port_name[--n] = '\0';
        }
        if (port_name[0] == '\0' || strchr(port_name, '/') != NULL) continue;

        char dev_target[256];
        char link_path[256];
        snprintf(dev_target, sizeof(dev_target), "/dev/%.128s", ent->d_name);
        snprintf(link_path, sizeof(link_path), "/dev/virtio-ports/%.128s", port_name);
        unlink(link_path);
        (void)!symlink(dev_target, link_path);
    }
    closedir(dir);
    return 0;
}
