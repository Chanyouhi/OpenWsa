/*
 * OpenWSA Health AIDL HAL Service (openwsa_health_hal)
 * Clean-room open-source replacement for Microsoft android.hardware.health-service.windows.
 *
 * Implements android.hardware.health.IHealth/default (AIDL V1) directly on top of
 * Android's stable C libbinder_ndk.so ABI with zero Microsoft or C++ STL dependencies.
 */
#define OPENWSA_DEFINE_BIONIC_START
#include "openwsa_bionic_crt.h"

/* libc / pthread declarations for -ffreestanding -nostdlib Bionic linking */
extern size_t strlen(const char* s);
extern int    open(const char* path, int flags, ...);
extern long   write(int fd, const void* buf, size_t count);
extern int    close(int fd);
extern int    snprintf(char* s, size_t n, const char* fmt, ...);
extern int    pthread_mutex_lock(void* m);
extern int    pthread_mutex_unlock(void* m);

#define LOG_TAG "OpenWsaHealthHal"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

static int g_kmsg_fd = -1;
static void kmsg_printf(const char* msg) {
    if (g_kmsg_fd < 0) g_kmsg_fd = open("/dev/kmsg", 1 /* O_WRONLY */);
    if (g_kmsg_fd >= 0 && msg) {
        long r = write(g_kmsg_fd, msg, strlen(msg));
        (void)r;
    }
}

static const char* const kIHealthDesc   = "android.hardware.health.IHealth";
static const char* const kICallbackDesc = "android.hardware.health.IHealthInfoCallback";
static const char* const kIHealthInst   = "android.hardware.health.IHealth/default";
static const char* const kIHealthHashV1 = "94e77215594f8ad98ab33a769263d48fdabed92e";
static const int32_t     kIHealthVerV1  = 1;

static AIBinder_Class* g_cb_class = NULL;

/* IHealth V1 transaction codes (hardware/interfaces/health/aidl/android/hardware/health/IHealth.aidl) */
enum {
    TX_REGISTER_CALLBACK             = FIRST_CALL_TRANSACTION + 0,  /* 1 */
    TX_UNREGISTER_CALLBACK           = FIRST_CALL_TRANSACTION + 1,  /* 2 */
    TX_UPDATE                        = FIRST_CALL_TRANSACTION + 2,  /* 3 */
    TX_GET_CHARGE_COUNTER_UAH        = FIRST_CALL_TRANSACTION + 3,  /* 4 */
    TX_GET_CURRENT_NOW_UA            = FIRST_CALL_TRANSACTION + 4,  /* 5 */
    TX_GET_CURRENT_AVG_UA            = FIRST_CALL_TRANSACTION + 5,  /* 6 */
    TX_GET_CAPACITY                  = FIRST_CALL_TRANSACTION + 6,  /* 7 */
    TX_GET_ENERGY_COUNTER_NWH        = FIRST_CALL_TRANSACTION + 7,  /* 8 */
    TX_GET_CHARGE_STATUS             = FIRST_CALL_TRANSACTION + 8,  /* 9 */
    TX_GET_STORAGE_INFO              = FIRST_CALL_TRANSACTION + 9,  /* 10 */
    TX_GET_DISK_STATS                = FIRST_CALL_TRANSACTION + 10, /* 11 */
    TX_GET_HEALTH_INFO               = FIRST_CALL_TRANSACTION + 11, /* 12 */
};

/* BatteryStatus / BatteryHealth / BatteryCapacityLevel AIDL enum values */
#define BATTERY_STATUS_FULL      5
#define BATTERY_HEALTH_GOOD      2
#define BATTERY_CAP_LEVEL_FULL   5

#define MAX_CALLBACKS 16
static AIBinder* g_callbacks[MAX_CALLBACKS];
static uint64_t  g_cb_mutex_storage[8]; /* 64 bytes >= sizeof(pthread_mutex_t) on x86_64 bionic */

