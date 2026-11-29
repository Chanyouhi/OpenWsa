/*
 * OpenWSA GNSS AIDL V3 HAL Service (openwsa_gnss_hal)
 * Clean-room open-source replacement for Microsoft gnss-service.windows.
 *
 * Implements android.hardware.gnss.IGnss/default (AIDL V3) directly over
 * Android 15 libbinder_ndk.so. Listens on loopback UDP 127.0.0.1:58533 for
 * location fixes forwarded by OpenWsaSystemUI ONLY when the user enables the
 * Windows Location Sync toggle (default OFF), and delivers genuine hardware
 * GnssLocation callbacks (isMock=false) into Android's GnssLocationProvider.
 */
#define OPENWSA_DEFINE_BIONIC_START
#include "openwsa_bionic_crt.h"

typedef int64_t  ssize_t;
typedef uint32_t socklen_t;

struct timespec {
    long tv_sec;
    long tv_nsec;
};

struct in_addr {
    uint32_t s_addr;
};

struct sockaddr_in {
    uint16_t sin_family;
    uint16_t sin_port;
    struct in_addr sin_addr;
    uint8_t sin_zero[8];
};

#define AF_INET          2
#define SOCK_DGRAM       2
#define SOL_SOCKET       1
#define SO_REUSEADDR     2
#define CLOCK_BOOTTIME   7

extern size_t strlen(const char* s);
extern void*  memset(void* s, int c, size_t n);
extern double strtod(const char* nptr, char** endptr);
extern long long strtoll(const char* nptr, char** endptr, int base);
extern int    open(const char* path, int flags, ...);
extern long   write(int fd, const void* buf, size_t count);
extern int    snprintf(char* s, size_t n, const char* fmt, ...);
extern int    socket(int domain, int type, int protocol);
extern int    setsockopt(int fd, int level, int optname, const void* optval, socklen_t optlen);
extern int    bind(int fd, const void* addr, socklen_t len);
extern ssize_t recvfrom(int fd, void* buf, size_t len, int flags, void* src, socklen_t* slen);
extern int    close(int fd);
extern int    clock_gettime(int clk_id, struct timespec* tp);
extern int    pthread_create(uint64_t* thread, const void* attr, void* (*start_routine)(void*), void* arg);
extern int    pthread_mutex_lock(void* m);
extern int    pthread_mutex_unlock(void* m);

#define LOG_TAG "OpenWsaGnssHal"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN,  LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

extern char*  getenv(const char* name);
extern long   strtol(const char* nptr, char** endptr, int base);

static int g_kmsg_fd = -1;
static void kmsg_log(const char* msg) {
    if (g_kmsg_fd < 0) {
        const char* env_fd = getenv("ANDROID_FILE__dev_kmsg");
        if (env_fd && env_fd[0]) {
            long fd = strtol(env_fd, NULL, 10);
            if (fd >= 0) g_kmsg_fd = (int)fd;
        }
        if (g_kmsg_fd < 0) g_kmsg_fd = open("/dev/kmsg", 1 /* O_WRONLY */);
    }
    if (g_kmsg_fd >= 0 && msg) {
        long r = write(g_kmsg_fd, msg, strlen(msg));
        (void)r;
    }
}

static const char* const kIGnssDesc   = "android.hardware.gnss.IGnss";
static const char* const kICbDesc     = "android.hardware.gnss.IGnssCallback";
static const char* const kIGnssInst   = "android.hardware.gnss.IGnss/default";
static const char* const kIGnssHashV3 = "747fa8b8b4bb55d21f2c42446dd1b31de1dfbeaa";
static const int32_t     kIGnssVerV3  = 3;

