/*
 * OpenWSA Clean-Room Android 15 AIDL IComposer3 HAL Service
 * Replaces Microsoft /vendor/bin/hw/hwcomposer-service.windows (legacy HIDL 2.4).
 *
 * Exposes android.hardware.graphics.composer3.IComposer/default (AIDL V1) over
 * libbinder_ndk.so (ZERO HIDL, ZERO FMQ, ZERO libprotobuf, ZERO libc++),
 * delegating hardware composition directly to our open-source hwcomposer.openwsa.so.
 */
#define OPENWSA_DEFINE_BIONIC_START
#include "openwsa_bionic_crt.h"

extern binder_status_t AParcel_writeByte(AParcel* parcel, int8_t value);

extern void*  malloc(size_t n);
extern void*  calloc(size_t nmemb, size_t size);
extern void   free(void* p);
extern void*  memcpy(void* d, const void* s, size_t n);
extern void*  memset(void* d, int c, size_t n);
extern size_t strlen(const char* s);
extern int    close(int fd);
extern int    dup(int fd);
extern void*  dlopen(const char* filename, int flags);
extern void*  dlsym(void* handle, const char* symbol);
extern const char* dlerror(void);
extern int    pthread_mutex_lock(void* m);
extern int    pthread_mutex_unlock(void* m);

#define RTLD_NOW 2
#define LOG_TAG "OpenWsaComposer3"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN,  LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

/* ---- Stable AOSP native_handle_t & HWC2 module ABI ---- */
typedef struct native_handle {
    int version;
    int numFds;
    int numInts;
    int data[0];
} native_handle_t;

typedef uint64_t hwc2_display_t;
typedef uint64_t hwc2_layer_t;
typedef uint32_t hwc2_config_t;
typedef void*    hwc2_callback_data_t;
typedef void (*hwc2_function_pointer_t)(void);

typedef struct { int32_t left, top, right, bottom; } hwc_rect_t;
typedef struct { float left, top, right, bottom; } hwc_frect_t;
typedef struct { size_t numRects; const hwc_rect_t* rects; } hwc_region_t;
typedef struct { uint8_t r, g, b, a; } hwc_color_t;
typedef struct { int64_t desiredTimeNanos; uint8_t seamlessRequired; } hwc_vsync_constraints_t;
typedef struct { int64_t newVsyncAppliedTimeNanos; uint8_t refreshRequired; int64_t refreshTimeNanos; } hwc_vsync_timeline_t;

struct hw_module_t;
struct hw_device_t;
typedef struct {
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

/* HWC2 function pointers fetched from hwcomposer.openwsa.so */
typedef int32_t (*fn_accept_changes_t)(hwc2_device_t*, hwc2_display_t);
typedef int32_t (*fn_create_layer_t)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t*);
typedef int32_t (*fn_destroy_layer_t)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t);
typedef int32_t (*fn_get_active_config_t)(hwc2_device_t*, hwc2_display_t, hwc2_config_t*);
typedef int32_t (*fn_get_changed_types_t)(hwc2_device_t*, hwc2_display_t, uint32_t*, hwc2_layer_t*, int32_t*);
typedef int32_t (*fn_get_disp_attr_t)(hwc2_device_t*, hwc2_display_t, hwc2_config_t, int32_t, int32_t*);
typedef int32_t (*fn_get_disp_configs_t)(hwc2_device_t*, hwc2_display_t, uint32_t*, hwc2_config_t*);
typedef int32_t (*fn_get_disp_name_t)(hwc2_device_t*, hwc2_display_t, uint32_t*, char*);
typedef int32_t (*fn_get_disp_id_t)(hwc2_device_t*, hwc2_display_t, uint8_t*, uint32_t*, uint8_t*);
typedef int32_t (*fn_get_disp_vsync_t)(hwc2_device_t*, hwc2_display_t, uint32_t*);
typedef int32_t (*fn_present_display_t)(hwc2_device_t*, hwc2_display_t, int32_t*);
typedef int32_t (*fn_register_cb_t)(hwc2_device_t*, int32_t, hwc2_callback_data_t, hwc2_function_pointer_t);
typedef int32_t (*fn_set_active_config_t)(hwc2_device_t*, hwc2_display_t, hwc2_config_t);
typedef int32_t (*fn_set_active_cfg_c_t)(hwc2_device_t*, hwc2_display_t, hwc2_config_t, hwc_vsync_constraints_t*, hwc_vsync_timeline_t*);
typedef int32_t (*fn_set_client_target_t)(hwc2_device_t*, hwc2_display_t, const void*, int32_t, int32_t, hwc_region_t);
typedef int32_t (*fn_set_layer_blend_t)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t, int32_t);
typedef int32_t (*fn_set_layer_buffer_t)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t, const void*, int32_t);
typedef int32_t (*fn_set_layer_color_t)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t, hwc_color_t);
typedef int32_t (*fn_set_layer_comp_t)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t, int32_t);
typedef int32_t (*fn_set_layer_ds_t)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t, int32_t);
typedef int32_t (*fn_set_layer_df_t)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t, hwc_rect_t);
typedef int32_t (*fn_set_layer_alpha_t)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t, float);
typedef int32_t (*fn_set_layer_crop_t)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t, hwc_frect_t);
typedef int32_t (*fn_set_layer_xform_t)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t, int32_t);
typedef int32_t (*fn_set_layer_z_t)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t, uint32_t);
typedef int32_t (*fn_set_power_t)(hwc2_device_t*, hwc2_display_t, int32_t);
typedef int32_t (*fn_set_vsync_t)(hwc2_device_t*, hwc2_display_t, int32_t);
typedef int32_t (*fn_validate_display_t)(hwc2_device_t*, hwc2_display_t, uint32_t*, uint32_t*);

static hwc2_device_t* g_hwc = NULL;
static fn_accept_changes_t    p_accept_changes;
static fn_create_layer_t      p_create_layer;
static fn_destroy_layer_t     p_destroy_layer;
static fn_get_active_config_t p_get_active_config;
static fn_get_changed_types_t p_get_changed_types;
static fn_get_disp_attr_t     p_get_disp_attr;
static fn_get_disp_configs_t  p_get_disp_configs;
static fn_get_disp_name_t     p_get_disp_name;
static fn_get_disp_id_t       p_get_disp_id;
static fn_get_disp_vsync_t    p_get_disp_vsync;
static fn_present_display_t   p_present_display;
static fn_register_cb_t       p_register_cb;
static fn_set_active_config_t p_set_active_config;
static fn_set_active_cfg_c_t  p_set_active_cfg_c;
static fn_set_client_target_t p_set_client_target;
static fn_set_layer_blend_t   p_set_layer_blend;
static fn_set_layer_buffer_t  p_set_layer_buffer;
static fn_set_layer_color_t   p_set_layer_color;
static fn_set_layer_comp_t    p_set_layer_comp;
static fn_set_layer_ds_t      p_set_layer_ds;
static fn_set_layer_df_t      p_set_layer_df;
static fn_set_layer_alpha_t   p_set_layer_alpha;
static fn_set_layer_crop_t    p_set_layer_crop;
static fn_set_layer_xform_t   p_set_layer_xform;
static fn_set_layer_z_t       p_set_layer_z;
static fn_set_power_t         p_set_power;
static fn_set_vsync_t         p_set_vsync;
static fn_validate_display_t  p_validate_display;

/* ---- Buffer Slot Cache (IComposer3 sends handle on slot miss, null on slot hit) ---- */
#define MAX_CACHED_DISPLAYS 16
#define MAX_CACHED_LAYERS   128
#define MAX_CT_SLOTS        32
#define MAX_LAYER_SLOTS     64

typedef struct {
    bool             in_use;
    hwc2_display_t   disp;
    hwc2_layer_t     layer;
    native_handle_t* slots[MAX_LAYER_SLOTS];
} layer_cache_t;

