/*
 * OpenWSA Clean-Room Android 15 AIDL Graphics Allocator V2 HAL Service
 * Replaces Microsoft /vendor/bin/hw/android.hardware.graphics.allocator@4.0-service.windows.
 *
 * Exposes android.hardware.graphics.allocator.IAllocator/default (AIDL V2) over
 * libbinder_ndk.so (ZERO HIDL, ZERO libdrm, ZERO libprotobuf, ZERO libc++),
 * allocating Virtio-GPU ColorBuffers directly via Linux DRM ioctls on /dev/dri/renderD128
 * with 100% binary-compatible 100-byte wsa_gralloc_handle_t for gfxstream EGL & Vulkan.
 */
#define OPENWSA_DEFINE_BIONIC_START
#include "openwsa_bionic_crt.h"
#include "openwsa_gralloc_common.h"

/* Minimal Bionic libc / POSIX declarations (freestanding build) */
extern int    open(const char* pathname, int flags, ...);
extern int    close(int fd);
extern int    ioctl(int fd, unsigned long request, ...);
extern void*  mmap64(void* addr, size_t length, int prot, int flags, int fd, int64_t offset);
extern int    munmap(void* addr, size_t length);
extern void*  malloc(size_t size);
extern void*  calloc(size_t nmemb, size_t size);
extern void   free(void* ptr);
extern void*  memcpy(void* dest, const void* src, size_t n);
extern void*  memset(void* s, int c, size_t n);
extern size_t strnlen(const char* s, size_t maxlen);
extern int    pthread_mutex_lock(void* m);
extern int    pthread_mutex_unlock(void* m);
extern int*   __errno(void);

#define O_RDWR     2
#define O_CLOEXEC  02000000
#define PROT_READ  1
#define PROT_WRITE 2
#define MAP_SHARED 1
#define MAP_FAILED ((void*)(-1))
#define EINTR      4
#define EAGAIN     11

#define LOG_TAG "OpenWsaAllocator"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN,  LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

static const char* const kAllocDesc = "android.hardware.graphics.allocator.IAllocator";
static const char* const kAllocInst = "android.hardware.graphics.allocator.IAllocator/default";
static const char* const kAllocHash = "9499fec09c544e9de5be3c87125721600f8ade66";
static const char* const kMapperSuffix = "openwsa";

#define TX_ALLOCATE                   (FIRST_CALL_TRANSACTION + 0u) /* 1 */
#define TX_ALLOCATE2                  (FIRST_CALL_TRANSACTION + 1u) /* 2 */
#define TX_IS_SUPPORTED               (FIRST_CALL_TRANSACTION + 2u) /* 3 */
#define TX_GET_IMAPPER_LIBRARY_SUFFIX (FIRST_CALL_TRANSACTION + 3u) /* 4 */

/* AIDL android.hardware.graphics.allocator.AllocationError */
#define ALLOC_ERR_BAD_DESCRIPTOR 1
#define ALLOC_ERR_NO_RESOURCES   5
#define ALLOC_ERR_UNSUPPORTED    7

/* Protected buffer usage bit (BufferUsage::PROTECTED = 1 << 14) */
#define USAGE_PROTECTED (1ULL << 14)

static uint64_t g_drm_lock[8];
static int      g_drm_fd = -1;

static int drm_ioctl_retry(int fd, unsigned long req, void* arg) {
    int r;
    do {
        r = ioctl(fd, req, arg);
    } while (r == -1 && (*__errno() == EINTR || *__errno() == EAGAIN));
    return r;
}

static int get_drm_fd(void) {
    pthread_mutex_lock(g_drm_lock);
    if (g_drm_fd >= 0) {
        int fd = g_drm_fd;
        pthread_mutex_unlock(g_drm_lock);
        return fd;
    }

    int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        LOGE("open(/dev/dri/renderD128) failed errno=%d", *__errno());
        pthread_mutex_unlock(g_drm_lock);
        return -1;
    }

    /* Initialize Virtio-GPU context with capset 3 (gfxstream) */
    struct drm_virtgpu_context_set_param param;
    param.param = 1ULL; /* VIRTGPU_CONTEXT_PARAM_CAPSET_ID */
    param.value = 3ULL; /* VIRTGPU_CAPSET_GFXSTREAM */
    struct drm_virtgpu_context_init cinit;
    cinit.num_params = 1;
    cinit.pad = 0;
    cinit.ctx_set_params = (uint64_t)(uintptr_t)&param;
    if (drm_ioctl_retry(fd, DRM_IOCTL_VIRTGPU_CONTEXT_INIT, &cinit) != 0) {
        LOGW("VIRTGPU_CONTEXT_INIT(capset=3) returned errno=%d (continuing with default ctx)", *__errno());
    } else {
        LOGI("Initialized Virtio-GPU DRM fd=%d (capset=3)", fd);
    }

    g_drm_fd = fd;
    pthread_mutex_unlock(g_drm_lock);
    return fd;
}