/* Write exact AIDL V1 HealthInfo parcelable (matches android.hardware.health-V1-ndk.so) */
static binder_status_t write_health_info_parcelable(AParcel* p) {
    int32_t start_pos = AParcel_getDataPosition(p);
    binder_status_t st = AParcel_writeInt32(p, 0); /* parcelable size placeholder */
    if (st != STATUS_OK) return st;

    /* 1..4: charger online flags */
    AParcel_writeBool(p, true);  /* chargerAcOnline */
    AParcel_writeBool(p, true);  /* chargerUsbOnline */
    AParcel_writeBool(p, false); /* chargerWirelessOnline */
    AParcel_writeBool(p, false); /* chargerDockOnline */

    /* 5..8: charging limits, status, health */
    AParcel_writeInt32(p, 500000);              /* maxChargingCurrentMicroamps */
    AParcel_writeInt32(p, 5000000);             /* maxChargingVoltageMicrovolts */
    AParcel_writeInt32(p, BATTERY_STATUS_FULL); /* batteryStatus */
    AParcel_writeInt32(p, BATTERY_HEALTH_GOOD); /* batteryHealth */

    /* 9: batteryPresent */
    AParcel_writeBool(p, true);

    /* 10..16: level, voltage, temp, current, cycle, fullCharge, chargeCounter */
    AParcel_writeInt32(p, 100);     /* batteryLevel */
    AParcel_writeInt32(p, 3600);    /* batteryVoltageMillivolts */
    AParcel_writeInt32(p, 350);     /* batteryTemperatureTenthsCelsius (35.0 C) */
    AParcel_writeInt32(p, 0);       /* batteryCurrentMicroamps */
    AParcel_writeInt32(p, 0);       /* batteryCycleCount */
    AParcel_writeInt32(p, 1900000); /* batteryFullChargeUah */
    AParcel_writeInt32(p, 1900000); /* batteryChargeCounterUah */

    /* 17: batteryTechnology */
    AParcel_writeString(p, "Li-ion", 6);

    /* 18: batteryCurrentAverageMicroamps */
    AParcel_writeInt32(p, 0);

    /* 19..20: diskStats[], storageInfos[] (empty arrays -> length 0) */
    AParcel_writeInt32(p, 0);
    AParcel_writeInt32(p, 0);

    /* 21..23: batteryCapacityLevel, chargeTimeToFull, designCapacity */
    AParcel_writeInt32(p, BATTERY_CAP_LEVEL_FULL);
    AParcel_writeInt64(p, 0);
    AParcel_writeInt32(p, 1900000);

    int32_t end_pos = AParcel_getDataPosition(p);
    AParcel_setDataPosition(p, start_pos);
    AParcel_writeInt32(p, end_pos - start_pos);
    AParcel_setDataPosition(p, end_pos);
    return STATUS_OK;
}

static void notify_single_callback(AIBinder* cb) {
    if (!cb || !AIBinder_isAlive(cb)) return;
    if (g_cb_class) {
        AIBinder_associateClass(cb, g_cb_class);
    }
    AParcel* in = NULL;
    AParcel* out = NULL;
    binder_status_t pst = AIBinder_prepareTransaction(cb, &in);
    if (pst != STATUS_OK || !in) {
        char buf[96];
        snprintf(buf, sizeof(buf), "OpenWsaHealthHal: prepareTransaction(cb) failed st=%d\n", pst);
        kmsg_printf(buf);
        return;
    }
    /* IHealthInfoCallback::healthInfoChanged(in HealthInfo info) -> TX 1, oneway */
    AParcel_writeInt32(in, 1); /* non-null parcelable marker */
    write_health_info_parcelable(in);
    binder_status_t tst = AIBinder_transact(cb, FIRST_CALL_TRANSACTION + 0, &in, &out, FLAG_ONEWAY);
    if (tst != STATUS_OK) {
        char buf[96];
        snprintf(buf, sizeof(buf), "OpenWsaHealthHal: transact(cb) failed st=%d\n", tst);
        kmsg_printf(buf);
    }
    if (out) AParcel_delete(out);
}

static void notify_all_callbacks(void) {
    AIBinder* snap[MAX_CALLBACKS];
    int count = 0;
    pthread_mutex_lock(g_cb_mutex_storage);
    for (int i = 0; i < MAX_CALLBACKS; ++i) {
        if (g_callbacks[i]) {
            if (!AIBinder_isAlive(g_callbacks[i])) {
                AIBinder_decStrong(g_callbacks[i]);
                g_callbacks[i] = NULL;
            } else {
                AIBinder_incStrong(g_callbacks[i]);
                snap[count++] = g_callbacks[i];
            }
        }
    }
    pthread_mutex_unlock(g_cb_mutex_storage);

    for (int i = 0; i < count; ++i) {
        notify_single_callback(snap[i]);
        AIBinder_decStrong(snap[i]);
    }
}

static binder_status_t write_ok_status(AParcel* out) {
    AStatus* st = AStatus_newOk();
    binder_status_t r = AParcel_writeStatusHeader(out, st);
    AStatus_delete(st);
    return r;
}

static binder_status_t write_err_status(AParcel* out, int32_t ex) {
    AStatus* st = AStatus_fromExceptionCode(ex);
    binder_status_t r = AParcel_writeStatusHeader(out, st);
    AStatus_delete(st);
    return r;
}

static void* health_on_create(void* args) { return args; }
static void  health_on_destroy(void* ud)  { (void)ud; }