typedef struct {
    bool             in_use;
    hwc2_display_t   disp;
    native_handle_t* ct_slots[MAX_CT_SLOTS];
} disp_cache_t;

static uint64_t      g_cache_lock[8];
static disp_cache_t  g_disp_caches[MAX_CACHED_DISPLAYS];
static layer_cache_t g_layer_caches[MAX_CACHED_LAYERS];

static void free_native_handle(native_handle_t* nh) {
    if (!nh) return;
    for (int i = 0; i < nh->numFds; ++i) {
        if (nh->data[i] >= 0) close(nh->data[i]);
    }
    free(nh);
}

static disp_cache_t* get_disp_cache(hwc2_display_t disp, bool create) {
    for (int i = 0; i < MAX_CACHED_DISPLAYS; ++i) {
        if (g_disp_caches[i].in_use && g_disp_caches[i].disp == disp) return &g_disp_caches[i];
    }
    if (!create) return NULL;
    for (int i = 0; i < MAX_CACHED_DISPLAYS; ++i) {
        if (!g_disp_caches[i].in_use) {
            memset(&g_disp_caches[i], 0, sizeof(disp_cache_t));
            g_disp_caches[i].in_use = true;
            g_disp_caches[i].disp = disp;
            return &g_disp_caches[i];
        }
    }
    return NULL;
}

static layer_cache_t* get_layer_cache(hwc2_display_t disp, hwc2_layer_t layer, bool create) {
    for (int i = 0; i < MAX_CACHED_LAYERS; ++i) {
        if (g_layer_caches[i].in_use && g_layer_caches[i].disp == disp && g_layer_caches[i].layer == layer) {
            return &g_layer_caches[i];
        }
    }
    if (!create) return NULL;
    for (int i = 0; i < MAX_CACHED_LAYERS; ++i) {
        if (!g_layer_caches[i].in_use) {
            memset(&g_layer_caches[i], 0, sizeof(layer_cache_t));
            g_layer_caches[i].in_use = true;
            g_layer_caches[i].disp = disp;
            g_layer_caches[i].layer = layer;
            return &g_layer_caches[i];
        }
    }
    return NULL;
}

static void destroy_layer_cache(hwc2_display_t disp, hwc2_layer_t layer) {
    pthread_mutex_lock(g_cache_lock);
    layer_cache_t* lc = get_layer_cache(disp, layer, false);
    if (lc) {
        for (int s = 0; s < MAX_LAYER_SLOTS; ++s) {
            if (lc->slots[s]) { free_native_handle(lc->slots[s]); lc->slots[s] = NULL; }
        }
        lc->in_use = false;
    }
    pthread_mutex_unlock(g_cache_lock);
}

static void destroy_disp_cache(hwc2_display_t disp) {
    pthread_mutex_lock(g_cache_lock);
    disp_cache_t* dc = get_disp_cache(disp, false);
    if (dc) {
        for (int s = 0; s < MAX_CT_SLOTS; ++s) {
            if (dc->ct_slots[s]) { free_native_handle(dc->ct_slots[s]); dc->ct_slots[s] = NULL; }
        }
        dc->in_use = false;
    }
    for (int i = 0; i < MAX_CACHED_LAYERS; ++i) {
        if (g_layer_caches[i].in_use && g_layer_caches[i].disp == disp) {
            for (int s = 0; s < MAX_LAYER_SLOTS; ++s) {
                if (g_layer_caches[i].slots[s]) { free_native_handle(g_layer_caches[i].slots[s]); g_layer_caches[i].slots[s] = NULL; }
            }
            g_layer_caches[i].in_use = false;
        }
    }
    pthread_mutex_unlock(g_cache_lock);
}

static void clear_all_caches(void) {
    pthread_mutex_lock(g_cache_lock);
    for (int i = 0; i < MAX_CACHED_DISPLAYS; ++i) {
        if (g_disp_caches[i].in_use) {
            for (int s = 0; s < MAX_CT_SLOTS; ++s) {
                if (g_disp_caches[i].ct_slots[s]) { free_native_handle(g_disp_caches[i].ct_slots[s]); g_disp_caches[i].ct_slots[s] = NULL; }
            }
            g_disp_caches[i].in_use = false;
        }
    }
    for (int i = 0; i < MAX_CACHED_LAYERS; ++i) {
        if (g_layer_caches[i].in_use) {
            for (int s = 0; s < MAX_LAYER_SLOTS; ++s) {
                if (g_layer_caches[i].slots[s]) { free_native_handle(g_layer_caches[i].slots[s]); g_layer_caches[i].slots[s] = NULL; }
            }
            g_layer_caches[i].in_use = false;
        }
    }
    pthread_mutex_unlock(g_cache_lock);
}

/* ---- AIDL Constants & Binder State ---- */
static const char* const kCompDesc   = "android.hardware.graphics.composer3.IComposer";
static const char* const kCompInst   = "android.hardware.graphics.composer3.IComposer/default";
static const char* const kClientDesc = "android.hardware.graphics.composer3.IComposerClient";
static const char* const kCbDesc     = "android.hardware.graphics.composer3.IComposerCallback";
/* V1 frozen hash from AOSP hardware/interfaces/graphics/composer/aidl/aidl_api/android.hardware.graphics.composer3/1/.hash */
static const char* const kCompHash   = "6e0e98f955d0bf3e7502a30fac0465e56cc98e75";

static AIBinder_Class* g_comp_cls   = NULL;
static AIBinder_Class* g_client_cls = NULL;
static AIBinder_Class* g_cb_cls     = NULL;

static uint64_t  g_cb_lock[8];
static AIBinder* g_sf_cb = NULL;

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
static binder_status_t write_hwc_status(AParcel* out, int32_t err) {
    return (err == 0) ? write_ok(out) : write_svc_err(out, err);
}

/* ---- Parcel Helpers ---- */
static void skip_nullable_parcelable(const AParcel* in) {
    int32_t pres = 0;
    if (AParcel_readInt32(in, &pres) != STATUS_OK || pres == 0) return;
    int32_t sp = AParcel_getDataPosition(in);
    int32_t sz = 0;
    if (AParcel_readInt32(in, &sz) == STATUS_OK && sz >= 4) {
        AParcel_setDataPosition(in, sp + sz);
    }
}

static void skip_parcelable_array(const AParcel* in) {
    int32_t cnt = -1;
    if (AParcel_readInt32(in, &cnt) != STATUS_OK || cnt <= 0) return;
    for (int32_t i = 0; i < cnt; ++i) {
        skip_nullable_parcelable(in);
    }
}

static void skip_float_array(const AParcel* in) {
    int32_t cnt = -1;
    if (AParcel_readInt32(in, &cnt) != STATUS_OK || cnt <= 0) return;
    for (int32_t i = 0; i < cnt; ++i) {
        float f = 0.0f;
        AParcel_readFloat(in, &f);
    }
}

static void skip_int32_array(const AParcel* in) {
    int32_t cnt = -1;
    if (AParcel_readInt32(in, &cnt) != STATUS_OK || cnt <= 0) return;
    for (int32_t i = 0; i < cnt; ++i) {
        int32_t v = 0;
        AParcel_readInt32(in, &v);
    }
}

