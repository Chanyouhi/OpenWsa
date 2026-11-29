/*
 * OpenWSA Clean-Room Gralloc5 / Virtio-GPU Common Definitions
 * 100% binary-compatible with open-source gfxstream libOpenglSystemCommon.so (WsaGralloc)
 * and vulkan.ranchu.so on BOTH x86_64 and i686.
 */
#ifndef OPENWSA_GRALLOC_COMMON_H
#define OPENWSA_GRALLOC_COMMON_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define WSA_GRALLOC_MAGIC 0xABCDDCBBu

/* Exact 100-byte (0x64) native_handle_t layout (numFds=1, numInts=21) read by WsaGralloc */
typedef struct wsa_gralloc_handle {
    int      version;         /* 0x00: sizeof(native_handle_t) = 12 */
    int      numFds;          /* 0x04: 1 */
    int      numInts;         /* 0x08: 21 */
    int      fd;              /* 0x0c: PRIME dmabuf fd */
    uint32_t hostHandle;      /* 0x10: VirtGpu resource handle */
    uint32_t usage;           /* 0x14: HAL 32-bit usage */
    uint32_t width;           /* 0x18: width in pixels */
    uint32_t height;          /* 0x1c: height in pixels */
    uint32_t format;          /* 0x20: HAL pixel format */
    uint32_t glFormat;        /* 0x24: GL format */
    uint32_t yuvSubFormat;    /* 0x28: 0=RGB, 1=YV12, 2=YCbCr_420_888 */
    uint32_t glType;          /* 0x2c: GL type */
    uint32_t allocSize;       /* 0x30: (usage & 0xFF) ? pixelBufSize : 0 */
    uint32_t reservedSize;    /* 0x34: reserved region size */
    uint32_t pixelBufSize;    /* 0x38: total pixel bytes */
    uint32_t nameSize;        /* 0x3c: byte length of UTF-8 name at nameOffset */
    uint32_t nameOffset;      /* 0x40: pixelBufSize + reservedSize */
    uint32_t bpp;             /* 0x44: bytes per pixel */
    uint32_t stride;          /* 0x48: pixel stride */
    uint32_t lockedUsage;     /* 0x4c: active lock usage */
    int32_t  lockLeft;        /* 0x50 */
    int32_t  lockTop;         /* 0x54 */
    int32_t  lockWidth;       /* 0x58 */
    int32_t  lockHeight;      /* 0x5c */
    uint32_t magic;           /* 0x60: 0xABCDDCBB */
} wsa_gralloc_handle_t;

_Static_assert(sizeof(wsa_gralloc_handle_t) == 0x64, "wsa_gralloc_handle_t must be 100 bytes");

/* Linux DRM / Virtio-GPU kernel UAPI structs & ioctl numbers (identical on x86_64 & i686) */
#define DRM_CLOEXEC 02000000
#define DRM_RDWR    2

#define DRM_IOCTL_GEM_CLOSE                  0x40086409UL
#define DRM_IOCTL_PRIME_HANDLE_TO_FD         0xc00c642dUL
#define DRM_IOCTL_PRIME_FD_TO_HANDLE         0xc00c642eUL
#define DRM_IOCTL_VIRTGPU_MAP                0xc0106441UL
#define DRM_IOCTL_VIRTGPU_EXECBUFFER         0xc0286442UL
#define DRM_IOCTL_VIRTGPU_GETPARAM           0xc0106443UL
#define DRM_IOCTL_VIRTGPU_RESOURCE_INFO      0xc0106445UL
#define DRM_IOCTL_VIRTGPU_TRANSFER_FROM_HOST 0xc02c6446UL
#define DRM_IOCTL_VIRTGPU_TRANSFER_TO_HOST   0xc02c6447UL
#define DRM_IOCTL_VIRTGPU_WAIT               0xc0086448UL
#define DRM_IOCTL_VIRTGPU_RESOURCE_CREATE_BLOB 0xc030644aUL
#define DRM_IOCTL_VIRTGPU_CONTEXT_INIT       0xc018644bUL

