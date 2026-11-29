/*
 * OpenWSA Camera AIDL V1 HAL Service (openwsa_camera_hal)
 * Clean-room open-source replacement for Microsoft android.hardware.camera-service.windows.
 *
 * Implements:
 *   - android.hardware.camera.provider.ICameraProvider/internal/0 (AIDL V1)
 *   - android.hardware.camera.device.ICameraDevice (AIDL V1)
 *   - android.hardware.camera.device.ICameraDeviceSession (AIDL V1)
 *
 * Talks directly over AF_VSOCK to RcmServer (CID=2, port=35002) channel "Camera"
 * with zero librcm.so / libprotobuf dependency, and maps VirtioFs DAX shared
 * memory frames from /mnt/shared_mem/ into GraphicBufferMapper YCbCr/RGBA buffers.
 */
#define OPENWSA_DEFINE_BIONIC_START
#include "openwsa_bionic_crt.h"

typedef int64_t  ssize_t;
typedef uint32_t socklen_t;
typedef int64_t  off_t;

struct timespec { long tv_sec; long tv_nsec; };
struct sockaddr_vm {
    uint16_t svm_family;
    uint16_t svm_reserved1;
    uint32_t svm_port;
    uint32_t svm_cid;
    uint8_t  svm_zero[4];
};
struct timeval { long tv_sec; long tv_usec; };

#define AF_VSOCK           40
#define SOCK_STREAM        1
#define SOL_SOCKET         1
#define SO_RCVTIMEO        20
#define SO_SNDTIMEO        21
#define VMADDR_CID_ANY     0xFFFFFFFFu
#define VMADDR_CID_HOST    2u
#define VMADDR_PORT_ANY    0xFFFFFFFFu
#define RCM_HOST_PORT      35002u

#define O_RDONLY           0
#define PROT_READ          1
#define MAP_SHARED         1
#define MAP_FAILED         ((void*)(intptr_t)-1)
#define CLOCK_REALTIME     0
#define CLOCK_MONOTONIC    1
#define RTLD_NOW           2

/* libc / libdl / pthread / libcamera_metadata externs */
extern void*  malloc(size_t n);
extern void*  calloc(size_t nmemb, size_t size);
extern void   free(void* p);
extern void*  memcpy(void* d, const void* s, size_t n);
extern void*  memset(void* d, int c, size_t n);
extern int    strcmp(const char* a, const char* b);
extern int    strncmp(const char* a, const char* b, size_t n);
extern size_t strlen(const char* s);
extern int    snprintf(char* s, size_t n, const char* fmt, ...);
extern int    socket(int domain, int type, int protocol);
extern int    bind(int fd, const void* addr, socklen_t len);
extern int    listen(int fd, int backlog);
extern int    accept(int fd, void* addr, socklen_t* len);
extern int    connect(int fd, const void* addr, socklen_t len);
extern int    getsockname(int fd, void* addr, socklen_t* len);
extern int    setsockopt(int fd, int level, int optname, const void* optval, socklen_t optlen);
extern ssize_t recv(int fd, void* buf, size_t len, int flags);
extern ssize_t send(int fd, const void* buf, size_t len, int flags);
extern int    open(const char* path, int flags, ...);
extern int    close(int fd);
extern int    dup(int fd);
extern void*  mmap(void* addr, size_t len, int prot, int flags, int fd, off_t off);
extern int    munmap(void* addr, size_t len);
extern int    clock_gettime(int clk_id, struct timespec* tp);
extern int    usleep(uint32_t usec);
extern int    pthread_create(uint64_t* t, const void* a, void* (*fn)(void*), void* arg);
extern int    pthread_mutex_lock(void* m);
extern int    pthread_mutex_unlock(void* m);
extern int    pthread_cond_broadcast(void* c);
extern int    pthread_cond_timedwait(void* c, void* m, const struct timespec* abstime);
extern void*  dlopen(const char* filename, int flags);
extern void*  dlsym(void* handle, const char* symbol);

/* libcamera_metadata.so C API */
typedef struct camera_metadata camera_metadata_t;
extern camera_metadata_t* allocate_camera_metadata(size_t entry_capacity, size_t data_capacity);
extern void               free_camera_metadata(camera_metadata_t* dst);
extern int                add_camera_metadata_entry(camera_metadata_t* dst, uint32_t tag, const void* data, size_t data_count);
extern int                sort_camera_metadata(camera_metadata_t* dst);
extern size_t             get_camera_metadata_size(const camera_metadata_t* metadata);
extern int                validate_camera_metadata_structure(const camera_metadata_t* metadata, const size_t* expected_size);

/* native_handle_t & android_ycbcr & Rect (stable AOSP ABI) */
typedef struct native_handle {
    int version;
    int numFds;
    int numInts;
    int data[0];
} native_handle_t;

struct android_ycbcr {
    void*  y;
    void*  cb;
    void*  cr;
    size_t ystride;
    size_t cstride;
    size_t chroma_step;
    uint32_t reserved[8];
};

struct android_rect {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
};

/* Official Android LL-NDK libnativewindow.so AHardwareBuffer ABI (vendor-accessible!) */
typedef struct AHardwareBuffer AHardwareBuffer;
typedef struct AHardwareBuffer_Desc {
    uint32_t width;
    uint32_t height;
    uint32_t layers;
    uint32_t format;
    uint64_t usage;
    uint32_t stride;
    uint32_t rfu0;
    uint64_t rfu1;
} AHardwareBuffer_Desc;

typedef struct AHardwareBuffer_Plane {
    void*    data;
    uint32_t pixelStride;
    uint32_t rowStride;
} AHardwareBuffer_Plane;

typedef struct AHardwareBuffer_Planes {
    uint32_t              planeCount;
    AHardwareBuffer_Plane planes[4];
} AHardwareBuffer_Planes;

typedef int (*fn_ahb_create_from_handle_t)(const AHardwareBuffer_Desc* desc,
    const native_handle_t* handle, int32_t method, AHardwareBuffer** outBuffer);
typedef int (*fn_ahb_lock_planes_t)(AHardwareBuffer* buffer, uint64_t usage,
    int32_t fence, const struct android_rect* rect, AHardwareBuffer_Planes* outPlanes);
typedef int (*fn_ahb_lock_t)(AHardwareBuffer* buffer, uint64_t usage,
    int32_t fence, const struct android_rect* rect, void** outVirtualAddress);
typedef int (*fn_ahb_unlock_t)(AHardwareBuffer* buffer, int32_t* fence);
typedef void (*fn_ahb_release_t)(AHardwareBuffer* buffer);

static int g_ahb_ready = 0;
static fn_ahb_create_from_handle_t g_ahb_create_from_handle = NULL;
static fn_ahb_lock_planes_t        g_ahb_lock_planes = NULL;
static fn_ahb_lock_t               g_ahb_lock = NULL;
static fn_ahb_unlock_t             g_ahb_unlock = NULL;
static fn_ahb_release_t            g_ahb_release = NULL;

#define LOG_TAG "OpenWsaCameraHal"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN,  LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

static void init_gbm(void) {
    if (g_ahb_ready) return;
    void* h = dlopen("libnativewindow.so", RTLD_NOW);
    if (!h) { LOGE("dlopen(libnativewindow.so) failed"); return; }
    g_ahb_create_from_handle = (fn_ahb_create_from_handle_t)dlsym(h, "AHardwareBuffer_createFromHandle");
    g_ahb_lock_planes        = (fn_ahb_lock_planes_t)dlsym(h, "AHardwareBuffer_lockPlanes");
    g_ahb_lock               = (fn_ahb_lock_t)dlsym(h, "AHardwareBuffer_lock");
    g_ahb_unlock             = (fn_ahb_unlock_t)dlsym(h, "AHardwareBuffer_unlock");
    g_ahb_release            = (fn_ahb_release_t)dlsym(h, "AHardwareBuffer_release");
    if (g_ahb_create_from_handle && g_ahb_lock_planes && g_ahb_unlock && g_ahb_release) {
        g_ahb_ready = 1;
        LOGI("libnativewindow AHardwareBuffer ready: createFromHandle=%p lockPlanes=%p lock=%p unlock=%p release=%p",
             (void*)g_ahb_create_from_handle, (void*)g_ahb_lock_planes, (void*)g_ahb_lock,
             (void*)g_ahb_unlock, (void*)g_ahb_release);
    } else {
        LOGE("libnativewindow missing AHB symbols: create=%p lockPlanes=%p unlock=%p release=%p",
             (void*)g_ahb_create_from_handle, (void*)g_ahb_lock_planes, (void*)g_ahb_unlock, (void*)g_ahb_release);
    }
}

/* ============================================================================
 * 1. Direct AF_VSOCK RCM "Camera" Channel + Minimal Protobuf Wire Codec
 * ============================================================================ */

