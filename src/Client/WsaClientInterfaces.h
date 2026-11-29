#pragma once

#include <Windows.h>
#include <Unknwn.h>
#include <OleAuto.h>
#include <cstdint>

namespace openwsa::client {

// CLSIDs registered in WSA AppxManifest.xml
// {286DD941-F692-41ED-A20D-8E8AA9181B10}
inline constexpr CLSID kClsidWsaClient = {
    0x286DD941, 0xF692, 0x41ED, {0xA2, 0x0D, 0x8E, 0x8A, 0xA9, 0x18, 0x1B, 0x10}
};

// {E04AE257-E3B5-4A50-830F-7CFB124A8661}
inline constexpr CLSID kClsidWsaClientBindOnly = {
    0xE04AE257, 0xE3B5, 0x4A50, {0x83, 0x0F, 0x7C, 0xFB, 0x12, 0x4A, 0x86, 0x61}
};

// {BAF81707-7A8C-4A96-8B01-A9F16E444905}
inline constexpr CLSID kClsidWsaSession = {
    0xBAF81707, 0x7A8C, 0x4A96, {0x8B, 0x01, 0xA9, 0xF1, 0x6E, 0x44, 0x49, 0x05}
};

// {A09CE5A1-6194-4387-A6F1-FA4FD1C93AF0}
inline constexpr CLSID kClsidWsaTestHooks = {
    0xA09CE5A1, 0x6194, 0x4387, {0xA6, 0xF1, 0xFA, 0x4F, 0xD1, 0xC9, 0x3A, 0xF0}
};

// IIDs matching WsaProxy.dll MIDL proxy/stub metadata (docs/T1_COM_PROTOCOL.md)
// {BC35C837-7915-45DE-AC1B-7A743AAD7188}
inline constexpr IID kIidIWsaClient = {
    0xBC35C837, 0x7915, 0x45DE, {0xAC, 0x1B, 0x7A, 0x74, 0x3A, 0xAD, 0x71, 0x88}
};

// {D5873B8F-2048-4877-83A2-473DBA08ABD2}
inline constexpr IID kIidIWsaSession = {
    0xD5873B8F, 0x2048, 0x4877, {0x83, 0xA2, 0x47, 0x3D, 0xBA, 0x08, 0xAB, 0xD2}
};

// {A2FD4EB6-587F-4646-A548-E245BDDF6FEB}
inline constexpr IID kIidIWsaSessionCallbacks = {
    0xA2FD4EB6, 0x587F, 0x4646, {0xA5, 0x48, 0xE2, 0x45, 0xBD, 0xDF, 0x6F, 0xEB}
};

// {E080792C-6458-49A4-AA35-D77EE2C6B1C9}
inline constexpr IID kIidIWsaTestHooks = {
    0xE080792C, 0x6458, 0x49A4, {0xAA, 0x35, 0xD7, 0x7E, 0xE2, 0xC6, 0xB1, 0xC9}
};

struct __declspec(uuid("A2FD4EB6-587F-4646-A548-E245BDDF6FEB"))
    IWsaSessionCallbacks : public IUnknown {
    virtual HRESULT __stdcall OnSessionEvent() = 0;                                    // slot 3
    virtual HRESULT __stdcall OnMessage(BSTR message) = 0;                             // slot 4
    virtual HRESULT __stdcall OnMessageWithWindow(BSTR message, HWND hwnd, LONG code) = 0; // slot 5
};

struct __declspec(uuid("BC35C837-7915-45DE-AC1B-7A743AAD7188"))
    IWsaClient : public IUnknown {
    virtual HRESULT __stdcall LaunchApplication(BSTR uri) = 0;                         // slot 3
    virtual HRESULT __stdcall StartVM() = 0;                                           // slot 4
    virtual HRESULT __stdcall GetVMName(BSTR* name) = 0;                               // slot 5
    virtual HRESULT __stdcall TerminateVM() = 0;                                       // slot 6
    virtual HRESULT __stdcall Restart() = 0;                                           // slot 7
    virtual HRESULT __stdcall ApplySaveOptionalDiagnosticDataSetting() = 0;            // slot 8
    virtual HRESULT __stdcall GetSession() = 0;                                        // slot 9
    virtual HRESULT __stdcall ApplyOptionalDiagnosticDataSetting() = 0;                // slot 10
    virtual HRESULT __stdcall ApplyDeveloperModeSettings() = 0;                        // slot 11
    virtual HRESULT __stdcall SetFocusedWindow(BSTR windowName) = 0;                   // slot 12
    virtual HRESULT __stdcall ClearFocusedWindow() = 0;                                // slot 13
};

struct __declspec(uuid("D5873B8F-2048-4877-83A2-473DBA08ABD2"))
    IWsaSession : public IUnknown {
    virtual HRESULT __stdcall GetState(int32_t* state) = 0;                            // slot 3
    virtual HRESULT __stdcall GetVmId(LONG* id) = 0;                                   // slot 4
    virtual HRESULT __stdcall SetAdbPort(LONG port) = 0;                               // slot 5
    virtual HRESULT __stdcall OpenDeveloperSettings() = 0;                             // slot 6
    virtual HRESULT __stdcall GetDeveloperModeEnabled(LONG* enabled) = 0;              // slot 7
    virtual HRESULT __stdcall RegisterSessionCallbacks(IWsaSessionCallbacks* cb) = 0;  // slot 8
    virtual HRESULT __stdcall LaunchApp(BSTR app, LONG a, LONG b, LONG c, LONG d) = 0; // slot 9
    virtual HRESULT __stdcall OpenUrl(BSTR uri) = 0;                                   // slot 10
    virtual HRESULT __stdcall SetStayAwakeEnabled(LONG enabled) = 0;                   // slot 11
    virtual HRESULT __stdcall SetFixedFocusMode(int32_t mode) = 0;                     // slot 12
    virtual HRESULT __stdcall SetVMLifeCycleMode(int32_t mode) = 0;                    // slot 13
    virtual HRESULT __stdcall Close() = 0;                                             // slot 14
};

struct __declspec(uuid("E080792C-6458-49A4-AA35-D77EE2C6B1C9"))
    IWsaTestHooks : public IUnknown {
    virtual HRESULT __stdcall RunTestHook() = 0;                                       // slot 3
};

// CLSID_VirtioGpuDevice registered in AppxManifest.xml and CoRegisterClassObject
// {A6727475-2A07-4ACC-9FA6-58347FDF7A37}
inline constexpr CLSID kClsidVirtioGpuDevice = {
    0xA6727475, 0x2A07, 0x4ACC, {0x9F, 0xA6, 0x58, 0x34, 0x7F, 0xDF, 0x7A, 0x37}
};

// Interface queried from wsldevicehost!CreateVirtioDeviceInstance for guest memory translation/mapping
// {FD04AECE-1DA7-40A0-98FD-FCECB88D8ECD}
struct __declspec(uuid("FD04AECE-1DA7-40A0-98FD-FCECB88D8ECD"))
    IWslVirtioPluginHost : public IUnknown {
    virtual HRESULT __stdcall TranslateGuestMemory(
        const GUID* deviceId,
        uint64_t guestPhysicalAddress,
        uint32_t size,
        uint8_t writable,
        void** outHostAddress) = 0;                                                    // slot 3 (+0x18)
    virtual HRESULT __stdcall UntranslateGuestMemory(void* hostAddress) = 0;           // slot 4 (+0x20)
    virtual HRESULT __stdcall MapSectionToGuest(
        const GUID* deviceId,
        uint64_t guestPhysicalAddress,
        HANDLE sectionHandle,
        uint64_t sectionOffset,
        uint64_t pageCount,
        uint8_t writable) = 0;                                                         // slot 5 (+0x28)
    virtual HRESULT __stdcall UnmapSectionFromGuest(
        const GUID* deviceId,
        uint64_t guestPhysicalAddress,
        uint64_t pageCount) = 0;                                                       // slot 6 (+0x30)
};

inline constexpr IID kIidIWslVirtioPluginHost = __uuidof(IWslVirtioPluginHost);

} // namespace openwsa::client
