/*
 * OpenWSA Bionic Minimal CRT & libbinder_ndk C ABI Header
 * Clean-room open-source header for compiling Android 15 x86_64 HALs with clang + ld.lld.
 */
#ifndef OPENWSA_BIONIC_CRT_H
#define OPENWSA_BIONIC_CRT_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* ---- Android Bionic libc / liblog minimal declarations ---- */
extern int __android_log_print(int prio, const char* tag, const char* fmt, ...);
#define ANDROID_LOG_DEBUG 3
#define ANDROID_LOG_INFO  4
#define ANDROID_LOG_WARN  5
#define ANDROID_LOG_ERROR 6

/* ---- libbinder_ndk.so stable C ABI (NDK API 29-35) ---- */
typedef struct AIBinder AIBinder;
typedef struct AIBinder_Class AIBinder_Class;
typedef struct AParcel AParcel;
typedef struct AStatus AStatus;
typedef int32_t binder_status_t;
typedef uint32_t transaction_code_t;
typedef uint32_t binder_flags_t;

#define STATUS_OK                 0
#define STATUS_UNKNOWN_TRANSACTION (-2)
#define STATUS_BAD_VALUE          (-22)
#define STATUS_FAILED_TRANSACTION (-2147483646)

#define FIRST_CALL_TRANSACTION    0x00000001u
#define LAST_CALL_TRANSACTION     0x00ffffffu
#define FLAG_ONEWAY               0x00000001u

/* Standard AIDL reserved meta-transaction codes */
#define AIDL_TRANSACTION_GET_INTERFACE_VERSION (FIRST_CALL_TRANSACTION + 16777214u) /* 0x00ffffff */
#define AIDL_TRANSACTION_GET_INTERFACE_HASH    (FIRST_CALL_TRANSACTION + 16777213u) /* 0x00fffffe */

#define EX_NONE                  0
#define EX_SECURITY             -1
#define EX_BAD_PARCELABLE       -2
#define EX_ILLEGAL_ARGUMENT     -3
#define EX_NULL_POINTER         -4
#define EX_ILLEGAL_STATE        -5
#define EX_UNSUPPORTED_OPERATION -7
#define EX_SERVICE_SPECIFIC     -8

typedef void* (*AIBinder_Class_onCreate)(void* args);
typedef void  (*AIBinder_Class_onDestroy)(void* userData);
typedef binder_status_t (*AIBinder_Class_onTransact)(
    AIBinder* binder, transaction_code_t code, const AParcel* in, AParcel* out);

extern AIBinder_Class* AIBinder_Class_define(
    const char* interfaceDescriptor,
    AIBinder_Class_onCreate onCreate,
    AIBinder_Class_onDestroy onDestroy,
    AIBinder_Class_onTransact onTransact);
extern void AIBinder_Class_setTransactionCodeToFunctionNameMap(
    AIBinder_Class* clazz, const char* (*map)(transaction_code_t));
extern void AIBinder_markVintfStability(AIBinder* binder);
extern bool AIBinder_associateClass(AIBinder* binder, const AIBinder_Class* clazz);
extern AIBinder* AIBinder_new(const AIBinder_Class* clazz, void* args);
extern void* AIBinder_getUserData(AIBinder* binder);
extern void AIBinder_incStrong(AIBinder* binder);
extern void AIBinder_decStrong(AIBinder* binder);
extern bool AIBinder_isAlive(const AIBinder* binder);
extern binder_status_t AIBinder_prepareTransaction(AIBinder* binder, AParcel** in);
extern binder_status_t AIBinder_transact(
    AIBinder* binder, transaction_code_t code, AParcel** in, AParcel** out, binder_flags_t flags);

extern binder_status_t AServiceManager_addService(AIBinder* binder, const char* instance);
extern bool ABinderProcess_setThreadPoolMaxThreadCount(uint32_t numThreads);
extern void ABinderProcess_startThreadPool(void);
extern void ABinderProcess_joinThreadPool(void);

