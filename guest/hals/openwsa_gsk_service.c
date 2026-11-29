/*
 * OpenWSA Clean-Room GSK Server Connection Service (openwsa-gsk-service)
 * Replaces Microsoft windows.services.graphics@1.0-service (zero librcm.so / libapipipe.so).
 *
 * Implements AIDL V1 windows.services.graphics.IGSKServerConnection/default:
 *   - On startup: opens persistent AF_VSOCK control stream to host RcmServer GSK_CTRL (0x57C5)
 *   - tx 1 (getGLRenderChannel): opens fresh AF_VSOCK stream to GSK_GPU (0x57C6) and returns PFD
 *   - tx 16777215 (getInterfaceVersion): returns 1
 *   - tx 16777214 (getInterfaceHash): returns "74a9f579cba5a70937f3c21f3191b6b6260af988"
 */
#define OPENWSA_DEFINE_BIONIC_START
#include "openwsa_bionic_crt.h"

#define AF_VSOCK            40
#define SOCK_STREAM         1
#define VMADDR_CID_HOST     2u
#define GSK_CTRL_VSOCK_PORT 0x57C5u /* 22469 — RcmServer kGuestGskControlPort */
#define GSK_GPU_VSOCK_PORT  0x57C6u /* 22470 — RcmServer kGuestGskGpuPort */

struct sockaddr_vm {
    uint16_t svm_family;
    uint16_t svm_reserved1;
    uint32_t svm_port;
    uint32_t svm_cid;
    uint8_t  svm_zero[4];
};

extern int     socket(int domain, int type, int protocol);
extern int     connect(int fd, const void* addr, uint32_t len);
extern int     close(int fd);
extern int     usleep(unsigned int usec);
extern void*   memset(void* s, int c, size_t n);

#define LOG_TAG "OpenWsaGsk"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

#define TX_GET_GL_RENDER_CHANNEL (FIRST_CALL_TRANSACTION + 0u)

static const char* kDescriptor = "windows.services.graphics.IGSKServerConnection";
static const char* kInstance   = "windows.services.graphics.IGSKServerConnection/default";
static const char* kHash       = "74a9f579cba5a70937f3c21f3191b6b6260af988";
static int g_ctrl_fd = -1;

static int open_gsk_vsock(uint32_t port) {
    int fd = socket(AF_VSOCK, SOCK_STREAM, 0);
    if (fd < 0) {
        LOGE("socket(AF_VSOCK) failed");
        return -1;
    }
    struct sockaddr_vm sa;
    memset(&sa, 0, sizeof(sa));
    sa.svm_family = AF_VSOCK;
    sa.svm_cid    = VMADDR_CID_HOST;
    sa.svm_port   = port;
    if (connect(fd, &sa, sizeof(sa)) != 0) {
        LOGE("connect(AF_VSOCK CID=2 port=0x%x) failed", port);
        close(fd);
        return -1;
    }
    return fd;
}

static void* on_create(void* args) { return args; }
static void  on_destroy(void* userData) { (void)userData; }

static binder_status_t on_transact(
    AIBinder* binder, transaction_code_t code, const AParcel* in, AParcel* out) {
    (void)binder;
    (void)in;

    if (code == TX_GET_GL_RENDER_CHANNEL) {
        int fd = open_gsk_vsock(GSK_GPU_VSOCK_PORT);
        if (fd < 0) {
            AStatus* st = AStatus_fromServiceSpecificError(-1);
            binder_status_t rc = AParcel_writeStatusHeader(out, st);
            AStatus_delete(st);
            return rc;
        }
        AStatus* ok = AStatus_newOk();
        binder_status_t rc = AParcel_writeStatusHeader(out, ok);
        AStatus_delete(ok);
        if (rc == STATUS_OK) {
            rc = AParcel_writeParcelFileDescriptor(out, fd);
        }
        close(fd);
        return rc;
    }
    if (code == AIDL_TRANSACTION_GET_INTERFACE_VERSION) {
        AStatus* ok = AStatus_newOk();
        binder_status_t rc = AParcel_writeStatusHeader(out, ok);
        AStatus_delete(ok);
        if (rc == STATUS_OK) rc = AParcel_writeInt32(out, 1);
        return rc;
    }
    if (code == AIDL_TRANSACTION_GET_INTERFACE_HASH) {
        AStatus* ok = AStatus_newOk();
        binder_status_t rc = AParcel_writeStatusHeader(out, ok);
        AStatus_delete(ok);
        if (rc == STATUS_OK) rc = AParcel_writeString(out, kHash, 40);
        return rc;
    }
    return STATUS_UNKNOWN_TRANSACTION;
}

int openwsa_main(int argc, char** argv) {
    (void)argc; (void)argv;
    LOGI("Starting OpenWSA GSK Server Connection service (direct AF_VSOCK)");

    for (int i = 0; i < 30 && g_ctrl_fd < 0; ++i) {
        g_ctrl_fd = open_gsk_vsock(GSK_CTRL_VSOCK_PORT);
        if (g_ctrl_fd < 0) usleep(100000);
    }
    if (g_ctrl_fd >= 0) {
        LOGI("Connected persistent GSK_CTRL stream (port 0x%x fd=%d)", GSK_CTRL_VSOCK_PORT, g_ctrl_fd);
    }

    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();

    AIBinder_Class* clazz = AIBinder_Class_define(kDescriptor, on_create, on_destroy, on_transact);
    if (!clazz) {
        LOGE("AIBinder_Class_define failed");
        return 1;
    }
    AIBinder* binder = AIBinder_new(clazz, (void*)1);
    if (!binder) {
        LOGE("AIBinder_new failed");
        return 1;
    }
    AIBinder_markVintfStability(binder);
    binder_status_t rc = AServiceManager_addService(binder, kInstance);
    AIBinder_decStrong(binder);
    if (rc != STATUS_OK) {
        LOGE("AServiceManager_addService(%s) failed rc=%d", kInstance, rc);
        return 1;
    }
    LOGI("Registered %s (zero librcm.so)", kInstance);
    ABinderProcess_joinThreadPool();
    return 0;
}
