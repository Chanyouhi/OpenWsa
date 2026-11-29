/*
 * OpenWSA Clean-Room HWComposer 2.4 HAL (hwcomposer.openwsa.so)
 * Replaces Microsoft hwcomposer.windows.so with ZERO librcm.so / libapipipe.so / libprotobuf!
 *
 * Connects directly over Linux AF_VSOCK to host RcmServer (CID=2, port=35002) channel "Composition",
 * acquires zero-copy D3D11 shared texture handles via open-source AOSP libOpenglSystemCommon.so
 * (HostConnection / renderControl), and supports Path A multi-display hotplug + 60Hz VSync.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef int64_t  ssize_t;
typedef uint32_t socklen_t;
typedef uint64_t hwc2_display_t;
typedef uint64_t hwc2_layer_t;
typedef uint32_t hwc2_config_t;
typedef void*    hwc2_callback_data_t;
typedef void (*hwc2_function_pointer_t)(void);

typedef struct hwc_rect { int32_t left, top, right, bottom; } hwc_rect_t;
typedef struct hwc_frect { float left, top, right, bottom; } hwc_frect_t;
typedef struct hwc_region { size_t numRects; const hwc_rect_t* rects; } hwc_region_t;
typedef struct hwc_color { uint8_t r, g, b, a; } hwc_color_t;
typedef struct hwc_vsync_period_change_constraints {
    int64_t desiredTimeNanos;
    uint8_t seamlessRequired;
} hwc_vsync_period_change_constraints_t;
typedef struct hwc_vsync_period_change_timeline {
    int64_t newVsyncAppliedTimeNanos;
    uint8_t refreshRequired;
    int64_t refreshTimeNanos;
} hwc_vsync_period_change_timeline_t;
typedef struct hwc_client_target_property {
    int32_t pixelFormat;
    int32_t dataspace;
} hwc_client_target_property_t;

struct hw_module_t;
struct hw_device_t;
typedef struct hw_module_methods_t {
    int (*open)(const struct hw_module_t* module, const char* id, struct hw_device_t** device);
} hw_module_methods_t;

typedef struct hw_module_t {
    uint32_t tag;
    uint16_t module_api_version;
    uint16_t hal_api_version;
    const char* id;
    const char* name;
    const char* author;
    hw_module_methods_t* methods;
    void* dso;
    uint64_t reserved[32 - 7];
} hw_module_t;

typedef struct hw_device_t {
    uint32_t tag;
    uint32_t version;
    hw_module_t* module;
    uint64_t reserved[12];
    int (*close)(struct hw_device_t* device);
} hw_device_t;

typedef struct hwc2_device {
    hw_device_t common;
    void (*getCapabilities)(struct hwc2_device* device, uint32_t* outCount, int32_t* outCapabilities);
    hwc2_function_pointer_t (*getFunction)(struct hwc2_device* device, int32_t descriptor);
} hwc2_device_t;

#define HARDWARE_MODULE_TAG 0x48574D54u
#define HARDWARE_DEVICE_TAG 0x48574454u
#define HWC_DEVICE_API_VERSION_2_0 0x02000000u

/* HWC2 errors */
#define HWC2_ERROR_NONE              0
#define HWC2_ERROR_BAD_CONFIG        1
#define HWC2_ERROR_BAD_DISPLAY       2
#define HWC2_ERROR_BAD_LAYER         3
#define HWC2_ERROR_BAD_PARAMETER     4
#define HWC2_ERROR_HAS_CHANGES       5
#define HWC2_ERROR_NO_RESOURCES      6
#define HWC2_ERROR_NOT_VALIDATED     7
#define HWC2_ERROR_UNSUPPORTED       8

/* HWC2 composition types */
#define HWC2_COMPOSITION_INVALID     0
#define HWC2_COMPOSITION_CLIENT      1
#define HWC2_COMPOSITION_DEVICE      2
#define HWC2_COMPOSITION_SOLID_COLOR 3
#define HWC2_COMPOSITION_CURSOR      4
#define HWC2_COMPOSITION_SIDEBAND    5

/* HWC2 callbacks */
#define HWC2_CALLBACK_HOTPLUG        1
#define HWC2_CALLBACK_REFRESH        2
#define HWC2_CALLBACK_VSYNC          3
#define HWC2_CALLBACK_VSYNC_2_4      4
#define HWC2_CALLBACK_VSYNC_PERIOD_TIMING_CHANGED 5

/* HWC2 hotplug connection states */
#define HWC2_CONNECTION_INVALID      0
#define HWC2_CONNECTION_CONNECTED    1
#define HWC2_CONNECTION_DISCONNECTED 2

/* HWC2 display attributes */
#define HWC2_ATTRIBUTE_WIDTH         1
#define HWC2_ATTRIBUTE_HEIGHT        2
#define HWC2_ATTRIBUTE_VSYNC_PERIOD  3
#define HWC2_ATTRIBUTE_DPI_X         4
#define HWC2_ATTRIBUTE_DPI_Y         5
#define HWC2_ATTRIBUTE_CONFIG_GROUP  7

/* Socket / pthread / libc externs (Bionic x86_64) */
struct sockaddr_vm {
    uint16_t svm_family;
    uint16_t svm_reserved1;
    uint32_t svm_port;
    uint32_t svm_cid;
    uint8_t  svm_zero[4];
};
struct timespec { int64_t tv_sec; int64_t tv_nsec; };
struct timeval  { int64_t tv_sec; int64_t tv_usec; };
typedef struct { uint8_t opaque[40]; } pthread_mutex_t;
typedef struct { uint8_t opaque[48]; } pthread_cond_t;
typedef unsigned long pthread_t;

#define AF_VSOCK        40
#define SOCK_STREAM     1
#define SOL_SOCKET      1
#define SO_RCVTIMEO     20
#define VMADDR_CID_ANY  0xFFFFFFFFu
#define VMADDR_CID_HOST 2u
#define VMADDR_PORT_ANY 0xFFFFFFFFu
#define RCM_HOST_PORT   35002u
#define CLOCK_MONOTONIC 1
#define TIMER_ABSTIME   1

extern int __android_log_print(int prio, const char* tag, const char* fmt, ...);
extern void*  malloc(size_t n);
extern void*  calloc(size_t nmemb, size_t size);
extern void*  realloc(void* p, size_t n);
extern void   free(void* p);
extern void*  memcpy(void* d, const void* s, size_t n);
extern void*  memset(void* d, int c, size_t n);
extern size_t strlen(const char* s);
extern int    strcmp(const char* a, const char* b);
extern int    strncmp(const char* a, const char* b, size_t n);
extern int    socket(int domain, int type, int protocol);
extern int    bind(int fd, const void* addr, socklen_t len);
extern int    listen(int fd, int backlog);
extern int    accept(int fd, void* addr, socklen_t* len);
extern int    connect(int fd, const void* addr, socklen_t len);
extern int    getsockname(int fd, void* addr, socklen_t* len);
extern int    setsockopt(int fd, int level, int optname, const void* optval, socklen_t optlen);
extern ssize_t recv(int fd, void* buf, size_t len, int flags);
extern ssize_t send(int fd, const void* buf, size_t len, int flags);
extern int    close(int fd);
extern int    usleep(unsigned int usec);
extern int    clock_gettime(int clk_id, struct timespec* tp);
extern int    clock_nanosleep(int clk_id, int flags, const struct timespec* req, struct timespec* rem);
extern int    pthread_mutex_init(pthread_mutex_t* m, const void* attr);
extern int    pthread_mutex_lock(pthread_mutex_t* m);
extern int    pthread_mutex_unlock(pthread_mutex_t* m);
extern int    pthread_cond_init(pthread_cond_t* c, const void* attr);
extern int    pthread_cond_broadcast(pthread_cond_t* c);
extern int    pthread_cond_wait(pthread_cond_t* c, pthread_mutex_t* m);
extern int    pthread_create(pthread_t* t, const void* attr, void* (*fn)(void*), void* arg);
extern int    sync_wait(int fd, int timeout_ms);

/* Open-source AOSP libOpenglSystemCommon.so C++ ABI (verified against vendor/lib64) */
extern void  _ZN14HostConnection12createUniqueE13VirtGpuCapset(void** out_unique_ptr, int capset);
extern void* _ZN14HostConnection9rcEncoderEv(void* self);

#define LOG_TAG "OpenWsaHwc"
#define LOGI(...) __android_log_print(4, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(5, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(6, LOG_TAG, __VA_ARGS__)

/* ---- Minimal Protobuf Encoder / Decoder ---- */
typedef struct {
    uint8_t* data;
    size_t   len;
    size_t   cap;
} pb_buf_t;