static binder_status_t health_on_transact(
    AIBinder* binder, transaction_code_t code, const AParcel* in, AParcel* out) {
    (void)binder;
    {
        char buf[96];
        snprintf(buf, sizeof(buf), "OpenWsaHealthHal: onTransact code=%u\n", code);
        kmsg_printf(buf);
    }

    switch (code) {
    case TX_REGISTER_CALLBACK: {
        AIBinder* cb = NULL;
        binder_status_t st = AParcel_readStrongBinder(in, &cb);
        if (st != STATUS_OK) return st;
        if (cb) {
            pthread_mutex_lock(g_cb_mutex_storage);
            int placed = 0;
            for (int i = 0; i < MAX_CALLBACKS; ++i) {
                if (g_callbacks[i] == cb) { placed = 1; break; }
            }
            if (!placed) {
                for (int i = 0; i < MAX_CALLBACKS; ++i) {
                    if (!g_callbacks[i] || !AIBinder_isAlive(g_callbacks[i])) {
                        if (g_callbacks[i]) AIBinder_decStrong(g_callbacks[i]);
                        AIBinder_incStrong(cb);
                        g_callbacks[i] = cb;
                        placed = 1;
                        break;
                    }
                }
            }
            pthread_mutex_unlock(g_cb_mutex_storage);
            notify_single_callback(cb);
            AIBinder_decStrong(cb);
        }
        return write_ok_status(out);
    }

    case TX_UNREGISTER_CALLBACK: {
        AIBinder* cb = NULL;
        binder_status_t st = AParcel_readStrongBinder(in, &cb);
        if (st != STATUS_OK) return st;
        if (cb) {
            pthread_mutex_lock(g_cb_mutex_storage);
            for (int i = 0; i < MAX_CALLBACKS; ++i) {
                if (g_callbacks[i] == cb) {
                    AIBinder_decStrong(g_callbacks[i]);
                    g_callbacks[i] = NULL;
                    break;
                }
            }
            pthread_mutex_unlock(g_cb_mutex_storage);
            AIBinder_decStrong(cb);
        }
        return write_ok_status(out);
    }

    case TX_UPDATE:
        notify_all_callbacks();
        return write_ok_status(out);

    case TX_GET_CHARGE_COUNTER_UAH:
        write_ok_status(out);
        return AParcel_writeInt32(out, 1900000);

    case TX_GET_CURRENT_NOW_UA:
    case TX_GET_CURRENT_AVG_UA:
        write_ok_status(out);
        return AParcel_writeInt32(out, 0);

    case TX_GET_CAPACITY:
        write_ok_status(out);
        return AParcel_writeInt32(out, 100);

    case TX_GET_ENERGY_COUNTER_NWH:
        return write_err_status(out, EX_UNSUPPORTED_OPERATION);

    case TX_GET_CHARGE_STATUS:
        write_ok_status(out);
        return AParcel_writeInt32(out, BATTERY_STATUS_FULL);

    case TX_GET_STORAGE_INFO:
    case TX_GET_DISK_STATS:
        write_ok_status(out);
        return AParcel_writeInt32(out, 0); /* empty parcelable array */

    case TX_GET_HEALTH_INFO:
        write_ok_status(out);
        AParcel_writeInt32(out, 1); /* non-null out parcelable */
        return write_health_info_parcelable(out);

    case AIDL_TRANSACTION_GET_INTERFACE_VERSION:
        write_ok_status(out);
        return AParcel_writeInt32(out, kIHealthVerV1);

    case AIDL_TRANSACTION_GET_INTERFACE_HASH:
        write_ok_status(out);
        return AParcel_writeString(out, kIHealthHashV1, (int32_t)strlen(kIHealthHashV1));

    default:
        return STATUS_UNKNOWN_TRANSACTION;
    }
}

static binder_status_t cb_noop_transact(
    AIBinder* b, transaction_code_t c, const AParcel* in, AParcel* out) {
    (void)b; (void)c; (void)in; (void)out;
    return STATUS_UNKNOWN_TRANSACTION;
}

int openwsa_main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    kmsg_printf("OpenWsaHealthHal: starting...\n");
    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();

    g_cb_class = AIBinder_Class_define(
        kICallbackDesc, health_on_create, health_on_destroy, cb_noop_transact);

    AIBinder_Class* clazz = AIBinder_Class_define(
        kIHealthDesc, health_on_create, health_on_destroy, health_on_transact);
    if (!clazz) {
        kmsg_printf("OpenWsaHealthHal: AIBinder_Class_define failed\n");
        LOGE("AIBinder_Class_define failed");
        return 1;
    }

    AIBinder* binder = AIBinder_new(clazz, NULL);
    if (!binder) {
        kmsg_printf("OpenWsaHealthHal: AIBinder_new failed\n");
        LOGE("AIBinder_new failed");
        return 1;
    }
    AIBinder_markVintfStability(binder);

    binder_status_t st = AServiceManager_addService(binder, kIHealthInst);
    if (st != STATUS_OK) {
        char buf[96];
        snprintf(buf, sizeof(buf), "OpenWsaHealthHal: addService failed st=%d\n", st);
        kmsg_printf(buf);
        LOGE("AServiceManager_addService(%s) failed: %d", kIHealthInst, st);
        return 1;
    }

    kmsg_printf("OpenWsaHealthHal: registered android.hardware.health.IHealth/default OK\n");
    LOGI("OpenWSA open-source IHealth/default AIDL V1 HAL registered cleanly");
    ABinderProcess_joinThreadPool();
    return 0;
}