static int vsock_write_all(int fd, const void* buf, size_t len) {
    const uint8_t* p = (const uint8_t*)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static int vsock_read_all(int fd, void* buf, size_t len) {
    uint8_t* p = (uint8_t*)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    return 0;
}

static int rcm_open_channel(const char* name) {
    int lfd = socket(AF_VSOCK, SOCK_STREAM, 0);
    if (lfd < 0) return -1;
    struct sockaddr_vm lsa;
    memset(&lsa, 0, sizeof(lsa));
    lsa.svm_family = AF_VSOCK;
    lsa.svm_cid    = VMADDR_CID_ANY;
    lsa.svm_port   = VMADDR_PORT_ANY;
    if (bind(lfd, &lsa, sizeof(lsa)) != 0 || listen(lfd, 1) != 0) {
        close(lfd);
        return -1;
    }
    socklen_t slen = sizeof(lsa);
    if (getsockname(lfd, &lsa, &slen) != 0) {
        close(lfd);
        return -1;
    }
    uint32_t local_port = lsa.svm_port;

    int cfd = socket(AF_VSOCK, SOCK_STREAM, 0);
    if (cfd < 0) { close(lfd); return -1; }
    struct sockaddr_vm hsa;
    memset(&hsa, 0, sizeof(hsa));
    hsa.svm_family = AF_VSOCK;
    hsa.svm_cid    = VMADDR_CID_HOST;
    hsa.svm_port   = RCM_HOST_PORT;
    if (connect(cfd, &hsa, sizeof(hsa)) != 0) {
        close(cfd);
        close(lfd);
        return -1;
    }

    uint32_t name_len = (uint32_t)strlen(name);
    uint8_t pkt[96];
    uint32_t total = 24u + name_len + 1u;
    uint32_t hdr[6] = { total, 1u, 0u, local_port, name_len, 0u };
    memcpy(pkt, hdr, 24);
    memcpy(pkt + 24, name, name_len + 1u);
    int wrc = vsock_write_all(cfd, pkt, total);
    close(cfd);
    if (wrc != 0) { close(lfd); return -1; }

    struct timeval tv;
    tv.tv_sec = 4; tv.tv_usec = 0;
    setsockopt(lfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int ch = accept(lfd, NULL, NULL);
    close(lfd);
    if (ch >= 0) {
        tv.tv_sec = 5; tv.tv_usec = 0;
        setsockopt(ch, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(ch, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }
    return ch;
}

/* Minimal protobuf encoder/decoder */
typedef struct {
    uint8_t* data;
    size_t   len;
    size_t   cap;
} pbuf_t;

static void pb_put(pbuf_t* b, uint8_t v) {
    if (b->len < b->cap) b->data[b->len++] = v;
}
static void pb_varint(pbuf_t* b, uint64_t v) {
    do {
        uint8_t byte = (uint8_t)(v & 0x7Fu);
        v >>= 7;
        if (v) byte |= 0x80u;
        pb_put(b, byte);
    } while (v);
}
static void pb_tag_varint(pbuf_t* b, uint32_t fn, uint64_t v) {
    pb_varint(b, ((uint64_t)fn << 3) | 0u);
    pb_varint(b, v);
}
static void pb_tag_bytes(pbuf_t* b, uint32_t fn, const void* d, size_t n) {
    pb_varint(b, ((uint64_t)fn << 3) | 2u);
    pb_varint(b, n);
    if (b->len + n <= b->cap) {
        memcpy(b->data + b->len, d, n);
        b->len += n;
    }
}
static void pb_tag_str(pbuf_t* b, uint32_t fn, const char* s) {
    pb_tag_bytes(b, fn, s, strlen(s));
}
static int pb_read_varint(const uint8_t* d, size_t n, size_t* pos, uint64_t* out) {
    uint64_t v = 0;
    int shift = 0;
    while (*pos < n && shift < 64) {
        uint8_t byte = d[(*pos)++];
        v |= (uint64_t)(byte & 0x7Fu) << shift;
        if (!(byte & 0x80u)) { *out = v; return 1; }
        shift += 7;
    }
    return 0;
}
static int pb_skip(const uint8_t* d, size_t n, size_t* pos, uint32_t wt) {
    uint64_t v = 0;
    if (wt == 0) return pb_read_varint(d, n, pos, &v);
    if (wt == 1) { if (*pos + 8 > n) return 0; *pos += 8; return 1; }
    if (wt == 5) { if (*pos + 4 > n) return 0; *pos += 4; return 1; }
    if (wt == 2) {
        if (!pb_read_varint(d, n, pos, &v) || v > n - *pos) return 0;
        *pos += (size_t)v;
        return 1;
    }
    return 0;
}

/* ============================================================================
 * 2. Host Camera State & RPC Layer
 * ============================================================================ */

#define MAX_CAMERAS      4
#define MAX_MEDIA_TYPES  16
#define MAX_STREAMS      8
#define MAX_CACHED_BUFS  32

typedef struct {
    int32_t width;
    int32_t height;
    int32_t fps;
} cam_mode_t;

typedef struct {
    int32_t    host_id;
    int32_t    facing; /* 0 = FRONT, 1 = BACK */
    char       symlink[256];
    char       friendly_name[128];
    int        probed;
    int        num_modes;
    cam_mode_t modes[MAX_MEDIA_TYPES];
    int64_t    min_exp_ns;
    int64_t    max_exp_ns;
    int64_t    def_exp_ns;
} host_cam_t;

typedef struct {
    int32_t  camera_id;
    int32_t  width;
    int32_t  height;
    uint32_t buffer_size;
    uint32_t section_offset;
    int64_t  timestamp_ns;
    uint64_t seq;
} latest_sample_t;

static uint64_t g_rpc_mutex[8];
static uint64_t g_reply_mutex[8];
static uint64_t g_reply_cond[8]; /* zero-initialized = PTHREAD_COND_INITIALIZER on Bionic x86_64 */
static uint64_t g_sample_mutex[8];
static uint64_t g_sample_cond[8]; /* zero-initialized = PTHREAD_COND_INITIALIZER on Bionic x86_64 */
static int      g_cam_sock = -1;
static uint64_t g_next_call_id = 1;
static int      g_reader_started = 0;

static volatile uint64_t g_wait_call_id = 0;
static volatile int      g_reply_ready = 0;
static int32_t           g_reply_rc = -1;
static uint8_t           g_reply_buf[32768];
static size_t            g_reply_len = 0;

static int        g_num_cams = 0;
static host_cam_t g_cams[MAX_CAMERAS];
static latest_sample_t g_latest_sample;

static void parse_sample_callback(const uint8_t* payload, size_t len) {
    size_t pos = 0;
    uint32_t msg_type = 0;
    const uint8_t* sub = NULL;
    size_t slen = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!pb_read_varint(payload, len, &pos, &tag)) break;
        uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
        if (fn == 1 && wt == 0) { uint64_t v = 0; if (pb_read_varint(payload, len, &pos, &v)) msg_type = (uint32_t)v; }
        else if (fn == 4 && wt == 2) {
            uint64_t l = 0;
            if (!pb_read_varint(payload, len, &pos, &l) || l > len - pos) break;
            sub = payload + pos; slen = (size_t)l; pos += slen;
        } else if (!pb_skip(payload, len, &pos, wt)) break;
    }
    if (msg_type != 3 || !sub) return;

    latest_sample_t s;
    memset(&s, 0, sizeof(s));
    size_t sp = 0;
    int ok = 1;
    while (sp < slen) {
        uint64_t tag = 0;
        if (!pb_read_varint(sub, slen, &sp, &tag)) break;
        uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
        if (wt == 0) {
            uint64_t v = 0;
            if (!pb_read_varint(sub, slen, &sp, &v)) break;
            if (fn == 1) s.camera_id = (int32_t)v;
            else if (fn == 4) s.timestamp_ns = (int64_t)v;
            else if (fn == 7) s.width = (int32_t)v;
            else if (fn == 8) s.height = (int32_t)v;
            else if (fn == 9) s.buffer_size = (uint32_t)v;
            else if (fn == 10) s.section_offset = (uint32_t)v;
            else if (fn == 11) ok = (v != 0);
        } else if (!pb_skip(sub, slen, &sp, wt)) break;
    }
    if (ok && s.width > 0 && s.height > 0 && s.buffer_size > 0) {
        pthread_mutex_lock(g_sample_mutex);
        uint64_t next_seq = g_latest_sample.seq + 1;
        g_latest_sample = s;
        g_latest_sample.seq = next_seq;
        pthread_cond_broadcast(g_sample_cond);
        pthread_mutex_unlock(g_sample_mutex);
    }
}

static void* cam_vsock_reader_thread(void* arg) {
    (void)arg;
    uint8_t* frame = (uint8_t*)malloc(65536);
    if (!frame) return NULL;
    for (;;) {
        int fd = g_cam_sock;
        if (fd < 0) { usleep(50000); continue; }
        uint32_t flen = 0;
        if (vsock_read_all(fd, &flen, 4) != 0) {
            /* timeout or disconnect; check if still open */
            continue;
        }
        if (flen == 0 || flen > 65536) continue;
        if (vsock_read_all(fd, frame, flen) != 0) continue;

        /* ApiMessage envelope (matches RcmServer BuildApiCall/BuildApiReply):
         *   1: call_id (varint)
         *   2: is_reply (varint: 0=call, 1=reply)
         *   3: ret_code (varint)
         *   4: payload (bytes) */
        size_t pos = 0;
        uint64_t call_id = 0;
        uint64_t is_reply = 0;
        int32_t  ret_code = 0;
        const uint8_t* pay_bytes = NULL; size_t pay_len = 0;
        while (pos < flen) {
            uint64_t tag = 0;
            if (!pb_read_varint(frame, flen, &pos, &tag)) break;
            uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
            if (fn == 1 && wt == 0) pb_read_varint(frame, flen, &pos, &call_id);
            else if (fn == 2 && wt == 0) pb_read_varint(frame, flen, &pos, &is_reply);
            else if (fn == 3 && wt == 0) { uint64_t v = 0; if (pb_read_varint(frame, flen, &pos, &v)) ret_code = (int32_t)v; }
            else if (fn == 4 && wt == 2) {
                uint64_t l = 0;
                if (!pb_read_varint(frame, flen, &pos, &l) || l > flen - pos) break;
                pay_bytes = frame + pos; pay_len = (size_t)l; pos += pay_len;
            } else if (!pb_skip(frame, flen, &pos, wt)) break;
        }

        if (!is_reply && pay_bytes && pay_len > 0) {
            parse_sample_callback(pay_bytes, pay_len);
        } else if (is_reply) {
            pthread_mutex_lock(g_reply_mutex);
            if (call_id == g_wait_call_id) {
                g_reply_rc = ret_code;
                if (pay_bytes && pay_len > 0 && pay_len <= sizeof(g_reply_buf)) {
                    memcpy(g_reply_buf, pay_bytes, pay_len);
                    g_reply_len = pay_len;
                } else {
                    g_reply_len = 0;
                }
                g_reply_ready = 1;
                pthread_cond_broadcast(g_reply_cond);
            }
            pthread_mutex_unlock(g_reply_mutex);
        }
    }
    return NULL;
}

static int ensure_camera_channel(void) {
    if (g_cam_sock >= 0) return 0;
    for (int attempt = 0; attempt < 5; ++attempt) {
        int fd = rcm_open_channel("Camera");
        if (fd >= 0) {
            g_cam_sock = fd;
            if (!g_reader_started) {
                g_reader_started = 1;
                uint64_t tid = 0;
                pthread_create(&tid, NULL, cam_vsock_reader_thread, NULL);
            }
            LOGI("Connected direct AF_VSOCK Camera channel (fd=%d)", fd);
            return 0;
        }
        usleep(200000);
    }
    LOGW("Failed to connect AF_VSOCK Camera channel");
    return -1;
}

static int cam_rpc(const uint8_t* payload, size_t plen, uint8_t* out_reply, size_t* out_len) {
    pthread_mutex_lock(g_rpc_mutex);
    if (ensure_camera_channel() != 0) {
        pthread_mutex_unlock(g_rpc_mutex);
        return -1;
    }
    uint64_t cid = g_next_call_id++;
    /* ApiMessage envelope: 1: call_id, 2: is_reply(0), 3: ret_code(0), 4: payload */
    uint8_t env_buf[1100];
    pbuf_t eb = { env_buf + 4, 0, sizeof(env_buf) - 4 };
    pb_tag_varint(&eb, 1, cid);
    pb_tag_varint(&eb, 2, 0u);
    pb_tag_varint(&eb, 3, 0u);
    pb_tag_bytes(&eb, 4, payload, plen);
    uint32_t flen = (uint32_t)eb.len;
    memcpy(env_buf, &flen, 4);

    pthread_mutex_lock(g_reply_mutex);
    g_reply_ready = 0;
    g_reply_rc = -1;
    g_reply_len = 0;
    g_wait_call_id = cid;
    pthread_mutex_unlock(g_reply_mutex);

    if (vsock_write_all(g_cam_sock, env_buf, 4 + flen) != 0) {
        close(g_cam_sock);
        g_cam_sock = -1;
        pthread_mutex_lock(g_reply_mutex);
        g_wait_call_id = 0;
        pthread_mutex_unlock(g_reply_mutex);
        pthread_mutex_unlock(g_rpc_mutex);
        return -1;
    }

    /* Event-driven condvar wait (ZERO usleep polling!) */
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 4;
    pthread_mutex_lock(g_reply_mutex);
    while (!g_reply_ready) {
        if (pthread_cond_timedwait(g_reply_cond, g_reply_mutex, &deadline) != 0) {
            break;
        }
    }
    int rc = g_reply_ready ? g_reply_rc : -1;
    if (g_reply_ready && out_reply && out_len) {
        size_t cp = g_reply_len < *out_len ? g_reply_len : *out_len;
        if (cp > 0) memcpy(out_reply, g_reply_buf, cp);
        *out_len = cp;
    }
    g_wait_call_id = 0;
    pthread_mutex_unlock(g_reply_mutex);
    pthread_mutex_unlock(g_rpc_mutex);
    return rc;
}

static void host_probe_camera(host_cam_t* cam) {
    if (cam->probed) return;
    cam->probed = 1;
    cam->min_exp_ns = 100000LL;
    cam->max_exp_ns = 100000000LL;
    cam->def_exp_ns = 33333333LL;
    cam->num_modes = 0;

    uint8_t sub[320], msg[384], rep[8192];
    pbuf_t sb = { sub, 0, sizeof(sub) };
    pb_tag_str(&sb, 1, cam->symlink);
    pb_tag_varint(&sb, 2, (uint64_t)(uint32_t)cam->host_id);
    pbuf_t mb = { msg, 0, sizeof(msg) };
    pb_tag_varint(&mb, 1, 2); /* CreateHostCamera */
    pb_tag_bytes(&mb, 3, sb.data, sb.len);
    size_t rlen = sizeof(rep);
    if (cam_rpc(mb.data, mb.len, rep, &rlen) == 0 && rlen > 0) {
        /* Parse field 3 (CreateHostCamera reply) -> field 7 (StreamCategory cat=0 -> repeated field 2 MediaType) */
        size_t p = 0;
        while (p < rlen) {
            uint64_t tag = 0;
            if (!pb_read_varint(rep, rlen, &p, &tag)) break;
            uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
            if (fn == 3 && wt == 2) {
                uint64_t cl = 0;
                if (!pb_read_varint(rep, rlen, &p, &cl) || cl > rlen - p) break;
                const uint8_t* c = rep + p; size_t cp = 0;
                while (cp < cl) {
                    uint64_t ctag = 0;
                    if (!pb_read_varint(c, (size_t)cl, &cp, &ctag)) break;
                    uint32_t cfn = (uint32_t)(ctag >> 3), cwt = (uint32_t)(ctag & 7u);
                    if (cfn == 7 && cwt == 2) {
                        uint64_t scl = 0;
                        if (!pb_read_varint(c, (size_t)cl, &cp, &scl) || scl > cl - cp) break;
                        const uint8_t* sc = c + cp; size_t scp = 0;
                        uint32_t cat = 99;
                        while (scp < scl) {
                            uint64_t sctag = 0;
                            if (!pb_read_varint(sc, (size_t)scl, &scp, &sctag)) break;
                            uint32_t scfn = (uint32_t)(sctag >> 3), scwt = (uint32_t)(sctag & 7u);
                            if (scfn == 1 && scwt == 0) {
                                uint64_t v = 0; pb_read_varint(sc, (size_t)scl, &scp, &v); cat = (uint32_t)v;
                            } else if (scfn == 2 && scwt == 2 && cat == 0 && cam->num_modes < MAX_MEDIA_TYPES) {
                                uint64_t ml = 0;
                                if (!pb_read_varint(sc, (size_t)scl, &scp, &ml) || ml > scl - scp) break;
                                const uint8_t* mt = sc + scp; size_t mp = 0;
                                int32_t mw = 0, mh = 0, mfps = 30;
                                while (mp < ml) {
                                    uint64_t mtag = 0;
                                    if (!pb_read_varint(mt, (size_t)ml, &mp, &mtag)) break;
                                    uint32_t mfn = (uint32_t)(mtag >> 3), mwt = (uint32_t)(mtag & 7u);
                                    if (mwt == 0) {
                                        uint64_t mv = 0; pb_read_varint(mt, (size_t)ml, &mp, &mv);
                                        if (mfn == 1) mh = (int32_t)mv;
                                        else if (mfn == 2) mw = (int32_t)mv;
                                        else if (mfn == 4) mfps = (int32_t)mv;
                                    } else if (!pb_skip(mt, (size_t)ml, &mp, mwt)) break;
                                }
                                if (mw >= 320 && mh >= 240) {
                                    cam->modes[cam->num_modes].width = mw;
                                    cam->modes[cam->num_modes].height = mh;
                                    cam->modes[cam->num_modes].fps = mfps > 0 ? mfps : 30;
                                    cam->num_modes++;
                                }
                                scp += (size_t)ml;
                            } else if (!pb_skip(sc, (size_t)scl, &scp, scwt)) break;
                        }
                        cp += (size_t)scl;
                    } else if (!pb_skip(c, (size_t)cl, &cp, cwt)) break;
                }
                p += (size_t)cl;
            } else if (!pb_skip(rep, rlen, &p, wt)) break;
        }
    }
    if (cam->num_modes == 0) {
        cam->modes[0] = (cam_mode_t){ 640, 480, 30 };
        cam->modes[1] = (cam_mode_t){ 1280, 720, 30 };
        cam->num_modes = 2;
    }
    LOGI("Probed host camera id=%d '%s' modes=%d (first=%dx%d)",
         cam->host_id, cam->friendly_name, cam->num_modes, cam->modes[0].width, cam->modes[0].height);
}

static void host_enumerate_cameras(void) {
    uint8_t msg[16], rep[8192];
    pbuf_t mb = { msg, 0, sizeof(msg) };
    pb_tag_varint(&mb, 1, 1); /* EnumerateDevices */
    size_t rlen = sizeof(rep);
    if (cam_rpc(mb.data, mb.len, rep, &rlen) != 0 || rlen == 0) {
        LOGW("EnumerateDevices RPC failed");
        return;
    }

    int count = 0;
    size_t p = 0;
    while (p < rlen) {
        uint64_t tag = 0;
        if (!pb_read_varint(rep, rlen, &p, &tag)) break;
        uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
        if (fn == 2 && wt == 2) {
            uint64_t el = 0;
            if (!pb_read_varint(rep, rlen, &p, &el) || el > rlen - p) break;
            const uint8_t* eb = rep + p; size_t ep = 0;
            while (ep < el && count < MAX_CAMERAS) {
                uint64_t etag = 0;
                if (!pb_read_varint(eb, (size_t)el, &ep, &etag)) break;
                uint32_t efn = (uint32_t)(etag >> 3), ewt = (uint32_t)(etag & 7u);
                if (efn == 1 && ewt == 2) {
                    uint64_t cil = 0;
                    if (!pb_read_varint(eb, (size_t)el, &ep, &cil) || cil > el - ep) break;
                    const uint8_t* ci = eb + ep; size_t cip = 0;
                    host_cam_t* c = &g_cams[count];
                    memset(c, 0, sizeof(*c));
                    c->facing = (count == 0) ? 0 /* FRONT */ : 1 /* BACK */;
                    while (cip < cil) {
                        uint64_t ctag = 0;
                        if (!pb_read_varint(ci, (size_t)cil, &cip, &ctag)) break;
                        uint32_t cfn = (uint32_t)(ctag >> 3), cwt = (uint32_t)(ctag & 7u);
                        if (cwt == 0) {
                            uint64_t v = 0; pb_read_varint(ci, (size_t)cil, &cip, &v);
                            if (cfn == 1) c->host_id = (int32_t)v;
                            else if (cfn == 3) c->facing = (v == 5u) ? 1 : 0;
                        } else if (cwt == 2) {
                            uint64_t sl = 0;
                            if (!pb_read_varint(ci, (size_t)cil, &cip, &sl) || sl > cil - cip) break;
                            if (cfn == 2) {
                                size_t n = sl < sizeof(c->symlink) - 1 ? (size_t)sl : sizeof(c->symlink) - 1;
                                memcpy(c->symlink, ci + cip, n); c->symlink[n] = '\0';
                            } else if (cfn == 4) {
                                size_t n = sl < sizeof(c->friendly_name) - 1 ? (size_t)sl : sizeof(c->friendly_name) - 1;
                                memcpy(c->friendly_name, ci + cip, n); c->friendly_name[n] = '\0';
                            }
                            cip += (size_t)sl;
                        } else if (!pb_skip(ci, (size_t)cil, &cip, cwt)) break;
                    }
                    if (c->host_id > 0) count++;
                    ep += (size_t)cil;
                } else if (!pb_skip(eb, (size_t)el, &ep, ewt)) break;
            }
            p += (size_t)el;
        } else if (!pb_skip(rep, rlen, &p, wt)) break;
    }
    g_num_cams = count;
    LOGI("Enumerated %d Windows host camera(s)", g_num_cams);
    for (int i = 0; i < g_num_cams; ++i) {
        host_probe_camera(&g_cams[i]);
    }
}

static int host_set_media_type(int32_t cam_id, int32_t w, int32_t h, int32_t* out_size, char* out_sec, size_t sec_cap) {
    uint8_t mt[32], smt[64], msg[128], rep[512];
    pbuf_t mtb = { mt, 0, sizeof(mt) };
    pb_tag_varint(&mtb, 1, (uint64_t)(uint32_t)h);
    pb_tag_varint(&mtb, 2, (uint64_t)(uint32_t)w);
    pb_tag_varint(&mtb, 3, 3u); /* NV12 (planar I420 on shm) */

    pbuf_t sb = { smt, 0, sizeof(smt) };
    pb_tag_varint(&sb, 1, (uint64_t)(uint32_t)cam_id);
    pb_tag_varint(&sb, 2, 0u); /* Preview */
    pb_tag_bytes(&sb, 3, mtb.data, mtb.len);

    pbuf_t mb = { msg, 0, sizeof(msg) };
    pb_tag_varint(&mb, 1, 4u); /* SetMediaType */
    pb_tag_bytes(&mb, 5, sb.data, sb.len);

    size_t rlen = sizeof(rep);
    if (cam_rpc(mb.data, mb.len, rep, &rlen) != 0) return -1;

    *out_size = 0;
    out_sec[0] = '\0';
    size_t p = 0;
    while (p < rlen) {
        uint64_t tag = 0;
        if (!pb_read_varint(rep, rlen, &p, &tag)) break;
        uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
        if (fn == 5 && wt == 2) {
            uint64_t sl = 0;
            if (!pb_read_varint(rep, rlen, &p, &sl) || sl > rlen - p) break;
            const uint8_t* sub = rep + p; size_t sp = 0;
            while (sp < sl) {
                uint64_t stag = 0;
                if (!pb_read_varint(sub, (size_t)sl, &sp, &stag)) break;
                uint32_t sfn = (uint32_t)(stag >> 3), swt = (uint32_t)(stag & 7u);
                if (sfn == 4 && swt == 0) {
                    uint64_t v = 0; pb_read_varint(sub, (size_t)sl, &sp, &v);
                    *out_size = (int32_t)v;
                } else if (sfn == 5 && swt == 2) {
                    uint64_t n = 0;
                    if (!pb_read_varint(sub, (size_t)sl, &sp, &n) || n > sl - sp) break;
                    size_t cp = n < sec_cap - 1 ? (size_t)n : sec_cap - 1;
                    memcpy(out_sec, sub + sp, cp); out_sec[cp] = '\0';
                    sp += (size_t)n;
                } else if (!pb_skip(sub, (size_t)sl, &sp, swt)) break;
            }
            p += (size_t)sl;
        } else if (!pb_skip(rep, rlen, &p, wt)) break;
    }
    return (*out_size > 0 && out_sec[0]) ? 0 : -1;
}

static int host_start_streaming(int32_t cam_id, const char* sec_name) {
    uint8_t sub[128], msg[160], rep[64];
    pbuf_t sb = { sub, 0, sizeof(sub) };
    pb_tag_varint(&sb, 1, (uint64_t)(uint32_t)cam_id);
    pb_tag_varint(&sb, 2, 1u);
    pb_tag_str(&sb, 3, sec_name);
    pbuf_t mb = { msg, 0, sizeof(msg) };
    pb_tag_varint(&mb, 1, 7u); /* StartHostCameraStreaming */
    pb_tag_bytes(&mb, 8, sb.data, sb.len);
    size_t rlen = sizeof(rep);
    return cam_rpc(mb.data, mb.len, rep, &rlen);
}

static void host_stop_streaming(int32_t cam_id) {
    uint8_t sub[32], msg[64], rep[64];
    pbuf_t sb = { sub, 0, sizeof(sub) };
    pb_tag_varint(&sb, 1, (uint64_t)(uint32_t)cam_id);
    pb_tag_varint(&sb, 2, 0u);
    pbuf_t mb = { msg, 0, sizeof(msg) };
    pb_tag_varint(&mb, 1, 8u); /* StopHostCamera */
    pb_tag_bytes(&mb, 9, sb.data, sb.len);
    size_t rlen = sizeof(rep);
    cam_rpc(mb.data, mb.len, rep, &rlen);
}

/* ============================================================================
 * 3. Camera2 Metadata Builders (using AOSP libcamera_metadata.so)
 * ============================================================================ */

enum {
    TAG_COLOR_ABERRATION_MODES   = 0x00003,
    TAG_CTRL_AE_ANTIBANDING      = 0x10000,
    TAG_CTRL_AE_EXP_COMP         = 0x10001,
    TAG_CTRL_AE_LOCK             = 0x10002,
    TAG_CTRL_AE_MODE             = 0x10003,
    TAG_CTRL_AE_TARGET_FPS_RANGE = 0x10005,
    TAG_CTRL_AE_PRECAPTURE       = 0x10006,
    TAG_CTRL_AF_MODE             = 0x10007,
    TAG_CTRL_AF_TRIGGER          = 0x10009,
    TAG_CTRL_AWB_LOCK            = 0x1000a,
    TAG_CTRL_AWB_MODE            = 0x1000b,
    TAG_CTRL_CAPTURE_INTENT      = 0x1000d,
    TAG_CTRL_EFFECT_MODE         = 0x1000e,
    TAG_CTRL_MODE                = 0x1000f,
    TAG_CTRL_SCENE_MODE          = 0x10010,
    TAG_CTRL_VIDEO_STAB_MODE     = 0x10011,
    TAG_CTRL_AE_AVAIL_ANTIBAND   = 0x10012,
    TAG_CTRL_AE_AVAIL_MODES      = 0x10013,
    TAG_CTRL_AE_AVAIL_FPS_RANGES = 0x10014,
    TAG_CTRL_AE_COMP_RANGE       = 0x10015,
    TAG_CTRL_AE_COMP_STEP        = 0x10016,
    TAG_CTRL_AF_AVAIL_MODES      = 0x10017,
    TAG_CTRL_AVAIL_EFFECTS       = 0x10018,
    TAG_CTRL_AVAIL_SCENE_MODES   = 0x10019,
    TAG_CTRL_AVAIL_VIDEO_STAB    = 0x1001a,
    TAG_CTRL_AWB_AVAIL_MODES     = 0x1001b,
    TAG_CTRL_MAX_REGIONS         = 0x1001c,
    TAG_CTRL_AE_STATE            = 0x1001f,
    TAG_CTRL_AF_STATE            = 0x10020,
    TAG_CTRL_AWB_STATE           = 0x10022,
    TAG_CTRL_AVAIL_MODES         = 0x10026,
    TAG_FLASH_MODE               = 0x40002,
    TAG_FLASH_STATE              = 0x40005,
    TAG_FLASH_INFO_AVAILABLE     = 0x50000,
    TAG_JPEG_ORIENTATION         = 0x70004,
    TAG_JPEG_QUALITY             = 0x70005,
    TAG_JPEG_THUMB_QUALITY       = 0x70006,
    TAG_JPEG_THUMB_SIZE          = 0x70007,
    TAG_JPEG_AVAIL_THUMB_SIZES   = 0x70008,
    TAG_JPEG_MAX_SIZE            = 0x70009,
    TAG_LENS_FOCAL_LENGTH        = 0x80002,
    TAG_LENS_FACING              = 0x80005,
    TAG_LENS_AVAIL_FOCAL_LENGTHS = 0x90002,
    TAG_NR_MODE                  = 0xa0000,
    TAG_NR_AVAIL_MODES           = 0xa0002,
    TAG_REQ_MAX_OUT_STREAMS      = 0xc0002,
    TAG_REQ_PIPELINE_DEPTH       = 0xc0007,
    TAG_REQ_PIPELINE_MAX_DEPTH   = 0xc0008,
    TAG_REQ_PARTIAL_RESULT_CNT   = 0xc0009,
    TAG_REQ_AVAIL_CAPS           = 0xc000a,
    TAG_REQ_AVAIL_REQ_KEYS       = 0xc000b,
    TAG_REQ_AVAIL_RES_KEYS       = 0xc000c,
    TAG_REQ_AVAIL_CHAR_KEYS      = 0xc000d,
    TAG_SCALER_CROP_REGION       = 0xd0000,
    TAG_SCALER_MAX_DIGITAL_ZOOM  = 0xd0004,
    TAG_SCALER_STREAM_CONFIGS    = 0xd000a,
    TAG_SCALER_MIN_FRAME_DUR     = 0xd000b,
    TAG_SCALER_STALL_DUR         = 0xd000c,
    TAG_SCALER_CROPPING_TYPE     = 0xd000d,
    TAG_SENSOR_EXPOSURE_TIME     = 0xe0000,
    TAG_SENSOR_FRAME_DURATION    = 0xe0001,
    TAG_SENSOR_ORIENTATION       = 0xe000e,
    TAG_SENSOR_TIMESTAMP         = 0xe0010,
    TAG_SENSOR_ACTIVE_ARRAY      = 0xf0000,
    TAG_SENSOR_PHYSICAL_SIZE     = 0xf0005,
    TAG_SENSOR_PIXEL_ARRAY       = 0xf0006,
    TAG_SENSOR_TIMESTAMP_SRC     = 0xf0008,
    TAG_STAT_FACE_DETECT_MODE    = 0x110000,
    TAG_STAT_AVAIL_FACE_MODES    = 0x120000,
    TAG_STAT_MAX_FACE_COUNT      = 0x120002,
    /* AOSP section 21 = ANDROID_INFO (0x150000), section 23 = ANDROID_SYNC (0x170000) */
    TAG_INFO_HW_LEVEL            = 0x150000,
    TAG_SYNC_MAX_LATENCY         = 0x170001,
};

static camera_metadata_t* build_characteristics(const host_cam_t* cam) {
    camera_metadata_t* m = allocate_camera_metadata(96, 8192);
    if (!m) return NULL;

    int32_t max_w = 640, max_h = 480;
    for (int i = 0; i < cam->num_modes; ++i) {
        if (cam->modes[i].width * cam->modes[i].height > max_w * max_h) {
            max_w = cam->modes[i].width;
            max_h = cam->modes[i].height;
        }
    }

    uint8_t u8;
    int32_t i32;
    float   f32;

    u8 = 2; /* LEGACY */
    add_camera_metadata_entry(m, TAG_INFO_HW_LEVEL, &u8, 1);
    u8 = (uint8_t)(cam->facing == 1 ? 1 : 0);
    add_camera_metadata_entry(m, TAG_LENS_FACING, &u8, 1);
    i32 = 0;
    add_camera_metadata_entry(m, TAG_SENSOR_ORIENTATION, &i32, 1);
    int32_t active_arr[4] = { 0, 0, max_w, max_h };
    add_camera_metadata_entry(m, TAG_SENSOR_ACTIVE_ARRAY, active_arr, 4);
    int32_t pixel_arr[2] = { max_w, max_h };
    add_camera_metadata_entry(m, TAG_SENSOR_PIXEL_ARRAY, pixel_arr, 2);
    float phys_size[2] = { 4.8f, 3.6f };
    add_camera_metadata_entry(m, TAG_SENSOR_PHYSICAL_SIZE, phys_size, 2);
    u8 = 0; /* UNKNOWN (MONOTONIC) */
    add_camera_metadata_entry(m, TAG_SENSOR_TIMESTAMP_SRC, &u8, 1);

    /* Stream configs: YCbCr_420_888 (0x23), IMPLEMENTATION_DEFINED (0x22), BLOB (0x21) */
    int32_t formats[3] = { 0x23, 0x22, 0x21 };
    int32_t scfg[MAX_MEDIA_TYPES * 3 * 4];
    int64_t mindur[MAX_MEDIA_TYPES * 3 * 4];
    int64_t stall[MAX_MEDIA_TYPES * 3 * 4];
    int ncfg = 0;
    for (int i = 0; i < cam->num_modes; ++i) {
        for (int f = 0; f < 3; ++f) {
            int idx = ncfg * 4;
            scfg[idx + 0] = formats[f];
            scfg[idx + 1] = cam->modes[i].width;
            scfg[idx + 2] = cam->modes[i].height;
            scfg[idx + 3] = 0; /* OUTPUT */
            mindur[idx + 0] = formats[f];
            mindur[idx + 1] = cam->modes[i].width;
            mindur[idx + 2] = cam->modes[i].height;
            mindur[idx + 3] = 33333333LL;
            stall[idx + 0] = formats[f];
            stall[idx + 1] = cam->modes[i].width;
            stall[idx + 2] = cam->modes[i].height;
            stall[idx + 3] = (formats[f] == 0x21) ? 33333333LL : 0LL;
            ncfg++;
        }
    }
    add_camera_metadata_entry(m, TAG_SCALER_STREAM_CONFIGS, scfg, (size_t)ncfg * 4);
    add_camera_metadata_entry(m, TAG_SCALER_MIN_FRAME_DUR, mindur, (size_t)ncfg * 4);
    add_camera_metadata_entry(m, TAG_SCALER_STALL_DUR, stall, (size_t)ncfg * 4);
    f32 = 1.0f;
    add_camera_metadata_entry(m, TAG_SCALER_MAX_DIGITAL_ZOOM, &f32, 1);
    u8 = 0;
    add_camera_metadata_entry(m, TAG_SCALER_CROPPING_TYPE, &u8, 1);

    uint8_t antiband[2] = { 0, 3 }; /* OFF, AUTO */
    add_camera_metadata_entry(m, TAG_CTRL_AE_AVAIL_ANTIBAND, antiband, 2);
    uint8_t ae_modes[1] = { 1 }; /* ON */
    add_camera_metadata_entry(m, TAG_CTRL_AE_AVAIL_MODES, ae_modes, 1);
    int32_t fps_ranges[4] = { 15, 30, 30, 30 };
    add_camera_metadata_entry(m, TAG_CTRL_AE_AVAIL_FPS_RANGES, fps_ranges, 4);
    int32_t ae_comp[2] = { 0, 0 };
    add_camera_metadata_entry(m, TAG_CTRL_AE_COMP_RANGE, ae_comp, 2);
    int32_t ae_step[2] = { 0, 1 };
    add_camera_metadata_entry(m, TAG_CTRL_AE_COMP_STEP, ae_step, 1);
    uint8_t af_modes[1] = { 0 }; /* OFF */
    add_camera_metadata_entry(m, TAG_CTRL_AF_AVAIL_MODES, af_modes, 1);
    uint8_t effects[1] = { 0 };
    add_camera_metadata_entry(m, TAG_CTRL_AVAIL_EFFECTS, effects, 1);
    uint8_t scenes[1] = { 0 };
    add_camera_metadata_entry(m, TAG_CTRL_AVAIL_SCENE_MODES, scenes, 1);
    uint8_t vstab[1] = { 0 };
    add_camera_metadata_entry(m, TAG_CTRL_AVAIL_VIDEO_STAB, vstab, 1);
    uint8_t awb_modes[1] = { 1 }; /* AUTO */
    add_camera_metadata_entry(m, TAG_CTRL_AWB_AVAIL_MODES, awb_modes, 1);
    int32_t max_reg[3] = { 0, 0, 0 };
    add_camera_metadata_entry(m, TAG_CTRL_MAX_REGIONS, max_reg, 3);
    uint8_t ctrl_modes[1] = { 1 }; /* AUTO */
    add_camera_metadata_entry(m, TAG_CTRL_AVAIL_MODES, ctrl_modes, 1);

    u8 = 0;
    add_camera_metadata_entry(m, TAG_FLASH_INFO_AVAILABLE, &u8, 1);
    int32_t thumb_sizes[4] = { 0, 0, 160, 120 };
    add_camera_metadata_entry(m, TAG_JPEG_AVAIL_THUMB_SIZES, thumb_sizes, 4);
    i32 = max_w * max_h * 2;
    add_camera_metadata_entry(m, TAG_JPEG_MAX_SIZE, &i32, 1);
    f32 = 3.5f;
    add_camera_metadata_entry(m, TAG_LENS_AVAIL_FOCAL_LENGTHS, &f32, 1);
    uint8_t nr_modes[1] = { 0 };
    add_camera_metadata_entry(m, TAG_NR_AVAIL_MODES, nr_modes, 1);
    uint8_t ca_modes[1] = { 0 };
    add_camera_metadata_entry(m, TAG_COLOR_ABERRATION_MODES, ca_modes, 1);
    uint8_t caps[1] = { 0 }; /* BACKWARD_COMPATIBLE */
    add_camera_metadata_entry(m, TAG_REQ_AVAIL_CAPS, caps, 1);
    int32_t max_out[3] = { 0, 2, 1 }; /* raw, proc, stall */
    add_camera_metadata_entry(m, TAG_REQ_MAX_OUT_STREAMS, max_out, 3);
    i32 = 1;
    add_camera_metadata_entry(m, TAG_REQ_PARTIAL_RESULT_CNT, &i32, 1);
    u8 = 4;
    add_camera_metadata_entry(m, TAG_REQ_PIPELINE_MAX_DEPTH, &u8, 1);
    uint8_t face_modes[1] = { 0 };
    add_camera_metadata_entry(m, TAG_STAT_AVAIL_FACE_MODES, face_modes, 1);
    i32 = 0;
    add_camera_metadata_entry(m, TAG_STAT_MAX_FACE_COUNT, &i32, 1);
    i32 = -1; /* UNKNOWN */
    add_camera_metadata_entry(m, TAG_SYNC_MAX_LATENCY, &i32, 1);

    int32_t req_keys[] = {
        TAG_CTRL_AE_ANTIBANDING, TAG_CTRL_AE_EXP_COMP, TAG_CTRL_AE_LOCK, TAG_CTRL_AE_MODE,
        TAG_CTRL_AE_TARGET_FPS_RANGE, TAG_CTRL_AE_PRECAPTURE, TAG_CTRL_AF_MODE, TAG_CTRL_AF_TRIGGER,
        TAG_CTRL_AWB_LOCK, TAG_CTRL_AWB_MODE, TAG_CTRL_CAPTURE_INTENT, TAG_CTRL_EFFECT_MODE,
        TAG_CTRL_MODE, TAG_CTRL_SCENE_MODE, TAG_CTRL_VIDEO_STAB_MODE, TAG_FLASH_MODE,
        TAG_JPEG_ORIENTATION, TAG_JPEG_QUALITY, TAG_JPEG_THUMB_QUALITY, TAG_JPEG_THUMB_SIZE,
        TAG_SCALER_CROP_REGION, TAG_STAT_FACE_DETECT_MODE
    };
    add_camera_metadata_entry(m, TAG_REQ_AVAIL_REQ_KEYS, req_keys, sizeof(req_keys) / sizeof(req_keys[0]));

    int32_t res_keys[] = {
        TAG_CTRL_AE_MODE, TAG_CTRL_AE_STATE, TAG_CTRL_AF_MODE, TAG_CTRL_AF_STATE,
        TAG_CTRL_AWB_MODE, TAG_CTRL_AWB_STATE, TAG_CTRL_MODE, TAG_FLASH_STATE,
        TAG_LENS_FOCAL_LENGTH, TAG_REQ_PIPELINE_DEPTH, TAG_SENSOR_TIMESTAMP
    };
    add_camera_metadata_entry(m, TAG_REQ_AVAIL_RES_KEYS, res_keys, sizeof(res_keys) / sizeof(res_keys[0]));

    int32_t char_keys[] = {
        TAG_INFO_HW_LEVEL, TAG_LENS_FACING, TAG_SENSOR_ORIENTATION, TAG_SENSOR_ACTIVE_ARRAY,
        TAG_SENSOR_PIXEL_ARRAY, TAG_SENSOR_PHYSICAL_SIZE, TAG_SENSOR_TIMESTAMP_SRC,
        TAG_SCALER_STREAM_CONFIGS, TAG_SCALER_MIN_FRAME_DUR, TAG_SCALER_STALL_DUR,
        TAG_SCALER_MAX_DIGITAL_ZOOM, TAG_SCALER_CROPPING_TYPE, TAG_CTRL_AE_AVAIL_ANTIBAND,
        TAG_CTRL_AE_AVAIL_MODES, TAG_CTRL_AE_AVAIL_FPS_RANGES, TAG_CTRL_AE_COMP_RANGE,
        TAG_CTRL_AE_COMP_STEP, TAG_CTRL_AF_AVAIL_MODES, TAG_CTRL_AVAIL_EFFECTS,
        TAG_CTRL_AVAIL_SCENE_MODES, TAG_CTRL_AVAIL_VIDEO_STAB, TAG_CTRL_AWB_AVAIL_MODES,
        TAG_CTRL_MAX_REGIONS, TAG_CTRL_AVAIL_MODES, TAG_FLASH_INFO_AVAILABLE,
        TAG_JPEG_AVAIL_THUMB_SIZES, TAG_JPEG_MAX_SIZE, TAG_LENS_AVAIL_FOCAL_LENGTHS,
        TAG_NR_AVAIL_MODES, TAG_COLOR_ABERRATION_MODES, TAG_REQ_AVAIL_CAPS,
        TAG_REQ_MAX_OUT_STREAMS, TAG_REQ_PARTIAL_RESULT_CNT, TAG_REQ_PIPELINE_MAX_DEPTH,
        TAG_STAT_AVAIL_FACE_MODES, TAG_STAT_MAX_FACE_COUNT, TAG_SYNC_MAX_LATENCY
    };
    add_camera_metadata_entry(m, TAG_REQ_AVAIL_CHAR_KEYS, char_keys, sizeof(char_keys) / sizeof(char_keys[0]));

    sort_camera_metadata(m);
    return m;
}

static camera_metadata_t* build_default_request(const host_cam_t* cam, int32_t tpl) {
    camera_metadata_t* m = allocate_camera_metadata(32, 1024);
    if (!m) return NULL;
    uint8_t u8;
    int32_t i32;
    u8 = 1; add_camera_metadata_entry(m, TAG_CTRL_MODE, &u8, 1);
    u8 = 1; add_camera_metadata_entry(m, TAG_CTRL_AE_MODE, &u8, 1);
    u8 = 3; add_camera_metadata_entry(m, TAG_CTRL_AE_ANTIBANDING, &u8, 1);
    i32 = 0; add_camera_metadata_entry(m, TAG_CTRL_AE_EXP_COMP, &i32, 1);
    u8 = 0; add_camera_metadata_entry(m, TAG_CTRL_AE_LOCK, &u8, 1);
    u8 = 0; add_camera_metadata_entry(m, TAG_CTRL_AE_PRECAPTURE, &u8, 1);
    int32_t fps[2] = { 15, 30 };
    add_camera_metadata_entry(m, TAG_CTRL_AE_TARGET_FPS_RANGE, fps, 2);
    u8 = 0; add_camera_metadata_entry(m, TAG_CTRL_AF_MODE, &u8, 1);
    u8 = 0; add_camera_metadata_entry(m, TAG_CTRL_AF_TRIGGER, &u8, 1);
    u8 = 0; add_camera_metadata_entry(m, TAG_CTRL_AWB_LOCK, &u8, 1);
    u8 = 1; add_camera_metadata_entry(m, TAG_CTRL_AWB_MODE, &u8, 1);
    u8 = (uint8_t)(tpl == 2 ? 2 : (tpl == 3 ? 3 : 1)); /* STILL_CAPTURE / VIDEO_RECORD / PREVIEW */
    add_camera_metadata_entry(m, TAG_CTRL_CAPTURE_INTENT, &u8, 1);
    u8 = 0; add_camera_metadata_entry(m, TAG_CTRL_EFFECT_MODE, &u8, 1);
    u8 = 0; add_camera_metadata_entry(m, TAG_CTRL_SCENE_MODE, &u8, 1);
    u8 = 0; add_camera_metadata_entry(m, TAG_CTRL_VIDEO_STAB_MODE, &u8, 1);
    u8 = 0; add_camera_metadata_entry(m, TAG_FLASH_MODE, &u8, 1);
    i32 = 0; add_camera_metadata_entry(m, TAG_JPEG_ORIENTATION, &i32, 1);
    u8 = 90; add_camera_metadata_entry(m, TAG_JPEG_QUALITY, &u8, 1);
    u8 = 85; add_camera_metadata_entry(m, TAG_JPEG_THUMB_QUALITY, &u8, 1);
    int32_t tsz[2] = { 0, 0 };
    add_camera_metadata_entry(m, TAG_JPEG_THUMB_SIZE, tsz, 2);
    int32_t w = cam->num_modes > 0 ? cam->modes[0].width : 640;
    int32_t h = cam->num_modes > 0 ? cam->modes[0].height : 480;
    int32_t crop[4] = { 0, 0, w, h };
    add_camera_metadata_entry(m, TAG_SCALER_CROP_REGION, crop, 4);
    u8 = 0; add_camera_metadata_entry(m, TAG_STAT_FACE_DETECT_MODE, &u8, 1);
    sort_camera_metadata(m);
    return m;
}

static camera_metadata_t* build_result_metadata(int64_t ts_ns) {
    camera_metadata_t* m = allocate_camera_metadata(20, 512);
    if (!m) return NULL;
    uint8_t u8;
    float f32 = 3.5f;
    u8 = 1; add_camera_metadata_entry(m, TAG_CTRL_MODE, &u8, 1);
    u8 = 1; add_camera_metadata_entry(m, TAG_CTRL_AE_MODE, &u8, 1);
    u8 = 2; add_camera_metadata_entry(m, TAG_CTRL_AE_STATE, &u8, 1); /* CONVERGED */
    u8 = 0; add_camera_metadata_entry(m, TAG_CTRL_AF_MODE, &u8, 1);
    u8 = 0; add_camera_metadata_entry(m, TAG_CTRL_AF_STATE, &u8, 1); /* INACTIVE */
    u8 = 1; add_camera_metadata_entry(m, TAG_CTRL_AWB_MODE, &u8, 1);
    u8 = 2; add_camera_metadata_entry(m, TAG_CTRL_AWB_STATE, &u8, 1); /* CONVERGED */
    u8 = 0; add_camera_metadata_entry(m, TAG_FLASH_STATE, &u8, 1);
    add_camera_metadata_entry(m, TAG_LENS_FOCAL_LENGTH, &f32, 1);
    u8 = 1; add_camera_metadata_entry(m, TAG_REQ_PIPELINE_DEPTH, &u8, 1);
    add_camera_metadata_entry(m, TAG_SENSOR_TIMESTAMP, &ts_ns, 1);
    sort_camera_metadata(m);
    return m;
}

/* ============================================================================
 * 4. AIDL Parcel Helpers (verified against android.hardware.camera.*-V1-ndk.so)
 * ============================================================================ */

static const char* const kIProvDesc  = "android.hardware.camera.provider.ICameraProvider";
static const char* const kIProvInst  = "android.hardware.camera.provider.ICameraProvider/internal/0";
static const char* const kIProvHash  = "5904a53ea55472ca9b45b731cb148c65d1090ba5";

static const char* const kIDevDesc   = "android.hardware.camera.device.ICameraDevice";
static const char* const kISessDesc  = "android.hardware.camera.device.ICameraDeviceSession";
static const char* const kICbDesc    = "android.hardware.camera.device.ICameraDeviceCallback";
static const char* const kIDevHash   = "ef5889d8da1473ff5dfc481b9ce32a3f173ea048";

static AIBinder_Class* g_prov_cls = NULL;
static AIBinder_Class* g_dev_cls  = NULL;
static AIBinder_Class* g_sess_cls = NULL;
static AIBinder_Class* g_cb_cls   = NULL;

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

static binder_status_t write_unsup(AParcel* out) {
    AStatus* st = AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    binder_status_t r = AParcel_writeStatusHeader(out, st);
    AStatus_delete(st);
    return r;
}

typedef struct { char* buf; size_t cap; } str_alloc_ctx_t;
static bool read_str_alloc(void* data, int32_t len, char** out) {
    str_alloc_ctx_t* c = (str_alloc_ctx_t*)data;
    if (len < 0 || (size_t)len >= c->cap) return false;
    *out = c->buf;
    c->buf[len] = '\0';
    return true;
}

static void parcel_skip_parcelable(const AParcel* in) {
    int32_t present = 0;
    if (AParcel_readInt32(in, &present) != STATUS_OK || present == 0) return;
    int32_t sp = AParcel_getDataPosition(in);
    int32_t sz = 0;
    if (AParcel_readInt32(in, &sz) == STATUS_OK && sz >= 4) {
        AParcel_setDataPosition(in, sp + sz);
    }
}

static void write_camera_metadata_parcelable(AParcel* out, const camera_metadata_t* m) {
    AParcel_writeInt32(out, 1); /* non-null marker */
    int32_t sp = AParcel_getDataPosition(out);
    AParcel_writeInt32(out, 0);
    if (m) {
        size_t sz = get_camera_metadata_size(m);
        AParcel_writeByteArray(out, (const int8_t*)m, (int32_t)sz);
    } else {
        AParcel_writeByteArray(out, NULL, 0);
    }
    int32_t ep = AParcel_getDataPosition(out);
    AParcel_setDataPosition(out, sp);
    AParcel_writeInt32(out, ep - sp);
    AParcel_setDataPosition(out, ep);
}

static void write_empty_native_handle(AParcel* out) {
    AParcel_writeInt32(out, 1);
    int32_t sp = AParcel_getDataPosition(out);
    AParcel_writeInt32(out, 0);
    AParcel_writeInt32(out, 0); /* fds count = 0 */
    AParcel_writeInt32(out, 0); /* ints count = 0 */
    int32_t ep = AParcel_getDataPosition(out);
    AParcel_setDataPosition(out, sp);
    AParcel_writeInt32(out, ep - sp);
    AParcel_setDataPosition(out, ep);
}

static void write_empty_mq_descriptor(AParcel* out) {
    AParcel_writeInt32(out, 1);
    int32_t sp = AParcel_getDataPosition(out);
    AParcel_writeInt32(out, 0);
    AParcel_writeInt32(out, 0); /* grantors count = 0 */
    write_empty_native_handle(out);
    AParcel_writeInt32(out, 1); /* quantum */
    AParcel_writeInt32(out, 0); /* flags */
    int32_t ep = AParcel_getDataPosition(out);
    AParcel_setDataPosition(out, sp);
    AParcel_writeInt32(out, ep - sp);
    AParcel_setDataPosition(out, ep);
}

static native_handle_t* read_native_handle_parcelable(const AParcel* in) {
    int32_t present = 0;
    if (AParcel_readInt32(in, &present) != STATUS_OK || present == 0) return NULL;
    int32_t sp = AParcel_getDataPosition(in);
    int32_t sz = 0;
    if (AParcel_readInt32(in, &sz) != STATUS_OK || sz < 4) return NULL;
    int32_t end_pos = sp + sz;

    int32_t nfds = 0;
    AParcel_readInt32(in, &nfds);
    if (nfds < 0 || nfds > 16) { AParcel_setDataPosition(in, end_pos); return NULL; }
    int fds[16];
    for (int i = 0; i < nfds; ++i) {
        fds[i] = -1;
        /* android.hardware.common.NativeHandle.fds is non-nullable ParcelFileDescriptor[]:
         * each element is written directly as a flat_binder_object (BINDER_TYPE_FD) with
         * NO preceding present/nonNull int32. */
        if (AParcel_readParcelFileDescriptor(in, &fds[i]) != STATUS_OK) {
            fds[i] = -1;
        }
    }

    int32_t nints = 0;
    AParcel_readInt32(in, &nints);
    if (nints < 0 || nints > 256) {
        for (int i = 0; i < nfds; ++i) if (fds[i] >= 0) close(fds[i]);
        AParcel_setDataPosition(in, end_pos);
        return NULL;
    }
    static int s_nh_logged = 0;
    if (s_nh_logged < 3 && (nfds > 0 || nints > 0)) {
        s_nh_logged++;
        LOGI("read_native_handle #%d nfds=%d fd0=%d nints=%d", s_nh_logged, nfds, nfds > 0 ? fds[0] : -1, nints);
    }
    native_handle_t* nh = NULL;
    if (nfds > 0 || nints > 0) {
        nh = (native_handle_t*)malloc(sizeof(native_handle_t) + (size_t)(nfds + nints) * sizeof(int));
        if (nh) {
            nh->version = (int)sizeof(native_handle_t);
            nh->numFds = nfds;
            nh->numInts = nints;
            for (int i = 0; i < nfds; ++i) nh->data[i] = fds[i];
            for (int i = 0; i < nints; ++i) {
                int32_t v = 0;
                AParcel_readInt32(in, &v);
                nh->data[nfds + i] = v;
            }
        }
    }
    if (!nh) {
        for (int i = 0; i < nfds; ++i) if (fds[i] >= 0) close(fds[i]);
    }
    AParcel_setDataPosition(in, end_pos);
    return nh;
}

static void destroy_raw_native_handle(native_handle_t* nh) {
    if (!nh) return;
    for (int i = 0; i < nh->numFds; ++i) {
        if (nh->data[i] >= 0) close(nh->data[i]);
    }
    free(nh);
}

/* ============================================================================
 * 5. Camera Device Session (Streams, Buffer Cache, Frame Copy, Callbacks)
 * ============================================================================ */

typedef struct {
    int32_t stream_id;
    int32_t width;
    int32_t height;
    int32_t format;
    int32_t buf_size;
} cfg_stream_t;

typedef struct {
    int32_t          stream_id;
    int64_t          buffer_id;
    AHardwareBuffer* ahb;
} cached_buf_t;

typedef struct {
    int          cam_idx;
    AIBinder*    cb;
    uint64_t     lock[8];
    int          num_streams;
    cfg_stream_t streams[MAX_STREAMS];
    cached_buf_t bufs[MAX_CACHED_BUFS];
    int          num_bufs;
    int          shm_fd;
    uint8_t*     shm_ptr;
    size_t       shm_size;
    int32_t      shm_w;
    int32_t      shm_h;
    int          streaming;
    uint64_t     last_seq;
    uint32_t     frames_filled;
} cam_session_t;

static void session_clear_buffers(cam_session_t* s) {
    for (int i = 0; i < s->num_bufs; ++i) {
        if (s->bufs[i].ahb && g_ahb_release) {
            g_ahb_release(s->bufs[i].ahb);
            s->bufs[i].ahb = NULL;
        }
    }
    s->num_bufs = 0;
}

static AHardwareBuffer* session_find_or_import(
    cam_session_t* s, int32_t sid, int64_t bid, native_handle_t* raw,
    int32_t w, int32_t h, int32_t fmt, int32_t blob_sz) {
    for (int i = 0; i < s->num_bufs; ++i) {
        if (s->bufs[i].stream_id == sid && s->bufs[i].buffer_id == bid) {
            return s->bufs[i].ahb;
        }
    }
    if (!raw || !g_ahb_ready || !g_ahb_create_from_handle) return NULL;
    AHardwareBuffer_Desc desc;
    memset(&desc, 0, sizeof(desc));
    if (fmt == 0x21 /* HAL_PIXEL_FORMAT_BLOB */) {
        desc.width  = (uint32_t)(blob_sz > 0 ? blob_sz : (w * h * 2));
        desc.height = 1u;
        desc.format = 0x21u;
    } else {
        desc.width  = (uint32_t)(w > 0 ? w : 640);
        desc.height = (uint32_t)(h > 0 ? h : 480);
        desc.format = (uint32_t)((fmt == 0x22 || fmt == 0) ? 0x23 : fmt);
    }
    desc.layers = 1u;
    desc.usage  = 0x30ULL; /* AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN */
    desc.stride = desc.width;
    AHardwareBuffer* ahb = NULL;
    /* AOSP <vndk/hardware_buffer.h>:
     *   AHARDWAREBUFFER_CREATE_FROM_HANDLE_METHOD_REGISTER = 2 (takes ownership & frees raw!)
     *   AHARDWAREBUFFER_CREATE_FROM_HANDLE_METHOD_CLONE    = 3 (clones handle; caller frees raw) */
    int rc = g_ahb_create_from_handle(&desc, raw, 3, &ahb);
    if (rc != 0 || !ahb) {
        LOGW("AHardwareBuffer_createFromHandle(CLONE=3) failed sid=%d bid=%lld %dx%d fmt=0x%x rc=%d",
             sid, (long long)bid, w, h, fmt, rc);
        return NULL;
    }
    LOGI("Imported AHardwareBuffer sid=%d bid=%lld %dx%d fmt=0x%x ahb=%p",
         sid, (long long)bid, w, h, fmt, (void*)ahb);
    if (s->num_bufs < MAX_CACHED_BUFS) {
        s->bufs[s->num_bufs].stream_id = sid;
        s->bufs[s->num_bufs].buffer_id = bid;
        s->bufs[s->num_bufs].ahb       = ahb;
        s->num_bufs++;
    }
    return ahb;
}

static void copy_i420_to_ycbcr(
    const uint8_t* src, int32_t sw, int32_t sh,
    const struct android_ycbcr* dst, int32_t dw, int32_t dh) {
    const uint8_t* srcY = src;
    const uint8_t* srcU = srcY + (size_t)sw * (size_t)sh;
    const uint8_t* srcV = srcU + (size_t)(sw / 2) * (size_t)(sh / 2);

    uint8_t* dY = (uint8_t*)dst->y;
    for (int32_t y = 0; y < dh; ++y) {
        int32_t sy = (y * sh) / dh;
        const uint8_t* sRow = srcY + (size_t)sy * (size_t)sw;
        uint8_t* dRow = dY + (size_t)y * dst->ystride;
        if (sw == dw) {
            memcpy(dRow, sRow, (size_t)dw);
        } else {
            for (int32_t x = 0; x < dw; ++x) dRow[x] = sRow[(x * sw) / dw];
        }
    }

    int32_t dw2 = dw / 2, dh2 = dh / 2;
    int32_t sw2 = sw / 2, sh2 = sh / 2;
    uint8_t* dCb = (uint8_t*)dst->cb;
    uint8_t* dCr = (uint8_t*)dst->cr;
    size_t step = dst->chroma_step > 0 ? dst->chroma_step : 1;
    for (int32_t y = 0; y < dh2; ++y) {
        int32_t sy = (y * sh2) / dh2;
        const uint8_t* sUR = srcU + (size_t)sy * (size_t)sw2;
        const uint8_t* sVR = srcV + (size_t)sy * (size_t)sw2;
        uint8_t* cRow = dCb + (size_t)y * dst->cstride;
        uint8_t* rRow = dCr + (size_t)y * dst->cstride;
        for (int32_t x = 0; x < dw2; ++x) {
            int32_t sx = (x * sw2) / dw2;
            cRow[(size_t)x * step] = sUR[sx];
            rRow[(size_t)x * step] = sVR[sx];
        }
    }
}

static void copy_i420_to_rgba(
    const uint8_t* src, int32_t sw, int32_t sh,
    uint8_t* dst, int32_t dw, int32_t dh) {
    const uint8_t* srcY = src;
    const uint8_t* srcU = srcY + (size_t)sw * (size_t)sh;
    const uint8_t* srcV = srcU + (size_t)(sw / 2) * (size_t)(sh / 2);
    int32_t sw2 = sw / 2, sh2 = sh / 2;
    for (int32_t y = 0; y < dh; ++y) {
        int32_t sy = (y * sh) / dh;
        int32_t sy2 = (sy / 2 < sh2) ? (sy / 2) : (sh2 - 1);
        const uint8_t* sY = srcY + (size_t)sy * (size_t)sw;
        const uint8_t* sU = srcU + (size_t)sy2 * (size_t)sw2;
        const uint8_t* sV = srcV + (size_t)sy2 * (size_t)sw2;
        uint8_t* dRow = dst + (size_t)y * (size_t)dw * 4u;
        for (int32_t x = 0; x < dw; ++x) {
            int32_t sx = (x * sw) / dw;
            int32_t sx2 = (sx / 2 < sw2) ? (sx / 2) : (sw2 - 1);
            int32_t Y = (int32_t)sY[sx] - 16;
            int32_t U = (int32_t)sU[sx2] - 128;
            int32_t V = (int32_t)sV[sx2] - 128;
            if (Y < 0) Y = 0;
            int32_t C = 298 * Y;
            int32_t R = (C + 409 * V + 128) >> 8;
            int32_t G = (C - 100 * U - 208 * V + 128) >> 8;
            int32_t B = (C + 516 * U + 128) >> 8;
            dRow[x * 4 + 0] = (uint8_t)(R < 0 ? 0 : (R > 255 ? 255 : R));
            dRow[x * 4 + 1] = (uint8_t)(G < 0 ? 0 : (G > 255 ? 255 : G));
            dRow[x * 4 + 2] = (uint8_t)(B < 0 ? 0 : (B > 255 ? 255 : B));
            dRow[x * 4 + 3] = 255u;
        }
    }
}

/* ============================================================================
 * Minimal Self-Contained Baseline JPEG (4:2:0 YCbCr) Encoder for BLOB (0x21)
 * Zero external library dependencies; writes standard JFIF + Android camera3_jpeg_blob trailer.
 * ============================================================================ */

static const uint8_t kJpegZigZag[64] = {
     0,  1,  5,  6, 14, 15, 27, 28,
     2,  4,  7, 13, 16, 26, 29, 42,
     3,  8, 12, 17, 25, 30, 41, 43,
     9, 11, 18, 24, 31, 40, 44, 53,
    10, 19, 23, 32, 39, 45, 52, 54,
    20, 22, 33, 38, 46, 51, 55, 60,
    21, 34, 37, 47, 50, 56, 59, 61,
    35, 36, 48, 49, 57, 58, 62, 63
};

/* Standard Annex K tables (quality ~80) in zigzag order */
static const uint8_t kJpegQuantY[64] = {
     6,  4,  4,  6, 10, 16, 20, 24,
     5,  5,  6,  8, 10, 23, 24, 22,
     6,  5,  6, 10, 16, 23, 28, 22,
     6,  7,  9, 12, 20, 35, 32, 25,
     7,  9, 15, 22, 27, 44, 41, 31,
    10, 14, 22, 26, 32, 42, 45, 37,
    20, 26, 31, 35, 41, 48, 48, 40,
    29, 37, 38, 39, 45, 40, 41, 40
};
static const uint8_t kJpegQuantC[64] = {
     7,  7, 10, 19, 40, 40, 40, 40,
     7,  8, 10, 26, 40, 40, 40, 40,
    10, 10, 22, 40, 40, 40, 40, 40,
    19, 26, 40, 40, 40, 40, 40, 40,
    40, 40, 40, 40, 40, 40, 40, 40,
    40, 40, 40, 40, 40, 40, 40, 40,
    40, 40, 40, 40, 40, 40, 40, 40,
    40, 40, 40, 40, 40, 40, 40, 40
};

static const uint8_t kDhtDcYBits[16]  = {0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0};
static const uint8_t kDhtDcYVals[12]  = {0,1,2,3,4,5,6,7,8,9,10,11};
static const uint8_t kDhtDcCBits[16]  = {0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0};
static const uint8_t kDhtDcCVals[12]  = {0,1,2,3,4,5,6,7,8,9,10,11};
static const uint8_t kDhtAcYBits[16]  = {0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,125};
static const uint8_t kDhtAcYVals[162] = {
    0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
    0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
    0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
    0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
    0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
    0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
    0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
    0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
    0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
    0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
    0xf9,0xfa
};
static const uint8_t kDhtAcCBits[16]  = {0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,119};
static const uint8_t kDhtAcCVals[162] = {
    0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
    0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,
    0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
    0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,
    0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,
    0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
    0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,
    0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,
    0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
    0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
    0xf9,0xfa
};

/* Precomputed 8x8 DCT basis C[u][x] = alpha(u) * cos((2x+1)*u*pi/16) * 0.5 */
static const float kDctCos[8][8] = {
    { 0.35355339f,  0.35355339f,  0.35355339f,  0.35355339f,  0.35355339f,  0.35355339f,  0.35355339f,  0.35355339f},
    { 0.49039264f,  0.41573481f,  0.27778512f,  0.09754516f, -0.09754516f, -0.27778512f, -0.41573481f, -0.49039264f},
    { 0.46193977f,  0.19134172f, -0.19134172f, -0.46193977f, -0.46193977f, -0.19134172f,  0.19134172f,  0.46193977f},
    { 0.41573481f, -0.09754516f, -0.49039264f, -0.27778512f,  0.27778512f,  0.49039264f,  0.09754516f, -0.41573481f},
    { 0.35355339f, -0.35355339f, -0.35355339f,  0.35355339f,  0.35355339f, -0.35355339f, -0.35355339f,  0.35355339f},
    { 0.27778512f, -0.49039264f,  0.09754516f,  0.41573481f, -0.41573481f, -0.09754516f,  0.49039264f, -0.27778512f},
    { 0.19134172f, -0.46193977f,  0.46193977f, -0.19134172f, -0.19134172f,  0.46193977f, -0.46193977f,  0.19134172f},
    { 0.09754516f, -0.27778512f,  0.41573481f, -0.49039264f,  0.49039264f, -0.41573481f,  0.27778512f, -0.09754516f}
};

typedef struct { uint16_t code; uint8_t len; } huff_ent_t;
typedef struct {
    uint8_t* dst;
    size_t   pos;
    size_t   cap;
    uint32_t bitbuf;
    int      bitcnt;
} jw_t;

static void jw_byte(jw_t* w, uint8_t b) {
    if (w->pos < w->cap) w->dst[w->pos++] = b;
}
static void jw_bytes(jw_t* w, const void* d, size_t n) {
    if (w->pos + n <= w->cap) { memcpy(w->dst + w->pos, d, n); w->pos += n; }
}
static void jw_put_bits(jw_t* w, uint32_t bits, int nbits) {
    w->bitbuf = (w->bitbuf << nbits) | (bits & ((1u << nbits) - 1u));
    w->bitcnt += nbits;
    while (w->bitcnt >= 8) {
        w->bitcnt -= 8;
        uint8_t b = (uint8_t)((w->bitbuf >> w->bitcnt) & 0xFFu);
        jw_byte(w, b);
        if (b == 0xFFu) jw_byte(w, 0x00u);
    }
}
static void jw_flush_bits(jw_t* w) {
    if (w->bitcnt > 0) jw_put_bits(w, (1u << (8 - w->bitcnt)) - 1u, 8 - w->bitcnt);
}
static void jw_build_huff(const uint8_t bits[16], const uint8_t* vals, huff_ent_t tbl[256]) {
    memset(tbl, 0, sizeof(huff_ent_t) * 256);
    uint32_t code = 0;
    int idx = 0;
    for (int len = 1; len <= 16; ++len) {
        for (int i = 0; i < bits[len - 1]; ++i) {
            uint8_t sym = vals[idx++];
            tbl[sym].code = (uint16_t)code;
            tbl[sym].len  = (uint8_t)len;
            code++;
        }
        code <<= 1;
    }
}
static void jw_write_dht(jw_t* w, uint8_t tc_th, const uint8_t bits[16], const uint8_t* vals, int nvals) {
    uint16_t len = (uint16_t)(2 + 1 + 16 + nvals);
    jw_byte(w, 0xFF); jw_byte(w, 0xC4);
    jw_byte(w, (uint8_t)(len >> 8)); jw_byte(w, (uint8_t)(len & 0xFF));
    jw_byte(w, tc_th);
    jw_bytes(w, bits, 16);
    jw_bytes(w, vals, (size_t)nvals);
}
static void jw_encode_block(
    jw_t* w, const float blk[64], const uint8_t quant[64],
    const huff_ent_t dc_tbl[256], const huff_ent_t ac_tbl[256], int* prev_dc) {
    float tmp[64];
    for (int r = 0; r < 8; ++r) {
        for (int u = 0; u < 8; ++u) {
            float s = 0.0f;
            for (int x = 0; x < 8; ++x) s += blk[r * 8 + x] * kDctCos[u][x];
            tmp[r * 8 + u] = s;
        }
    }
    int zz[64];
    for (int v = 0; v < 8; ++v) {
        for (int u = 0; u < 8; ++u) {
            float s = 0.0f;
            for (int y = 0; y < 8; ++y) s += kDctCos[v][y] * tmp[y * 8 + u];
            int zi = kJpegZigZag[v * 8 + u];
            float qv = s / (float)quant[v * 8 + u];
            zz[zi] = (int)(qv >= 0.0f ? (qv + 0.5f) : (qv - 0.5f));
        }
    }
    int diff = zz[0] - *prev_dc;
    *prev_dc = zz[0];
    int ad = diff < 0 ? -diff : diff;
    int cat = 0;
    while (ad > 0) { cat++; ad >>= 1; }
    jw_put_bits(w, dc_tbl[cat].code, dc_tbl[cat].len);
    if (cat > 0) {
        uint32_t bits = (uint32_t)(diff < 0 ? (diff + ((1 << cat) - 1)) : diff);
        jw_put_bits(w, bits, cat);
    }
    int last_nz = 63;
    while (last_nz > 0 && zz[last_nz] == 0) last_nz--;
    int zrun = 0;
    for (int i = 1; i <= last_nz; ++i) {
        int val = zz[i];
        if (val == 0) {
            zrun++;
            if (zrun == 16) {
                jw_put_bits(w, ac_tbl[0xF0].code, ac_tbl[0xF0].len);
                zrun = 0;
            }
        } else {
            int av = val < 0 ? -val : val;
            int acat = 0;
            while (av > 0) { acat++; av >>= 1; }
            uint8_t sym = (uint8_t)((zrun << 4) | acat);
            jw_put_bits(w, ac_tbl[sym].code, ac_tbl[sym].len);
            uint32_t bits = (uint32_t)(val < 0 ? (val + ((1 << acat) - 1)) : val);
            jw_put_bits(w, bits, acat);
            zrun = 0;
        }
    }
    if (last_nz < 63) {
        jw_put_bits(w, ac_tbl[0x00].code, ac_tbl[0x00].len);
    }
}

static size_t encode_i420_to_jpeg(
    const uint8_t* src, int32_t sw, int32_t sh,
    uint8_t* out_buf, size_t out_cap, int32_t dw, int32_t dh) {
    if (!out_buf || out_cap < 512 || dw <= 0 || dh <= 0) return 0;
    huff_ent_t dcY[256], acY[256], dcC[256], acC[256];
    jw_build_huff(kDhtDcYBits, kDhtDcYVals, dcY);
    jw_build_huff(kDhtAcYBits, kDhtAcYVals, acY);
    jw_build_huff(kDhtDcCBits, kDhtDcCVals, dcC);
    jw_build_huff(kDhtAcCBits, kDhtAcCVals, acC);

    jw_t w;
    memset(&w, 0, sizeof(w));
    w.dst = out_buf;
    w.cap = out_cap;

    /* SOI + APP0 (JFIF) */
    static const uint8_t kHdr[] = {
        0xFF,0xD8, 0xFF,0xE0, 0x00,0x10, 'J','F','I','F',0x00, 0x01,0x01, 0x00, 0x00,0x01, 0x00,0x01, 0x00,0x00
    };
    jw_bytes(&w, kHdr, sizeof(kHdr));

    /* DQT Y (0) & C (1) in zigzag order */
    uint8_t qzzY[64], qzzC[64];
    for (int i = 0; i < 64; ++i) { qzzY[kJpegZigZag[i]] = kJpegQuantY[i]; qzzC[kJpegZigZag[i]] = kJpegQuantC[i]; }
    jw_byte(&w, 0xFF); jw_byte(&w, 0xDB); jw_byte(&w, 0x00); jw_byte(&w, 67); jw_byte(&w, 0); jw_bytes(&w, qzzY, 64);
    jw_byte(&w, 0xFF); jw_byte(&w, 0xDB); jw_byte(&w, 0x00); jw_byte(&w, 67); jw_byte(&w, 1); jw_bytes(&w, qzzC, 64);

    /* SOF0 (Baseline 4:2:0) */
    uint8_t sof0[19] = {
        0xFF,0xC0, 0x00,17, 8,
        (uint8_t)((dh >> 8) & 0xFF), (uint8_t)(dh & 0xFF),
        (uint8_t)((dw >> 8) & 0xFF), (uint8_t)(dw & 0xFF),
        3,
        1, 0x22, 0,
        2, 0x11, 1,
        3, 0x11, 1
    };
    jw_bytes(&w, sof0, sizeof(sof0));

    /* DHT */
    jw_write_dht(&w, 0x00, kDhtDcYBits, kDhtDcYVals, 12);
    jw_write_dht(&w, 0x10, kDhtAcYBits, kDhtAcYVals, 162);
    jw_write_dht(&w, 0x01, kDhtDcCBits, kDhtDcCVals, 12);
    jw_write_dht(&w, 0x11, kDhtAcCBits, kDhtAcCVals, 162);

    /* SOS */
    static const uint8_t kSos[14] = { 0xFF,0xDA, 0x00,12, 3, 1,0x00, 2,0x11, 3,0x11, 0,63,0 };
    jw_bytes(&w, kSos, sizeof(kSos));

    const uint8_t* srcY = src;
    const uint8_t* srcU = src ? (srcY + (size_t)sw * (size_t)sh) : NULL;
    const uint8_t* srcV = src ? (srcU + (size_t)(sw / 2) * (size_t)(sh / 2)) : NULL;
    int32_t sw2 = sw / 2, sh2 = sh / 2;

    int prevY = 0, prevU = 0, prevV = 0;
    float blk[64];
    for (int32_t my = 0; my < dh; my += 16) {
        for (int32_t mx = 0; mx < dw; mx += 16) {
            /* 4 Y blocks */
            for (int by = 0; by < 2; ++by) {
                for (int bx = 0; bx < 2; ++bx) {
                    for (int y = 0; y < 8; ++y) {
                        int32_t py = my + by * 8 + y;
                        if (py >= dh) py = dh - 1;
                        int32_t sy = src ? ((py * sh) / dh) : 0;
                        const uint8_t* row = src ? (srcY + (size_t)sy * (size_t)sw) : NULL;
                        for (int x = 0; x < 8; ++x) {
                            int32_t px = mx + bx * 8 + x;
                            if (px >= dw) px = dw - 1;
                            float v = row ? (float)row[(px * sw) / dw] : 32.0f;
                            blk[y * 8 + x] = v - 128.0f;
                        }
                    }
                    jw_encode_block(&w, blk, kJpegQuantY, dcY, acY, &prevY);
                }
            }
            /* U block */
            for (int y = 0; y < 8; ++y) {
                int32_t py = my + y * 2;
                if (py >= dh) py = dh - 1;
                int32_t sy2 = src ? (((py * sh) / dh) / 2) : 0;
                if (sy2 >= sh2 && sh2 > 0) sy2 = sh2 - 1;
                const uint8_t* row = src ? (srcU + (size_t)sy2 * (size_t)sw2) : NULL;
                for (int x = 0; x < 8; ++x) {
                    int32_t px = mx + x * 2;
                    if (px >= dw) px = dw - 1;
                    int32_t sx2 = src ? (((px * sw) / dw) / 2) : 0;
                    if (sx2 >= sw2 && sw2 > 0) sx2 = sw2 - 1;
                    blk[y * 8 + x] = (row ? (float)row[sx2] : 128.0f) - 128.0f;
                }
            }
            jw_encode_block(&w, blk, kJpegQuantC, dcC, acC, &prevU);
            /* V block */
            for (int y = 0; y < 8; ++y) {
                int32_t py = my + y * 2;
                if (py >= dh) py = dh - 1;
                int32_t sy2 = src ? (((py * sh) / dh) / 2) : 0;
                if (sy2 >= sh2 && sh2 > 0) sy2 = sh2 - 1;
                const uint8_t* row = src ? (srcV + (size_t)sy2 * (size_t)sw2) : NULL;
                for (int x = 0; x < 8; ++x) {
                    int32_t px = mx + x * 2;
                    if (px >= dw) px = dw - 1;
                    int32_t sx2 = src ? (((px * sw) / dw) / 2) : 0;
                    if (sx2 >= sw2 && sw2 > 0) sx2 = sw2 - 1;
                    blk[y * 8 + x] = (row ? (float)row[sx2] : 128.0f) - 128.0f;
                }
            }
            jw_encode_block(&w, blk, kJpegQuantC, dcC, acC, &prevV);
        }
    }
    jw_flush_bits(&w);
    jw_byte(&w, 0xFF); jw_byte(&w, 0xD9); /* EOI */
    return w.pos;
}

typedef struct {
    uint16_t jpeg_blob_id; /* 0x00FF */
    uint32_t jpeg_size;
} camera3_jpeg_blob_t;

static void fill_buffer_from_host(
    cam_session_t* s, AHardwareBuffer* ahb, int32_t dw, int32_t dh, int32_t fmt, int32_t blob_sz) {
    if (!ahb || !g_ahb_ready || !g_ahb_lock_planes || !g_ahb_unlock) return;

    /* Pure event-driven wait via pthread_cond_timedwait (ZERO usleep polling, <1ms wakeup!) */
    latest_sample_t snap;
    memset(&snap, 0, sizeof(snap));
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_nsec += 120000000L; /* 120ms max wait during initial camera warmup */
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec += 1;
        deadline.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(g_sample_mutex);
    while (g_latest_sample.seq <= s->last_seq || g_latest_sample.buffer_size == 0) {
        if (pthread_cond_timedwait(g_sample_cond, g_sample_mutex, &deadline) != 0) {
            break;
        }
    }
    snap = g_latest_sample;
    if (snap.seq > s->last_seq && snap.buffer_size > 0) {
        s->last_seq = snap.seq;
    }
    pthread_mutex_unlock(g_sample_mutex);

    /* BLOB / JPEG (0x21) still image capture */
    if (fmt == 0x21 && g_ahb_lock) {
        int32_t bsz = blob_sz > (int32_t)sizeof(camera3_jpeg_blob_t) ? blob_sz : (dw * dh * 2);
        struct android_rect br = { 0, 0, bsz, 1 };
        void* vaddr = NULL;
        if (g_ahb_lock(ahb, 0x30ULL, -1, &br, &vaddr) == 0 && vaddr) {
            const uint8_t* src = NULL;
            if (s->shm_ptr && snap.width > 0 && snap.height > 0 &&
                (size_t)snap.section_offset + (size_t)snap.buffer_size <= s->shm_size) {
                src = s->shm_ptr + snap.section_offset;
            }
            size_t max_jpg = (size_t)bsz - sizeof(camera3_jpeg_blob_t);
            size_t jlen = encode_i420_to_jpeg(src, snap.width > 0 ? snap.width : dw,
                                              snap.height > 0 ? snap.height : dh,
                                              (uint8_t*)vaddr, max_jpg, dw, dh);
            camera3_jpeg_blob_t trailer;
            trailer.jpeg_blob_id = 0x00FFu;
            trailer.jpeg_size    = (uint32_t)jlen;
            memcpy((uint8_t*)vaddr + (size_t)bsz - sizeof(camera3_jpeg_blob_t),
                   &trailer, sizeof(camera3_jpeg_blob_t));
            int fence_out = -1;
            g_ahb_unlock(ahb, &fence_out);
            if (fence_out >= 0) close(fence_out);
            LOGI("Encoded JPEG still capture %dx%d -> %zu bytes (blob_sz=%d)", dw, dh, jlen, bsz);
        } else {
            LOGW("AHardwareBuffer_lock(BLOB) failed bsz=%d", bsz);
        }
        return;
    }

    struct android_rect r = { 0, 0, dw, dh };
    AHardwareBuffer_Planes planes;
    memset(&planes, 0, sizeof(planes));
    int rc = g_ahb_lock_planes(ahb, 0x30ULL /* CPU_WRITE_OFTEN */, -1, &r, &planes);
    if (rc == 0 && planes.planeCount >= 3 && planes.planes[0].data && planes.planes[1].data && planes.planes[2].data) {
        struct android_ycbcr ycbcr;
        memset(&ycbcr, 0, sizeof(ycbcr));
        ycbcr.y = planes.planes[0].data;
        ycbcr.ystride = planes.planes[0].rowStride;
        ycbcr.cb = planes.planes[1].data;
        ycbcr.cr = planes.planes[2].data;
        ycbcr.cstride = planes.planes[1].rowStride;
        ycbcr.chroma_step = planes.planes[1].pixelStride > 0 ? planes.planes[1].pixelStride : 1;

        int copied = 0;
        if (s->shm_ptr && snap.width > 0 && snap.height > 0 &&
            (size_t)snap.section_offset + (size_t)snap.buffer_size <= s->shm_size) {
            copy_i420_to_ycbcr(s->shm_ptr + snap.section_offset, snap.width, snap.height, &ycbcr, dw, dh);
            copied = 1;
        } else {
            /* Neutral dark slate frame while camera sensor warms up */
            for (int32_t y = 0; y < dh; ++y) memset((uint8_t*)ycbcr.y + (size_t)y * ycbcr.ystride, 32, (size_t)dw);
            size_t step = ycbcr.chroma_step > 0 ? ycbcr.chroma_step : 1;
            for (int32_t y = 0; y < dh / 2; ++y) {
                for (int32_t x = 0; x < dw / 2; ++x) {
                    ((uint8_t*)ycbcr.cb + (size_t)y * ycbcr.cstride)[(size_t)x * step] = 128;
                    ((uint8_t*)ycbcr.cr + (size_t)y * ycbcr.cstride)[(size_t)x * step] = 128;
                }
            }
        }
        s->frames_filled++;
        if (s->frames_filled == 1 || s->frames_filled == 30) {
            uint8_t sampleY = ((const uint8_t*)ycbcr.y)[(size_t)(dh / 2) * ycbcr.ystride + (size_t)(dw / 2)];
            LOGI("fill_buffer_from_host #%u copied=%d dst=%dx%d src=%dx%d shm=%p off=%lld sampleY=%u",
                 s->frames_filled, copied, dw, dh, snap.width, snap.height, (void*)s->shm_ptr,
                 (long long)snap.section_offset, (unsigned)sampleY);
        }
        int fence_out = -1;
        g_ahb_unlock(ahb, &fence_out);
        if (fence_out >= 0) close(fence_out);
    } else if (g_ahb_lock) {
        void* vaddr = NULL;
        if (g_ahb_lock(ahb, 0x30ULL, -1, &r, &vaddr) == 0 && vaddr) {
            if (s->shm_ptr && snap.width > 0 && snap.height > 0 &&
                (size_t)snap.section_offset + (size_t)snap.buffer_size <= s->shm_size) {
                copy_i420_to_rgba(s->shm_ptr + snap.section_offset, snap.width, snap.height, (uint8_t*)vaddr, dw, dh);
            } else {
                memset(vaddr, 32, (size_t)dw * (size_t)dh * 4u);
            }
            s->frames_filled++;
            int fence_out = -1;
            g_ahb_unlock(ahb, &fence_out);
            if (fence_out >= 0) close(fence_out);
        } else if (s->frames_filled < 3) {
            LOGW("AHardwareBuffer_lockPlanes/lock failed rc=%d planeCount=%u dst=%dx%d", rc, planes.planeCount, dw, dh);
        }
    } else if (s->frames_filled < 3) {
        LOGW("AHardwareBuffer_lockPlanes failed rc=%d planeCount=%u dst=%dx%d", rc, planes.planeCount, dw, dh);
    }
}

static void send_shutter_and_result(
    cam_session_t* s, int32_t frame_num, int64_t ts_ns,
    const int32_t* sids, const int64_t* bids, int nbufs) {
    if (!s->cb || !AIBinder_isAlive(s->cb)) return;
    if (g_cb_cls) AIBinder_associateClass(s->cb, g_cb_cls);

    /* 1. ICameraDeviceCallback::notify([NotifyMsg::shutter]) (TX 1) */
    AParcel* in = NULL; AParcel* out = NULL;
    if (AIBinder_prepareTransaction(s->cb, &in) == STATUS_OK && in) {
        AParcel_writeInt32(in, 1); /* vector<NotifyMsg> count = 1 */
        AParcel_writeInt32(in, 1); /* NotifyMsg non-null */
        AParcel_writeInt32(in, 1); /* union tag = shutter (1) */
        AParcel_writeInt32(in, 1); /* ShutterMsg non-null */
        int32_t sp = AParcel_getDataPosition(in);
        AParcel_writeInt32(in, 0);
        AParcel_writeInt32(in, frame_num);
        AParcel_writeInt64(in, ts_ns);
        AParcel_writeInt64(in, ts_ns);
        int32_t ep = AParcel_getDataPosition(in);
        AParcel_setDataPosition(in, sp);
        AParcel_writeInt32(in, ep - sp);
        AParcel_setDataPosition(in, ep);
        binder_status_t tr1 = AIBinder_transact(s->cb, FIRST_CALL_TRANSACTION + 0, &in, &out, 0);
        if (frame_num <= 2) {
            int32_t exc1 = -999;
            if (out) AParcel_readInt32(out, &exc1);
            LOGI("cb notify frame=%d transact_rc=%d exc=%d", frame_num, (int)tr1, exc1);
        }
        if (out) AParcel_delete(out);
    }

    /* 2. ICameraDeviceCallback::processCaptureResult([CaptureResult]) (TX 2) */
    camera_metadata_t* rmeta = build_result_metadata(ts_ns);
    in = NULL; out = NULL;
    if (AIBinder_prepareTransaction(s->cb, &in) == STATUS_OK && in) {
        AParcel_writeInt32(in, 1); /* vector<CaptureResult> count = 1 */
        AParcel_writeInt32(in, 1); /* CaptureResult non-null */
        int32_t sp = AParcel_getDataPosition(in);
        AParcel_writeInt32(in, 0);
        AParcel_writeInt32(in, frame_num);
        AParcel_writeInt64(in, 0); /* fmqResultSize */
        write_camera_metadata_parcelable(in, rmeta);

        /* outputBuffers */
        AParcel_writeInt32(in, nbufs);
        for (int i = 0; i < nbufs; ++i) {
            AParcel_writeInt32(in, 1);
            int32_t bsp = AParcel_getDataPosition(in);
            AParcel_writeInt32(in, 0);
            AParcel_writeInt32(in, sids[i]);
            AParcel_writeInt64(in, bids[i]);
            write_empty_native_handle(in); /* buffer (null handle in result) */
            AParcel_writeInt32(in, 0);     /* BufferStatus::OK */
            write_empty_native_handle(in); /* acquireFence */
            write_empty_native_handle(in); /* releaseFence */
            int32_t bep = AParcel_getDataPosition(in);
            AParcel_setDataPosition(in, bsp);
            AParcel_writeInt32(in, bep - bsp);
            AParcel_setDataPosition(in, bep);
        }

        /* inputBuffer (unused: streamId=-1) */
        AParcel_writeInt32(in, 1);
        int32_t isp = AParcel_getDataPosition(in);
        AParcel_writeInt32(in, 0);
        AParcel_writeInt32(in, -1);
        AParcel_writeInt64(in, 0);
        write_empty_native_handle(in);
        AParcel_writeInt32(in, 0);
        write_empty_native_handle(in);
        write_empty_native_handle(in);
        int32_t iep = AParcel_getDataPosition(in);
        AParcel_setDataPosition(in, isp);
        AParcel_writeInt32(in, iep - isp);
        AParcel_setDataPosition(in, iep);

        AParcel_writeInt32(in, 1); /* partialResult = 1 */
        AParcel_writeInt32(in, 0); /* physicalCameraMetadata count = 0 */

        int32_t ep = AParcel_getDataPosition(in);
        AParcel_setDataPosition(in, sp);
        AParcel_writeInt32(in, ep - sp);
        AParcel_setDataPosition(in, ep);

        binder_status_t tr2 = AIBinder_transact(s->cb, FIRST_CALL_TRANSACTION + 1, &in, &out, 0);
        if (frame_num <= 2) {
            int32_t exc2 = -999;
            if (out) AParcel_readInt32(out, &exc2);
            LOGI("cb processCaptureResult frame=%d nbufs=%d transact_rc=%d exc=%d",
                 frame_num, nbufs, (int)tr2, exc2);
        }
        if (out) AParcel_delete(out);
    }
    if (rmeta) free_camera_metadata(rmeta);
}

static void session_close_internal(cam_session_t* s) {
    pthread_mutex_lock(s->lock);
    if (s->streaming) {
        host_stop_streaming(g_cams[s->cam_idx].host_id);
        s->streaming = 0;
    }
    if (s->shm_ptr && s->shm_ptr != MAP_FAILED) {
        munmap(s->shm_ptr, s->shm_size);
        s->shm_ptr = NULL;
    }
    if (s->shm_fd >= 0) { close(s->shm_fd); s->shm_fd = -1; }
    session_clear_buffers(s);
    if (s->cb) { AIBinder_decStrong(s->cb); s->cb = NULL; }
    pthread_mutex_unlock(s->lock);
}

static void* sess_on_create(void* args) { return args; }
static void  sess_on_destroy(void* ud) {
    cam_session_t* s = (cam_session_t*)ud;
    if (s) { session_close_internal(s); free(s); }
}

static binder_status_t session_on_transact(
    AIBinder* binder, transaction_code_t code, const AParcel* in, AParcel* out) {
    cam_session_t* s = (cam_session_t*)AIBinder_getUserData(binder);
    if (!s) return STATUS_BAD_VALUE;

    switch (code) {
    case FIRST_CALL_TRANSACTION + 0: /* 1: close */
        session_close_internal(s);
        return write_ok(out);

    case FIRST_CALL_TRANSACTION + 1: { /* 2: configureStreams */
        int32_t present = 0;
        AParcel_readInt32(in, &present);
        int32_t sp = AParcel_getDataPosition(in);
        int32_t sz = 0;
        AParcel_readInt32(in, &sz);

        int32_t scount = 0;
        AParcel_readInt32(in, &scount);
        if (scount < 0) scount = 0;
        if (scount > MAX_STREAMS) scount = MAX_STREAMS;

        pthread_mutex_lock(s->lock);
        session_clear_buffers(s);
        s->num_streams = 0;
        int32_t best_w = 640, best_h = 480;

        for (int32_t i = 0; i < scount; ++i) {
            int32_t spres = 0;
            AParcel_readInt32(in, &spres);
            if (!spres) continue;
            int32_t ssp = AParcel_getDataPosition(in);
            int32_t ssz = 0;
            AParcel_readInt32(in, &ssz);
            int32_t sid = 0, stype = 0, sw = 640, sh = 480, sfmt = 0x23;
            int64_t susage = 0;
            int32_t sdspace = 0, srot = 0, sbufsz = 0;
            char sphy[64];
            sphy[0] = '\0';
            str_alloc_ctx_t sphy_ctx = { sphy, sizeof(sphy) };
            AParcel_readInt32(in, &sid);
            AParcel_readInt32(in, &stype);
            AParcel_readInt32(in, &sw);
            AParcel_readInt32(in, &sh);
            AParcel_readInt32(in, &sfmt);
            AParcel_readInt64(in, &susage);
            AParcel_readInt32(in, &sdspace);
            AParcel_readInt32(in, &srot);
            AParcel_readString(in, &sphy_ctx, read_str_alloc);
            AParcel_readInt32(in, &sbufsz);
            (void)stype; (void)susage; (void)sdspace; (void)srot;
            AParcel_setDataPosition(in, ssp + ssz);

            s->streams[s->num_streams].stream_id = sid;
            s->streams[s->num_streams].width = sw;
            s->streams[s->num_streams].height = sh;
            s->streams[s->num_streams].format = sfmt;
            s->streams[s->num_streams].buf_size = sbufsz;
            s->num_streams++;
            if (sw * sh >= best_w * best_h) { best_w = sw; best_h = sh; }
        }
        (void)sp; (void)sz;

        /* Configure host camera stream & map VirtioFs shared memory */
        if (s->streaming) {
            host_stop_streaming(g_cams[s->cam_idx].host_id);
            s->streaming = 0;
        }
        if (s->shm_ptr && s->shm_ptr != MAP_FAILED) { munmap(s->shm_ptr, s->shm_size); s->shm_ptr = NULL; }
        if (s->shm_fd >= 0) { close(s->shm_fd); s->shm_fd = -1; }

        int32_t total_sz = 0;
        char sec_name[128];
        if (host_set_media_type(g_cams[s->cam_idx].host_id, best_w, best_h, &total_sz, sec_name, sizeof(sec_name)) == 0) {
            char shm_path[256];
            snprintf(shm_path, sizeof(shm_path), "/mnt/shared_mem/%s", sec_name);
            int fd = open(shm_path, O_RDONLY);
            if (fd >= 0) {
                void* p = mmap(NULL, (size_t)total_sz, PROT_READ, MAP_SHARED, fd, 0);
                if (p != MAP_FAILED) {
                    s->shm_fd = fd;
                    s->shm_ptr = (uint8_t*)p;
                    s->shm_size = (size_t)total_sz;
                    s->shm_w = best_w;
                    s->shm_h = best_h;
                } else {
                    close(fd);
                }
            }
            if (host_start_streaming(g_cams[s->cam_idx].host_id, sec_name) == 0) {
                s->streaming = 1;
            }
            LOGI("configureStreams cam=%d streams=%d host=%dx%d shm=%s fd=%d streaming=%d",
                 s->cam_idx, s->num_streams, best_w, best_h, shm_path, s->shm_fd, s->streaming);
        }

        write_ok(out);
        AParcel_writeInt32(out, s->num_streams);
        for (int i = 0; i < s->num_streams; ++i) {
            AParcel_writeInt32(out, 1);
            int32_t hsp = AParcel_getDataPosition(out);
            AParcel_writeInt32(out, 0);
            int32_t ov_fmt = (s->streams[i].format == 0x22) ? 0x23 : s->streams[i].format;
            AParcel_writeInt32(out, s->streams[i].stream_id);
            AParcel_writeInt32(out, ov_fmt);
            AParcel_writeInt64(out, 0x30LL /* GRALLOC_USAGE_SW_WRITE_OFTEN */);
            AParcel_writeInt64(out, 0LL);
            AParcel_writeInt32(out, 4); /* maxBuffers */
            AParcel_writeInt32(out, 0); /* overrideDataSpace */
            AParcel_writeString(out, "", 0); /* physicalCameraId */
            AParcel_writeBool(out, false); /* supportOffline */
            int32_t hep = AParcel_getDataPosition(out);
            AParcel_setDataPosition(out, hsp);
            AParcel_writeInt32(out, hep - hsp);
            AParcel_setDataPosition(out, hep);
        }
        pthread_mutex_unlock(s->lock);
        return STATUS_OK;
    }

    case FIRST_CALL_TRANSACTION + 2: { /* 3: constructDefaultRequestSettings */
        int32_t tpl = 1;
        AParcel_readInt32(in, &tpl);
        camera_metadata_t* m = build_default_request(&g_cams[s->cam_idx], tpl);
        write_ok(out);
        write_camera_metadata_parcelable(out, m);
        if (m) free_camera_metadata(m);
        return STATUS_OK;
    }

    case FIRST_CALL_TRANSACTION + 3: /* 4: flush */
        return write_ok(out);

    case FIRST_CALL_TRANSACTION + 4: /* 5: getCaptureRequestMetadataQueue */
    case FIRST_CALL_TRANSACTION + 5: /* 6: getCaptureResultMetadataQueue */
        write_ok(out);
        write_empty_mq_descriptor(out);
        return STATUS_OK;

    case FIRST_CALL_TRANSACTION + 6: /* 7: isReconfigurationRequired */
        write_ok(out);
        AParcel_writeBool(out, false);
        return STATUS_OK;

    case FIRST_CALL_TRANSACTION + 7: { /* 8: processCaptureRequest */
        int32_t req_cnt = 0;
        AParcel_readInt32(in, &req_cnt);
        if (req_cnt < 0) req_cnt = 0;
        int32_t processed = 0;

        pthread_mutex_lock(s->lock);
        for (int32_t r = 0; r < req_cnt; ++r) {
            int32_t rpres = 0;
            AParcel_readInt32(in, &rpres);
            if (!rpres) continue;
            int32_t rsp = AParcel_getDataPosition(in);
            int32_t rsz = 0;
            AParcel_readInt32(in, &rsz);
            int32_t rend = rsp + rsz;

            int32_t fnum = 0;
            int64_t fmq_sz = 0;
            AParcel_readInt32(in, &fnum);
            AParcel_readInt64(in, &fmq_sz);
            parcel_skip_parcelable(in); /* settings CameraMetadata */
            parcel_skip_parcelable(in); /* inputBuffer StreamBuffer */
            int32_t in_w = 0, in_h = 0;
            AParcel_readInt32(in, &in_w);
            AParcel_readInt32(in, &in_h);

            int32_t out_cnt = 0;
            AParcel_readInt32(in, &out_cnt);
            int32_t sids[MAX_STREAMS];
            int64_t bids[MAX_STREAMS];
            int nbufs = 0;
            for (int32_t b = 0; b < out_cnt; ++b) {
                int32_t bpres = 0;
                AParcel_readInt32(in, &bpres);
                if (!bpres) continue;
                int32_t bsp = AParcel_getDataPosition(in);
                int32_t bsz = 0;
                AParcel_readInt32(in, &bsz);
                int32_t sid = -1;
                int64_t bid = 0;
                AParcel_readInt32(in, &sid);
                AParcel_readInt64(in, &bid);
                native_handle_t* raw_h = read_native_handle_parcelable(in);
                AParcel_setDataPosition(in, bsp + bsz);

                int32_t sw = 640, sh = 480, sfmt = 0x23, sbsz = 0;
                for (int k = 0; k < s->num_streams; ++k) {
                    if (s->streams[k].stream_id == sid) {
                        sw = s->streams[k].width;
                        sh = s->streams[k].height;
                        sfmt = s->streams[k].format;
                        sbsz = s->streams[k].buf_size;
                        break;
                    }
                }
                AHardwareBuffer* ahb = session_find_or_import(s, sid, bid, raw_h, sw, sh, sfmt, sbsz);
                if (raw_h) destroy_raw_native_handle(raw_h);
                if (ahb) fill_buffer_from_host(s, ahb, sw, sh, sfmt, sbsz);
                if (nbufs < MAX_STREAMS) { sids[nbufs] = sid; bids[nbufs] = bid; nbufs++; }
            }
            AParcel_setDataPosition(in, rend);

            struct timespec ts;
            clock_gettime(CLOCK_MONOTONIC, &ts);
            int64_t ts_ns = (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
            send_shutter_and_result(s, fnum, ts_ns, sids, bids, nbufs);
            processed++;
        }
        pthread_mutex_unlock(s->lock);

        write_ok(out);
        AParcel_writeInt32(out, processed);
        return STATUS_OK;
    }

    case FIRST_CALL_TRANSACTION + 8: /* 9: signalStreamFlush (oneway) */
    case FIRST_CALL_TRANSACTION + 10: /* 11: repeatingRequestEnd */
        return write_ok(out);

    case FIRST_CALL_TRANSACTION + 9: /* 10: switchToOffline */
        return write_svc_err(out, 2 /* OPERATION_NOT_SUPPORTED */);

    case AIDL_TRANSACTION_GET_INTERFACE_VERSION:
        write_ok(out);
        return AParcel_writeInt32(out, 1);

    case AIDL_TRANSACTION_GET_INTERFACE_HASH:
        write_ok(out);
        return AParcel_writeString(out, kIDevHash, (int32_t)strlen(kIDevHash));

    default:
        return STATUS_UNKNOWN_TRANSACTION;
    }
}

/* ============================================================================
 * 6. ICameraDevice & ICameraProvider AIDL V1 Implementations
 * ============================================================================ */

static void* noop_create(void* a) { return a; }
static void  noop_destroy(void* u) { (void)u; }
static binder_status_t noop_transact(AIBinder* b, transaction_code_t c, const AParcel* i, AParcel* o) {
    (void)b; (void)c; (void)i; (void)o; return STATUS_UNKNOWN_TRANSACTION;
}

static binder_status_t device_on_transact(
    AIBinder* binder, transaction_code_t code, const AParcel* in, AParcel* out) {
    int cam_idx = (int)(intptr_t)AIBinder_getUserData(binder);
    if (cam_idx < 0 || cam_idx >= g_num_cams) return write_svc_err(out, 1 /* ILLEGAL_ARGUMENT */);

    switch (code) {
    case FIRST_CALL_TRANSACTION + 0: { /* 1: getCameraCharacteristics */
        camera_metadata_t* m = build_characteristics(&g_cams[cam_idx]);
        write_ok(out);
        write_camera_metadata_parcelable(out, m);
        if (m) free_camera_metadata(m);
        return STATUS_OK;
    }

    case FIRST_CALL_TRANSACTION + 1: /* 2: getPhysicalCameraCharacteristics */
        return write_svc_err(out, 1 /* ILLEGAL_ARGUMENT */);

    case FIRST_CALL_TRANSACTION + 2: { /* 3: getResourceCost */
        write_ok(out);
        AParcel_writeInt32(out, 1);
        int32_t sp = AParcel_getDataPosition(out);
        AParcel_writeInt32(out, 0);
        AParcel_writeInt32(out, 100); /* resourceCost */
        AParcel_writeInt32(out, 0);   /* conflictingDevices count = 0 */
        int32_t ep = AParcel_getDataPosition(out);
        AParcel_setDataPosition(out, sp);
        AParcel_writeInt32(out, ep - sp);
        AParcel_setDataPosition(out, ep);
        return STATUS_OK;
    }

    case FIRST_CALL_TRANSACTION + 3: /* 4: isStreamCombinationSupported */
        write_ok(out);
        AParcel_writeBool(out, true);
        return STATUS_OK;

    case FIRST_CALL_TRANSACTION + 4: { /* 5: open(ICameraDeviceCallback) -> ICameraDeviceSession */
        AIBinder* cb = NULL;
        if (AParcel_readStrongBinder(in, &cb) != STATUS_OK || !cb) {
            return write_svc_err(out, 1);
        }
        cam_session_t* sess = (cam_session_t*)calloc(1, sizeof(cam_session_t));
        if (!sess) { AIBinder_decStrong(cb); return write_svc_err(out, 6); }
        sess->cam_idx = cam_idx;
        sess->cb = cb; /* takes ownership of ref from readStrongBinder */
        sess->shm_fd = -1;
        AIBinder* sb = AIBinder_new(g_sess_cls, sess);
        if (!sb) { free(sess); AIBinder_decStrong(cb); return write_svc_err(out, 6); }
        AIBinder_markVintfStability(sb);
        write_ok(out);
        AParcel_writeStrongBinder(out, sb);
        AIBinder_decStrong(sb);
        LOGI("Opened ICameraDeviceSession for camera %d ('%s')", cam_idx, g_cams[cam_idx].friendly_name);
        return STATUS_OK;
    }

    case FIRST_CALL_TRANSACTION + 5: /* 6: openInjectionSession */
        return write_unsup(out);

    case FIRST_CALL_TRANSACTION + 6: /* 7: setTorchMode */
    case FIRST_CALL_TRANSACTION + 7: /* 8: turnOnTorchWithStrengthLevel */
    case FIRST_CALL_TRANSACTION + 8: /* 9: getTorchStrengthLevel */
        return write_svc_err(out, 2 /* OPERATION_NOT_SUPPORTED */);

    case AIDL_TRANSACTION_GET_INTERFACE_VERSION:
        write_ok(out);
        return AParcel_writeInt32(out, 1);

    case AIDL_TRANSACTION_GET_INTERFACE_HASH:
        write_ok(out);
        return AParcel_writeString(out, kIDevHash, (int32_t)strlen(kIDevHash));

    default:
        return STATUS_UNKNOWN_TRANSACTION;
    }
}

static binder_status_t provider_on_transact(
    AIBinder* binder, transaction_code_t code, const AParcel* in, AParcel* out) {
    (void)binder;
    switch (code) {
    case FIRST_CALL_TRANSACTION + 0: { /* 1: setCallback */
        AIBinder* cb = NULL;
        AParcel_readStrongBinder(in, &cb);
        if (cb) AIBinder_decStrong(cb);
        if (g_num_cams == 0) host_enumerate_cameras();
        return write_ok(out);
    }

    case FIRST_CALL_TRANSACTION + 1: /* 2: getVendorTags */
        write_ok(out);
        return AParcel_writeInt32(out, 0);

    case FIRST_CALL_TRANSACTION + 2: { /* 3: getCameraIdList */
        if (g_num_cams == 0) host_enumerate_cameras();
        write_ok(out);
        AParcel_writeInt32(out, g_num_cams);
        for (int i = 0; i < g_num_cams; ++i) {
            char name[64];
            snprintf(name, sizeof(name), "device@1.1/internal/%d", i);
            AParcel_writeString(out, name, (int32_t)strlen(name));
        }
        return STATUS_OK;
    }

    case FIRST_CALL_TRANSACTION + 3: { /* 4: getCameraDeviceInterface */
        char name[128];
        name[0] = '\0';
        str_alloc_ctx_t ctx = { name, sizeof(name) };
        AParcel_readString(in, &ctx, read_str_alloc);
        int idx = -1;
        for (int i = 0; i < g_num_cams; ++i) {
            char expected[64];
            snprintf(expected, sizeof(expected), "device@1.1/internal/%d", i);
            if (strcmp(name, expected) == 0) { idx = i; break; }
        }
        if (idx < 0) return write_svc_err(out, 1 /* ILLEGAL_ARGUMENT */);
        AIBinder* db = AIBinder_new(g_dev_cls, (void*)(intptr_t)idx);
        if (!db) return write_svc_err(out, 6);
        AIBinder_markVintfStability(db);
        write_ok(out);
        AParcel_writeStrongBinder(out, db);
        AIBinder_decStrong(db);
        return STATUS_OK;
    }

    case FIRST_CALL_TRANSACTION + 4: /* 5: notifyDeviceStateChange */
        return write_ok(out);

    case FIRST_CALL_TRANSACTION + 5: /* 6: getConcurrentCameraIds */
        write_ok(out);
        return AParcel_writeInt32(out, 0);

    case FIRST_CALL_TRANSACTION + 6: /* 7: isConcurrentStreamCombinationSupported */
        write_ok(out);
        return AParcel_writeBool(out, false);

    case AIDL_TRANSACTION_GET_INTERFACE_VERSION:
        write_ok(out);
        return AParcel_writeInt32(out, 1);

    case AIDL_TRANSACTION_GET_INTERFACE_HASH:
        write_ok(out);
        return AParcel_writeString(out, kIProvHash, (int32_t)strlen(kIProvHash));

    default:
        return STATUS_UNKNOWN_TRANSACTION;
    }
}

int openwsa_main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    init_gbm();
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();

    g_cb_cls   = AIBinder_Class_define(kICbDesc,   noop_create, noop_destroy, noop_transact);
    g_sess_cls = AIBinder_Class_define(kISessDesc, sess_on_create, sess_on_destroy, session_on_transact);
    g_dev_cls  = AIBinder_Class_define(kIDevDesc,  noop_create, noop_destroy, device_on_transact);
    g_prov_cls = AIBinder_Class_define(kIProvDesc, noop_create, noop_destroy, provider_on_transact);
    if (!g_prov_cls || !g_dev_cls || !g_sess_cls) return 1;

    host_enumerate_cameras();

    AIBinder* prov = AIBinder_new(g_prov_cls, NULL);
    if (!prov) return 1;
    AIBinder_markVintfStability(prov);

    if (AServiceManager_addService(prov, kIProvInst) != STATUS_OK) {
        LOGE("AServiceManager_addService(%s) failed", kIProvInst);
        return 1;
    }
    LOGI("OpenWSA open-source ICameraProvider/internal/0 AIDL V1 HAL registered cleanly (cams=%d)", g_num_cams);
    ABinderProcess_joinThreadPool();
    return 0;
}