static void pb_init(pb_buf_t* b, size_t init_cap) {
    b->cap = init_cap > 64 ? init_cap : 64;
    b->data = (uint8_t*)malloc(b->cap);
    b->len = 0;
}
static void pb_free(pb_buf_t* b) { free(b->data); b->data = NULL; b->len = b->cap = 0; }
static void pb_reserve(pb_buf_t* b, size_t extra) {
    if (b->len + extra <= b->cap) return;
    while (b->len + extra > b->cap) b->cap *= 2;
    b->data = (uint8_t*)realloc(b->data, b->cap);
}
static void pb_varint(pb_buf_t* b, uint64_t v) {
    pb_reserve(b, 10);
    while (v >= 0x80u) {
        b->data[b->len++] = (uint8_t)((v & 0x7Fu) | 0x80u);
        v >>= 7;
    }
    b->data[b->len++] = (uint8_t)v;
}
static void pb_tag_varint(pb_buf_t* b, uint32_t fn, uint64_t v) {
    pb_varint(b, ((uint64_t)fn << 3) | 0u);
    pb_varint(b, v);
}
static void pb_tag_float(pb_buf_t* b, uint32_t fn, float f) {
    pb_varint(b, ((uint64_t)fn << 3) | 5u);
    pb_reserve(b, 4);
    memcpy(b->data + b->len, &f, 4);
    b->len += 4;
}
static void pb_tag_bytes(pb_buf_t* b, uint32_t fn, const uint8_t* p, size_t n) {
    pb_varint(b, ((uint64_t)fn << 3) | 2u);
    pb_varint(b, (uint64_t)n);
    if (n > 0) {
        pb_reserve(b, n);
        memcpy(b->data + b->len, p, n);
        b->len += n;
    }
}
static bool pb_read_varint(const uint8_t* d, size_t len, size_t* pos, uint64_t* out) {
    uint64_t res = 0;
    int shift = 0;
    while (*pos < len && shift < 64) {
        uint8_t c = d[(*pos)++];
        res |= ((uint64_t)(c & 0x7Fu)) << shift;
        if ((c & 0x80u) == 0) { *out = res; return true; }
        shift += 7;
    }
    return false;
}
static bool pb_skip(const uint8_t* d, size_t len, size_t* pos, uint32_t wt) {
    uint64_t v = 0;
    if (wt == 0) return pb_read_varint(d, len, pos, &v);
    if (wt == 1) { if (*pos + 8 > len) return false; *pos += 8; return true; }
    if (wt == 2) { if (!pb_read_varint(d, len, pos, &v) || *pos + v > len) return false; *pos += (size_t)v; return true; }
    if (wt == 5) { if (*pos + 4 > len) return false; *pos += 4; return true; }
    return false;
}

/* ---- Direct AF_VSOCK "Composition" Channel ---- */
static int write_all(int fd, const void* buf, size_t len) {
    const uint8_t* p = (const uint8_t*)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}
static int read_all(int fd, void* buf, size_t len) {
    uint8_t* p = (uint8_t*)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    return 0;
}
static int open_rcm_channel(const char* name) {
    int lfd = socket(AF_VSOCK, SOCK_STREAM, 0);
    if (lfd < 0) return -1;
    struct sockaddr_vm lsa;
    memset(&lsa, 0, sizeof(lsa));
    lsa.svm_family = AF_VSOCK;
    lsa.svm_cid    = VMADDR_CID_ANY;
    lsa.svm_port   = VMADDR_PORT_ANY;
    if (bind(lfd, &lsa, sizeof(lsa)) != 0 || listen(lfd, 1) != 0) { close(lfd); return -1; }
    socklen_t slen = sizeof(lsa);
    if (getsockname(lfd, &lsa, &slen) != 0) { close(lfd); return -1; }
    uint32_t local_port = lsa.svm_port;

    int cfd = socket(AF_VSOCK, SOCK_STREAM, 0);
    if (cfd < 0) { close(lfd); return -1; }
    struct sockaddr_vm hsa;
    memset(&hsa, 0, sizeof(hsa));
    hsa.svm_family = AF_VSOCK;
    hsa.svm_cid    = VMADDR_CID_HOST;
    hsa.svm_port   = RCM_HOST_PORT;
    if (connect(cfd, &hsa, sizeof(hsa)) != 0) { close(cfd); close(lfd); return -1; }

    uint32_t nlen = (uint32_t)strlen(name);
    uint8_t pkt[96];
    uint32_t total = 24u + nlen + 1u;
    uint32_t hdr[6] = { total, 1u, 0u, local_port, nlen, 0u };
    memcpy(pkt, hdr, 24);
    memcpy(pkt + 24, name, nlen + 1u);
    int wrc = write_all(cfd, pkt, total);
    close(cfd);
    if (wrc != 0) { close(lfd); return -1; }

    struct timeval tv = { 5, 0 };
    setsockopt(lfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int ch = accept(lfd, NULL, NULL);
    close(lfd);
    return ch;
}

/* ---- HWC2 State Structures ---- */
#define MAX_DISPLAYS      16
#define MAX_LAYERS        128
#define MAX_HOTPLUG_QUEUE 32

typedef struct {
    hwc2_display_t id;
    int32_t        conn;
} ow_hp_event_t;

typedef struct {
    bool         in_use;
    hwc2_layer_t id;
    const void*  buffer;
    int          acquire_fence;
    int32_t      comp_type;
    int32_t      validated_type;
    int32_t      blend_mode;
    int32_t      dataspace;
    int32_t      transform;
    float        plane_alpha;
    uint32_t     z_order;
    hwc_rect_t   display_frame;
    hwc_frect_t  source_crop;
    int32_t      task_id;
    bool         has_task_id;
} ow_layer_t;

typedef struct {
    bool           active;
    hwc2_display_t id;
    uint32_t       config_id;
    uint32_t       width;
    uint32_t       height;
    uint32_t       dpi_x;
    uint32_t       dpi_y;
    int32_t        vsync_period_ns;
    bool           vsync_enabled;
    bool           validated;
    const void*    client_target;
    int            client_target_fence;
    ow_layer_t     layers[MAX_LAYERS];
} ow_display_t;

typedef struct {
    hwc2_device_t   hwc;
    pthread_mutex_t lock;
    pthread_mutex_t rpc_lock;
    pthread_cond_t  rpc_cond;

    /* Event-driven hotplug dispatch queue (prevents AB-BA deadlock between comp_reader_thread
     * and synchronous AIDL IComposerCallback::onHotplug while SurfaceFlinger waits on comp_rpc_call) */
    pthread_mutex_t hp_lock;
    pthread_cond_t  hp_cond;
    ow_hp_event_t   hp_q[MAX_HOTPLUG_QUEUE];
    uint32_t        hp_head;
    uint32_t        hp_tail;

    int             comp_fd;
    uint64_t        next_call_id;
    uint64_t        next_layer_id;
    uint64_t        present_count;
    bool            stop;

    /* Pending synchronous RPC response */
    uint64_t        wait_call_id;
    bool            reply_ready;
    uint8_t*        reply_payload;
    size_t          reply_len;

    /* Open-source gfxstream HostConnection for D3D11 shared handle acquire/release */
    void*           host_conn;

    /* Displays */
    ow_display_t    displays[MAX_DISPLAYS];

    /* SurfaceFlinger callbacks */
    void (*cb_hotplug)(hwc2_callback_data_t, hwc2_display_t, int32_t);
    hwc2_callback_data_t cb_hotplug_data;
    void (*cb_refresh)(hwc2_callback_data_t, hwc2_display_t);
    hwc2_callback_data_t cb_refresh_data;
    void (*cb_vsync)(hwc2_callback_data_t, hwc2_display_t, int64_t);
    hwc2_callback_data_t cb_vsync_data;
    void (*cb_vsync24)(hwc2_callback_data_t, hwc2_display_t, int64_t, uint32_t);
    hwc2_callback_data_t cb_vsync24_data;
} ow_hwc_dev_t;

static ow_hwc_dev_t* g_dev = NULL;

/* ---- HostConnection D3D11 Shared Handle Helper ---- */
static void ensure_host_conn(ow_hwc_dev_t* dev) {
    if (dev->host_conn) return;
    void* hc = NULL;
    _ZN14HostConnection12createUniqueE13VirtGpuCapset(&hc, 0);
    dev->host_conn = hc;
    if (hc) {
        LOGI("Acquired open-source gfxstream HostConnection=%p", hc);
    } else {
        LOGW("HostConnection::createUnique returned NULL");
    }
}

static uint32_t get_gralloc_host_handle(ow_hwc_dev_t* dev, const void* buf) {
    if (!dev->host_conn || !buf) return 0;
    void* gh = *(void**)((uint8_t*)dev->host_conn + 0x48);
    if (!gh) return 0;
    void** vtbl = *(void***)gh;
    uint32_t (*fn)(void*, const void*) = (uint32_t (*)(void*, const void*))vtbl[1];
    return fn ? fn(gh, buf) : 0;
}

static uint64_t acquire_host_resource(ow_hwc_dev_t* dev, const void* buf, uint64_t* out_fh, uint64_t* out_fv) {
    *out_fh = 0; *out_fv = 0;
    ensure_host_conn(dev);
    if (!dev->host_conn || !buf) return 0;
    void* rc = _ZN14HostConnection9rcEncoderEv(dev->host_conn);
    if (!rc) return 0;
    uint32_t hh = get_gralloc_host_handle(dev, buf);
    if (hh == 0) return 0;
    uint64_t (*fn)(void*, uint32_t, uint64_t*, uint64_t*) =
        *(uint64_t (**)(void*, uint32_t, uint64_t*, uint64_t*))((uint8_t*)rc + 0x238);
    return fn ? fn(rc, hh, out_fh, out_fv) : 0;
}

static void release_host_resource(ow_hwc_dev_t* dev, const void* buf) {
    if (!dev->host_conn || !buf) return;
    void* rc = _ZN14HostConnection9rcEncoderEv(dev->host_conn);
    if (!rc) return;
    uint32_t hh = get_gralloc_host_handle(dev, buf);
    if (hh == 0) return;
    void (*fn)(void*, uint32_t) = *(void (**)(void*, uint32_t))((uint8_t*)rc + 0x240);
    if (fn) fn(rc, hh);
}

/* ---- Direct AF_VSOCK RPC Helpers ---- */
static bool comp_send_framed(ow_hwc_dev_t* dev, const uint8_t* body, size_t len) {
    if (dev->comp_fd < 0) return false;
    uint32_t ulen = (uint32_t)len;
    if (write_all(dev->comp_fd, &ulen, 4) != 0) return false;
    if (len > 0 && write_all(dev->comp_fd, body, len) != 0) return false;
    return true;
}

static bool comp_send_reply(ow_hwc_dev_t* dev, uint64_t call_id, uint32_t msg_type) {
    pb_buf_t pay, api;
    pb_init(&pay, 16); pb_init(&api, 32);
    pb_tag_varint(&pay, 1, msg_type);
    pb_tag_varint(&api, 1, call_id);
    pb_tag_varint(&api, 2, 1); /* is_reply = true */
    pb_tag_varint(&api, 3, 0); /* ret_code = 0 */
    pb_tag_bytes(&api, 4, pay.data, pay.len);
    pthread_mutex_lock(&dev->rpc_lock);
    bool ok = comp_send_framed(dev, api.data, api.len);
    pthread_mutex_unlock(&dev->rpc_lock);
    pb_free(&pay); pb_free(&api);
    return ok;
}

static bool comp_rpc_call(ow_hwc_dev_t* dev, const uint8_t* payload, size_t plen, uint8_t** out_reply, size_t* out_len) {
    if (out_reply) *out_reply = NULL;
    if (out_len) *out_len = 0;

    pthread_mutex_lock(&dev->rpc_lock);
    if (dev->comp_fd < 0) {
        pthread_mutex_unlock(&dev->rpc_lock);
        return false;
    }
    uint64_t cid = ++dev->next_call_id;
    dev->wait_call_id = cid;
    dev->reply_ready = false;
    free(dev->reply_payload);
    dev->reply_payload = NULL;
    dev->reply_len = 0;

    pb_buf_t api;
    pb_init(&api, plen + 32);
    pb_tag_varint(&api, 1, cid);
    pb_tag_varint(&api, 2, 0);
    pb_tag_varint(&api, 3, 0);
    pb_tag_bytes(&api, 4, payload, plen);
    bool sent = comp_send_framed(dev, api.data, api.len);
    pb_free(&api);
    if (!sent) {
        dev->wait_call_id = 0;
        pthread_mutex_unlock(&dev->rpc_lock);
        return false;
    }
    while (!dev->reply_ready && dev->comp_fd >= 0 && !dev->stop) {
        pthread_cond_wait(&dev->rpc_cond, &dev->rpc_lock);
    }
    bool ok = dev->reply_ready;
    if (ok && out_reply && out_len) {
        *out_reply = dev->reply_payload;
        *out_len = dev->reply_len;
        dev->reply_payload = NULL;
        dev->reply_len = 0;
    } else {
        free(dev->reply_payload);
        dev->reply_payload = NULL;
        dev->reply_len = 0;
    }
    dev->wait_call_id = 0;
    pthread_mutex_unlock(&dev->rpc_lock);
    return ok;
}

/* ---- Display Config Parsing & Hotplug ---- */
typedef struct {
    uint64_t id;
    uint32_t width;
    uint32_t height;
    int32_t  vsync_ns;
    uint32_t dpi_x;
    uint32_t dpi_y;
    bool     connected;
} wsa_disp_cfg_t;

static void parse_wsa_disp_cfg(const uint8_t* d, size_t len, wsa_disp_cfg_t* c) {
    memset(c, 0, sizeof(*c));
    c->width = 1920; c->height = 1080; c->vsync_ns = 16666666; c->dpi_x = 160; c->dpi_y = 160; c->connected = true;
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!pb_read_varint(d, len, &pos, &tag)) break;
        uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
        uint64_t v = 0;
        if (wt == 0 && pb_read_varint(d, len, &pos, &v)) {
            if (fn == 1) c->id = v;
            else if (fn == 2 && v >= 64) c->width = (uint32_t)v;
            else if (fn == 3 && v >= 64) c->height = (uint32_t)v;
            else if (fn == 4 && v >= 1000000) c->vsync_ns = (int32_t)v;
            else if (fn == 5 && v >= 72) c->dpi_x = (uint32_t)v;
            else if (fn == 6 && v >= 72) c->dpi_y = (uint32_t)v;
            else if (fn == 7) c->connected = (v != 0);
        } else if (!pb_skip(d, len, &pos, wt)) break;
    }
}

