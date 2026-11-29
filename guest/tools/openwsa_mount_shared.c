// OpenWSA Clean-Room Open-Source Shared Folder Mounter (replaces mount_shared_folder)
// Build: gcc -O2 -static -Wall -Wextra -Werror -s -o openwsa_mount_shared openwsa_mount_shared.c
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

static void klog(const char* fmt, ...) {
    int fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (fd >= 0 && n > 0) {
        size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
        (void)!write(fd, buf, len);
        close(fd);
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        klog("<3>openwsa_mount_shared: usage: <virtiofs_tag> <target_dir> [selinux_ref_dir]\n");
        return 1;
    }
    const char* tag = argv[1];
    const char* target = argv[2];
    const char* ref_dir = (argc >= 4) ? argv[3] : NULL;

    mkdir(target, 02770);

    char ctx[256];
    memset(ctx, 0, sizeof(ctx));
    char opts[384];
    memset(opts, 0, sizeof(opts));

    if (ref_dir && ref_dir[0] != '\0') {
        ssize_t n = getxattr(ref_dir, "security.selinux", ctx, sizeof(ctx) - 1);
        if (n > 0) {
            while (n > 0 && (ctx[n - 1] == '\0' || ctx[n - 1] == '\n')) --n;
            ctx[n] = '\0';
            // Quote SELinux context when it contains commas (e.g. :s0:c64,c256,c512,c768),
            // otherwise Linux mount(2) splits on commas and fails with EINVAL (22)!
            if (strchr(ctx, ',') != NULL) {
                snprintf(opts, sizeof(opts), "context=\"%s\"", ctx);
            } else {
                snprintf(opts, sizeof(opts), "context=%s", ctx);
            }
        }
    }
    if (opts[0] == '\0') {
        snprintf(opts, sizeof(opts), "context=u:object_r:media_rw_data_file:s0");
    }

    if (mount(tag, target, "virtiofs", MS_NOSUID | MS_NODEV | MS_NOATIME, opts) != 0) {
        if (errno == EBUSY) {
            klog("<6>openwsa_mount_shared: %s already mounted on %s\n", tag, target);
            return 0;
        }
        int first_err = errno;
        const char* fallback_opts = "context=u:object_r:media_rw_data_file:s0";
        if (strcmp(opts, fallback_opts) != 0 &&
            mount(tag, target, "virtiofs", MS_NOSUID | MS_NODEV | MS_NOATIME, fallback_opts) == 0) {
            klog("<6>openwsa_mount_shared: mounted virtiofs '%s' -> %s (%s, fallback after errno=%d)\n",
                 tag, target, fallback_opts, first_err);
            return 0;
        }
        klog("<4>openwsa_mount_shared: mount(%s -> %s, %s) failed errno=%d\n", tag, target, opts, first_err);
        return 0; // non-fatal when user folder sharing is disabled
    }
    klog("<6>openwsa_mount_shared: mounted virtiofs '%s' -> %s (%s)\n", tag, target, opts);
    return 0;
}