static native_handle_t* read_native_handle_parcelable(const AParcel* in) {
    int32_t pres = 0;
    if (AParcel_readInt32(in, &pres) != STATUS_OK || pres == 0) return NULL;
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
        /* android.hardware.common.NativeHandle.fds is non-nullable ParcelFileDescriptor[] */
        if (AParcel_readParcelFileDescriptor(in, &fds[i]) != STATUS_OK) fds[i] = -1;
    }

    int32_t nints = 0;
    AParcel_readInt32(in, &nints);
    if (nints < 0 || nints > 256) {
        for (int i = 0; i < nfds; ++i) if (fds[i] >= 0) close(fds[i]);
        AParcel_setDataPosition(in, end_pos);
        return NULL;
    }

    native_handle_t* nh = NULL;
    if (nfds > 0 || nints > 0) {
        nh = (native_handle_t*)malloc(sizeof(native_handle_t) + (size_t)(nfds + nints) * sizeof(int));
        if (nh) {
            nh->version = (int)sizeof(native_handle_t);
            nh->numFds  = nfds;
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

static bool read_buffer_parcelable(const AParcel* in, int32_t* out_slot, native_handle_t** out_nh, int* out_fence) {
    *out_slot = -1;
    *out_nh = NULL;
    *out_fence = -1;
    int32_t pres = 0;
    if (AParcel_readInt32(in, &pres) != STATUS_OK || pres == 0) return false;
    int32_t sp = AParcel_getDataPosition(in);
    int32_t sz = 0;
    if (AParcel_readInt32(in, &sz) != STATUS_OK || sz < 4) return false;
    int32_t end_pos = sp + sz;

    if (AParcel_getDataPosition(in) - sp < sz) {
        AParcel_readInt32(in, out_slot);
    }
    if (AParcel_getDataPosition(in) - sp < sz) {
        *out_nh = read_native_handle_parcelable(in);
    }
    if (AParcel_getDataPosition(in) - sp < sz) {
        int32_t fpres = 0;
        if (AParcel_readInt32(in, &fpres) == STATUS_OK && fpres != 0) {
            int f = -1;
            if (AParcel_readParcelFileDescriptor(in, &f) == STATUS_OK) *out_fence = f;
        }
    }
    AParcel_setDataPosition(in, end_pos);
    return true;
}

/* ---- HWC2 -> IComposerCallback Trampolines ---- */
static void hwc_cb_hotplug(hwc2_callback_data_t data, hwc2_display_t disp, int32_t conn) {
    (void)data;
    if (conn != 1) {
        destroy_disp_cache(disp);
    }
    pthread_mutex_lock(g_cb_lock);
    AIBinder* cb = g_sf_cb;
    if (cb) AIBinder_incStrong(cb);
    pthread_mutex_unlock(g_cb_lock);
    if (!cb) return;

    AParcel* in = NULL; AParcel* out = NULL;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK && in) {
        AParcel_writeInt64(in, (int64_t)disp);
        AParcel_writeBool(in, conn == 1);
        /* AOSP IComposerCallback.aidl: onHotplug is synchronous (NOT oneway) so SurfaceFlinger::init()
         * is guaranteed to receive the initial primary display hotplug before registerCallback returns! */
        binder_status_t tr = AIBinder_transact(cb, FIRST_CALL_TRANSACTION + 0 /* 1: onHotplug */, &in, &out, 0);
        if (out) AParcel_delete(out);
        LOGI("onHotplug(disp=%llu, connected=%d) -> tr=%d", (unsigned long long)disp, conn == 1 ? 1 : 0, (int)tr);
    }
    AIBinder_decStrong(cb);
}

static void hwc_cb_refresh(hwc2_callback_data_t data, hwc2_display_t disp) {
    (void)data;
    pthread_mutex_lock(g_cb_lock);
    AIBinder* cb = g_sf_cb;
    if (cb) AIBinder_incStrong(cb);
    pthread_mutex_unlock(g_cb_lock);
    if (!cb) return;

    AParcel* in = NULL; AParcel* out = NULL;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK && in) {
        AParcel_writeInt64(in, (int64_t)disp);
        AIBinder_transact(cb, FIRST_CALL_TRANSACTION + 1 /* 2: onRefresh */, &in, &out, FLAG_ONEWAY);
        if (out) AParcel_delete(out);
    }
    AIBinder_decStrong(cb);
}

static void hwc_cb_vsync24(hwc2_callback_data_t data, hwc2_display_t disp, int64_t ts, uint32_t period) {
    (void)data;
    pthread_mutex_lock(g_cb_lock);
    AIBinder* cb = g_sf_cb;
    if (cb) AIBinder_incStrong(cb);
    pthread_mutex_unlock(g_cb_lock);
    if (!cb) return;

    AParcel* in = NULL; AParcel* out = NULL;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK && in) {
        AParcel_writeInt64(in, (int64_t)disp);
        AParcel_writeInt64(in, ts);
        AParcel_writeInt32(in, (int32_t)period);
        AIBinder_transact(cb, FIRST_CALL_TRANSACTION + 3 /* 4: onVsync */, &in, &out, FLAG_ONEWAY);
        if (out) AParcel_delete(out);
    }
    AIBinder_decStrong(cb);
}

/* ---- CommandResultPayload Builder for executeCommands ---- */
#define MAX_CMD_RESULTS 64
typedef struct {
    int32_t tag;
    int64_t display;
    int32_t int_val;        /* error code or PresentOrValidate result (0=VALIDATED, 1=PRESENTED) */
    int32_t cmd_idx;        /* for CommandError */
    int     fence_fd;       /* for PresentFence */
    int     n_changed;
    hwc2_layer_t ch_layers[128];
    int32_t      ch_types[128];
} cmd_result_t;

static void write_command_results(AParcel* out, const cmd_result_t* res, int nres) {
    AParcel_writeInt32(out, nres);
    for (int i = 0; i < nres; ++i) {
        const cmd_result_t* r = &res[i];
        AParcel_writeInt32(out, 1);      /* CommandResultPayload non-null */
        AParcel_writeInt32(out, r->tag); /* union tag */
        if (r->tag == 0 /* CommandError */) {
            AParcel_writeInt32(out, 1);
            int32_t sp = AParcel_getDataPosition(out);
            AParcel_writeInt32(out, 0);
            AParcel_writeInt32(out, r->cmd_idx);
            AParcel_writeInt32(out, r->int_val);
            int32_t ep = AParcel_getDataPosition(out);
            AParcel_setDataPosition(out, sp); AParcel_writeInt32(out, ep - sp); AParcel_setDataPosition(out, ep);
        } else if (r->tag == 1 /* ChangedCompositionTypes */) {
            AParcel_writeInt32(out, 1);
            int32_t sp = AParcel_getDataPosition(out);
            AParcel_writeInt32(out, 0);
            AParcel_writeInt64(out, r->display);
            AParcel_writeInt32(out, r->n_changed);
            for (int k = 0; k < r->n_changed; ++k) {
                AParcel_writeInt32(out, 1);
                int32_t lsp = AParcel_getDataPosition(out);
                AParcel_writeInt32(out, 0);
                AParcel_writeInt64(out, (int64_t)r->ch_layers[k]);
                AParcel_writeInt32(out, r->ch_types[k]);
                int32_t lep = AParcel_getDataPosition(out);
                AParcel_setDataPosition(out, lsp); AParcel_writeInt32(out, lep - lsp); AParcel_setDataPosition(out, lep);
            }
            int32_t ep = AParcel_getDataPosition(out);
            AParcel_setDataPosition(out, sp); AParcel_writeInt32(out, ep - sp); AParcel_setDataPosition(out, ep);
        } else if (r->tag == 3 /* PresentFence */) {
            AParcel_writeInt32(out, 1);
            int32_t sp = AParcel_getDataPosition(out);
            AParcel_writeInt32(out, 0);
            AParcel_writeInt64(out, r->display);
            if (r->fence_fd >= 0) {
                AParcel_writeInt32(out, 1);
                AParcel_writeParcelFileDescriptor(out, r->fence_fd);
            } else {
                AParcel_writeInt32(out, 0);
            }
            int32_t ep = AParcel_getDataPosition(out);
            AParcel_setDataPosition(out, sp); AParcel_writeInt32(out, ep - sp); AParcel_setDataPosition(out, ep);
        } else if (r->tag == 5 /* PresentOrValidate */) {
            AParcel_writeInt32(out, 1);
            int32_t sp = AParcel_getDataPosition(out);
            AParcel_writeInt32(out, 0);
            AParcel_writeInt64(out, r->display);
            AParcel_writeInt32(out, r->int_val);
            int32_t ep = AParcel_getDataPosition(out);
            AParcel_setDataPosition(out, sp); AParcel_writeInt32(out, ep - sp); AParcel_setDataPosition(out, ep);
        } else if (r->tag == 6 /* ClientTargetPropertyWithBrightness */) {
            AParcel_writeInt32(out, 1);
            int32_t sp = AParcel_getDataPosition(out);
            AParcel_writeInt32(out, 0);
            AParcel_writeInt64(out, r->display);
            /* ClientTargetProperty */
            AParcel_writeInt32(out, 1);
            int32_t psp = AParcel_getDataPosition(out);
            AParcel_writeInt32(out, 0);
            AParcel_writeInt32(out, 1); /* RGBA_8888 */
            AParcel_writeInt32(out, 0); /* Dataspace UNKNOWN */
            int32_t pep = AParcel_getDataPosition(out);
            AParcel_setDataPosition(out, psp); AParcel_writeInt32(out, pep - psp); AParcel_setDataPosition(out, pep);
            AParcel_writeFloat(out, 1.0f); /* brightness */
            AParcel_writeInt32(out, 0);    /* DimmingStage NONE */
            int32_t ep = AParcel_getDataPosition(out);
            AParcel_setDataPosition(out, sp); AParcel_writeInt32(out, ep - sp); AParcel_setDataPosition(out, ep);
        }
    }
}

