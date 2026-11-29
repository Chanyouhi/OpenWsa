/*
 * OpenWSA Clean-Room NDK AIDL Client Stub for IGSKServerConnection
 * Replaces Microsoft vendor/lib{,64}/windows.services.graphics-V1-ndk.so (both 32-bit and 64-bit).
 *
 * Links ONLY libbinder_ndk.so, liblog.so, libc.so (ZERO libc++, ZERO librcm).
 * Implements the exact Itanium C++ ABI symbols imported by open-source AOSP gfxstream
 * (libOpenglSystemCommon.so, libvulkan_enc.so, libstagefrighthw.so):
 *   - aidl::windows::services::graphics::IGSKServerConnection::descriptor
 *   - aidl::windows::services::graphics::IGSKServerConnection::fromBinder(ndk::SpAIBinder const&)
 *   - BpGSKServerConnection::getGLRenderChannel(ndk::ScopedFileDescriptor*) [vtable slot 6]
 */
#include <stdint.h>
#include <stddef.h>

extern "C" {
struct AIBinder;
struct AIBinder_Class;
struct AParcel;
struct AStatus;

extern void* malloc(size_t n);
extern void  free(void* p);
extern int   close(int fd);
extern int   __android_log_print(int prio, const char* tag, const char* fmt, ...);

extern AIBinder_Class* AIBinder_Class_define(
    const char* interfaceDescriptor,
    void* (*onCreate)(void* args),
    void (*onDestroy)(void* userData),
    int32_t (*onTransact)(AIBinder* binder, uint32_t code, const AParcel* in, AParcel* out));
extern bool    AIBinder_associateClass(AIBinder* binder, const AIBinder_Class* clazz);
extern void    AIBinder_incStrong(AIBinder* binder);
extern void    AIBinder_decStrong(AIBinder* binder);
extern int32_t AIBinder_prepareTransaction(AIBinder* binder, AParcel** in);
extern int32_t AIBinder_transact(AIBinder* binder, uint32_t code, AParcel** in, AParcel** out, uint32_t flags);
extern void    AParcel_delete(AParcel* parcel);
extern int32_t AParcel_readStatusHeader(const AParcel* parcel, AStatus** status);
extern int32_t AParcel_readParcelFileDescriptor(const AParcel* parcel, int* fd);
extern AStatus* AStatus_fromStatus(int32_t status);
extern bool    AStatus_isOk(const AStatus* status);
extern void    AStatus_delete(AStatus* status);
}

#define LOG_TAG "OpenWsaGskNdk"
#define LOGE(...) __android_log_print(6, LOG_TAG, __VA_ARGS__)

static const char kGskDescriptor[] = "windows.services.graphics.IGSKServerConnection";
static AIBinder_Class* g_gsk_class = nullptr;

static void* dummy_on_create(void* args) { return args; }
static void  dummy_on_destroy(void* ud) { (void)ud; }
static int32_t dummy_on_transact(AIBinder*, uint32_t, const AParcel*, AParcel*) { return -19; }