static ow_display_t* find_display(ow_hwc_dev_t* dev, hwc2_display_t id) {
    for (int i = 0; i < MAX_DISPLAYS; ++i) {
        if (dev->displays[i].active && dev->displays[i].id == id) return &dev->displays[i];
    }
    return NULL;
}

static void enqueue_hotplug_event(ow_hwc_dev_t* dev, hwc2_display_t id, int32_t conn) {
    pthread_mutex_lock(&dev->hp_lock);
    uint32_t next = (dev->hp_tail + 1u) % MAX_HOTPLUG_QUEUE;
    if (next == dev->hp_head) {
        /* Queue full: drop oldest event so latest state always wins */
        dev->hp_head = (dev->hp_head + 1u) % MAX_HOTPLUG_QUEUE;
    }
    dev->hp_q[dev->hp_tail].id = id;
    dev->hp_q[dev->hp_tail].conn = conn;
    dev->hp_tail = next;
    pthread_cond_broadcast(&dev->hp_cond);
    pthread_mutex_unlock(&dev->hp_lock);
}

static void* hotplug_dispatch_thread(void* arg) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)arg;
    while (!dev->stop) {
        pthread_mutex_lock(&dev->hp_lock);
        while (!dev->stop && dev->hp_head == dev->hp_tail) {
            pthread_cond_wait(&dev->hp_cond, &dev->hp_lock);
        }
        if (dev->stop) {
            pthread_mutex_unlock(&dev->hp_lock);
            break;
        }
        ow_hp_event_t ev = dev->hp_q[dev->hp_head];
        dev->hp_head = (dev->hp_head + 1u) % MAX_HOTPLUG_QUEUE;
        pthread_mutex_unlock(&dev->hp_lock);

        pthread_mutex_lock(&dev->lock);
        void (*hp)(hwc2_callback_data_t, hwc2_display_t, int32_t) = dev->cb_hotplug;
        hwc2_callback_data_t hpd = dev->cb_hotplug_data;
        pthread_mutex_unlock(&dev->lock);
        if (hp) {
            hp(hpd, ev.id, ev.conn);
        }
    }
    return NULL;
}

static void apply_disp_cfg(ow_hwc_dev_t* dev, const wsa_disp_cfg_t* cfg, bool fire_cb) {
    if (!cfg->connected) {
        pthread_mutex_lock(&dev->lock);
        ow_display_t* d = find_display(dev, cfg->id);
        if (d) {
            for (int j = 0; j < MAX_LAYERS; ++j) {
                if (d->layers[j].in_use && d->layers[j].acquire_fence >= 0) close(d->layers[j].acquire_fence);
            }
            if (d->client_target_fence >= 0) close(d->client_target_fence);
            memset(d, 0, sizeof(*d));
            d->client_target_fence = -1;
        }
        pthread_mutex_unlock(&dev->lock);
        LOGI("Hotplug DISCONNECT display=%llu", (unsigned long long)cfg->id);
        if (fire_cb) enqueue_hotplug_event(dev, cfg->id, HWC2_CONNECTION_DISCONNECTED);
        return;
    }

    bool existed = false;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* d = find_display(dev, cfg->id);
    if (d) {
        existed = true;
    } else {
        for (int i = 0; i < MAX_DISPLAYS; ++i) {
            if (!dev->displays[i].active) {
                d = &dev->displays[i];
                memset(d, 0, sizeof(*d));
                d->active = true;
                d->id = cfg->id;
                d->client_target_fence = -1;
                break;
            }
        }
    }
    if (d) {
        bool geom_changed = existed && (d->width != cfg->width || d->height != cfg->height || d->dpi_x != cfg->dpi_x);
        if (!existed) {
            d->config_id = (uint32_t)cfg->id;
        } else if (geom_changed) {
            /* Bump HwcConfigId so Android 15 SurfaceFlinger reloads the new WxH mode cleanly */
            d->config_id += 16u;
        }
        d->width = cfg->width;
        d->height = cfg->height;
        d->dpi_x = cfg->dpi_x;
        d->dpi_y = cfg->dpi_y;
        d->vsync_period_ns = cfg->vsync_ns > 0 ? cfg->vsync_ns : 16666666;
    }
    pthread_mutex_unlock(&dev->lock);

    LOGI("Display config id=%llu %ux%u dpi=%u vsync=%dns existed=%d",
         (unsigned long long)cfg->id, cfg->width, cfg->height, cfg->dpi_x, cfg->vsync_ns, existed ? 1 : 0);
    if (fire_cb) {
        enqueue_hotplug_event(dev, cfg->id, HWC2_CONNECTION_CONNECTED);
    }
}

static void parse_and_apply_disp_list(ow_hwc_dev_t* dev, const uint8_t* sub, size_t slen, bool fire_cb) {
    size_t pos = 0;
    while (pos < slen) {
        uint64_t tag = 0;
        if (!pb_read_varint(sub, slen, &pos, &tag)) break;
        uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
        if (fn == 1 && wt == 2) {
            uint64_t cl = 0;
            if (!pb_read_varint(sub, slen, &pos, &cl) || pos + cl > slen) break;
            wsa_disp_cfg_t cfg;
            parse_wsa_disp_cfg(sub + pos, (size_t)cl, &cfg);
            pos += (size_t)cl;
            apply_disp_cfg(dev, &cfg, fire_cb);
        } else if (!pb_skip(sub, slen, &pos, wt)) break;
    }
}