/* ---- Parcel helpers ---- */
static binder_status_t write_ok(AParcel* out) {
    AStatus* st = AStatus_newOk();
    binder_status_t r = AParcel_writeStatusHeader(out, st);
    AStatus_delete(st);
    return r;
}

static binder_status_t write_svc_err(AParcel* out, int32_t code) {
    AStatus* st = AStatus_fromServiceSpecificError(code);
    binder_status_t r = AParcel_writeStatusHeader(out, st);
    AStatus_delete(st);
    return r;
}

static binder_status_t write_ex_err(AParcel* out, int32_t ex) {
    AStatus* st = AStatus_fromExceptionCode(ex);
    binder_status_t r = AParcel_writeStatusHeader(out, st);
    AStatus_delete(st);
    return r;
}

typedef struct {
    char     name[128];
    int32_t  width;
    int32_t  height;
    int32_t  layerCount;
    int32_t  format;
    int64_t  usage;
    int64_t  reservedSize;
} bdi_t;

static bool bdi_name_alloc(void* arrayData, int32_t length, int8_t** outBuffer) {
    if (length != 128) return false;
    *outBuffer = (int8_t*)arrayData;
    return true;
}

static bool read_bdi_parcelable(const AParcel* in, bdi_t* out) {
    memset(out, 0, sizeof(*out));
    int32_t pres = 0;
    if (AParcel_readInt32(in, &pres) != STATUS_OK || pres == 0) return false;
    int32_t start_pos = AParcel_getDataPosition(in);
    int32_t psize = 0;
    if (AParcel_readInt32(in, &psize) != STATUS_OK || psize < 4) return false;
    int32_t end_pos = start_pos + psize;

    if (AParcel_readByteArray(in, out->name, bdi_name_alloc) != STATUS_OK) {
        AParcel_setDataPosition(in, end_pos);
        return false;
    }
    if (AParcel_readInt32(in, &out->width) != STATUS_OK ||
        AParcel_readInt32(in, &out->height) != STATUS_OK ||
        AParcel_readInt32(in, &out->layerCount) != STATUS_OK ||
        AParcel_readInt32(in, &out->format) != STATUS_OK ||
        AParcel_readInt64(in, &out->usage) != STATUS_OK ||
        AParcel_readInt64(in, &out->reservedSize) != STATUS_OK) {
        AParcel_setDataPosition(in, end_pos);
        return false;
    }
    /* Skip additionalOptions and any future V2+ fields cleanly */
    AParcel_setDataPosition(in, end_pos);
    return true;
}

static bool validate_bdi(const bdi_t* d,
                         uint32_t* out_fmt, uint32_t* out_gl_fmt, uint32_t* out_gl_type,
                         uint32_t* out_yuv_sub, uint32_t* out_bpp,
                         uint32_t* out_stride, uint32_t* out_pixel_bytes) {
    if (d->width <= 0 || d->height <= 0 || d->layerCount != 1) return false;
    if (d->reservedSize < 0 || d->reservedSize > (64LL * 1024 * 1024)) return false;
    if (((uint64_t)d->usage) & USAGE_PROTECTED) return false;
    return openwsa_resolve_format(
        (uint32_t)d->format, (uint64_t)d->usage,
        (uint32_t)d->width, (uint32_t)d->height,
        out_fmt, out_gl_fmt, out_gl_type, out_yuv_sub,
        out_bpp, out_stride, out_pixel_bytes);
}