static AIBinder_Class* get_gsk_class() {
    AIBinder_Class* c = __atomic_load_n(&g_gsk_class, __ATOMIC_ACQUIRE);
    if (!c) {
        AIBinder_Class* nc = AIBinder_Class_define(
            kGskDescriptor, dummy_on_create, dummy_on_destroy, dummy_on_transact);
        if (!__atomic_compare_exchange_n(&g_gsk_class, &c, nc, false, __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
            /* Another thread initialized it first; keep existing class */
        } else {
            c = nc;
        }
    }
    return c;
}

/*
 * Non-trivial destructor forces exact Itanium C++ ABI hidden-sret return convention
 * on BOTH x86_64 (rdi=sret) and i386 (hidden stack arg popped with `ret $4`).
 */
struct ScopedAStatusABI {
    AStatus* mStatus;
    ~ScopedAStatusABI() {}
};

struct SharedPtrABI {
    void* ptr;
    void* cntrl;
    ~SharedPtrABI() {}
};

struct BpGskProxy {
    void* const* vtable;
    AIBinder*    binder;
};

/* libc++ std::__1::__shared_weak_count ABI layout */
struct SharedCtrlBlock {
    void* const* vtable;
    long         shared_owners;      /* 0 => 1 owner */
    long         shared_weak_owners; /* 0 => 1 weak ref */
    BpGskProxy*  proxy;
};

static void ctrl_dtor(SharedCtrlBlock*) {}
static void ctrl_dtor_del(SharedCtrlBlock* c) { free(c); }
static void ctrl_on_zero_shared(SharedCtrlBlock* c) {
    if (c && c->proxy) {
        if (c->proxy->binder) {
            AIBinder_decStrong(c->proxy->binder);
            c->proxy->binder = nullptr;
        }
        free(c->proxy);
        c->proxy = nullptr;
    }
}
static void ctrl_on_zero_shared_weak(SharedCtrlBlock* c) {
    free(c);
}
static const void* ctrl_get_deleter(SharedCtrlBlock*, const void*) { return nullptr; }

static void* const g_ctrl_vtable[5] = {
    (void*)&ctrl_dtor,
    (void*)&ctrl_dtor_del,
    (void*)&ctrl_on_zero_shared,
    (void*)&ctrl_on_zero_shared_weak,
    (void*)&ctrl_get_deleter,
};

static void proxy_dtor(BpGskProxy*) {}
static void proxy_dtor_del(BpGskProxy* p) {
    if (p) {
        if (p->binder) AIBinder_decStrong(p->binder);
        free(p);
    }
}
static void* proxy_as_binder(BpGskProxy* p) {
    if (p && p->binder) AIBinder_incStrong(p->binder);
    return p ? p->binder : nullptr;
}
static bool proxy_is_remote(BpGskProxy*) { return true; }
static int32_t proxy_dump(BpGskProxy*, int, const char**, uint32_t) { return 0; }
static ScopedAStatusABI proxy_get_version(BpGskProxy*, int32_t* ver) {
    if (ver) *ver = 1;
    ScopedAStatusABI r{ AStatus_fromStatus(0) };
    return r;
}

/* vtable slot 6 (0x30 on x86_64, 0x18 on i386): getGLRenderChannel(ndk::ScopedFileDescriptor*) */
static ScopedAStatusABI proxy_get_gl_render_channel(BpGskProxy* self, int* out_fd) {
    if (!self || !self->binder || !out_fd) {
        ScopedAStatusABI r{ AStatus_fromStatus(-22) };
        return r;
    }
    AParcel* in = nullptr;
    AParcel* out = nullptr;
    int32_t st = AIBinder_prepareTransaction(self->binder, &in);
    if (st != 0) {
        if (in) AParcel_delete(in);
        LOGE("prepareTransaction failed: %d", st);
        ScopedAStatusABI r{ AStatus_fromStatus(st) };
        return r;
    }
    st = AIBinder_transact(self->binder, 1 /* FIRST_CALL_TRANSACTION */, &in, &out, 0);
    if (in) AParcel_delete(in);
    if (st != 0) {
        if (out) AParcel_delete(out);
        LOGE("transact(getGLRenderChannel) failed: %d", st);
        ScopedAStatusABI r{ AStatus_fromStatus(st) };
        return r;
    }
    AStatus* astatus = nullptr;
    st = AParcel_readStatusHeader(out, &astatus);
    if (st != 0) {
        if (astatus) AStatus_delete(astatus);
        AParcel_delete(out);
        ScopedAStatusABI r{ AStatus_fromStatus(st) };
        return r;
    }
    if (!AStatus_isOk(astatus)) {
        AParcel_delete(out);
        ScopedAStatusABI r{ astatus };
        return r;
    }
    int new_fd = -1;
    st = AParcel_readParcelFileDescriptor(out, &new_fd);
    AParcel_delete(out);
    if (st != 0) {
        AStatus_delete(astatus);
        LOGE("readParcelFileDescriptor failed: %d", st);
        ScopedAStatusABI r{ AStatus_fromStatus(st) };
        return r;
    }
    if (*out_fd >= 0) close(*out_fd);
    *out_fd = new_fd;
    ScopedAStatusABI r{ astatus };
    return r;
}

/*
 * Exact vtable layout matching aidl::windows::services::graphics::BpGSKServerConnection:
 *   [0] ~BpGSKServerConnection() (complete)
 *   [1] ~BpGSKServerConnection() (deleting)
 *   [2] asBinder()
 *   [3] isRemote()
 *   [4] dump()
 *   [5] unused / getInterfaceVersion
 *   [6] getGLRenderChannel(ndk::ScopedFileDescriptor*)  <-- offset 0x30 (64-bit) / 0x18 (32-bit)
 *   [7] getInterfaceVersion(int*)
 *   [8] getInterfaceHash(std::string*)
 */
static void* const g_proxy_vtable[9] = {
    (void*)&proxy_dtor,
    (void*)&proxy_dtor_del,
    (void*)&proxy_as_binder,
    (void*)&proxy_is_remote,
    (void*)&proxy_dump,
    (void*)&proxy_get_version,
    (void*)&proxy_get_gl_render_channel,
    (void*)&proxy_get_version,
    (void*)&proxy_get_version,
};

extern "C" {

__attribute__((visibility("default")))
const char* _ZN4aidl7windows8services8graphics20IGSKServerConnection10descriptorE = kGskDescriptor;

__attribute__((visibility("default")))
SharedPtrABI _ZN4aidl7windows8services8graphics20IGSKServerConnection10fromBinderERKN3ndk10SpAIBinderE(
    AIBinder* const* sp_binder)
{
    if (!sp_binder || !*sp_binder) {
        SharedPtrABI empty{ nullptr, nullptr };
        return empty;
    }
    AIBinder* b = *sp_binder;
    AIBinder_Class* cls = get_gsk_class();
    if (!AIBinder_associateClass(b, cls)) {
        LOGE("AIBinder_associateClass failed for %s", kGskDescriptor);
        SharedPtrABI empty{ nullptr, nullptr };
        return empty;
    }
    BpGskProxy* proxy = (BpGskProxy*)malloc(sizeof(BpGskProxy));
    SharedCtrlBlock* ctrl = (SharedCtrlBlock*)malloc(sizeof(SharedCtrlBlock));
    if (!proxy || !ctrl) {
        free(proxy);
        free(ctrl);
        SharedPtrABI empty{ nullptr, nullptr };
        return empty;
    }
    AIBinder_incStrong(b);
    proxy->vtable = g_proxy_vtable;
    proxy->binder = b;

    ctrl->vtable = g_ctrl_vtable;
    ctrl->shared_owners = 0;
    ctrl->shared_weak_owners = 0;
    ctrl->proxy = proxy;

    SharedPtrABI out{ (void*)proxy, (void*)ctrl };
    return out;
}

} /* extern "C" */
