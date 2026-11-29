#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <unistd.h>
#include <zlib.h>

#define BOOT_MAGIC "ANDROID!"
#define BOOT_MAGIC_SIZE 8
#define BOOT_V3_PAGE_SIZE 4096U
#define MAX_RAMDISK_COMPRESSED (32U * 1024U * 1024U)
#define MAX_RAMDISK_UNCOMPRESSED (64U * 1024U * 1024U)
#define STOCK_MARKER "OPENWSA_STOCK_RAMDISK_MARKER_V1"

typedef struct __attribute__((packed)) {
    char magic[8];
    uint32_t kernel_size;
    uint32_t ramdisk_size;
    uint32_t os_version;
    uint32_t header_size;
    uint32_t reserved[4];
    uint32_t header_version;
    char cmdline[1536];
} BootImgHeaderV3;

static int g_kmsg_fd = -1;
static char g_trace_buf[8192];
static size_t g_trace_len = 0;

static void flush_trace_to_misc(void) {
    char dev[64];
    char dir_path[] = "/sys/bus/scsi/devices/0:0:0:7/block";
    DIR* d = opendir(dir_path);
    if (!d) return;
    dev[0] = '\0';
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] != '.') {
            snprintf(dev, sizeof(dev), "%.63s", ent->d_name);
            break;
        }
    }
    closedir(d);
    if (!dev[0]) return;
    char sys_dev[128];
    snprintf(sys_dev, sizeof(sys_dev), "/sys/block/%s/dev", dev);
    FILE* f = fopen(sys_dev, "r");
    if (!f) return;
    unsigned int maj = 0, min = 0;
    int got = fscanf(f, "%u:%u", &maj, &min);
    fclose(f);
    if (got != 2) return;
    char blk[128];
    snprintf(blk, sizeof(blk), "/dev/block/%s", dev);
    mkdir("/dev/block", 0755);
    (void)mknod(blk, S_IFBLK | 0600, makedev(maj, min));
    int fd = open(blk, O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        char page[8192];
        memset(page, 0, sizeof(page));
        size_t n = g_trace_len < sizeof(page) - 1 ? g_trace_len : sizeof(page) - 1;
        memcpy(page, g_trace_buf, n);
        (void)!pwrite(fd, page, sizeof(page), 0x2000);
        fsync(fd);
        close(fd);
    }
}

static void klog(const char* fmt, ...) {
    if (g_kmsg_fd < 0) {
        g_kmsg_fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    }
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) {
        size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
        if (g_kmsg_fd >= 0) {
            (void)!write(g_kmsg_fd, buf, len);
        }
        if (g_trace_len + len < sizeof(g_trace_buf) - 1) {
            memcpy(g_trace_buf + g_trace_len, buf, len);
            g_trace_len += len;
            g_trace_buf[g_trace_len] = '\0';
        }
    }
}

static uint32_t align_up(uint32_t val, uint32_t align) {
    return (val + align - 1U) & ~(align - 1U);
}

static void mkdir_p(const char* path, mode_t mode) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';
    for (char* p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, mode);
            *p = '/';
        }
    }
    mkdir(tmp, mode);
}

static bool resolve_scsi_dev(int lun, char* out_name, size_t out_sz, int max_attempts) {
    char dir_path[128];
    snprintf(dir_path, sizeof(dir_path), "/sys/bus/scsi/devices/0:0:0:%d/block", lun);
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        DIR* d = opendir(dir_path);
        if (d) {
            struct dirent* ent;
            while ((ent = readdir(d)) != NULL) {
                if (ent->d_name[0] == '.') continue;
                snprintf(out_name, out_sz, "%.63s", ent->d_name);
                closedir(d);
                return true;
            }
            closedir(d);
        }
        usleep(20000);
    }
    return false;
}