/* Verified against Android 15 /system/lib64/android.hardware.gnss-V3-cpp.so */
enum {
    TX_GNSS_SET_CALLBACK        = FIRST_CALL_TRANSACTION + 0,  /* 1 */
    TX_GNSS_CLOSE               = FIRST_CALL_TRANSACTION + 1,  /* 2 */
    TX_GNSS_GET_EXT_PSDS        = FIRST_CALL_TRANSACTION + 2,  /* 3 */
    TX_GNSS_GET_EXT_CONFIG      = FIRST_CALL_TRANSACTION + 3,  /* 4 */
    TX_GNSS_GET_EXT_MEASUREMENT = FIRST_CALL_TRANSACTION + 4,  /* 5 */
    TX_GNSS_GET_EXT_POWER_IND   = FIRST_CALL_TRANSACTION + 5,  /* 6 */
    TX_GNSS_GET_EXT_BATCHING    = FIRST_CALL_TRANSACTION + 6,  /* 7 */
    TX_GNSS_GET_EXT_GEOFENCE    = FIRST_CALL_TRANSACTION + 7,  /* 8 */
    TX_GNSS_GET_EXT_NAV_MSG     = FIRST_CALL_TRANSACTION + 8,  /* 9 */
    TX_GNSS_GET_EXT_AGNSS       = FIRST_CALL_TRANSACTION + 9,  /* 10 */
    TX_GNSS_GET_EXT_AGNSS_RIL   = FIRST_CALL_TRANSACTION + 10, /* 11 */
    TX_GNSS_GET_EXT_DEBUG       = FIRST_CALL_TRANSACTION + 11, /* 12 */
    TX_GNSS_GET_EXT_VISIBILITY  = FIRST_CALL_TRANSACTION + 12, /* 13 */
    TX_GNSS_START               = FIRST_CALL_TRANSACTION + 13, /* 14 */
    TX_GNSS_STOP                = FIRST_CALL_TRANSACTION + 14, /* 15 */
    TX_GNSS_INJECT_TIME         = FIRST_CALL_TRANSACTION + 15, /* 16 */
    TX_GNSS_INJECT_BEST_LOC     = FIRST_CALL_TRANSACTION + 16, /* 17 */
    TX_GNSS_INJECT_LOCATION     = FIRST_CALL_TRANSACTION + 17, /* 18 */
    TX_GNSS_DELETE_AIDING_DATA  = FIRST_CALL_TRANSACTION + 18, /* 19 */
    TX_GNSS_SET_POSITION_MODE   = FIRST_CALL_TRANSACTION + 19, /* 20 */
    TX_GNSS_GET_EXT_ANTENNA     = FIRST_CALL_TRANSACTION + 20, /* 21 */
    TX_GNSS_GET_EXT_MEAS_CORR   = FIRST_CALL_TRANSACTION + 21, /* 22 */
    TX_GNSS_START_SV_STATUS     = FIRST_CALL_TRANSACTION + 22, /* 23 */
    TX_GNSS_STOP_SV_STATUS      = FIRST_CALL_TRANSACTION + 23, /* 24 */
    TX_GNSS_START_NMEA          = FIRST_CALL_TRANSACTION + 24, /* 25 */
    TX_GNSS_STOP_NMEA           = FIRST_CALL_TRANSACTION + 25, /* 26 */
};

enum {
    TX_CB_SET_CAPABILITIES = FIRST_CALL_TRANSACTION + 0, /* 1 */
    TX_CB_STATUS           = FIRST_CALL_TRANSACTION + 1, /* 2 */
    TX_CB_SV_STATUS        = FIRST_CALL_TRANSACTION + 2, /* 3 */
    TX_CB_LOCATION         = FIRST_CALL_TRANSACTION + 3, /* 4 */
    TX_CB_NMEA             = FIRST_CALL_TRANSACTION + 4, /* 5 */
    TX_CB_ACQUIRE_WAKELOCK = FIRST_CALL_TRANSACTION + 5, /* 6 */
    TX_CB_RELEASE_WAKELOCK = FIRST_CALL_TRANSACTION + 6, /* 7 */
    TX_CB_SET_SYSTEM_INFO  = FIRST_CALL_TRANSACTION + 7, /* 8 */
};

static uint64_t g_mutex[8];
static AIBinder_Class* g_cb_class = NULL;
static AIBinder* g_callback = NULL;
static volatile int g_started = 0;

static uint16_t htons_u16(uint16_t v) {
    return (uint16_t)((v >> 8) | (v << 8));
}

static uint32_t htonl_u32(uint32_t v) {
    return ((v & 0x000000FFu) << 24) |
           ((v & 0x0000FF00u) << 8)  |
           ((v & 0x00FF0000u) >> 8)  |
           ((v & 0xFF000000u) >> 24);
}

static binder_status_t write_ok_status(AParcel* out) {
    AStatus* st = AStatus_newOk();
    binder_status_t r = AParcel_writeStatusHeader(out, st);
    AStatus_delete(st);
    return r;
}

static binder_status_t write_unsupported_status(AParcel* out) {
    AStatus* st = AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    binder_status_t r = AParcel_writeStatusHeader(out, st);
    AStatus_delete(st);
    return r;
}