static bool alloc_one_buffer(const bdi_t* d,
                             uint32_t fmt, uint32_t gl_fmt, uint32_t gl_type,
                             uint32_t yuv_sub, uint32_t bpp,
                             uint32_t stride, uint32_t pixel_bytes,
                             wsa_gralloc_handle_t* out_h) {
    int drm_fd = get_drm_fd();
    if (drm_fd < 0) return false;

    uint32_t name_len = (uint32_t)strnlen(d->name, 128);
    uint32_t res_sz   = (uint32_t)d->reservedSize;
    uint32_t name_off = pixel_bytes + res_sz;
    uint64_t raw_sz   = (uint64_t)name_off + (uint64_t)name_len;
    if (raw_sz == 0) raw_sz = 4096;
    uint64_t aligned_sz = (raw_sz + 4095ULL) & ~4095ULL;

    /* 1. Create Virtio-GPU blob (exact verified WSA params: blob_mem=2, blob_flags=1, blob_id=0) */
    struct drm_virtgpu_resource_create_blob cb;
    memset(&cb, 0, sizeof(cb));
    cb.blob_mem   = 2u; /* VIRTGPU_BLOB_MEM_HOST3D (WSA kernel/host) */
    cb.blob_flags = 1u; /* VIRTGPU_BLOB_FLAG_USE_MAPPABLE */
    cb.size       = aligned_sz;
    cb.blob_id    = 0ULL;
    if (drm_ioctl_retry(drm_fd, DRM_IOCTL_VIRTGPU_RESOURCE_CREATE_BLOB, &cb) != 0) {
        LOGE("RESOURCE_CREATE_BLOB(size=%llu) failed errno=%d", (unsigned long long)aligned_sz, *__errno());
        return false;
    }

    /* 2. Always map blob once before 0xB001 (matches MS allocator sequence) and write buffer name */
    {
        struct drm_virtgpu_map vmap;
        memset(&vmap, 0, sizeof(vmap));
        vmap.handle = cb.bo_handle;
        if (drm_ioctl_retry(drm_fd, DRM_IOCTL_VIRTGPU_MAP, &vmap) == 0) {
            void* ptr = mmap64(NULL, (size_t)aligned_sz, PROT_READ | PROT_WRITE,
                               MAP_SHARED, drm_fd, (int64_t)vmap.offset);
            if (ptr != MAP_FAILED) {
                if (name_len > 0) {
                    memcpy((uint8_t*)ptr + name_off, d->name, name_len);
                }
                munmap(ptr, (size_t)aligned_sz);
            }
        }
    }

    /* 3. Register host gfxstream ColorBuffer via 28-byte 0xB001 execbuffer */
    struct openwsa_create_cb_cmd cmd;
    cmd.cmd         = 0xB001u;
    cmd.res_handle  = cb.res_handle;
    cmd.height      = (uint32_t)d->height;
    cmd.width       = (uint32_t)d->width;
    cmd.format      = (fmt == HAL_PF_RGBX_8888) ? 0x1907u : gl_fmt;
    cmd.internalFmt = gl_fmt;
    cmd.yuvSubFmt   = yuv_sub;

    struct drm_virtgpu_execbuffer eb;
    memset(&eb, 0, sizeof(eb));
    eb.flags          = 0u;
    eb.size           = (uint32_t)sizeof(cmd);
    eb.command        = (uint64_t)(uintptr_t)&cmd;
    eb.bo_handles     = 0ULL;
    eb.num_bo_handles = 0u;
    eb.fence_fd       = -1;
    eb.ring_idx       = 0u;
    if (drm_ioctl_retry(drm_fd, DRM_IOCTL_VIRTGPU_EXECBUFFER, &eb) != 0) {
        LOGE("VIRTGPU_EXECBUFFER(0xB001 res=%u %dx%d fmt=0x%x) failed errno=%d",
             cb.res_handle, d->width, d->height, fmt, *__errno());
        struct drm_gem_close gc = { cb.bo_handle, 0 };
        drm_ioctl_retry(drm_fd, DRM_IOCTL_GEM_CLOSE, &gc);
        return false;
    }

    /* 4. Export PRIME dmabuf fd */
    struct drm_prime_handle ph;
    ph.handle = cb.bo_handle;
    ph.flags  = DRM_CLOEXEC | DRM_RDWR;
    ph.fd     = -1;
    if (drm_ioctl_retry(drm_fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &ph) != 0 || ph.fd < 0) {
        LOGE("PRIME_HANDLE_TO_FD(bo=%u) failed errno=%d", cb.bo_handle, *__errno());
        struct drm_gem_close gc = { cb.bo_handle, 0 };
        drm_ioctl_retry(drm_fd, DRM_IOCTL_GEM_CLOSE, &gc);
        return false;
    }

    /* Release allocator's local GEM handle; PRIME dmabuf fd keeps BO alive */
    struct drm_gem_close gc = { cb.bo_handle, 0 };
    drm_ioctl_retry(drm_fd, DRM_IOCTL_GEM_CLOSE, &gc);

    /* 5. Populate exact 100-byte wsa_gralloc_handle_t */
    /* Match MS allocator (0x474b): YUV / camera-write buffers always set CPU_READ|CPU_WRITE (0x33) so allocSize != 0 */
    uint64_t eff_usage = (uint64_t)d->usage;
    if (yuv_sub != 0u || (eff_usage & 0x20000ULL /* CAMERA_WRITE */) != 0ULL) {
        eff_usage |= 0x33ULL;
    }
    memset(out_h, 0, sizeof(*out_h));
    out_h->version      = 12; /* sizeof(native_handle_t) */
    out_h->numFds       = 1;
    out_h->numInts      = 21;
    out_h->fd           = ph.fd;
    out_h->hostHandle   = cb.res_handle;
    out_h->usage        = (uint32_t)(eff_usage & 0xFFFFFFFFULL);
    out_h->width        = (uint32_t)d->width;
    out_h->height       = (uint32_t)d->height;
    out_h->format       = fmt;
    out_h->glFormat     = gl_fmt;
    out_h->yuvSubFormat = yuv_sub;
    out_h->glType       = gl_type;
    out_h->allocSize    = ((eff_usage & 0xFFULL) != 0ULL) ? pixel_bytes : 0u;
    out_h->reservedSize = res_sz;
    out_h->pixelBufSize = pixel_bytes;
    out_h->nameSize     = name_len;
    out_h->nameOffset   = name_off;
    out_h->bpp          = bpp;
    out_h->stride       = stride;
    out_h->lockedUsage  = 0u;
    out_h->lockLeft     = 0;
    out_h->lockTop      = 0;
    out_h->lockWidth    = 0;
    out_h->lockHeight   = 0;
    out_h->magic        = WSA_GRALLOC_MAGIC;
    return true;
}