/* ---- Background Composition Reader Thread ---- */
static void* comp_reader_thread(void* arg) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)arg;
    while (!dev->stop && dev->comp_fd >= 0) {
        uint32_t flen = 0;
        if (read_all(dev->comp_fd, &flen, 4) != 0) break;
        if (flen == 0 || flen > (4u * 1024u * 1024u)) break;
        uint8_t* buf = (uint8_t*)malloc(flen);
        if (!buf) break;
        if (read_all(dev->comp_fd, buf, flen) != 0) { free(buf); break; }

        uint64_t call_id = 0, is_reply = 0;
        const uint8_t* pay = NULL;
        size_t plen = 0;
        size_t pos = 0;
        while (pos < flen) {
            uint64_t tag = 0;
            if (!pb_read_varint(buf, flen, &pos, &tag)) break;
            uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
            if (wt == 0) {
                uint64_t v = 0;
                if (!pb_read_varint(buf, flen, &pos, &v)) break;
                if (fn == 1) call_id = v;
                else if (fn == 2) is_reply = v;
            } else if (fn == 4 && wt == 2) {
                uint64_t l = 0;
                if (!pb_read_varint(buf, flen, &pos, &l) || pos + l > flen) break;
                pay = buf + pos;
                plen = (size_t)l;
                pos += plen;
            } else if (!pb_skip(buf, flen, &pos, wt)) break;
        }

        if (is_reply) {
            pthread_mutex_lock(&dev->rpc_lock);
            if (call_id == dev->wait_call_id) {
                free(dev->reply_payload);
                dev->reply_payload = NULL;
                dev->reply_len = 0;
                if (pay && plen > 0) {
                    dev->reply_payload = (uint8_t*)malloc(plen);
                    if (dev->reply_payload) {
                        memcpy(dev->reply_payload, pay, plen);
                        dev->reply_len = plen;
                    }
                }
                dev->reply_ready = true;
                pthread_cond_broadcast(&dev->rpc_cond);
            }
            pthread_mutex_unlock(&dev->rpc_lock);
        } else if (pay && plen > 0) {
            /* Incoming host call (DisplayHotplug: msgType=3, field 4) */
            uint32_t mtype = 0;
            const uint8_t* hp_sub = NULL;
            size_t hp_len = 0;
            size_t pp = 0;
            while (pp < plen) {
                uint64_t tag = 0;
                if (!pb_read_varint(pay, plen, &pp, &tag)) break;
                uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
                if (fn == 1 && wt == 0) {
                    uint64_t v = 0;
                    if (pb_read_varint(pay, plen, &pp, &v)) mtype = (uint32_t)v;
                } else if (fn == 4 && wt == 2) {
                    uint64_t l = 0;
                    if (!pb_read_varint(pay, plen, &pp, &l) || pp + l > plen) break;
                    hp_sub = pay + pp;
                    hp_len = (size_t)l;
                    pp += hp_len;
                } else if (!pb_skip(pay, plen, &pp, wt)) break;
            }
            comp_send_reply(dev, call_id, mtype);
            if (mtype == 3 && hp_sub && hp_len > 0) {
                parse_and_apply_disp_list(dev, hp_sub, hp_len, true);
            }
        }
        free(buf);
    }
    LOGW("Composition reader exited");
    pthread_mutex_lock(&dev->rpc_lock);
    if (dev->comp_fd >= 0) { close(dev->comp_fd); dev->comp_fd = -1; }
    pthread_cond_broadcast(&dev->rpc_cond);
    pthread_mutex_unlock(&dev->rpc_lock);
    return NULL;
}

/* ---- 60Hz VSync Thread ---- */
static void* vsync_thread(void* arg) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)arg;
    struct timespec next_ts;
    clock_gettime(CLOCK_MONOTONIC, &next_ts);

    while (!dev->stop) {
        int64_t period = 16666666;
        pthread_mutex_lock(&dev->lock);
        if (dev->displays[0].active && dev->displays[0].vsync_period_ns > 0) {
            period = dev->displays[0].vsync_period_ns;
        }
        pthread_mutex_unlock(&dev->lock);

        next_ts.tv_nsec += period;
        while (next_ts.tv_nsec >= 1000000000LL) {
            next_ts.tv_sec += 1;
            next_ts.tv_nsec -= 1000000000LL;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next_ts, NULL);

        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        int64_t ts_ns = now.tv_sec * 1000000000LL + now.tv_nsec;

        hwc2_display_t ids[MAX_DISPLAYS];
        uint32_t periods[MAX_DISPLAYS];
        int n = 0;
        void (*cb24)(hwc2_callback_data_t, hwc2_display_t, int64_t, uint32_t) = NULL;
        hwc2_callback_data_t d24 = NULL;
        void (*cb21)(hwc2_callback_data_t, hwc2_display_t, int64_t) = NULL;
        hwc2_callback_data_t d21 = NULL;

        pthread_mutex_lock(&dev->lock);
        cb24 = dev->cb_vsync24; d24 = dev->cb_vsync24_data;
        cb21 = dev->cb_vsync;   d21 = dev->cb_vsync_data;
        for (int i = 0; i < MAX_DISPLAYS; ++i) {
            if (dev->displays[i].active && dev->displays[i].vsync_enabled) {
                ids[n] = dev->displays[i].id;
                periods[n] = (uint32_t)dev->displays[i].vsync_period_ns;
                ++n;
            }
        }
        pthread_mutex_unlock(&dev->lock);

        for (int i = 0; i < n; ++i) {
            if (cb24) cb24(d24, ids[i], ts_ns, periods[i]);
            else if (cb21) cb21(d21, ids[i], ts_ns);
        }
    }
    return NULL;
}

/* ---- HWC2 Function Implementations ---- */
static ow_layer_t* find_layer(ow_display_t* d, hwc2_layer_t lid) {
    if (!d) return NULL;
    for (int i = 0; i < MAX_LAYERS; ++i) {
        if (d->layers[i].in_use && d->layers[i].id == lid) return &d->layers[i];
    }
    return NULL;
}

static int32_t hwc_accept_display_changes(hwc2_device_t* d, hwc2_display_t disp) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    if (!dp) { pthread_mutex_unlock(&dev->lock); return HWC2_ERROR_BAD_DISPLAY; }
    for (int i = 0; i < MAX_LAYERS; ++i) {
        if (dp->layers[i].in_use) dp->layers[i].comp_type = dp->layers[i].validated_type;
    }
    pthread_mutex_unlock(&dev->lock);
    return HWC2_ERROR_NONE;
}

static int32_t hwc_create_layer(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t* out_layer) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    if (!dp) { pthread_mutex_unlock(&dev->lock); return HWC2_ERROR_BAD_DISPLAY; }
    for (int i = 0; i < MAX_LAYERS; ++i) {
        if (!dp->layers[i].in_use) {
            ow_layer_t* l = &dp->layers[i];
            memset(l, 0, sizeof(*l));
            l->in_use = true;
            l->id = ++dev->next_layer_id;
            l->acquire_fence = -1;
            l->comp_type = HWC2_COMPOSITION_DEVICE;
            l->validated_type = HWC2_COMPOSITION_DEVICE;
            l->plane_alpha = 1.0f;
            *out_layer = l->id;
            pthread_mutex_unlock(&dev->lock);
            return HWC2_ERROR_NONE;
        }
    }
    pthread_mutex_unlock(&dev->lock);
    return HWC2_ERROR_NO_RESOURCES;
}

static int32_t hwc_destroy_layer(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    if (!dp) { pthread_mutex_unlock(&dev->lock); return HWC2_ERROR_BAD_DISPLAY; }
    ow_layer_t* l = find_layer(dp, lid);
    if (!l) { pthread_mutex_unlock(&dev->lock); return HWC2_ERROR_BAD_LAYER; }
    if (l->acquire_fence >= 0) close(l->acquire_fence);
    l->in_use = false;
    pthread_mutex_unlock(&dev->lock);

    pb_buf_t dl, msg;
    pb_init(&dl, 16); pb_init(&msg, 32);
    pb_tag_varint(&dl, 1, lid);
    pb_tag_varint(&msg, 1, 4); /* DestroyLayer */
    pb_tag_bytes(&msg, 5, dl.data, dl.len);
    comp_rpc_call(dev, msg.data, msg.len, NULL, NULL);
    pb_free(&dl); pb_free(&msg);
    return HWC2_ERROR_NONE;
}

static void hwc_dump(hwc2_device_t* d, uint32_t* outSize, char* outBuffer) {
    (void)d;
    const char* txt = "OpenWSA HWComposer 2.4 (direct AF_VSOCK Composition, zero librcm.so)\n";
    uint32_t n = (uint32_t)strlen(txt);
    if (!outBuffer) { *outSize = n; return; }
    if (*outSize > n) *outSize = n;
    memcpy(outBuffer, txt, *outSize);
}

static int32_t hwc_get_active_config(hwc2_device_t* d, hwc2_display_t disp, hwc2_config_t* out) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    uint32_t cid = dp ? dp->config_id : 0u;
    pthread_mutex_unlock(&dev->lock);
    if (!dp) return HWC2_ERROR_BAD_DISPLAY;
    *out = cid;
    return HWC2_ERROR_NONE;
}

static int32_t hwc_get_changed_comp_types(hwc2_device_t* d, hwc2_display_t disp,
                                          uint32_t* outCount, hwc2_layer_t* outLayers, int32_t* outTypes) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    if (!dp) { pthread_mutex_unlock(&dev->lock); return HWC2_ERROR_BAD_DISPLAY; }
    uint32_t cnt = 0;
    for (int i = 0; i < MAX_LAYERS; ++i) {
        ow_layer_t* l = &dp->layers[i];
        if (!l->in_use || l->comp_type == l->validated_type) continue;
        if (outLayers && outTypes) {
            if (cnt < *outCount) {
                outLayers[cnt] = l->id;
                outTypes[cnt] = l->validated_type;
                ++cnt;
            }
        } else {
            ++cnt;
        }
    }
    *outCount = cnt;
    pthread_mutex_unlock(&dev->lock);
    return HWC2_ERROR_NONE;
}

static int32_t hwc_get_client_target_support(hwc2_device_t* d, hwc2_display_t disp,
                                             uint32_t w, uint32_t h, int32_t fmt, int32_t ds) {
    (void)d; (void)disp; (void)w; (void)h; (void)fmt; (void)ds;
    return HWC2_ERROR_NONE;
}

static int32_t hwc_get_color_modes(hwc2_device_t* d, hwc2_display_t disp, uint32_t* cnt, int32_t* modes) {
    (void)d; (void)disp;
    if (!modes) { *cnt = 1; return HWC2_ERROR_NONE; }
    if (*cnt >= 1) { modes[0] = 0; *cnt = 1; }
    return HWC2_ERROR_NONE;
}