extern AStatus* AStatus_newOk(void);
extern AStatus* AStatus_fromExceptionCode(int32_t exception);
extern AStatus* AStatus_fromServiceSpecificError(int32_t serviceSpecific);
extern AStatus* AStatus_fromStatus(binder_status_t status);
extern void AStatus_delete(AStatus* status);

typedef bool (*AParcel_stringAllocator)(void* stringData, int32_t length, char** buffer);
typedef bool (*AParcel_byteArrayAllocator)(void* arrayData, int32_t length, int8_t** outBuffer);

extern binder_status_t AParcel_writeStatusHeader(AParcel* parcel, const AStatus* status);
extern binder_status_t AParcel_readStatusHeader(const AParcel* parcel, AStatus** status);
extern binder_status_t AParcel_writeInt32(AParcel* parcel, int32_t value);
extern binder_status_t AParcel_readInt32(const AParcel* parcel, int32_t* value);
extern binder_status_t AParcel_writeInt64(AParcel* parcel, int64_t value);
extern binder_status_t AParcel_readInt64(const AParcel* parcel, int64_t* value);
extern binder_status_t AParcel_writeBool(AParcel* parcel, bool value);
extern binder_status_t AParcel_readBool(const AParcel* parcel, bool* value);
extern binder_status_t AParcel_writeFloat(AParcel* parcel, float value);
extern binder_status_t AParcel_readFloat(const AParcel* parcel, float* value);
extern binder_status_t AParcel_writeDouble(AParcel* parcel, double value);
extern binder_status_t AParcel_readDouble(const AParcel* parcel, double* value);
extern binder_status_t AParcel_writeString(AParcel* parcel, const char* string, int32_t length);
extern binder_status_t AParcel_readString(const AParcel* parcel, void* stringData, AParcel_stringAllocator allocator);
extern binder_status_t AParcel_writeByteArray(AParcel* parcel, const int8_t* arrayData, int32_t length);
extern binder_status_t AParcel_readByteArray(const AParcel* parcel, void* arrayData, AParcel_byteArrayAllocator allocator);
extern binder_status_t AParcel_writeParcelFileDescriptor(AParcel* parcel, int fd);
extern binder_status_t AParcel_readParcelFileDescriptor(const AParcel* parcel, int* fd);
extern binder_status_t AParcel_writeStrongBinder(AParcel* parcel, AIBinder* binder);
extern binder_status_t AParcel_readStrongBinder(const AParcel* parcel, AIBinder** binder);
extern int32_t AParcel_getDataPosition(const AParcel* parcel);
extern binder_status_t AParcel_setDataPosition(const AParcel* parcel, int32_t position);
extern void AParcel_delete(AParcel* parcel);

/* ---- Minimal Bionic _start trampoline for PIE executables ---- */
#ifdef OPENWSA_DEFINE_BIONIC_START
struct openwsa_libc_structors {
    void (*preinit_array)(void);
    void (*init_array)(void);
    void (*fini_array)(void);
};
extern void __libc_init(
    void* raw_args,
    void (*onexit)(void),
    int (*slingshot)(int, char**, char**),
    const struct openwsa_libc_structors* structors);

int openwsa_main(int argc, char** argv);

__attribute__((used)) static int openwsa_bionic_slingshot(int argc, char** argv, char** envp) {
    (void)envp;
    return openwsa_main(argc, argv);
}

__attribute__((naked)) void _start(void) {
    __asm__ volatile(
        "movq %rsp, %rdi\n"
        "xorq %rsi, %rsi\n"
        "leaq openwsa_bionic_slingshot(%rip), %rdx\n"
        "leaq 1f(%rip), %rcx\n"
        "call __libc_init@PLT\n"
        ".section .rodata\n"
        "1: .quad 0, 0, 0\n"
        ".text\n"
    );
}
#endif /* OPENWSA_DEFINE_BIONIC_START */

#endif /* OPENWSA_BIONIC_CRT_H */