static binder_status_t write_native_handle_parcelable(AParcel* out, const wsa_gralloc_handle_t* h) {
    /* Non-null parcelable marker */
    AParcel_writeInt32(out, 1);
    int32_t sp = AParcel_getDataPosition(out);
    AParcel_writeInt32(out, 0);

    /* fds: ParcelFileDescriptor[1] */
    AParcel_writeInt32(out, 1);
    binder_status_t r = AParcel_writeParcelFileDescriptor(out, h->fd);
    if (r != STATUS_OK) return r;

    /* ints: int32[21] starting at &h->hostHandle */
    AParcel_writeInt32(out, 21);
    const int32_t* ints = (const int32_t*)(const void*)&h->hostHandle;
    for (int i = 0; i < 21; ++i) {
        r = AParcel_writeInt32(out, ints[i]);
        if (r != STATUS_OK) return r;
    }

    int32_t ep = AParcel_getDataPosition(out);
    AParcel_setDataPosition(out, sp);
    AParcel_writeInt32(out, ep - sp);
    AParcel_setDataPosition(out, ep);
    return STATUS_OK;
}

static binder_status_t handle_allocate2(const AParcel* in, AParcel* out) {
    bdi_t d;
    if (!read_bdi_parcelable(in, &d)) {
        return write_svc_err(out, ALLOC_ERR_BAD_DESCRIPTOR);
    }
    int32_t count = 0;
    if (AParcel_readInt32(in, &count) != STATUS_OK || count < 0 || count > 64) {
        return write_svc_err(out, ALLOC_ERR_BAD_DESCRIPTOR);
    }

    uint32_t fmt, gl_fmt, gl_type, yuv_sub, bpp, stride, pixel_bytes;
    if (!validate_bdi(&d, &fmt, &gl_fmt, &gl_type, &yuv_sub, &bpp, &stride, &pixel_bytes)) {
        LOGW("allocate2 unsupported: %dx%d layers=%d fmt=0x%x usage=0x%llx",
             d.width, d.height, d.layerCount, d.format, (unsigned long long)d.usage);
        return write_svc_err(out, ALLOC_ERR_UNSUPPORTED);
    }

    wsa_gralloc_handle_t* handles = NULL;
    if (count > 0) {
        handles = (wsa_gralloc_handle_t*)calloc((size_t)count, sizeof(wsa_gralloc_handle_t));
        if (!handles) return write_svc_err(out, ALLOC_ERR_NO_RESOURCES);
        for (int32_t i = 0; i < count; ++i) {
            handles[i].fd = -1;
            if (!alloc_one_buffer(&d, fmt, gl_fmt, gl_type, yuv_sub, bpp, stride, pixel_bytes, &handles[i])) {
                for (int32_t j = 0; j < i; ++j) {
                    if (handles[j].fd >= 0) close(handles[j].fd);
                }
                free(handles);
                return write_svc_err(out, ALLOC_ERR_NO_RESOURCES);
            }
        }
    }

    /* Write AllocationResult */
    write_ok(out);
    /* Non-null parcelable marker */
    AParcel_writeInt32(out, 1);
    int32_t sp = AParcel_getDataPosition(out);
    AParcel_writeInt32(out, 0);

    AParcel_writeInt32(out, (int32_t)stride);
    AParcel_writeInt32(out, count);
    for (int32_t i = 0; i < count; ++i) {
        write_native_handle_parcelable(out, &handles[i]);
    }

    int32_t ep = AParcel_getDataPosition(out);
    AParcel_setDataPosition(out, sp);
    AParcel_writeInt32(out, ep - sp);
    AParcel_setDataPosition(out, ep);

    if (handles) {
        for (int32_t i = 0; i < count; ++i) {
            if (handles[i].fd >= 0) close(handles[i].fd);
        }
        free(handles);
    }
    return STATUS_OK;
}