static void send_cb_capabilities_and_sysinfo(AIBinder* cb) {
    if (!cb || !AIBinder_isAlive(cb)) return;
    if (g_cb_class) AIBinder_associateClass(cb, g_cb_class);

    /* 1. gnssSetCapabilitiesCb(int capabilities = 0) */
    AParcel* in = NULL;
    AParcel* out = NULL;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK && in) {
        AParcel_writeInt32(in, 0);
        binder_status_t st1 = AIBinder_transact(cb, TX_CB_SET_CAPABILITIES, &in, &out, 0);
        char b1[96];
        snprintf(b1, sizeof(b1), "OpenWsaGnssHal: gnssSetCapabilitiesCb st=%d\n", st1);
        kmsg_log(b1);
        if (out) AParcel_delete(out);
    }

    /* 2. gnssSetSystemInfoCb(in GnssSystemInfo) — Parcel::readParcelable expects leading int32(1)! */
    in = NULL; out = NULL;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK && in) {
        AParcel_writeInt32(in, 1); /* non-null parcelable marker for Parcel::readParcelable */
        int32_t sp = AParcel_getDataPosition(in);
        AParcel_writeInt32(in, 0);
        AParcel_writeInt32(in, 2025);
        AParcel_writeString(in, "OpenWSA GNSS", 12);
        int32_t ep = AParcel_getDataPosition(in);
        AParcel_setDataPosition(in, sp);
        AParcel_writeInt32(in, ep - sp);
        AParcel_setDataPosition(in, ep);
        binder_status_t st2 = AIBinder_transact(cb, TX_CB_SET_SYSTEM_INFO, &in, &out, 0);
        char b2[96];
        snprintf(b2, sizeof(b2), "OpenWsaGnssHal: gnssSetSystemInfoCb st=%d\n", st2);
        kmsg_log(b2);
        if (out) AParcel_delete(out);
    }
}

static void send_cb_status(AIBinder* cb, int32_t status_val) {
    if (!cb || !AIBinder_isAlive(cb)) return;
    if (g_cb_class) AIBinder_associateClass(cb, g_cb_class);
    AParcel* in = NULL;
    AParcel* out = NULL;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK && in) {
        AParcel_writeInt32(in, status_val);
        AIBinder_transact(cb, TX_CB_STATUS, &in, &out, 0);
        if (out) AParcel_delete(out);
    }
}

static void send_gnss_location(
    double lat, double lon, double alt, double acc, double spd, double brg, int64_t epoch_ms) {
    AIBinder* cb = NULL;
    pthread_mutex_lock(g_mutex);
    if (g_callback && AIBinder_isAlive(g_callback)) {
        AIBinder_incStrong(g_callback);
        cb = g_callback;
    }
    pthread_mutex_unlock(g_mutex);
    if (!cb) return;

    if (g_cb_class) AIBinder_associateClass(cb, g_cb_class);
    AParcel* in = NULL;
    AParcel* out = NULL;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK && in) {
        /* Parcel::readParcelable expects leading int32(1) non-null marker! */
        AParcel_writeInt32(in, 1);
        int32_t sp = AParcel_getDataPosition(in);
        AParcel_writeInt32(in, 0); /* GnssLocation size placeholder */

        int32_t flags = 0x01 /* HAS_LAT_LONG */ | 0x10 /* HAS_HORIZONTAL_ACCURACY */;
        if (alt != 0.0) flags |= 0x02 /* HAS_ALTITUDE */;
        if (spd > 0.0)  flags |= 0x04 /* HAS_SPEED */;
        if (brg > 0.0)  flags |= 0x08 /* HAS_BEARING */;

        AParcel_writeInt32(in, flags);
        AParcel_writeDouble(in, lat);
        AParcel_writeDouble(in, lon);
        AParcel_writeDouble(in, alt);
        AParcel_writeDouble(in, spd);
        AParcel_writeDouble(in, brg);
        AParcel_writeDouble(in, acc > 0.0 ? acc : 15.0); /* horizontalAccuracyMeters */
        AParcel_writeDouble(in, 15.0);                   /* verticalAccuracyMeters */
        AParcel_writeDouble(in, 1.0);                    /* speedAccuracyMetersPerSecond */
        AParcel_writeDouble(in, 10.0);                   /* bearingAccuracyDegrees */
        AParcel_writeInt64(in, epoch_ms);                /* timestampMillis */

        /* Embedded ElapsedRealtime parcelable (Parcel::readParcelable -> leading 1!) */
        struct timespec ts;
        clock_gettime(CLOCK_BOOTTIME, &ts);
        int64_t boot_ns = (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;

        AParcel_writeInt32(in, 1);
        int32_t esp = AParcel_getDataPosition(in);
        AParcel_writeInt32(in, 0);
        AParcel_writeInt32(in, 3);        /* HAS_TIMESTAMP_NS | HAS_TIME_UNCERTAINTY_NS */
        AParcel_writeInt64(in, boot_ns);  /* timestampNs */
        AParcel_writeDouble(in, 1000000.0); /* timeUncertaintyNs (1ms) */
        int32_t eep = AParcel_getDataPosition(in);
        AParcel_setDataPosition(in, esp);
        AParcel_writeInt32(in, eep - esp);
        AParcel_setDataPosition(in, eep);

        int32_t ep = AParcel_getDataPosition(in);
        AParcel_setDataPosition(in, sp);
        AParcel_writeInt32(in, ep - sp);
        AParcel_setDataPosition(in, ep);

        binder_status_t st = AIBinder_transact(cb, TX_CB_LOCATION, &in, &out, 0);
        if (out) AParcel_delete(out);
        LOGI("Delivered hardware GnssLocation (lat=%.4f lon=%.4f acc=%.1f) st=%d", lat, lon, acc, st);
    }
    AIBinder_decStrong(cb);
}