struct drm_gem_close {
    uint32_t handle;
    uint32_t pad;
};
struct drm_prime_handle {
    uint32_t handle;
    uint32_t flags;
    int32_t  fd;
};
struct drm_virtgpu_map {
    uint64_t offset;
    uint32_t handle;
    uint32_t pad;
};
struct drm_virtgpu_resource_info {
    uint32_t bo_handle;
    uint32_t res_handle;
    uint32_t size;
    uint32_t blob_mem;
};
struct drm_virtgpu_3d_box {
    uint32_t x, y, z, w, h, d;
};
struct drm_virtgpu_3d_transfer_to_host {
    uint32_t bo_handle;
    struct drm_virtgpu_3d_box box;
    uint32_t level;
    uint32_t offset;
    uint32_t stride;
    uint32_t layer_stride;
};
struct drm_virtgpu_3d_transfer_from_host {
    uint32_t bo_handle;
    struct drm_virtgpu_3d_box box;
    uint32_t level;
    uint32_t offset;
    uint32_t stride;
    uint32_t layer_stride;
};
struct drm_virtgpu_3d_wait {
    uint32_t handle;
    uint32_t flags;
};
struct drm_virtgpu_resource_create_blob {
    uint32_t blob_mem;
    uint32_t blob_flags;
    uint32_t bo_handle;
    uint32_t res_handle;
    uint64_t size;
    uint32_t pad;
    uint32_t cmd_size;
    uint64_t cmd;
    uint64_t blob_id;
};
struct drm_virtgpu_execbuffer {
    uint32_t flags;
    uint32_t size;
    uint64_t command;
    uint64_t bo_handles;
    uint32_t num_bo_handles;
    int32_t  fence_fd;
    uint32_t ring_idx;
    uint32_t pad;
};
struct drm_virtgpu_context_set_param {
    uint64_t param;
    uint64_t value;
};
struct drm_virtgpu_context_init {
    uint32_t num_params;
    uint32_t pad;
    uint64_t ctx_set_params;
};

/* Host VirtioGpuDevice 28-byte ColorBuffer creation command (0xB001) */
struct openwsa_create_cb_cmd {
    uint32_t cmd;          /* 0xB001 */
    uint32_t res_handle;
    uint32_t height;
    uint32_t width;
    uint32_t format;       /* GL format (0x1907 for RGBX_8888, else glFormat) */
    uint32_t internalFmt;  /* glFormat */
    uint32_t yuvSubFmt;    /* 0=RGB, 1=YV12, 2=YCbCr_420_888 */
};

/* HAL PixelFormat constants */
#define HAL_PF_RGBA_8888            0x01
#define HAL_PF_RGBX_8888            0x02
#define HAL_PF_RGB_888              0x03
#define HAL_PF_RGB_565              0x04
#define HAL_PF_BGRA_8888            0x05
#define HAL_PF_YCrCb_420_SP         0x11
#define HAL_PF_RGBA_FP16            0x16
#define HAL_PF_BLOB                 0x21
#define HAL_PF_IMPLEMENTATION_DEF   0x22
#define HAL_PF_YCbCr_420_888        0x23
#define HAL_PF_RGBA_1010102         0x2B
#define HAL_PF_YV12                 0x32315659
#define HAL_PF_Y16                  0x20363159

/* DRM FourCC codes */
#define FOURCC_CODE(a,b,c,d) ((uint32_t)(a) | ((uint32_t)(b)<<8) | ((uint32_t)(c)<<16) | ((uint32_t)(d)<<24))
#define DRM_FMT_ABGR8888     FOURCC_CODE('A','B','2','4')
#define DRM_FMT_XBGR8888     FOURCC_CODE('X','B','2','4')
#define DRM_FMT_BGR888       FOURCC_CODE('B','G','2','4')
#define DRM_FMT_RGB565       FOURCC_CODE('R','G','1','6')
#define DRM_FMT_ARGB8888     FOURCC_CODE('A','R','2','4')
#define DRM_FMT_ABGR16161616F FOURCC_CODE('A','B','4','H')
#define DRM_FMT_ABGR2101010  FOURCC_CODE('A','B','3','0')
#define DRM_FMT_R8           FOURCC_CODE('R','8',' ',' ')
#define DRM_FMT_YVU420       FOURCC_CODE('Y','V','1','2')
#define DRM_FMT_YUV420       FOURCC_CODE('Y','U','1','2')
#define DRM_FMT_NV21         FOURCC_CODE('N','V','2','1')

static inline uint32_t openwsa_drm_fourcc_from_hal(uint32_t fmt) {
    switch (fmt) {
        case HAL_PF_RGBA_8888:      return DRM_FMT_ABGR8888;
        case HAL_PF_RGBX_8888:      return DRM_FMT_XBGR8888;
        case HAL_PF_RGB_888:        return DRM_FMT_BGR888;
        case HAL_PF_RGB_565:        return DRM_FMT_RGB565;
        case HAL_PF_BGRA_8888:      return DRM_FMT_ARGB8888;
        case HAL_PF_RGBA_FP16:      return DRM_FMT_ABGR16161616F;
        case HAL_PF_RGBA_1010102:   return DRM_FMT_ABGR2101010;
        case HAL_PF_BLOB:           return DRM_FMT_R8;
        case HAL_PF_YV12:           return DRM_FMT_YVU420;
        case HAL_PF_YCbCr_420_888:  return DRM_FMT_YUV420;
        case HAL_PF_YCrCb_420_SP:   return DRM_FMT_NV21;
        case HAL_PF_Y16:            return FOURCC_CODE('R','1','6',' ');
        default:                    return DRM_FMT_ABGR8888;
    }
}