static int32_t hwc_get_display_attribute(hwc2_device_t* d, hwc2_display_t disp, hwc2_config_t cfg,
                                         int32_t attr, int32_t* outVal) {
    (void)cfg;
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    if (!dp) { pthread_mutex_unlock(&dev->lock); return HWC2_ERROR_BAD_DISPLAY; }
    int32_t val = -1;
    if (attr == HWC2_ATTRIBUTE_WIDTH) val = (int32_t)dp->width;
    else if (attr == HWC2_ATTRIBUTE_HEIGHT) val = (int32_t)dp->height;
    else if (attr == HWC2_ATTRIBUTE_VSYNC_PERIOD) val = dp->vsync_period_ns;
    else if (attr == HWC2_ATTRIBUTE_DPI_X) val = (int32_t)(dp->dpi_x * 1000u);
    else if (attr == HWC2_ATTRIBUTE_DPI_Y) val = (int32_t)(dp->dpi_y * 1000u);
    else if (attr == HWC2_ATTRIBUTE_CONFIG_GROUP) val = 0;
    pthread_mutex_unlock(&dev->lock);
    *outVal = val;
    return HWC2_ERROR_NONE;
}

static int32_t hwc_get_display_configs(hwc2_device_t* d, hwc2_display_t disp, uint32_t* cnt, hwc2_config_t* cfgs) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    uint32_t cid = dp ? dp->config_id : 0u;
    pthread_mutex_unlock(&dev->lock);
    if (!dp) return HWC2_ERROR_BAD_DISPLAY;
    if (!cfgs) { *cnt = 1; return HWC2_ERROR_NONE; }
    if (*cnt >= 1) { cfgs[0] = cid; *cnt = 1; }
    return HWC2_ERROR_NONE;
}

static int32_t hwc_get_display_name(hwc2_device_t* d, hwc2_display_t disp, uint32_t* outSize, char* outName) {
    (void)d; (void)disp;
    const char* n = "OpenWSA Display";
    uint32_t l = (uint32_t)strlen(n);
    if (!outName) { *outSize = l; return HWC2_ERROR_NONE; }
    if (*outSize > l) *outSize = l;
    memcpy(outName, n, *outSize);
    return HWC2_ERROR_NONE;
}

static int32_t hwc_get_display_requests(hwc2_device_t* d, hwc2_display_t disp,
                                        int32_t* outDisplayReqs, uint32_t* outNum, hwc2_layer_t* outL, int32_t* outLR) {
    (void)d; (void)disp; (void)outL; (void)outLR;
    if (outDisplayReqs) *outDisplayReqs = 0;
    if (outNum) *outNum = 0;
    return HWC2_ERROR_NONE;
}

static int32_t hwc_get_display_type(hwc2_device_t* d, hwc2_display_t disp, int32_t* outType) {
    (void)d; (void)disp;
    *outType = 1; /* HWC2_DISPLAY_TYPE_PHYSICAL */
    return HWC2_ERROR_NONE;
}

static int32_t hwc_get_doze_support(hwc2_device_t* d, hwc2_display_t disp, int32_t* out) {
    (void)d; (void)disp; *out = 0; return HWC2_ERROR_NONE;
}

static int32_t hwc_get_hdr_caps(hwc2_device_t* d, hwc2_display_t disp, uint32_t* cnt, int32_t* types,
                                float* maxLum, float* maxAvg, float* minLum) {
    (void)d; (void)disp; (void)types;
    *cnt = 0;
    if (maxLum) *maxLum = 0.0f;
    if (maxAvg) *maxAvg = 0.0f;
    if (minLum) *minLum = 0.0f;
    return HWC2_ERROR_NONE;
}

static uint32_t hwc_get_max_virtual_displays(hwc2_device_t* d) { (void)d; return 0; }

static int32_t hwc_get_release_fences(hwc2_device_t* d, hwc2_display_t disp,
                                      uint32_t* outNum, hwc2_layer_t* outL, int32_t* outF) {
    (void)d; (void)disp; (void)outL; (void)outF;
    *outNum = 0;
    return HWC2_ERROR_NONE;
}

static void encode_layer_state(pb_buf_t* out, const ow_layer_t* l,
                               uint64_t tex_h, uint64_t fence_h, uint64_t fence_v, bool with_gsk) {
    if (with_gsk && tex_h != 0) {
        pb_buf_t gsk, bs;
        pb_init(&gsk, 32); pb_init(&bs, 48);
        pb_tag_varint(&gsk, 1, tex_h);
        if (fence_h) pb_tag_varint(&gsk, 2, fence_h);
        if (fence_v) pb_tag_varint(&gsk, 3, fence_v);
        pb_tag_varint(&bs, 1, 2); /* renderer = GSK (2) */
        pb_tag_bytes(&bs, 3, gsk.data, gsk.len);
        pb_tag_bytes(out, 1, bs.data, bs.len);
        pb_free(&gsk); pb_free(&bs);
    }
    if (l) {
        if (l->has_task_id && l->task_id > 0) pb_tag_varint(out, 2, (uint64_t)(uint32_t)l->task_id);
        pb_buf_t df, sc;
        pb_init(&df, 32); pb_init(&sc, 32);
        pb_tag_varint(&df, 3, (uint64_t)(uint32_t)l->display_frame.left);
        pb_tag_varint(&df, 4, (uint64_t)(uint32_t)l->display_frame.top);
        pb_tag_varint(&df, 5, (uint64_t)(uint32_t)l->display_frame.right);
        pb_tag_varint(&df, 6, (uint64_t)(uint32_t)l->display_frame.bottom);
        pb_tag_bytes(out, 3, df.data, df.len);

        pb_tag_float(&sc, 3, l->source_crop.left);
        pb_tag_float(&sc, 4, l->source_crop.top);
        pb_tag_float(&sc, 5, l->source_crop.right);
        pb_tag_float(&sc, 6, l->source_crop.bottom);
        pb_tag_bytes(out, 4, sc.data, sc.len);
        pb_free(&df); pb_free(&sc);

        pb_tag_varint(out, 6, l->id);
    }
}

static int32_t hwc_validate_display(hwc2_device_t* d, hwc2_display_t disp,
                                    uint32_t* outNumTypes, uint32_t* outNumReqs) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    if (!dp) { pthread_mutex_unlock(&dev->lock); return HWC2_ERROR_BAD_DISPLAY; }

    /* If any layer requires GPU client composition (solid color, alpha blend, transform,
     * missing buffer, or stacked translucent layers on a secondary display), force CLIENT
     * composition for the display so SurfaceFlinger composites scrollbars/ripples/shadows
     * cleanly into client_target with ZERO missing/black frames. */
    bool force_all_client = false;
    int active_layers = 0;
    for (int i = 0; i < MAX_LAYERS; ++i) {
        ow_layer_t* l = &dp->layers[i];
        if (!l->in_use) continue;
        ++active_layers;
        if (l->comp_type == HWC2_COMPOSITION_CLIENT ||
            l->comp_type == HWC2_COMPOSITION_SOLID_COLOR ||
            l->comp_type == HWC2_COMPOSITION_CURSOR ||
            l->comp_type == HWC2_COMPOSITION_SIDEBAND ||
            l->buffer == NULL ||
            l->transform != 0 ||
            l->plane_alpha < 0.999f) {
            force_all_client = true;
        }
    }
    if (disp != 0 && active_layers > 1) {
        force_all_client = true;
    }

    uint32_t changed = 0;
    for (int i = 0; i < MAX_LAYERS; ++i) {
        ow_layer_t* l = &dp->layers[i];
        if (!l->in_use) continue;
        int32_t want = force_all_client ? HWC2_COMPOSITION_CLIENT : HWC2_COMPOSITION_DEVICE;
        l->validated_type = want;
        if (want != l->comp_type) ++changed;
    }
    dp->validated = true;
    pthread_mutex_unlock(&dev->lock);

    *outNumTypes = changed;
    *outNumReqs = 0;
    return changed > 0 ? HWC2_ERROR_HAS_CHANGES : HWC2_ERROR_NONE;
}