static bool ensure_block_node(const char* dev_name, char* out_path, size_t out_sz) {
    snprintf(out_path, out_sz, "/dev/block/%s", dev_name);
    struct stat st;
    if (stat(out_path, &st) == 0 && S_ISBLK(st.st_mode)) {
        return true;
    }
    char sys_dev[128];
    snprintf(sys_dev, sizeof(sys_dev), "/sys/block/%s/dev", dev_name);
    FILE* f = fopen(sys_dev, "r");
    if (!f) return false;
    unsigned int maj = 0, min = 0;
    int got = fscanf(f, "%u:%u", &maj, &min);
    fclose(f);
    if (got != 2) return false;
    mkdir_p("/dev/block", 0755);
    unlink(out_path);
    if (mknod(out_path, S_IFBLK | 0600, makedev(maj, min)) != 0 && errno != EEXIST) {
        return false;
    }
    return true;
}

static bool read_file_exact(int fd, off_t offset, void* buf, size_t len) {
    if (lseek(fd, offset, SEEK_SET) != offset) return false;
    uint8_t* p = (uint8_t*)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t r = read(fd, p + got, len - got);
        if (r <= 0) return false;
        got += (size_t)r;
    }
    return true;
}

static bool decompress_gzip(const uint8_t* in_buf, size_t in_len, uint8_t** out_buf, size_t* out_len) {
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, 15 + 32) != Z_OK) return false;

    size_t cap = in_len * 4U;
    if (cap < 256U * 1024U) cap = 256U * 1024U;
    if (cap > MAX_RAMDISK_UNCOMPRESSED) cap = MAX_RAMDISK_UNCOMPRESSED;
    uint8_t* dst = (uint8_t*)malloc(cap);
    if (!dst) {
        inflateEnd(&zs);
        return false;
    }

    zs.next_in = (Bytef*)in_buf;
    zs.avail_in = (uInt)in_len;
    size_t total = 0;
    int ret = Z_OK;
    while (ret != Z_STREAM_END) {
        if (total == cap) {
            size_t next_cap = cap * 2U;
            if (next_cap > MAX_RAMDISK_UNCOMPRESSED) {
                free(dst);
                inflateEnd(&zs);
                return false;
            }
            uint8_t* ndst = (uint8_t*)realloc(dst, next_cap);
            if (!ndst) {
                free(dst);
                inflateEnd(&zs);
                return false;
            }
            dst = ndst;
            cap = next_cap;
        }
        zs.next_out = dst + total;
        zs.avail_out = (uInt)(cap - total);
        ret = inflate(&zs, Z_NO_FLUSH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            free(dst);
            inflateEnd(&zs);
            return false;
        }
        total = cap - zs.avail_out;
        if (zs.avail_in == 0 && ret != Z_STREAM_END) {
            // Handle concatenated gzip streams or truncated trailer cleanly
            break;
        }
    }
    inflateEnd(&zs);
    *out_buf = dst;
    *out_len = total;
    return total > 0;
}

static uint32_t parse_hex8(const char* s) {
    uint32_t v = 0;
    for (int i = 0; i < 8; ++i) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (uint32_t)(c - 'A' + 10);
    }
    return v;
}