/* ---- LayerCommand & DisplayCommand Execution ---- */
static void handle_layer_command(hwc2_display_t disp, const AParcel* in) {
    int32_t pres = 0;
    if (AParcel_readInt32(in, &pres) != STATUS_OK || pres == 0) return;
    int32_t sp = AParcel_getDataPosition(in);
    int32_t sz = 0;
    if (AParcel_readInt32(in, &sz) != STATUS_OK || sz < 4) return;
    int32_t end_pos = sp + sz;

    /* 1. int64 layer */
    int64_t layer_id = 0;
    if (AParcel_getDataPosition(in) < end_pos) AParcel_readInt64(in, &layer_id);
    hwc2_layer_t lid = (hwc2_layer_t)layer_id;

    /* 2. @nullable Point cursorPosition */
    if (AParcel_getDataPosition(in) < end_pos) skip_nullable_parcelable(in);

    /* 3. @nullable Buffer buffer */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t slot = -1;
        native_handle_t* nh = NULL;
        int fence = -1;
        if (read_buffer_parcelable(in, &slot, &nh, &fence)) {
            const native_handle_t* use_nh = NULL;
            if (slot >= 0 && slot < MAX_LAYER_SLOTS) {
                pthread_mutex_lock(g_cache_lock);
                layer_cache_t* lc = get_layer_cache(disp, lid, true);
                if (lc) {
                    if (nh) {
                        if (lc->slots[slot]) free_native_handle(lc->slots[slot]);
                        lc->slots[slot] = nh;
                        nh = NULL;
                    }
                    use_nh = lc->slots[slot];
                }
                pthread_mutex_unlock(g_cache_lock);
            }
            if (nh) free_native_handle(nh);
            if (p_set_layer_buffer) p_set_layer_buffer(g_hwc, disp, lid, use_nh, fence);
            else if (fence >= 0) close(fence);
        }
    }

    /* 4. @nullable Rect[] damage */
    if (AParcel_getDataPosition(in) < end_pos) skip_parcelable_array(in);

    /* 5. @nullable ParcelableBlendMode blendMode */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t p = 0;
        if (AParcel_readInt32(in, &p) == STATUS_OK && p != 0) {
            int32_t msp = AParcel_getDataPosition(in), msz = 0;
            AParcel_readInt32(in, &msz);
            int32_t bm = 0;
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readInt32(in, &bm);
            AParcel_setDataPosition(in, msp + msz);
            if (p_set_layer_blend) p_set_layer_blend(g_hwc, disp, lid, bm);
        }
    }

    /* 6. @nullable Color color (4 floats r,g,b,a in 0..1) */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t p = 0;
        if (AParcel_readInt32(in, &p) == STATUS_OK && p != 0) {
            int32_t msp = AParcel_getDataPosition(in), msz = 0;
            AParcel_readInt32(in, &msz);
            float r = 0, g = 0, b = 0, a = 1;
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readFloat(in, &r);
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readFloat(in, &g);
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readFloat(in, &b);
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readFloat(in, &a);
            AParcel_setDataPosition(in, msp + msz);
            hwc_color_t c = { (uint8_t)(r * 255.0f), (uint8_t)(g * 255.0f), (uint8_t)(b * 255.0f), (uint8_t)(a * 255.0f) };
            if (p_set_layer_color) p_set_layer_color(g_hwc, disp, lid, c);
        }
    }

    /* 7. @nullable ParcelableComposition composition */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t p = 0;
        if (AParcel_readInt32(in, &p) == STATUS_OK && p != 0) {
            int32_t msp = AParcel_getDataPosition(in), msz = 0;
            AParcel_readInt32(in, &msz);
            int32_t ct = 2;
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readInt32(in, &ct);
            AParcel_setDataPosition(in, msp + msz);
            if (p_set_layer_comp) p_set_layer_comp(g_hwc, disp, lid, ct);
        }
    }

    /* 8. @nullable ParcelableDataspace dataspace */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t p = 0;
        if (AParcel_readInt32(in, &p) == STATUS_OK && p != 0) {
            int32_t msp = AParcel_getDataPosition(in), msz = 0;
            AParcel_readInt32(in, &msz);
            int32_t ds = 0;
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readInt32(in, &ds);
            AParcel_setDataPosition(in, msp + msz);
            if (p_set_layer_ds) p_set_layer_ds(g_hwc, disp, lid, ds);
        }
    }

    /* 9. @nullable Rect displayFrame */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t p = 0;
        if (AParcel_readInt32(in, &p) == STATUS_OK && p != 0) {
            int32_t msp = AParcel_getDataPosition(in), msz = 0;
            AParcel_readInt32(in, &msz);
            hwc_rect_t df = { 0, 0, 0, 0 };
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readInt32(in, &df.left);
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readInt32(in, &df.top);
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readInt32(in, &df.right);
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readInt32(in, &df.bottom);
            AParcel_setDataPosition(in, msp + msz);
            if (p_set_layer_df) p_set_layer_df(g_hwc, disp, lid, df);
        }
    }

    /* 10. @nullable PlaneAlpha planeAlpha */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t p = 0;
        if (AParcel_readInt32(in, &p) == STATUS_OK && p != 0) {
            int32_t msp = AParcel_getDataPosition(in), msz = 0;
            AParcel_readInt32(in, &msz);
            float alpha = 1.0f;
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readFloat(in, &alpha);
            AParcel_setDataPosition(in, msp + msz);
            if (p_set_layer_alpha) p_set_layer_alpha(g_hwc, disp, lid, alpha);
        }
    }

    /* 11. @nullable NativeHandle sidebandStream */
    if (AParcel_getDataPosition(in) < end_pos) {
        native_handle_t* sb = read_native_handle_parcelable(in);
        if (sb) free_native_handle(sb);
    }

    /* 12. @nullable FRect sourceCrop */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t p = 0;
        if (AParcel_readInt32(in, &p) == STATUS_OK && p != 0) {
            int32_t msp = AParcel_getDataPosition(in), msz = 0;
            AParcel_readInt32(in, &msz);
            hwc_frect_t sc = { 0, 0, 0, 0 };
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readFloat(in, &sc.left);
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readFloat(in, &sc.top);
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readFloat(in, &sc.right);
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readFloat(in, &sc.bottom);
            AParcel_setDataPosition(in, msp + msz);
            if (p_set_layer_crop) p_set_layer_crop(g_hwc, disp, lid, sc);
        }
    }

    /* 13. @nullable ParcelableTransform transform */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t p = 0;
        if (AParcel_readInt32(in, &p) == STATUS_OK && p != 0) {
            int32_t msp = AParcel_getDataPosition(in), msz = 0;
            AParcel_readInt32(in, &msz);
            int32_t xf = 0;
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readInt32(in, &xf);
            AParcel_setDataPosition(in, msp + msz);
            if (p_set_layer_xform) p_set_layer_xform(g_hwc, disp, lid, xf);
        }
    }

    /* 14. @nullable Rect[] visibleRegion */
    if (AParcel_getDataPosition(in) < end_pos) skip_parcelable_array(in);

    /* 15. @nullable ZOrder z */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t p = 0;
        if (AParcel_readInt32(in, &p) == STATUS_OK && p != 0) {
            int32_t msp = AParcel_getDataPosition(in), msz = 0;
            AParcel_readInt32(in, &msz);
            int32_t z = 0;
            if (AParcel_getDataPosition(in) - msp < msz) AParcel_readInt32(in, &z);
            AParcel_setDataPosition(in, msp + msz);
            if (p_set_layer_z) p_set_layer_z(g_hwc, disp, lid, (uint32_t)z);
        }
    }

    /* 16..20 skip colorTransform, brightness, perFrameMetadata, perFrameMetadataBlob, blockingRegion */
    if (AParcel_getDataPosition(in) < end_pos) skip_float_array(in);
    if (AParcel_getDataPosition(in) < end_pos) skip_nullable_parcelable(in);
    if (AParcel_getDataPosition(in) < end_pos) skip_parcelable_array(in);
    if (AParcel_getDataPosition(in) < end_pos) skip_parcelable_array(in);
    if (AParcel_getDataPosition(in) < end_pos) skip_parcelable_array(in);

    /* 21. int32[] bufferSlotsToClear */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t cnt = -1;
        if (AParcel_readInt32(in, &cnt) == STATUS_OK && cnt > 0) {
            pthread_mutex_lock(g_cache_lock);
            layer_cache_t* lc = get_layer_cache(disp, lid, false);
            for (int32_t k = 0; k < cnt; ++k) {
                int32_t sl = -1;
                AParcel_readInt32(in, &sl);
                if (lc && sl >= 0 && sl < MAX_LAYER_SLOTS && lc->slots[sl]) {
                    free_native_handle(lc->slots[sl]);
                    lc->slots[sl] = NULL;
                }
            }
            pthread_mutex_unlock(g_cache_lock);
        }
    }

    AParcel_setDataPosition(in, end_pos);
}

