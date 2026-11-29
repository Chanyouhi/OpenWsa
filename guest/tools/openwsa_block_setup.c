// OpenWSA Clean-Room Open-Source SCSI Block Setup Helper (replaces label_block_devices)
// Build: gcc -O2 -static -Wall -Wextra -Werror -s -o openwsa_block_setup openwsa_block_setup.c
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool resolve_scsi_dev(int lun, char* out, size_t out_sz) {
    char p[128];
    snprintf(p, sizeof(p), "/sys/bus/scsi/devices/0:0:0:%d/block", lun);
    DIR* d = opendir(p);
    if (!d) return false;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        snprintf(out, out_sz, "%.63s", ent->d_name);
        closedir(d);
        return true;
    }
    closedir(d);
    return false;
}

static void write_sysfs(const char* path, const char* val) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        (void)!write(fd, val, strlen(val));
        close(fd);
    }
}

int main(int argc, char** argv) {
    const bool post_boot = (argc >= 2 && strcmp(argv[1], "--post-boot") == 0);
    static const struct {
        int lun;
        const char* name;
        bool is_ro;
    } kParts[] = {
        {0, "system",     true},
        {1, "vendor",     true},
        {2, "system_ext", true},
        {3, "product",    true},
        {4, "userdata",   false},
        {5, "metadata",   false},
        {6, "boot",       false},
        {7, "misc",       false},
    };

    if (!post_boot) {
        mkdir("/dev/block/by-name", 0755);
    }

    for (size_t i = 0; i < sizeof(kParts) / sizeof(kParts[0]); ++i) {
        char dev[64];
        if (!resolve_scsi_dev(kParts[i].lun, dev, sizeof(dev))) continue;

        char sys_path[160];
        if (post_boot) {
            if (kParts[i].is_ro) {
                snprintf(sys_path, sizeof(sys_path), "/sys/block/%s/queue/read_ahead_kb", dev);
                write_sysfs(sys_path, "1024");
            }
            continue;
        }

        char target[128], link_p[128];
        snprintf(target, sizeof(target), "/dev/block/%s", dev);
        snprintf(link_p, sizeof(link_p), "/dev/block/by-name/%s", kParts[i].name);
        unlink(link_p);
        (void)!symlink(target, link_p);

        snprintf(sys_path, sizeof(sys_path), "/sys/block/%s/queue/rotational", dev);
        write_sysfs(sys_path, "0");

        snprintf(sys_path, sizeof(sys_path), "/sys/block/%s/queue/read_ahead_kb", dev);
        write_sysfs(sys_path, kParts[i].is_ro ? "4096" : "512");
    }
    return 0;
}