/* UDP 127.0.0.1:58533 listener: receives "LOC lat lon alt acc spd brg epochMs" from OpenWsaSystemUI */
static void* udp_listener_thread(void* arg) {
    (void)arg;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        LOGE("UDP socket creation failed");
        return NULL;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port   = htons_u16(58533u);
    sa.sin_addr.s_addr = htonl_u32(0x7F000001u); /* 127.0.0.1 */
    if (bind(fd, &sa, sizeof(sa)) != 0) {
        LOGE("UDP bind 127.0.0.1:58533 failed");
        close(fd);
        return NULL;
    }
    LOGI("Listening on UDP 127.0.0.1:58533 for Windows Location Sync fixes");

    char buf[256];
    for (;;) {
        ssize_t n = recvfrom(fd, buf, sizeof(buf) - 1, 0, NULL, NULL);
        if (n <= 0) continue;
        buf[n] = '\0';
        if (n >= 4 && buf[0] == 'L' && buf[1] == 'O' && buf[2] == 'C' && buf[3] == ' ') {
            char* p = buf + 4;
            double lat = strtod(p, &p);
            double lon = strtod(p, &p);
            double alt = strtod(p, &p);
            double acc = strtod(p, &p);
            double spd = strtod(p, &p);
            double brg = strtod(p, &p);
            int64_t epoch_ms = (int64_t)strtoll(p, &p, 10);
            if (epoch_ms <= 0) {
                struct timespec rt;
                clock_gettime(0 /* CLOCK_REALTIME */, &rt);
                epoch_ms = (int64_t)rt.tv_sec * 1000LL + (int64_t)(rt.tv_nsec / 1000000L);
            }
            send_gnss_location(lat, lon, alt, acc, spd, brg, epoch_ms);
        }
    }
    return NULL;
}

static void* noop_on_create(void* a) { return a; }
static void  noop_on_destroy(void* u) { (void)u; }
static binder_status_t cb_noop_transact(
    AIBinder* b, transaction_code_t c, const AParcel* in, AParcel* out) {
    (void)b; (void)c; (void)in; (void)out;
    return STATUS_UNKNOWN_TRANSACTION;
}