static inline bool openwsa_resolve_format(
    uint32_t req_fmt, uint64_t usage, uint32_t width, uint32_t height,
    uint32_t* out_fmt, uint32_t* out_gl_fmt, uint32_t* out_gl_type,
    uint32_t* out_yuv_sub, uint32_t* out_bpp, uint32_t* out_stride_px, uint32_t* out_pixel_bytes) {
    uint32_t fmt = req_fmt;
    if (fmt == HAL_PF_IMPLEMENTATION_DEF) {
        if (usage & 0x20000ULL /* CAMERA_WRITE */) {
            if (usage & 0x100ULL /* GPU_TEXTURE */) fmt = HAL_PF_RGBA_8888;
            else if (usage & 0x10000ULL /* VIDEO_ENCODER */) fmt = HAL_PF_YCrCb_420_SP;
            else fmt = HAL_PF_YCbCr_420_888;
        } else {
            fmt = HAL_PF_RGBA_8888;
        }
    }

    uint32_t gl_fmt = 0x1908u;  /* GL_RGBA */
    uint32_t gl_type = 0x1401u; /* GL_UNSIGNED_BYTE */
    uint32_t yuv_sub = 0u;
    uint32_t bpp = 4u;
    uint32_t align_mask = 0u;
    bool is_yuv = false;

    switch (fmt) {
        case HAL_PF_RGBA_8888:
        case HAL_PF_RGBX_8888:
        case HAL_PF_BGRA_8888:
            bpp = 4u; gl_fmt = 0x1908u; gl_type = 0x1401u; break;
        case HAL_PF_RGB_888:
            bpp = 3u; gl_fmt = 0x1907u; gl_type = 0x1401u; break;
        case HAL_PF_RGB_565:
            bpp = 2u; gl_fmt = 0x8d62u; gl_type = 0x8363u; break;
        case HAL_PF_RGBA_FP16:
            bpp = 8u; gl_fmt = 0x881au; gl_type = 0x140bu; break;
        case HAL_PF_RGBA_1010102:
            bpp = 4u; gl_fmt = 0x8059u; gl_type = 0x8368u; break;
        case HAL_PF_BLOB:
            bpp = 1u; gl_fmt = 0x1909u; gl_type = 0x1401u; break;
        case HAL_PF_Y16:
            bpp = 2u; gl_fmt = 0x1909u; gl_type = 0x1403u; align_mask = 31u; break;
        case HAL_PF_YV12:
            bpp = 1u; gl_fmt = 0x1907u; gl_type = 0x1401u; yuv_sub = 1u; align_mask = 15u; is_yuv = true; break;
        case HAL_PF_YCbCr_420_888:
            bpp = 1u; gl_fmt = 0x1908u; gl_type = 0x1401u; yuv_sub = 2u; align_mask = 0u; is_yuv = true; break;
        case HAL_PF_YCrCb_420_SP:
            bpp = 1u; gl_fmt = 0x1908u; gl_type = 0x1401u; yuv_sub = 2u; align_mask = 0u; is_yuv = true; break;
        default:
            return false;
    }

    uint64_t row_bytes = ((uint64_t)width * bpp + align_mask) & ~(uint64_t)align_mask;
    uint64_t total = row_bytes * (uint64_t)height;
    if (is_yuv) {
        uint64_t c_stride = ((row_bytes >> 1) + align_mask) & ~(uint64_t)align_mask;
        total += c_stride * (uint64_t)(height & ~1u);
    }
    if (total == 0) total = 4096;
    if (total > 0x7FFFFFFFULL) return false;

    *out_fmt = fmt;
    *out_gl_fmt = gl_fmt;
    *out_gl_type = gl_type;
    *out_yuv_sub = yuv_sub;
    *out_bpp = bpp;
    *out_stride_px = (uint32_t)(row_bytes / bpp);
    *out_pixel_bytes = (uint32_t)total;
    return true;
}

#endif /* OPENWSA_GRALLOC_COMMON_H */