static void handle_display_command(const AParcel* in, int32_t cmd_idx, cmd_result_t* res, int* nres) {
    int32_t pres = 0;
    if (AParcel_readInt32(in, &pres) != STATUS_OK || pres == 0) return;
    int32_t sp = AParcel_getDataPosition(in);
    int32_t sz = 0;
    if (AParcel_readInt32(in, &sz) != STATUS_OK || sz < 4) return;
    int32_t end_pos = sp + sz;

    /* 1. int64 display */
    int64_t disp_i64 = 0;
    if (AParcel_getDataPosition(in) < end_pos) AParcel_readInt64(in, &disp_i64);
    hwc2_display_t disp = (hwc2_display_t)disp_i64;

    /* 2. LayerCommand[] layers */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t lcnt = -1;
        if (AParcel_readInt32(in, &lcnt) == STATUS_OK && lcnt > 0) {
            for (int32_t i = 0; i < lcnt; ++i) handle_layer_command(disp, in);
        }
    }

    /* 3. @nullable float[] colorTransformMatrix */
    if (AParcel_getDataPosition(in) < end_pos) skip_float_array(in);

    /* 4. @nullable DisplayBrightness brightness */
    if (AParcel_getDataPosition(in) < end_pos) skip_nullable_parcelable(in);

    /* 5. @nullable ClientTarget clientTarget */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t ct_pres = 0;
        if (AParcel_readInt32(in, &ct_pres) == STATUS_OK && ct_pres != 0) {
            int32_t csp = AParcel_getDataPosition(in), csz = 0;
            AParcel_readInt32(in, &csz);
            int32_t cend = csp + csz;
            int32_t slot = -1;
            native_handle_t* nh = NULL;
            int fence = -1;
            int32_t ds = 0;
            if (AParcel_getDataPosition(in) < cend) read_buffer_parcelable(in, &slot, &nh, &fence);
            if (AParcel_getDataPosition(in) < cend) AParcel_readInt32(in, &ds);
            AParcel_setDataPosition(in, cend);

            const native_handle_t* use_ct = NULL;
            if (slot >= 0 && slot < MAX_CT_SLOTS) {
                pthread_mutex_lock(g_cache_lock);
                disp_cache_t* dc = get_disp_cache(disp, true);
                if (dc) {
                    if (nh) {
                        if (dc->ct_slots[slot]) free_native_handle(dc->ct_slots[slot]);
                        dc->ct_slots[slot] = nh;
                        nh = NULL;
                    }
                    use_ct = dc->ct_slots[slot];
                }
                pthread_mutex_unlock(g_cache_lock);
            }
            if (nh) free_native_handle(nh);
            hwc_region_t empty_reg = { 0, NULL };
            if (p_set_client_target) p_set_client_target(g_hwc, disp, use_ct, fence, ds, empty_reg);
            else if (fence >= 0) close(fence);
        }
    }

    /* 6. @nullable Buffer virtualDisplayOutputBuffer */
    if (AParcel_getDataPosition(in) < end_pos) {
        int32_t sl = -1; native_handle_t* vnh = NULL; int vf = -1;
        read_buffer_parcelable(in, &sl, &vnh, &vf);
        if (vnh) free_native_handle(vnh);
        if (vf >= 0) close(vf);
    }

    /* 7. @nullable ClockMonotonicTimestamp expectedPresentTime */
    if (AParcel_getDataPosition(in) < end_pos) skip_nullable_parcelable(in);

    /* 8..11: validateDisplay, acceptDisplayChanges, presentDisplay, presentOrValidateDisplay */
    bool do_validate = false, do_accept = false, do_present = false, do_pov = false;
    if (AParcel_getDataPosition(in) < end_pos) AParcel_readBool(in, &do_validate);
    if (AParcel_getDataPosition(in) < end_pos) AParcel_readBool(in, &do_accept);
    if (AParcel_getDataPosition(in) < end_pos) AParcel_readBool(in, &do_present);
    if (AParcel_getDataPosition(in) < end_pos) AParcel_readBool(in, &do_pov);

    AParcel_setDataPosition(in, end_pos);

    if (do_validate || do_pov) {
        uint32_t ntypes = 0, nreqs = 0;
        int32_t err = p_validate_display ? p_validate_display(g_hwc, disp, &ntypes, &nreqs) : 0;
        if (err != 0 && err != 5 /* HAS_CHANGES */) {
            if (*nres < MAX_CMD_RESULTS) {
                cmd_result_t* r = &res[(*nres)++];
                memset(r, 0, sizeof(*r));
                r->tag = 0; r->cmd_idx = cmd_idx; r->int_val = err; r->fence_fd = -1;
            }
            return;
        }
        if (ntypes > 0 && p_get_changed_types && *nres < MAX_CMD_RESULTS) {
            cmd_result_t* r = &res[(*nres)++];
            memset(r, 0, sizeof(*r));
            r->tag = 1; r->display = disp_i64; r->fence_fd = -1;
            uint32_t cap = ntypes > 128 ? 128 : ntypes;
            p_get_changed_types(g_hwc, disp, &cap, r->ch_layers, r->ch_types);
            r->n_changed = (int)cap;
        }
        if (*nres < MAX_CMD_RESULTS) {
            cmd_result_t* r = &res[(*nres)++];
            memset(r, 0, sizeof(*r));
            r->tag = 6; r->display = disp_i64; r->fence_fd = -1;
        }
        if (do_pov) {
            if (ntypes == 0) {
                int32_t pf = -1;
                if (p_present_display) p_present_display(g_hwc, disp, &pf);
                if (*nres < MAX_CMD_RESULTS) {
                    cmd_result_t* r = &res[(*nres)++];
                    memset(r, 0, sizeof(*r));
                    r->tag = 5; r->display = disp_i64; r->int_val = 1 /* PRESENTED */; r->fence_fd = -1;
                }
                if (pf >= 0) close(pf);
            } else {
                if (*nres < MAX_CMD_RESULTS) {
                    cmd_result_t* r = &res[(*nres)++];
                    memset(r, 0, sizeof(*r));
                    r->tag = 5; r->display = disp_i64; r->int_val = 0 /* VALIDATED */; r->fence_fd = -1;
                }
            }
        }
    }

    if (do_accept && p_accept_changes) {
        p_accept_changes(g_hwc, disp);
    }

    if (do_present) {
        int32_t pf = -1;
        int32_t err = p_present_display ? p_present_display(g_hwc, disp, &pf) : 0;
        if (err != 0) {
            if (*nres < MAX_CMD_RESULTS) {
                cmd_result_t* r = &res[(*nres)++];
                memset(r, 0, sizeof(*r));
                r->tag = 0; r->cmd_idx = cmd_idx; r->int_val = err; r->fence_fd = -1;
            }
        } else if (pf >= 0 && *nres < MAX_CMD_RESULTS) {
            cmd_result_t* r = &res[(*nres)++];
            memset(r, 0, sizeof(*r));
            r->tag = 3; r->display = disp_i64; r->fence_fd = pf;
        }
    }
}