static bool mem_contains(const uint8_t* hay, size_t hay_len, const char* needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0 || hay_len < nlen) return false;
    for (size_t i = 0; i + nlen <= hay_len; ++i) {
        if (hay[i] == (uint8_t)needle[0] && memcmp(hay + i, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

typedef struct {
    bool has_init;
    bool has_magisk;
    bool init_is_stock;
} CpioInspect;

static bool inspect_cpio(const uint8_t* data, size_t len, CpioInspect* out) {
    memset(out, 0, sizeof(*out));
    size_t off = 0;
    while (off + 110 <= len) {
        if (memcmp(data + off, "070701", 6) != 0 && memcmp(data + off, "070702", 6) != 0) {
            break;
        }
        uint32_t filesize = parse_hex8((const char*)(data + off + 54));
        uint32_t namesize = parse_hex8((const char*)(data + off + 94));
        size_t name_off = off + 110;
        if (namesize == 0 || name_off + namesize > len) return false;
        const char* name = (const char*)(data + name_off);
        size_t data_off = (name_off + namesize + 3U) & ~3U;
        if (data_off + filesize > len) return false;

        if (strcmp(name, "TRAILER!!!") == 0) {
            return true;
        }
        const char* norm = name;
        while (*norm == '.' && norm[1] == '/') norm += 2;
        while (*norm == '/') norm++;

        if (strcmp(norm, "init") == 0) {
            out->has_init = true;
            if (mem_contains(data + data_off, filesize, STOCK_MARKER)) {
                out->init_is_stock = true;
            }
        } else if (strcmp(norm, ".backup/.magisk") == 0 || strcmp(norm, ".backup/init") == 0) {
            out->has_magisk = true;
        }

        off = (data_off + filesize + 3U) & ~3U;
    }
    return out->has_init;
}

static bool extract_cpio_to(const uint8_t* data, size_t len, const char* root_dir) {
    size_t off = 0;
    while (off + 110 <= len) {
        if (memcmp(data + off, "070701", 6) != 0 && memcmp(data + off, "070702", 6) != 0) {
            break;
        }
        uint32_t mode = parse_hex8((const char*)(data + off + 14));
        uint32_t uid = parse_hex8((const char*)(data + off + 22));
        uint32_t gid = parse_hex8((const char*)(data + off + 30));
        uint32_t filesize = parse_hex8((const char*)(data + off + 54));
        uint32_t namesize = parse_hex8((const char*)(data + off + 94));
        size_t name_off = off + 110;
        if (namesize == 0 || name_off + namesize > len) return false;
        const char* name = (const char*)(data + name_off);
        size_t data_off = (name_off + namesize + 3U) & ~3U;
        if (data_off + filesize > len) return false;

        if (strcmp(name, "TRAILER!!!") == 0) {
            return true;
        }

        const char* norm = name;
        while (*norm == '.' && norm[1] == '/') norm += 2;
        while (*norm == '/') norm++;
        if (norm[0] != '\0' && strcmp(norm, ".") != 0 && strstr(norm, "..") == NULL) {
            char dst[1024];
            snprintf(dst, sizeof(dst), "%s/%s", root_dir, norm);

            // Ensure parent directory exists
            char* slash = strrchr(dst, '/');
            if (slash && slash != dst) {
                *slash = '\0';
                mkdir_p(dst, 0755);
                *slash = '/';
            }

            mode_t ftype = mode & S_IFMT;
            mode_t perms = mode & 07777;
            if (ftype == S_IFDIR) {
                mkdir_p(dst, perms ? perms : 0755);
                chmod(dst, perms ? perms : 0755);
                (void)!chown(dst, uid, gid);
            } else if (ftype == S_IFLNK) {
                char target[1024];
                size_t tlen = filesize < sizeof(target) - 1 ? filesize : sizeof(target) - 1;
                memcpy(target, data + data_off, tlen);
                target[tlen] = '\0';
                unlink(dst);
                if (symlink(target, dst) != 0) {
                    klog("<4>openwsa_init: symlink %s -> %s failed errno=%d\n", dst, target, errno);
                }
            } else if (ftype == S_IFREG || ftype == 0) {
                unlink(dst);
                int fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, perms ? perms : 0644);
                if (fd < 0) {
                    klog("<3>openwsa_init: create %s failed errno=%d\n", dst, errno);
                    return false;
                }
                size_t written = 0;
                while (written < filesize) {
                    ssize_t w = write(fd, data + data_off + written, filesize - written);
                    if (w <= 0) {
                        close(fd);
                        return false;
                    }
                    written += (size_t)w;
                }
                fchmod(fd, perms ? perms : 0644);
                (void)!fchown(fd, uid, gid);
                close(fd);
            }
        }

        off = (data_off + filesize + 3U) & ~3U;
    }
    return true;
}

static bool is_under_prefix(const char* path, const char* prefix) {
    size_t plen = strlen(prefix);
    if (strncmp(path, prefix, plen) != 0) return false;
    return path[plen] == '\0' || path[plen] == '/';
}

static int cmp_str_len(const void* a, const void* b) {
    size_t la = strlen((const char*)a);
    size_t lb = strlen((const char*)b);
    return (la > lb) - (la < lb);
}

static bool try_boot_ramdisk(char** envp, bool force_ramdisk) {
    char boot_dev_name[64];
    char boot_dev_path[128];
    if (!resolve_scsi_dev(6, boot_dev_name, sizeof(boot_dev_name), 25)) {
        klog("<6>openwsa_init: SCSI 0:0:0:6 (boot.vhdx) not attached; stock boot\n");
        return false;
    }
    if (!ensure_block_node(boot_dev_name, boot_dev_path, sizeof(boot_dev_path))) {
        klog("<4>openwsa_init: failed block node for %s\n", boot_dev_name);
        return false;
    }

    int fd = open(boot_dev_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        klog("<4>openwsa_init: open(%s) failed errno=%d\n", boot_dev_path, errno);
        return false;
    }

    BootImgHeaderV3 hdr;
    if (!read_file_exact(fd, 0, &hdr, sizeof(hdr))) {
        close(fd);
        return false;
    }
    if (memcmp(hdr.magic, BOOT_MAGIC, BOOT_MAGIC_SIZE) != 0 ||
        (hdr.header_version != 3U && hdr.header_version != 4U)) {
        klog("<4>openwsa_init: %s is not ANDROID! v3/v4 boot.img\n", boot_dev_path);
        close(fd);
        return false;
    }
    if (hdr.ramdisk_size == 0 || hdr.ramdisk_size > MAX_RAMDISK_COMPRESSED) {
        klog("<6>openwsa_init: boot.img ramdisk_size=%u; stock boot\n", hdr.ramdisk_size);
        close(fd);
        return false;
    }

    off_t rd_off = (off_t)(BOOT_V3_PAGE_SIZE + align_up(hdr.kernel_size, BOOT_V3_PAGE_SIZE));
    uint8_t* comp = (uint8_t*)malloc(hdr.ramdisk_size);
    if (!comp) {
        close(fd);
        return false;
    }
    if (!read_file_exact(fd, rd_off, comp, hdr.ramdisk_size)) {
        free(comp);
        close(fd);
        return false;
    }
    close(fd);

    uint8_t* cpio = NULL;
    size_t cpio_len = 0;
    bool cpio_owned = false;
    if (hdr.ramdisk_size >= 2 && comp[0] == 0x1f && comp[1] == 0x8b) {
        if (!decompress_gzip(comp, hdr.ramdisk_size, &cpio, &cpio_len)) {
            klog("<3>openwsa_init: gzip decompress of boot.img ramdisk failed\n");
            free(comp);
            return false;
        }
        cpio_owned = true;
    } else if (hdr.ramdisk_size >= 6 && (memcmp(comp, "070701", 6) == 0 || memcmp(comp, "070702", 6) == 0)) {
        cpio = comp;
        cpio_len = hdr.ramdisk_size;
    } else {
        klog("<3>openwsa_init: unsupported ramdisk compression magic=%02x%02x\n", comp[0], comp[1]);
        free(comp);
        return false;
    }

    CpioInspect info;
    if (!inspect_cpio(cpio, cpio_len, &info) || !info.has_init) {
        klog("<4>openwsa_init: boot.img ramdisk has no /init; stock boot\n");
        if (cpio_owned) free(cpio);
        free(comp);
        return false;
    }

    klog("<6>openwsa_init: boot.img ramdisk inspected: has_init=%d has_magisk=%d stock=%d force=%d (cpio=%zu B)\n",
         info.has_init, info.has_magisk, info.init_is_stock, force_ramdisk, cpio_len);

    if (info.init_is_stock && !info.has_magisk && !force_ramdisk) {
        klog("<6>openwsa_init: stock ramdisk verified -> fast-path /system/bin/init\n");
        if (cpio_owned) free(cpio);
        free(comp);
        return false;
    }

    // Pivot into a real tmpfs ramdisk at /debug_ramdisk so magiskinit (or custom init)
    // runs as genuine PID 1 on TMPFS_MAGIC with system.vhdx at /system!
    const char* rd_root = "/debug_ramdisk";
    if (mount(NULL, "/", NULL, MS_PRIVATE | MS_REC, NULL) != 0) {
        klog("<4>openwsa_init: MS_PRIVATE on / failed errno=%d\n", errno);
    }
    if (mount("tmpfs", rd_root, "tmpfs", 0, "mode=0755") != 0) {
        klog("<3>openwsa_init: mount tmpfs on %s failed errno=%d\n", rd_root, errno);
        if (cpio_owned) free(cpio);
        free(comp);
        return false;
    }

    if (!extract_cpio_to(cpio, cpio_len, rd_root)) {
        klog("<3>openwsa_init: extract_cpio_to(%s) failed\n", rd_root);
        umount2(rd_root, MNT_DETACH);
        if (cpio_owned) free(cpio);
        free(comp);
        return false;
    }
    if (cpio_owned) free(cpio);
    free(comp);

    // Ensure /system and /.old_root exist in tmpfs ramdisk
    char rd_sys[128], rd_old[128];
    snprintf(rd_sys, sizeof(rd_sys), "%s/system", rd_root);
    snprintf(rd_old, sizeof(rd_old), "%s/.old_root", rd_root);
    mkdir_p(rd_sys, 0755);
    mkdir_p(rd_old, 0755);

    // Bind-mount clean system.vhdx (current /, non-recursive) onto /debug_ramdisk/system
    if (mount("/", rd_sys, NULL, MS_BIND, NULL) != 0) {
        klog("<3>openwsa_init: bind mount / -> %s failed errno=%d\n", rd_sys, errno);
        umount2(rd_root, MNT_DETACH);
        return false;
    }

    // Collect top-level mounts under / (excluding / and /debug_ramdisk) and move them into rd_root
    char raw_mounts[128][256];
    int n_raw = 0;
    FILE* mf = fopen("/proc/self/mountinfo", "r");
    if (mf) {
        char line[1024];
        while (fgets(line, sizeof(line), mf) && n_raw < 128) {
            int id, parent, maj, min;
            char root[256], target[256];
            if (sscanf(line, "%d %d %d:%d %255s %255s", &id, &parent, &maj, &min, root, target) == 6) {
                if (strcmp(target, "/") == 0) continue;
                if (is_under_prefix(target, rd_root)) continue;
                snprintf(raw_mounts[n_raw++], sizeof(raw_mounts[0]), "%s", target);
            }
        }
        fclose(mf);
    }
    qsort(raw_mounts, (size_t)n_raw, sizeof(raw_mounts[0]), cmp_str_len);

    char mounts[64][256];
    int n_mounts = 0;
    for (int i = 0; i < n_raw && n_mounts < 64; ++i) {
        bool skip = false;
        for (int j = 0; j < n_mounts; ++j) {
            if (strcmp(mounts[j], raw_mounts[i]) == 0 || is_under_prefix(raw_mounts[i], mounts[j])) {
                skip = true;
                break;
            }
        }
        if (!skip) {
            snprintf(mounts[n_mounts++], sizeof(mounts[0]), "%.255s", raw_mounts[i]);
        }
    }

    for (int i = 0; i < n_mounts; ++i) {
        char dst[512];
        snprintf(dst, sizeof(dst), "%s%.255s", rd_root, mounts[i]);
        mkdir_p(dst, 0755);
        if (mount(mounts[i], dst, NULL, MS_MOVE, NULL) != 0) {
            klog("<4>openwsa_init: MS_MOVE %s -> %s failed errno=%d\n", mounts[i], dst, errno);
        }
    }

    if (chdir(rd_root) != 0) {
        klog("<3>openwsa_init: chdir(%s) failed errno=%d\n", rd_root, errno);
        return false;
    }
    if (syscall(SYS_pivot_root, ".", ".old_root") != 0) {
        klog("<3>openwsa_init: pivot_root failed errno=%d\n", errno);
        return false;
    }
    if (chroot(".") != 0 || chdir("/") != 0) {
        klog("<3>openwsa_init: chroot(.) after pivot_root failed errno=%d\n", errno);
        return false;
    }
    umount2("/.old_root", MNT_DETACH);
    rmdir("/.old_root");

    klog("<6>openwsa_init: Pivoted into boot.img tmpfs ramdisk -> execve(/init)!\n");
    flush_trace_to_misc();
    if (g_kmsg_fd >= 0) {
        close(g_kmsg_fd);
        g_kmsg_fd = -1;
    }

    char* rd_argv[] = {"/init", NULL};
    execve("/init", rd_argv, envp);
    klog("<3>openwsa_init: execve(/init) in ramdisk failed errno=%d\n", errno);
    return false;
}

int main(int argc, char** argv, char** envp) {
    // CRITICAL: When magiskinit::second_stage() finishes patching SELinux + init.rc,
    // it calls execve("/init", ["/system/bin/init", "selinux_setup"]).
    // Because /init -> /system/bin/wsa_init (this binary), immediately pass through
    // any non-first-stage invocation (argc > 1) directly to real AOSP /system/bin/init!
    if (argc > 1 && argv[1] != NULL && argv[1][0] != '\0') {
        execve("/system/bin/init", argv, envp);
        return 1;
    }

    struct stat st;
    bool mounted_dev = false;
    bool mounted_proc = false;
    bool mounted_sys = false;

    // wslcore mini_init does NOT mount tmpfs on /dev inside read-only system.vhdx before /init!
    // Mount a temporary tmpfs on /dev so /dev/kmsg and /dev/block/sdg work cleanly.
    if (stat("/dev/kmsg", &st) != 0) {
        if (mount("tmpfs", "/dev", "tmpfs", MS_NOSUID, "mode=0755") == 0) {
            mounted_dev = true;
            (void)mknod("/dev/kmsg", S_IFCHR | 0600, makedev(1, 11));
            (void)mknod("/dev/null", S_IFCHR | 0666, makedev(1, 3));
            (void)mknod("/dev/zero", S_IFCHR | 0666, makedev(1, 5));
            (void)mknod("/dev/random", S_IFCHR | 0666, makedev(1, 8));
            (void)mknod("/dev/urandom", S_IFCHR | 0666, makedev(1, 9));
            (void)mknod("/dev/tty", S_IFCHR | 0666, makedev(5, 0));
            (void)mknod("/dev/ptmx", S_IFCHR | 0666, makedev(5, 2));
        }
    }
    if (stat("/proc/cmdline", &st) != 0) {
        mkdir_p("/proc", 0755);
        if (mount("proc", "/proc", "proc", 0, NULL) == 0) {
            mounted_proc = true;
        }
    }
    if (stat("/sys/bus", &st) != 0) {
        mkdir_p("/sys", 0755);
        if (mount("sysfs", "/sys", "sysfs", 0, NULL) == 0) {
            mounted_sys = true;
        }
    }

    char cmdline[4096];
    memset(cmdline, 0, sizeof(cmdline));
    int cfd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
    if (cfd >= 0) {
        (void)!read(cfd, cmdline, sizeof(cmdline) - 1);
        close(cfd);
    }

    bool unlocked = (strstr(cmdline, "androidboot.flash.locked=0") != NULL);
    bool skip_rd = (strstr(cmdline, "androidboot.openwsa.skip_ramdisk=1") != NULL);
    bool force_rd = (strstr(cmdline, "androidboot.openwsa.force_ramdisk=1") != NULL);

    klog("<6>openwsa_init: PID 1 start (unlocked=%d skip_rd=%d force_rd=%d mdev=%d mproc=%d msys=%d)\n",
         unlocked, skip_rd, force_rd, mounted_dev, mounted_proc, mounted_sys);

    if (unlocked && !skip_rd) {
        try_boot_ramdisk(envp, force_rd);
    }

    klog("<6>openwsa_init: handoff to /system/bin/init (umount dev=%d proc=%d sys=%d)\n",
         mounted_dev, mounted_proc, mounted_sys);
    if (g_kmsg_fd >= 0) {
        close(g_kmsg_fd);
        g_kmsg_fd = -1;
    }

    // Critical: AOSP FirstStageMain calls CHECKCALL(mount(...)) on /dev, /proc, /sys
    // which fatal-panic with EBUSY if still mounted!
    if (mounted_sys) {
        umount2("/sys", MNT_DETACH);
    }
    if (mounted_proc) {
        umount2("/proc", MNT_DETACH);
    }
    if (mounted_dev) {
        umount2("/dev", MNT_DETACH);
    }

    execve("/system/bin/init", argv, envp);
    return 1;
}