static int32_t hwc_present_display(hwc2_device_t* d, hwc2_display_t disp, int32_t* outPresentFence) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    *outPresentFence = -1;

    /* Snapshot layers sorted by z_order under lock */
    ow_layer_t snap[MAX_LAYERS];
    int n_snap = 0;
    const void* ct_buf = NULL;
    int ct_fence = -1;

    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    if (!dp) { pthread_mutex_unlock(&dev->lock); return HWC2_ERROR_BAD_DISPLAY; }
    for (int i = 0; i < MAX_LAYERS; ++i) {
        if (dp->layers[i].in_use) {
            snap[n_snap] = dp->layers[i];
            dp->layers[i].acquire_fence = -1; /* take ownership */
            ++n_snap;
        }
    }
    ct_buf = dp->client_target;
    ct_fence = dp->client_target_fence;
    dp->client_target_fence = -1;
    pthread_mutex_unlock(&dev->lock);

    /* Simple insertion sort by z_order ascending */
    for (int i = 1; i < n_snap; ++i) {
        ow_layer_t key = snap[i];
        int j = i - 1;
        while (j >= 0 && snap[j].z_order > key.z_order) {
            snap[j + 1] = snap[j];
            --j;
        }
        snap[j + 1] = key;
    }

    const void* acquired[MAX_LAYERS + 1];
    int n_acq = 0;

    pb_buf_t pres, msg;
    pb_init(&pres, 512);
    pb_init(&msg, 560);
    pb_tag_varint(&pres, 1, disp);

    bool has_client = false;
    int n_dev = 0;
    uint64_t first_th = 0;
    for (int i = 0; i < n_snap; ++i) {
        ow_layer_t* l = &snap[i];
        if (l->acquire_fence >= 0) {
            sync_wait(l->acquire_fence, 1000);
            close(l->acquire_fence);
            l->acquire_fence = -1;
        }
        bool is_cli = (l->validated_type == HWC2_COMPOSITION_CLIENT ||
                       l->comp_type == HWC2_COMPOSITION_CLIENT ||
                       l->buffer == NULL);
        if (is_cli) {
            has_client = true;
            pb_buf_t ls;
            pb_init(&ls, 96);
            encode_layer_state(&ls, l, 0, 0, 0, false);
            pb_tag_bytes(&pres, 3, ls.data, ls.len); /* client_layers */
            pb_free(&ls);
        } else {
            uint64_t fh = 0, fv = 0;
            uint64_t th = acquire_host_resource(dev, l->buffer, &fh, &fv);
            if (th != 0) {
                if (!first_th) first_th = th;
                ++n_dev;
                acquired[n_acq++] = l->buffer;
                pb_buf_t ls;
                pb_init(&ls, 128);
                encode_layer_state(&ls, l, th, fh, fv, true);
                pb_tag_bytes(&pres, 2, ls.data, ls.len); /* device_layers */
                pb_free(&ls);
            } else if (ct_buf) {
                /* Fallback to client_target if layer buffer isn't a direct host texture */
                has_client = true;
                pb_buf_t ls;
                pb_init(&ls, 96);
                encode_layer_state(&ls, l, 0, 0, 0, false);
                pb_tag_bytes(&pres, 3, ls.data, ls.len);
                pb_free(&ls);
            }
        }
    }

    if (ct_fence >= 0) {
        sync_wait(ct_fence, 1000);
        close(ct_fence);
    }
    if ((has_client || (n_dev == 0 && n_snap > 0)) && ct_buf) {
        uint64_t fh = 0, fv = 0;
        uint64_t th = acquire_host_resource(dev, ct_buf, &fh, &fv);
        if (th != 0) {
            if (!first_th) first_th = th;
            acquired[n_acq++] = ct_buf;
            pb_buf_t ls;
            pb_init(&ls, 64);
            encode_layer_state(&ls, NULL, th, fh, fv, true);
            pb_tag_bytes(&pres, 4, ls.data, ls.len); /* client_target */
            pb_free(&ls);
        }
    }

    pb_tag_varint(&msg, 1, 2); /* Present */
    pb_tag_bytes(&msg, 3, pres.data, pres.len);
    bool rpc_ok = comp_rpc_call(dev, msg.data, msg.len, NULL, NULL);
    uint64_t pcnt = ++dev->present_count;
    if (pcnt <= 5 || (pcnt % 300) == 0) {
        LOGI("Present #%llu disp=%llu layers=%d dev=%d client=%d first_gsk=0x%llx ok=%d",
             (unsigned long long)pcnt, (unsigned long long)disp, n_snap, n_dev,
             has_client ? 1 : 0, (unsigned long long)first_th, rpc_ok ? 1 : 0);
    }

    for (int i = 0; i < n_acq; ++i) {
        release_host_resource(dev, acquired[i]);
    }
    pb_free(&pres);
    pb_free(&msg);
    return HWC2_ERROR_NONE;
}

static int32_t hwc_register_callback(hwc2_device_t* d, int32_t desc,
                                     hwc2_callback_data_t data, hwc2_function_pointer_t ptr) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    hwc2_display_t init_ids[MAX_DISPLAYS];
    int n_init = 0;

    pthread_mutex_lock(&dev->lock);
    if (desc == HWC2_CALLBACK_HOTPLUG) {
        dev->cb_hotplug = (void (*)(hwc2_callback_data_t, hwc2_display_t, int32_t))ptr;
        dev->cb_hotplug_data = data;
        for (int i = 0; i < MAX_DISPLAYS; ++i) {
            if (dev->displays[i].active) init_ids[n_init++] = dev->displays[i].id;
        }
    } else if (desc == HWC2_CALLBACK_REFRESH) {
        dev->cb_refresh = (void (*)(hwc2_callback_data_t, hwc2_display_t))ptr;
        dev->cb_refresh_data = data;
    } else if (desc == HWC2_CALLBACK_VSYNC) {
        dev->cb_vsync = (void (*)(hwc2_callback_data_t, hwc2_display_t, int64_t))ptr;
        dev->cb_vsync_data = data;
    } else if (desc == HWC2_CALLBACK_VSYNC_2_4) {
        dev->cb_vsync24 = (void (*)(hwc2_callback_data_t, hwc2_display_t, int64_t, uint32_t))ptr;
        dev->cb_vsync24_data = data;
    }
    pthread_mutex_unlock(&dev->lock);

    if (desc == HWC2_CALLBACK_HOTPLUG && ptr) {
        void (*hp)(hwc2_callback_data_t, hwc2_display_t, int32_t) =
            (void (*)(hwc2_callback_data_t, hwc2_display_t, int32_t))ptr;
        for (int i = 0; i < n_init; ++i) {
            LOGI("Delivering initial HOTPLUG display=%llu", (unsigned long long)init_ids[i]);
            hp(data, init_ids[i], 1);
        }
    }
    return HWC2_ERROR_NONE;
}

static int32_t hwc_set_active_config(hwc2_device_t* d, hwc2_display_t disp, hwc2_config_t cfg) {
    (void)d; (void)disp; (void)cfg; return HWC2_ERROR_NONE;
}
static int32_t hwc_set_client_target(hwc2_device_t* d, hwc2_display_t disp, const void* target,
                                     int32_t fence, int32_t ds, hwc_region_t dmg) {
    (void)ds; (void)dmg;
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    if (!dp) { pthread_mutex_unlock(&dev->lock); if (fence >= 0) close(fence); return HWC2_ERROR_BAD_DISPLAY; }
    if (dp->client_target_fence >= 0) close(dp->client_target_fence);
    dp->client_target = target;
    dp->client_target_fence = fence;
    pthread_mutex_unlock(&dev->lock);
    return HWC2_ERROR_NONE;
}
static int32_t hwc_set_color_mode(hwc2_device_t* d, hwc2_display_t disp, int32_t mode) { (void)d;(void)disp;(void)mode; return HWC2_ERROR_NONE; }
static int32_t hwc_set_color_transform(hwc2_device_t* d, hwc2_display_t disp, const float* m, int32_t hint) { (void)d;(void)disp;(void)m;(void)hint; return HWC2_ERROR_NONE; }
static int32_t hwc_set_cursor_pos(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t l, int32_t x, int32_t y) { (void)d;(void)disp;(void)l;(void)x;(void)y; return HWC2_ERROR_NONE; }
static int32_t hwc_set_power_mode(hwc2_device_t* d, hwc2_display_t disp, int32_t mode) { (void)d;(void)disp;(void)mode; return HWC2_ERROR_NONE; }
static int32_t hwc_set_vsync_enabled(hwc2_device_t* d, hwc2_display_t disp, int32_t en) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    if (dp) dp->vsync_enabled = (en == 1);
    pthread_mutex_unlock(&dev->lock);
    return dp ? HWC2_ERROR_NONE : HWC2_ERROR_BAD_DISPLAY;
}

static int32_t hwc_set_layer_blend(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, int32_t mode) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_layer_t* l = find_layer(find_display(dev, disp), lid);
    if (l) l->blend_mode = mode;
    pthread_mutex_unlock(&dev->lock);
    return l ? HWC2_ERROR_NONE : HWC2_ERROR_BAD_LAYER;
}
static int32_t hwc_set_layer_buffer(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, const void* buf, int32_t fence) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_layer_t* l = find_layer(find_display(dev, disp), lid);
    if (l) {
        if (l->acquire_fence >= 0) close(l->acquire_fence);
        l->buffer = buf;
        l->acquire_fence = fence;
    } else if (fence >= 0) {
        close(fence);
    }
    pthread_mutex_unlock(&dev->lock);
    return l ? HWC2_ERROR_NONE : HWC2_ERROR_BAD_LAYER;
}
static int32_t hwc_set_layer_color(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, hwc_color_t c) { (void)d;(void)disp;(void)lid;(void)c; return HWC2_ERROR_NONE; }
static int32_t hwc_set_layer_comp_type(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, int32_t type) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_layer_t* l = find_layer(find_display(dev, disp), lid);
    if (l) l->comp_type = type;
    pthread_mutex_unlock(&dev->lock);
    return l ? HWC2_ERROR_NONE : HWC2_ERROR_BAD_LAYER;
}
static int32_t hwc_set_layer_dataspace(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, int32_t ds) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_layer_t* l = find_layer(find_display(dev, disp), lid);
    if (l) l->dataspace = ds;
    pthread_mutex_unlock(&dev->lock);
    return l ? HWC2_ERROR_NONE : HWC2_ERROR_BAD_LAYER;
}
static int32_t hwc_set_layer_display_frame(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, hwc_rect_t r) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_layer_t* l = find_layer(find_display(dev, disp), lid);
    if (l) l->display_frame = r;
    pthread_mutex_unlock(&dev->lock);
    return l ? HWC2_ERROR_NONE : HWC2_ERROR_BAD_LAYER;
}
static int32_t hwc_set_layer_plane_alpha(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, float a) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_layer_t* l = find_layer(find_display(dev, disp), lid);
    if (l) l->plane_alpha = a;
    pthread_mutex_unlock(&dev->lock);
    return l ? HWC2_ERROR_NONE : HWC2_ERROR_BAD_LAYER;
}
static int32_t hwc_set_layer_source_crop(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, hwc_frect_t r) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_layer_t* l = find_layer(find_display(dev, disp), lid);
    if (l) l->source_crop = r;
    pthread_mutex_unlock(&dev->lock);
    return l ? HWC2_ERROR_NONE : HWC2_ERROR_BAD_LAYER;
}
static int32_t hwc_set_layer_damage(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, hwc_region_t r) { (void)d;(void)disp;(void)lid;(void)r; return HWC2_ERROR_NONE; }
static int32_t hwc_set_layer_transform(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, int32_t t) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_layer_t* l = find_layer(find_display(dev, disp), lid);
    if (l) l->transform = t;
    pthread_mutex_unlock(&dev->lock);
    return l ? HWC2_ERROR_NONE : HWC2_ERROR_BAD_LAYER;
}
static int32_t hwc_set_layer_visible(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, hwc_region_t r) { (void)d;(void)disp;(void)lid;(void)r; return HWC2_ERROR_NONE; }
static int32_t hwc_set_layer_z(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, uint32_t z) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_layer_t* l = find_layer(find_display(dev, disp), lid);
    if (l) l->z_order = z;
    pthread_mutex_unlock(&dev->lock);
    return l ? HWC2_ERROR_NONE : HWC2_ERROR_BAD_LAYER;
}