/* ---- IComposerClient Transaction Dispatcher ---- */
static void* client_on_create(void* args) { return args; }
static void  client_on_destroy(void* ud) {
    (void)ud;
    pthread_mutex_lock(g_cb_lock);
    if (g_sf_cb) { AIBinder_decStrong(g_sf_cb); g_sf_cb = NULL; }
    pthread_mutex_unlock(g_cb_lock);
    clear_all_caches();
}

static binder_status_t client_on_transact(
    AIBinder* binder, transaction_code_t code, const AParcel* in, AParcel* out) {
    (void)binder;
    switch (code) {
    case FIRST_CALL_TRANSACTION + 0: { /* 1: createLayer(disp, bufferSlotCount) -> layer */
        int64_t disp = 0; int32_t slots = 0;
        AParcel_readInt64(in, &disp);
        AParcel_readInt32(in, &slots);
        (void)slots;
        hwc2_layer_t lid = 0;
        int32_t err = p_create_layer ? p_create_layer(g_hwc, (hwc2_display_t)disp, &lid) : 8;
        write_hwc_status(out, err);
        if (err == 0) AParcel_writeInt64(out, (int64_t)lid);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 1: /* 2: createVirtualDisplay */
        return write_svc_err(out, 6 /* NO_RESOURCES */);
    case FIRST_CALL_TRANSACTION + 2: { /* 3: destroyLayer(disp, layer) */
        int64_t disp = 0, lid = 0;
        AParcel_readInt64(in, &disp);
        AParcel_readInt64(in, &lid);
        destroy_layer_cache((hwc2_display_t)disp, (hwc2_layer_t)lid);
        int32_t err = p_destroy_layer ? p_destroy_layer(g_hwc, (hwc2_display_t)disp, (hwc2_layer_t)lid) : 0;
        return write_hwc_status(out, err);
    }
    case FIRST_CALL_TRANSACTION + 3: /* 4: destroyVirtualDisplay */
        return write_svc_err(out, 2 /* BAD_DISPLAY */);
    case FIRST_CALL_TRANSACTION + 4: { /* 5: executeCommands(DisplayCommand[]) -> CommandResultPayload[] */
        int32_t ncmds = -1;
        AParcel_readInt32(in, &ncmds);
        cmd_result_t results[MAX_CMD_RESULTS];
        int nres = 0;
        for (int32_t i = 0; i < ncmds; ++i) {
            handle_display_command(in, i, results, &nres);
        }
        write_ok(out);
        write_command_results(out, results, nres);
        for (int i = 0; i < nres; ++i) {
            if (results[i].tag == 3 && results[i].fence_fd >= 0) close(results[i].fence_fd);
        }
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 5: { /* 6: getActiveConfig(disp) -> int32 */
        int64_t disp = 0; AParcel_readInt64(in, &disp);
        hwc2_config_t cfg = 0;
        int32_t err = p_get_active_config ? p_get_active_config(g_hwc, (hwc2_display_t)disp, &cfg) : 2;
        write_hwc_status(out, err);
        if (err == 0) AParcel_writeInt32(out, (int32_t)cfg);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 6: { /* 7: getColorModes(disp) -> int32[] */
        write_ok(out);
        AParcel_writeInt32(out, 1);
        AParcel_writeInt32(out, 0 /* NATIVE */);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 7: { /* 8: getDataspaceSaturationMatrix(ds) -> float[16] */
        static const float kId[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
        write_ok(out);
        AParcel_writeInt32(out, 16);
        for (int i = 0; i < 16; ++i) AParcel_writeFloat(out, kId[i]);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 8: { /* 9: getDisplayAttribute(disp, cfg, attr) -> int32 */
        int64_t disp = 0; int32_t cfg = 0, attr = 0;
        AParcel_readInt64(in, &disp);
        AParcel_readInt32(in, &cfg);
        AParcel_readInt32(in, &attr);
        int32_t val = -1;
        int32_t err = p_get_disp_attr ? p_get_disp_attr(g_hwc, (hwc2_display_t)disp, (hwc2_config_t)cfg, attr, &val) : 2;
        write_hwc_status(out, err);
        if (err == 0) AParcel_writeInt32(out, val);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 9: { /* 10: getDisplayCapabilities(disp) -> int32[] */
        write_ok(out);
        AParcel_writeInt32(out, 1);
        AParcel_writeInt32(out, 1 /* SKIP_CLIENT_COLOR_TRANSFORM */);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 10: { /* 11: getDisplayConfigs(disp) -> int32[] */
        int64_t disp = 0; AParcel_readInt64(in, &disp);
        uint32_t cnt = 8; hwc2_config_t cfgs[8];
        int32_t err = p_get_disp_configs ? p_get_disp_configs(g_hwc, (hwc2_display_t)disp, &cnt, cfgs) : 2;
        write_hwc_status(out, err);
        if (err == 0) {
            AParcel_writeInt32(out, (int32_t)cnt);
            for (uint32_t i = 0; i < cnt; ++i) AParcel_writeInt32(out, (int32_t)cfgs[i]);
        }
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 11: { /* 12: getDisplayConnectionType(disp) -> int32 */
        write_ok(out);
        AParcel_writeInt32(out, 0 /* INTERNAL */);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 12: { /* 13: getDisplayIdentificationData(disp) -> DisplayIdentification */
        int64_t disp = 0; AParcel_readInt64(in, &disp);
        uint8_t port = 0, edid[256]; uint32_t sz = sizeof(edid);
        int32_t err = p_get_disp_id ? p_get_disp_id(g_hwc, (hwc2_display_t)disp, &port, &sz, edid) : 8;
        write_hwc_status(out, err);
        if (err == 0) {
            AParcel_writeInt32(out, 1);
            int32_t sp = AParcel_getDataPosition(out);
            AParcel_writeInt32(out, 0);
            AParcel_writeByte(out, (int8_t)port);
            AParcel_writeByteArray(out, (const int8_t*)edid, (int32_t)sz);
            int32_t ep = AParcel_getDataPosition(out);
            AParcel_setDataPosition(out, sp); AParcel_writeInt32(out, ep - sp); AParcel_setDataPosition(out, ep);
        }
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 13: { /* 14: getDisplayName(disp) -> String */
        int64_t disp = 0; AParcel_readInt64(in, &disp);
        char name[64]; uint32_t sz = sizeof(name) - 1;
        memset(name, 0, sizeof(name));
        int32_t err = p_get_disp_name ? p_get_disp_name(g_hwc, (hwc2_display_t)disp, &sz, name) : 0;
        write_hwc_status(out, err);
        if (err == 0) AParcel_writeString(out, name, (int32_t)sz);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 14: { /* 15: getDisplayVsyncPeriod(disp) -> int32 */
        int64_t disp = 0; AParcel_readInt64(in, &disp);
        uint32_t period = 16666666u;
        int32_t err = p_get_disp_vsync ? p_get_disp_vsync(g_hwc, (hwc2_display_t)disp, &period) : 2;
        write_hwc_status(out, err);
        if (err == 0) AParcel_writeInt32(out, (int32_t)period);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 17: { /* 18: getDisplayPhysicalOrientation(disp) -> Transform::NONE(0) */
        write_ok(out);
        AParcel_writeInt32(out, 0);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 18: { /* 19: getHdrCapabilities(disp) -> HdrCapabilities */
        write_ok(out);
        AParcel_writeInt32(out, 1);
        int32_t sp = AParcel_getDataPosition(out);
        AParcel_writeInt32(out, 0);
        AParcel_writeInt32(out, 0); /* types[] empty */
        AParcel_writeFloat(out, 0.0f);
        AParcel_writeFloat(out, 0.0f);
        AParcel_writeFloat(out, 0.0f);
        int32_t ep = AParcel_getDataPosition(out);
        AParcel_setDataPosition(out, sp); AParcel_writeInt32(out, ep - sp); AParcel_setDataPosition(out, ep);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 19: { /* 20: getMaxVirtualDisplayCount() -> 0 */
        write_ok(out);
        AParcel_writeInt32(out, 0);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 20: { /* 21: getPerFrameMetadataKeys(disp) -> [] */
        write_ok(out);
        AParcel_writeInt32(out, 0);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 23: { /* 24: getRenderIntents(disp, mode) -> [0] */
        write_ok(out);
        AParcel_writeInt32(out, 1);
        AParcel_writeInt32(out, 0 /* COLORIMETRIC */);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 24: { /* 25: getSupportedContentTypes(disp) -> [] */
        write_ok(out);
        AParcel_writeInt32(out, 0);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 25: { /* 26: getDisplayDecorationSupport(disp) -> null */
        write_ok(out);
        AParcel_writeInt32(out, 0);
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 26: { /* 27: registerCallback(IComposerCallback) */
        AIBinder* cb = NULL;
        AParcel_readStrongBinder(in, &cb);
        if (cb && g_cb_cls) AIBinder_associateClass(cb, g_cb_cls);
        pthread_mutex_lock(g_cb_lock);
        if (g_sf_cb) AIBinder_decStrong(g_sf_cb);
        g_sf_cb = cb;
        pthread_mutex_unlock(g_cb_lock);
        write_ok(out);
        /* Register HWC2 callbacks AFTER write_ok? Wait: HWC2 delivers initial hotplug immediately,
         * and onHotplug is oneway so SurfaceFlinger handles it cleanly on its binder pool! */
        if (p_register_cb && cb) {
            p_register_cb(g_hwc, 2 /* REFRESH */, NULL, (hwc2_function_pointer_t)hwc_cb_refresh);
            p_register_cb(g_hwc, 4 /* VSYNC_2_4 */, NULL, (hwc2_function_pointer_t)hwc_cb_vsync24);
            p_register_cb(g_hwc, 1 /* HOTPLUG */, NULL, (hwc2_function_pointer_t)hwc_cb_hotplug);
        }
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 27: { /* 28: setActiveConfig(disp, cfg) */
        int64_t disp = 0; int32_t cfg = 0;
        AParcel_readInt64(in, &disp); AParcel_readInt32(in, &cfg);
        int32_t err = p_set_active_config ? p_set_active_config(g_hwc, (hwc2_display_t)disp, (hwc2_config_t)cfg) : 0;
        return write_hwc_status(out, err);
    }
    case FIRST_CALL_TRANSACTION + 28: { /* 29: setActiveConfigWithConstraints */
        int64_t disp = 0; int32_t cfg = 0;
        AParcel_readInt64(in, &disp); AParcel_readInt32(in, &cfg);
        hwc_vsync_constraints_t c = { 0, 0 };
        hwc_vsync_timeline_t tl = { 0, 0, 0 };
        int32_t err = p_set_active_cfg_c ? p_set_active_cfg_c(g_hwc, (hwc2_display_t)disp, (hwc2_config_t)cfg, &c, &tl) : 0;
        write_hwc_status(out, err);
        if (err == 0) {
            AParcel_writeInt32(out, 1);
            int32_t sp = AParcel_getDataPosition(out);
            AParcel_writeInt32(out, 0);
            AParcel_writeInt64(out, tl.newVsyncAppliedTimeNanos);
            AParcel_writeBool(out, tl.refreshRequired != 0);
            AParcel_writeInt64(out, tl.refreshTimeNanos);
            int32_t ep = AParcel_getDataPosition(out);
            AParcel_setDataPosition(out, sp); AParcel_writeInt32(out, ep - sp); AParcel_setDataPosition(out, ep);
        }
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 33: /* 34: setClientTargetSlotCount */
    case FIRST_CALL_TRANSACTION + 34: /* 35: setColorMode */
        return write_ok(out);
    case FIRST_CALL_TRANSACTION + 37: { /* 38: setPowerMode(disp, mode) */
        int64_t disp = 0; int32_t mode = 2;
        AParcel_readInt64(in, &disp); AParcel_readInt32(in, &mode);
        int32_t err = p_set_power ? p_set_power(g_hwc, (hwc2_display_t)disp, mode) : 0;
        return write_hwc_status(out, err);
    }
    case FIRST_CALL_TRANSACTION + 39: { /* 40: setVsyncEnabled(disp, enabled) */
        int64_t disp = 0; bool en = false;
        AParcel_readInt64(in, &disp); AParcel_readBool(in, &en);
        int32_t err = p_set_vsync ? p_set_vsync(g_hwc, (hwc2_display_t)disp, en ? 1 : 2) : 0;
        return write_hwc_status(out, err);
    }
    case FIRST_CALL_TRANSACTION + 15: /* 16: getDisplayedContentSample */
    case FIRST_CALL_TRANSACTION + 16: /* 17: getDisplayedContentSamplingAttributes */
    case FIRST_CALL_TRANSACTION + 21: /* 22: getReadbackBufferAttributes */
    case FIRST_CALL_TRANSACTION + 22: /* 23: getReadbackBufferFence */
    case FIRST_CALL_TRANSACTION + 29: /* 30: setBootDisplayConfig */
    case FIRST_CALL_TRANSACTION + 30: /* 31: clearBootDisplayConfig */
    case FIRST_CALL_TRANSACTION + 31: /* 32: getPreferredBootDisplayConfig */
    case FIRST_CALL_TRANSACTION + 32: /* 33: setAutoLowLatencyMode */
    case FIRST_CALL_TRANSACTION + 35: /* 36: setContentType */
    case FIRST_CALL_TRANSACTION + 36: /* 37: setDisplayedContentSamplingEnabled */
    case FIRST_CALL_TRANSACTION + 38: /* 39: setReadbackBuffer */
    case FIRST_CALL_TRANSACTION + 40: /* 41: setIdleTimerEnabled */
        return write_svc_err(out, 8 /* UNSUPPORTED */);

    case AIDL_TRANSACTION_GET_INTERFACE_VERSION:
        write_ok(out);
        return AParcel_writeInt32(out, 1);
    case AIDL_TRANSACTION_GET_INTERFACE_HASH:
        write_ok(out);
        return AParcel_writeString(out, kCompHash, (int32_t)strlen(kCompHash));
    default:
        return STATUS_UNKNOWN_TRANSACTION;
    }
}

/* ---- IComposer Transaction Dispatcher ---- */
static void* noop_create(void* a) { return a; }
static void  noop_destroy(void* u) { (void)u; }
static binder_status_t noop_transact(AIBinder* b, transaction_code_t c, const AParcel* i, AParcel* o) {
    (void)b; (void)c; (void)i; (void)o; return STATUS_UNKNOWN_TRANSACTION;
}

static binder_status_t composer_on_transact(
    AIBinder* binder, transaction_code_t code, const AParcel* in, AParcel* out) {
    (void)binder; (void)in;
    switch (code) {
    case FIRST_CALL_TRANSACTION + 0: { /* 1: createClient() -> IComposerClient */
        AIBinder* cli = AIBinder_new(g_client_cls, (void*)1);
        if (!cli) return write_svc_err(out, 6);
        AIBinder_markVintfStability(cli);
        write_ok(out);
        AParcel_writeStrongBinder(out, cli);
        AIBinder_decStrong(cli);
        LOGI("Created IComposerClient AIDL V1 session");
        return STATUS_OK;
    }
    case FIRST_CALL_TRANSACTION + 1: { /* 2: getCapabilities() -> int32[] */
        write_ok(out);
        AParcel_writeInt32(out, 0);
        return STATUS_OK;
    }
    case AIDL_TRANSACTION_GET_INTERFACE_VERSION:
        write_ok(out);
        return AParcel_writeInt32(out, 1);
    case AIDL_TRANSACTION_GET_INTERFACE_HASH:
        write_ok(out);
        return AParcel_writeString(out, kCompHash, (int32_t)strlen(kCompHash));
    default:
        return STATUS_UNKNOWN_TRANSACTION;
    }
}

static bool load_openwsa_hwc2(void) {
    void* so = dlopen("/vendor/lib64/hw/hwcomposer.openwsa.so", RTLD_NOW);
    if (!so) {
        LOGE("dlopen(hwcomposer.openwsa.so) failed: %s", dlerror() ? dlerror() : "?");
        return false;
    }
    hw_module_t* hmi = (hw_module_t*)dlsym(so, "HMI");
    if (!hmi || !hmi->methods || !hmi->methods->open) {
        LOGE("dlsym(HMI) failed");
        return false;
    }
    hw_device_t* dev = NULL;
    int rc = hmi->methods->open(hmi, "composer", &dev);
    if (rc != 0 || !dev) {
        LOGE("HMI->methods->open(composer) failed rc=%d", rc);
        return false;
    }
    g_hwc = (hwc2_device_t*)dev;
    p_accept_changes    = (fn_accept_changes_t)   g_hwc->getFunction(g_hwc, 1);
    p_create_layer      = (fn_create_layer_t)     g_hwc->getFunction(g_hwc, 2);
    p_destroy_layer     = (fn_destroy_layer_t)    g_hwc->getFunction(g_hwc, 4);
    p_get_active_config = (fn_get_active_config_t)g_hwc->getFunction(g_hwc, 7);
    p_get_changed_types = (fn_get_changed_types_t)g_hwc->getFunction(g_hwc, 8);
    p_get_disp_attr     = (fn_get_disp_attr_t)    g_hwc->getFunction(g_hwc, 11);
    p_get_disp_configs  = (fn_get_disp_configs_t) g_hwc->getFunction(g_hwc, 12);
    p_get_disp_name     = (fn_get_disp_name_t)    g_hwc->getFunction(g_hwc, 13);
    p_present_display   = (fn_present_display_t)  g_hwc->getFunction(g_hwc, 20);
    p_register_cb       = (fn_register_cb_t)      g_hwc->getFunction(g_hwc, 21);
    p_set_active_config = (fn_set_active_config_t)g_hwc->getFunction(g_hwc, 22);
    p_set_client_target = (fn_set_client_target_t)g_hwc->getFunction(g_hwc, 23);
    p_set_layer_blend   = (fn_set_layer_blend_t)  g_hwc->getFunction(g_hwc, 27);
    p_set_layer_buffer  = (fn_set_layer_buffer_t) g_hwc->getFunction(g_hwc, 28);
    p_set_layer_color   = (fn_set_layer_color_t)  g_hwc->getFunction(g_hwc, 29);
    p_set_layer_comp    = (fn_set_layer_comp_t)   g_hwc->getFunction(g_hwc, 30);
    p_set_layer_ds      = (fn_set_layer_ds_t)     g_hwc->getFunction(g_hwc, 31);
    p_set_layer_df      = (fn_set_layer_df_t)     g_hwc->getFunction(g_hwc, 32);
    p_set_layer_alpha   = (fn_set_layer_alpha_t)  g_hwc->getFunction(g_hwc, 33);
    p_set_layer_crop    = (fn_set_layer_crop_t)   g_hwc->getFunction(g_hwc, 35);
    p_set_layer_xform   = (fn_set_layer_xform_t)  g_hwc->getFunction(g_hwc, 37);
    p_set_layer_z       = (fn_set_layer_z_t)      g_hwc->getFunction(g_hwc, 39);
    p_set_power         = (fn_set_power_t)        g_hwc->getFunction(g_hwc, 41);
    p_set_vsync         = (fn_set_vsync_t)        g_hwc->getFunction(g_hwc, 42);
    p_validate_display  = (fn_validate_display_t) g_hwc->getFunction(g_hwc, 43);
    p_get_disp_id       = (fn_get_disp_id_t)      g_hwc->getFunction(g_hwc, 53);
    p_get_disp_vsync    = (fn_get_disp_vsync_t)   g_hwc->getFunction(g_hwc, 63);
    p_set_active_cfg_c  = (fn_set_active_cfg_c_t) g_hwc->getFunction(g_hwc, 64);
    LOGI("Loaded open-source hwcomposer.openwsa.so cleanly (g_hwc=%p)", (void*)g_hwc);
    return true;
}

int openwsa_main(int argc, char** argv) {
    (void)argc; (void)argv;
    LOGI("Starting OpenWSA Native Android 15 AIDL IComposer3 HAL (zero HIDL / zero MS)");

    if (!load_openwsa_hwc2()) return 1;

    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();

    g_cb_cls     = AIBinder_Class_define(kCbDesc,     noop_create, noop_destroy, noop_transact);
    g_client_cls = AIBinder_Class_define(kClientDesc, client_on_create, client_on_destroy, client_on_transact);
    g_comp_cls   = AIBinder_Class_define(kCompDesc,   noop_create, noop_destroy, composer_on_transact);
    if (!g_comp_cls || !g_client_cls || !g_cb_cls) return 1;

    AIBinder* svc = AIBinder_new(g_comp_cls, (void*)1);
    if (!svc) return 1;
    AIBinder_markVintfStability(svc);

    binder_status_t rc = AServiceManager_addService(svc, kCompInst);
    AIBinder_decStrong(svc);
    if (rc != STATUS_OK) {
        LOGE("AServiceManager_addService(%s) failed rc=%d", kCompInst, (int)rc);
        return 1;
    }
    LOGI("Registered %s (Android 15 AIDL V1, zero MS hwcomposer-service.windows)", kCompInst);
    ABinderProcess_joinThreadPool();
    return 0;
}