static binder_status_t gnss_on_transact(
    AIBinder* binder, transaction_code_t code, const AParcel* in, AParcel* out) {
    (void)binder;
    {
        char buf[96];
        snprintf(buf, sizeof(buf), "OpenWsaGnssHal: onTransact code=%u\n", code);
        kmsg_log(buf);
    }

    switch (code) {
    case TX_GNSS_SET_CALLBACK: {
        AIBinder* cb = NULL;
        binder_status_t st = AParcel_readStrongBinder(in, &cb);
        if (st != STATUS_OK) return st;
        pthread_mutex_lock(g_mutex);
        if (g_callback) {
            AIBinder_decStrong(g_callback);
            g_callback = NULL;
        }
        if (cb) {
            AIBinder_incStrong(cb);
            g_callback = cb;
        }
        pthread_mutex_unlock(g_mutex);
        if (cb) {
            send_cb_capabilities_and_sysinfo(cb);
            AIBinder_decStrong(cb);
        }
        return write_ok_status(out);
    }

    case TX_GNSS_CLOSE:
        pthread_mutex_lock(g_mutex);
        if (g_callback) {
            AIBinder_decStrong(g_callback);
            g_callback = NULL;
        }
        g_started = 0;
        pthread_mutex_unlock(g_mutex);
        return write_ok_status(out);

    case TX_GNSS_START: {
        g_started = 1;
        AIBinder* cb = NULL;
        pthread_mutex_lock(g_mutex);
        if (g_callback) { AIBinder_incStrong(g_callback); cb = g_callback; }
        pthread_mutex_unlock(g_mutex);
        if (cb) {
            send_cb_status(cb, 1 /* SESSION_BEGIN */);
            AIBinder_decStrong(cb);
        }
        return write_ok_status(out);
    }

    case TX_GNSS_STOP: {
        g_started = 0;
        AIBinder* cb = NULL;
        pthread_mutex_lock(g_mutex);
        if (g_callback) { AIBinder_incStrong(g_callback); cb = g_callback; }
        pthread_mutex_unlock(g_mutex);
        if (cb) {
            send_cb_status(cb, 2 /* SESSION_END */);
            AIBinder_decStrong(cb);
        }
        return write_ok_status(out);
    }

    /* Optional extension getters: return EX_UNSUPPORTED_OPERATION so libservices.core-gnss
     * sees !status.isOk() and skips wrapping a null binder (returning OK + null crashes GnssPsdsAidl!). */
    case TX_GNSS_GET_EXT_PSDS:
    case TX_GNSS_GET_EXT_CONFIG:
    case TX_GNSS_GET_EXT_MEASUREMENT:
    case TX_GNSS_GET_EXT_POWER_IND:
    case TX_GNSS_GET_EXT_BATCHING:
    case TX_GNSS_GET_EXT_GEOFENCE:
    case TX_GNSS_GET_EXT_NAV_MSG:
    case TX_GNSS_GET_EXT_AGNSS:
    case TX_GNSS_GET_EXT_AGNSS_RIL:
    case TX_GNSS_GET_EXT_DEBUG:
    case TX_GNSS_GET_EXT_VISIBILITY:
    case TX_GNSS_GET_EXT_ANTENNA:
    case TX_GNSS_GET_EXT_MEAS_CORR:
        return write_unsupported_status(out);

    /* Control / injection no-op OK replies */
    case TX_GNSS_INJECT_TIME:
    case TX_GNSS_INJECT_BEST_LOC:
    case TX_GNSS_INJECT_LOCATION:
    case TX_GNSS_DELETE_AIDING_DATA:
    case TX_GNSS_SET_POSITION_MODE:
    case TX_GNSS_START_SV_STATUS:
    case TX_GNSS_STOP_SV_STATUS:
    case TX_GNSS_START_NMEA:
    case TX_GNSS_STOP_NMEA:
        return write_ok_status(out);

    case AIDL_TRANSACTION_GET_INTERFACE_VERSION:
        write_ok_status(out);
        return AParcel_writeInt32(out, kIGnssVerV3);

    case AIDL_TRANSACTION_GET_INTERFACE_HASH:
        write_ok_status(out);
        return AParcel_writeString(out, kIGnssHashV3, (int32_t)strlen(kIGnssHashV3));

    default:
        return STATUS_UNKNOWN_TRANSACTION;
    }
}

int openwsa_main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();

    g_cb_class = AIBinder_Class_define(
        kICbDesc, noop_on_create, noop_on_destroy, cb_noop_transact);
    AIBinder_Class* clazz = AIBinder_Class_define(
        kIGnssDesc, noop_on_create, noop_on_destroy, gnss_on_transact);
    if (!clazz) return 1;

    AIBinder* binder = AIBinder_new(clazz, NULL);
    if (!binder) return 1;
    AIBinder_markVintfStability(binder);

    if (AServiceManager_addService(binder, kIGnssInst) != STATUS_OK) {
        kmsg_log("OpenWsaGnssHal: addService FAILED\n");
        LOGE("AServiceManager_addService(%s) failed", kIGnssInst);
        return 1;
    }

    uint64_t tid = 0;
    pthread_create(&tid, NULL, udp_listener_thread, NULL);

    kmsg_log("OpenWsaGnssHal: registered android.hardware.gnss.IGnss/default OK\n");
    LOGI("OpenWSA open-source IGnss/default AIDL V3 HAL registered cleanly");
    ABinderProcess_joinThreadPool();
    return 0;
}