/* HWC 2.2 / 2.3 / 2.4 functions */
static int32_t hwc_get_render_intents(hwc2_device_t* d, hwc2_display_t disp, int32_t mode, uint32_t* cnt, int32_t* intents) {
    (void)d; (void)disp; (void)mode;
    if (!intents) { *cnt = 1; return HWC2_ERROR_NONE; }
    if (*cnt >= 1) { intents[0] = 0; *cnt = 1; }
    return HWC2_ERROR_NONE;
}
static int32_t hwc_set_color_mode_intent(hwc2_device_t* d, hwc2_display_t disp, int32_t mode, int32_t intent) {
    (void)d;(void)disp;(void)mode;(void)intent; return HWC2_ERROR_NONE;
}
static int32_t hwc_get_display_identification_data(hwc2_device_t* d, hwc2_display_t disp,
                                                   uint8_t* outPort, uint32_t* outDataSize, uint8_t* outData) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    pthread_mutex_unlock(&dev->lock);
    if (!dp) return HWC2_ERROR_BAD_DISPLAY;
    if (!outPort || !outDataSize) return HWC2_ERROR_BAD_PARAMETER;

    /* Clean-room VESA EDID 1.3 (128 bytes) with Manufacturer ID "OWS" (OpenWSA) & sRGB primaries */
    uint8_t edid[128];
    memset(edid, 0, sizeof(edid));
    edid[0] = 0x00; edid[1] = 0xFF; edid[2] = 0xFF; edid[3] = 0xFF;
    edid[4] = 0xFF; edid[5] = 0xFF; edid[6] = 0xFF; edid[7] = 0x00;
    edid[8] = 0x3E; edid[9] = 0xF3; /* "OWS" */
    edid[10] = (uint8_t)((disp + 1u) & 0xFFu); edid[11] = 0x00; /* Product code */
    edid[12] = (uint8_t)((disp + 1u) & 0xFFu); /* Serial number */
    edid[16] = 0x01; edid[17] = 0x24; /* Week 1, Year 2026 */
    edid[18] = 0x01; edid[19] = 0x03; /* EDID 1.3 */
    edid[20] = 0x80; /* Digital input */
    edid[21] = 0x35; edid[22] = 0x1E; /* 53cm x 30cm */
    edid[23] = 0x78; /* Gamma 2.2 */
    edid[24] = 0x0A; /* RGB + preferred timing */
    /* Standard sRGB chromaticity coordinates */
    edid[25] = 0xEE; edid[26] = 0x91;
    edid[27] = 0xA3; edid[28] = 0x54; edid[29] = 0x4C; edid[30] = 0x99;
    edid[31] = 0x26; edid[32] = 0x0F; edid[33] = 0x50; edid[34] = 0x54;
    for (int i = 38; i < 54; i += 2) { edid[i] = 0x01; edid[i + 1] = 0x01; }
    /* Detailed timing descriptor: 1920x1080@60Hz */
    static const uint8_t dtd[18] = {
        0x02, 0x3A, 0x80, 0x18, 0x71, 0x38, 0x2D, 0x40, 0x58,
        0x2C, 0x45, 0x00, 0x09, 0x25, 0x21, 0x00, 0x00, 0x1E
    };
    memcpy(edid + 54, dtd, 18);
    /* Display Name descriptor: "OpenWSA DispX\n" */
    edid[72] = 0x00; edid[73] = 0x00; edid[74] = 0x00; edid[75] = 0xFC; edid[76] = 0x00;
    static const char dname[14] = "OpenWSA Disp0";
    memcpy(edid + 77, dname, 13);
    edid[89] = (uint8_t)('0' + (disp % 10u));
    /* Dummy descriptors */
    edid[93]  = 0x10;
    edid[111] = 0x10;
    uint8_t sum = 0;
    for (int i = 0; i < 127; ++i) sum = (uint8_t)(sum + edid[i]);
    edid[127] = (uint8_t)(0u - sum);

    *outPort = (uint8_t)(disp & 0xFFu);
    if (!outData) {
        *outDataSize = 128u;
        return HWC2_ERROR_NONE;
    }
    uint32_t copy_n = *outDataSize < 128u ? *outDataSize : 128u;
    memcpy(outData, edid, copy_n);
    *outDataSize = 128u;
    return HWC2_ERROR_NONE;
}
static int32_t hwc_get_display_caps(hwc2_device_t* d, hwc2_display_t disp, uint32_t* cnt, uint32_t* caps) {
    (void)d; (void)disp;
    if (!cnt) return HWC2_ERROR_NONE;
    if (caps && *cnt >= 1) caps[0] = 1u; /* HWC2_DISPLAY_CAPABILITY_SKIP_CLIENT_COLOR_TRANSFORM */
    *cnt = 1u;
    return HWC2_ERROR_NONE;
}
static int32_t hwc_get_display_brightness_support(hwc2_device_t* d, hwc2_display_t disp, bool* outSupport) {
    (void)d; (void)disp;
    if (outSupport) *outSupport = false;
    return HWC2_ERROR_NONE;
}
static int32_t hwc_set_display_brightness(hwc2_device_t* d, hwc2_display_t disp, float brightness) {
    (void)d; (void)disp; (void)brightness;
    return HWC2_ERROR_UNSUPPORTED;
}
static int32_t hwc_get_display_conn_type(hwc2_device_t* d, hwc2_display_t disp, uint32_t* outType) {
    (void)d; (void)disp; *outType = 0u; /* HWC2_DISPLAY_CONNECTION_TYPE_INTERNAL */ return HWC2_ERROR_NONE;
}
static int32_t hwc_get_display_vsync_period(hwc2_device_t* d, hwc2_display_t disp, uint32_t* outPeriod) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
    pthread_mutex_lock(&dev->lock);
    ow_display_t* dp = find_display(dev, disp);
    uint32_t p = dp ? (uint32_t)dp->vsync_period_ns : 16666666u;
    pthread_mutex_unlock(&dev->lock);
    *outPeriod = p;
    return dp ? HWC2_ERROR_NONE : HWC2_ERROR_BAD_DISPLAY;
}
static int32_t hwc_set_active_config_with_constraints(
    hwc2_device_t* d, hwc2_display_t disp, hwc2_config_t cfg,
    hwc_vsync_period_change_constraints_t* c, hwc_vsync_period_change_timeline_t* outTl) {
    (void)d; (void)disp; (void)cfg; (void)c;
    if (outTl) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        outTl->newVsyncAppliedTimeNanos = now.tv_sec * 1000000000LL + now.tv_nsec;
        outTl->refreshRequired = 0;
        outTl->refreshTimeNanos = 0;
    }
    return HWC2_ERROR_NONE;
}
static int32_t hwc_set_allm(hwc2_device_t* d, hwc2_display_t disp, bool on) { (void)d;(void)disp;(void)on; return HWC2_ERROR_UNSUPPORTED; }
static int32_t hwc_get_content_types(hwc2_device_t* d, hwc2_display_t disp, uint32_t* cnt, uint32_t* t) { (void)d;(void)disp;(void)t; *cnt = 0; return HWC2_ERROR_NONE; }
static int32_t hwc_set_content_type(hwc2_device_t* d, hwc2_display_t disp, int32_t t) { (void)d;(void)disp;(void)t; return HWC2_ERROR_UNSUPPORTED; }
static int32_t hwc_get_client_target_prop(hwc2_device_t* d, hwc2_display_t disp, hwc_client_target_property_t* out) {
    (void)d; (void)disp;
    if (out) { out->pixelFormat = 1; /* RGBA_8888 */ out->dataspace = 0; }
    return HWC2_ERROR_NONE;
}
static int32_t hwc_set_layer_generic_meta(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid,
                                          uint32_t keyLen, const char* key, bool mandatory,
                                          uint32_t valLen, const uint8_t* val) {
    (void)mandatory;
    if (!key || keyLen == 0) return HWC2_ERROR_NONE;
    if (val && valLen >= 4 &&
        ((keyLen == 24 && strncmp(key, "com.microsoft.wsa.taskid", 24) == 0) ||
         (keyLen == 28 && strncmp(key, "org.chromium.arc.V1_0.TaskId", 28) == 0))) {
        int32_t tid = 0;
        memcpy(&tid, val, 4);
        ow_hwc_dev_t* dev = (ow_hwc_dev_t*)d;
        pthread_mutex_lock(&dev->lock);
        ow_layer_t* l = find_layer(find_display(dev, disp), lid);
        if (l) { l->task_id = tid; l->has_task_id = true; }
        pthread_mutex_unlock(&dev->lock);
    }
    return HWC2_ERROR_NONE;
}
static void hwc_get_layer_generic_meta_key(hwc2_device_t* d, uint32_t keyIndex,
                                           uint32_t* outKeyLen, char* outKey, bool* outMandatory) {
    (void)d;
    static const char* kKeys[3] = {
        "com.microsoft.wsa.taskid",
        "org.chromium.arc.V1_0.TaskId",
        "com.microsoft.wsa.secure"
    };
    if (keyIndex >= 3) { *outKeyLen = 0; return; }
    const char* k = kKeys[keyIndex];
    uint32_t l = (uint32_t)strlen(k);
    if (!outKey) { *outKeyLen = l; return; }
    if (*outKeyLen > l) *outKeyLen = l;
    memcpy(outKey, k, *outKeyLen);
    if (outMandatory) *outMandatory = false;
}

static void hwc_get_capabilities(hwc2_device_t* d, uint32_t* outCount, int32_t* outCaps) {
    (void)d; (void)outCaps; *outCount = 0;
}