static binder_status_t handle_is_supported(const AParcel* in, AParcel* out) {
    bdi_t d;
    if (!read_bdi_parcelable(in, &d)) {
        write_ok(out);
        AParcel_writeBool(out, false);
        return STATUS_OK;
    }
    uint32_t fmt, gl_fmt, gl_type, yuv_sub, bpp, stride, pixel_bytes;
    bool ok = validate_bdi(&d, &fmt, &gl_fmt, &gl_type, &yuv_sub, &bpp, &stride, &pixel_bytes);
    write_ok(out);
    AParcel_writeBool(out, ok);
    return STATUS_OK;
}

static void* alloc_on_create(void* args) { return args; }
static void  alloc_on_destroy(void* ud)  { (void)ud; }

static binder_status_t alloc_on_transact(
    AIBinder* binder, transaction_code_t code, const AParcel* in, AParcel* out) {
    (void)binder;
    switch (code) {
        case TX_ALLOCATE:
            return write_ex_err(out, EX_UNSUPPORTED_OPERATION);
        case TX_ALLOCATE2:
            return handle_allocate2(in, out);
        case TX_IS_SUPPORTED:
            return handle_is_supported(in, out);
        case TX_GET_IMAPPER_LIBRARY_SUFFIX:
            write_ok(out);
            return AParcel_writeString(out, kMapperSuffix, 7);
        case AIDL_TRANSACTION_GET_INTERFACE_VERSION:
            write_ok(out);
            return AParcel_writeInt32(out, 2);
        case AIDL_TRANSACTION_GET_INTERFACE_HASH:
            write_ok(out);
            return AParcel_writeString(out, kAllocHash, 40);
        default:
            return STATUS_UNKNOWN_TRANSACTION;
    }
}

int openwsa_main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    LOGI("Starting OpenWSA Native AIDL IAllocator V2 service (suffix=%s)", kMapperSuffix);

    if (get_drm_fd() < 0) {
        LOGW("DRM render node not ready yet; will retry lazily on first allocation");
    }

    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();

    AIBinder_Class* cls = AIBinder_Class_define(
        kAllocDesc, alloc_on_create, alloc_on_destroy, alloc_on_transact);
    if (!cls) {
        LOGE("AIBinder_Class_define failed");
        return 1;
    }

    AIBinder* binder = AIBinder_new(cls, (void*)1);
    if (!binder) {
        LOGE("AIBinder_new failed");
        return 1;
    }
    AIBinder_markVintfStability(binder);

    binder_status_t st = AServiceManager_addService(binder, kAllocInst);
    if (st != STATUS_OK) {
        LOGE("AServiceManager_addService(%s) failed: %d", kAllocInst, st);
        AIBinder_decStrong(binder);
        return 1;
    }

    LOGI("Registered %s successfully", kAllocInst);
    ABinderProcess_joinThreadPool();
    AIBinder_decStrong(binder);
    return 0;
}
