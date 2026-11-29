#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int resolve_scsi(int lun, char* out, size_t sz) {
    char p[128];
    snprintf(p, sizeof(p), "/sys/bus/scsi/devices/0:0:0:%d/block", lun);
    DIR* d = opendir(p);
    if (!d) return 0;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        snprintf(out, sz, "%.63s", ent->d_name);
        closedir(d);
        return 1;
    }
    closedir(d);
    return 0;
}

int main(void) {
    static const struct {
        int lun;
        const char* name;
    } kParts[] = {
        {0, "system"},
        {1, "vendor"},
        {2, "system_ext"},
        {3, "product"},
        {4, "userdata"},
        {5, "metadata"},
        {6, "boot"},
        {7, "misc"},
    };
    mkdir("/dev/block", 0755);
    mkdir("/dev/block/by-name", 0755);
    chmod("/dev/block/by-name", 0755);

    for (size_t i = 0; i < sizeof(kParts) / sizeof(kParts[0]); ++i) {
        char dev[64];
        if (!resolve_scsi(kParts[i].lun, dev, sizeof(dev))) continue;
        char target[128], linkp[128];
        snprintf(target, sizeof(target), "/dev/block/%s", dev);
        snprintf(linkp, sizeof(linkp), "/dev/block/by-name/%s", kParts[i].name);
        unlink(linkp);
        (void)!symlink(target, linkp);
    }
    return 0;
}