static int32_t hwc_create_virtual_display(hwc2_device_t* d, uint32_t w, uint32_t h, int32_t* fmt, hwc2_display_t* out) {
    (void)d; (void)w; (void)h; (void)fmt; (void)out;
    return HWC2_ERROR_NO_RESOURCES;
}
static int32_t hwc_destroy_virtual_display(hwc2_device_t* d, hwc2_display_t disp) {
    (void)d; (void)disp;
    return HWC2_ERROR_BAD_DISPLAY;
}
static int32_t hwc_set_layer_sideband(hwc2_device_t* d, hwc2_display_t disp, hwc2_layer_t lid, const void* stream) {
    (void)d; (void)disp; (void)lid; (void)stream;
    return HWC2_ERROR_UNSUPPORTED;
}
static int32_t hwc_set_output_buffer(hwc2_device_t* d, hwc2_display_t disp, const void* buf, int32_t fence) {
    (void)d; (void)disp; (void)buf;
    if (fence >= 0) close(fence);
    return HWC2_ERROR_UNSUPPORTED;
}

static hwc2_function_pointer_t hwc_get_function(hwc2_device_t* d, int32_t desc) {
    (void)d;
    switch (desc) {
        case 1:  return (hwc2_function_pointer_t)hwc_accept_display_changes;
        case 2:  return (hwc2_function_pointer_t)hwc_create_layer;
        case 3:  return (hwc2_function_pointer_t)hwc_create_virtual_display;
        case 4:  return (hwc2_function_pointer_t)hwc_destroy_layer;
        case 5:  return (hwc2_function_pointer_t)hwc_destroy_virtual_display;
        case 6:  return (hwc2_function_pointer_t)hwc_dump;
        case 7:  return (hwc2_function_pointer_t)hwc_get_active_config;
        case 8:  return (hwc2_function_pointer_t)hwc_get_changed_comp_types;
        case 9:  return (hwc2_function_pointer_t)hwc_get_client_target_support;
        case 10: return (hwc2_function_pointer_t)hwc_get_color_modes;
        case 11: return (hwc2_function_pointer_t)hwc_get_display_attribute;
        case 12: return (hwc2_function_pointer_t)hwc_get_display_configs;
        case 13: return (hwc2_function_pointer_t)hwc_get_display_name;
        case 14: return (hwc2_function_pointer_t)hwc_get_display_requests;
        case 15: return (hwc2_function_pointer_t)hwc_get_display_type;
        case 16: return (hwc2_function_pointer_t)hwc_get_doze_support;
        case 17: return (hwc2_function_pointer_t)hwc_get_hdr_caps;
        case 18: return (hwc2_function_pointer_t)hwc_get_max_virtual_displays;
        case 19: return (hwc2_function_pointer_t)hwc_get_release_fences;
        case 20: return (hwc2_function_pointer_t)hwc_present_display;
        case 21: return (hwc2_function_pointer_t)hwc_register_callback;
        case 22: return (hwc2_function_pointer_t)hwc_set_active_config;
        case 23: return (hwc2_function_pointer_t)hwc_set_client_target;
        case 24: return (hwc2_function_pointer_t)hwc_set_color_mode;
        case 25: return (hwc2_function_pointer_t)hwc_set_color_transform;
        case 26: return (hwc2_function_pointer_t)hwc_set_cursor_pos;
        case 27: return (hwc2_function_pointer_t)hwc_set_layer_blend;
        case 28: return (hwc2_function_pointer_t)hwc_set_layer_buffer;
        case 29: return (hwc2_function_pointer_t)hwc_set_layer_color;
        case 30: return (hwc2_function_pointer_t)hwc_set_layer_comp_type;
        case 31: return (hwc2_function_pointer_t)hwc_set_layer_dataspace;
        case 32: return (hwc2_function_pointer_t)hwc_set_layer_display_frame;
        case 33: return (hwc2_function_pointer_t)hwc_set_layer_plane_alpha;
        case 34: return (hwc2_function_pointer_t)hwc_set_layer_sideband;
        case 35: return (hwc2_function_pointer_t)hwc_set_layer_source_crop;
        case 36: return (hwc2_function_pointer_t)hwc_set_layer_damage;
        case 37: return (hwc2_function_pointer_t)hwc_set_layer_transform;
        case 38: return (hwc2_function_pointer_t)hwc_set_layer_visible;
        case 39: return (hwc2_function_pointer_t)hwc_set_layer_z;
        case 40: return (hwc2_function_pointer_t)hwc_set_output_buffer;
        case 41: return (hwc2_function_pointer_t)hwc_set_power_mode;
        case 42: return (hwc2_function_pointer_t)hwc_set_vsync_enabled;
        case 43: return (hwc2_function_pointer_t)hwc_validate_display;
        case 50: return (hwc2_function_pointer_t)hwc_get_render_intents;
        case 51: return (hwc2_function_pointer_t)hwc_set_color_mode_intent;
        case 53: return (hwc2_function_pointer_t)hwc_get_display_identification_data;
        case 54: return (hwc2_function_pointer_t)hwc_get_display_caps;
        case 60: return (hwc2_function_pointer_t)hwc_get_display_brightness_support;
        case 61: return (hwc2_function_pointer_t)hwc_set_display_brightness;
        case 62: return (hwc2_function_pointer_t)hwc_get_display_conn_type;
        case 63: return (hwc2_function_pointer_t)hwc_get_display_vsync_period;
        case 64: return (hwc2_function_pointer_t)hwc_set_active_config_with_constraints;
        case 65: return (hwc2_function_pointer_t)hwc_set_allm;
        case 66: return (hwc2_function_pointer_t)hwc_get_content_types;
        case 67: return (hwc2_function_pointer_t)hwc_set_content_type;
        case 68: return (hwc2_function_pointer_t)hwc_get_client_target_prop;
        case 69: return (hwc2_function_pointer_t)hwc_set_layer_generic_meta;
        case 70: return (hwc2_function_pointer_t)hwc_get_layer_generic_meta_key;
        default: return NULL;
    }
}

static int hwc_close(hw_device_t* device) {
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)device;
    if (dev) {
        dev->stop = true;
        pthread_mutex_lock(&dev->hp_lock);
        pthread_cond_broadcast(&dev->hp_cond);
        pthread_mutex_unlock(&dev->hp_lock);
        if (dev->comp_fd >= 0) close(dev->comp_fd);
        free(dev);
    }
    return 0;
}

static int openwsa_hwc2_open(const hw_module_t* module, const char* id, hw_device_t** device) {
    if (!id || strcmp(id, "composer") != 0) return -22;
    ow_hwc_dev_t* dev = (ow_hwc_dev_t*)calloc(1, sizeof(ow_hwc_dev_t));
    if (!dev) return -12;

    dev->hwc.common.tag     = HARDWARE_DEVICE_TAG;
    dev->hwc.common.version = HWC_DEVICE_API_VERSION_2_0;
    dev->hwc.common.module  = (hw_module_t*)module;
    dev->hwc.common.close   = hwc_close;
    dev->hwc.getCapabilities = hwc_get_capabilities;
    dev->hwc.getFunction     = hwc_get_function;
    dev->comp_fd = -1;
    for (int i = 0; i < MAX_DISPLAYS; ++i) dev->displays[i].client_target_fence = -1;

    pthread_mutex_init(&dev->lock, NULL);
    pthread_mutex_init(&dev->rpc_lock, NULL);
    pthread_cond_init(&dev->rpc_cond, NULL);
    pthread_mutex_init(&dev->hp_lock, NULL);
    pthread_cond_init(&dev->hp_cond, NULL);

    pthread_t hpt;
    pthread_create(&hpt, NULL, hotplug_dispatch_thread, dev);

    LOGI("Opening OpenWSA HWComposer 2.4 (direct AF_VSOCK Composition, zero librcm.so)");
    for (int tries = 0; tries < 30 && dev->comp_fd < 0; ++tries) {
        dev->comp_fd = open_rcm_channel("Composition");
        if (dev->comp_fd < 0) usleep(200000);
    }

    if (dev->comp_fd >= 0) {
        LOGI("Opened direct AF_VSOCK channel 'Composition' fd=%d", dev->comp_fd);
        pthread_t rt;
        pthread_create(&rt, NULL, comp_reader_thread, dev);

        /* Query initial display configs from host RcmServer */
        pb_buf_t q;
        pb_init(&q, 16);
        pb_tag_varint(&q, 1, 1); /* GetDisplayConfigs */
        uint8_t* rep = NULL;
        size_t rlen = 0;
        if (comp_rpc_call(dev, q.data, q.len, &rep, &rlen) && rep && rlen > 0) {
            size_t pos = 0;
            while (pos < rlen) {
                uint64_t tag = 0;
                if (!pb_read_varint(rep, rlen, &pos, &tag)) break;
                uint32_t fn = (uint32_t)(tag >> 3), wt = (uint32_t)(tag & 7u);
                if (fn == 2 && wt == 2) {
                    uint64_t sl = 0;
                    if (!pb_read_varint(rep, rlen, &pos, &sl) || pos + sl > rlen) break;
                    parse_and_apply_disp_list(dev, rep + pos, (size_t)sl, false);
                    pos += (size_t)sl;
                } else if (!pb_skip(rep, rlen, &pos, wt)) break;
            }
            free(rep);
        }
        pb_free(&q);
    }

    /* Fallback primary display if host didn't reply yet */
    if (!dev->displays[0].active) {
        wsa_disp_cfg_t def = { 0, 1920, 1080, 16666666, 160, 160, true };
        apply_disp_cfg(dev, &def, false);
    }

    pthread_t vt;
    pthread_create(&vt, NULL, vsync_thread, dev);
    g_dev = dev;
    *device = &dev->hwc.common;
    return 0;
}

static hw_module_methods_t g_hwc_methods = {
    .open = openwsa_hwc2_open
};

__attribute__((visibility("default")))
hw_module_t HMI = {
    .tag = HARDWARE_MODULE_TAG,
    .module_api_version = 0x0001,
    .hal_api_version = 0x0000,
    .id = "hwcomposer",
    .name = "OpenWSA HWComposer 2.4",
    .author = "OpenWSA",
    .methods = &g_hwc_methods,
    .dso = NULL,
};
