#pragma once

#include <Windows.h>
#include <Unknwn.h>
#include <OleAuto.h>
#include <cstdint>

namespace openwsa::service {

// Server & interface GUIDs matching WSA AppxManifest.xml and WsaProxy.dll

// {D738F5F3-7527-4DD6-BA47-D75688104C46}
inline constexpr CLSID kClsidWsaServer = {
    0xD738F5F3, 0x7527, 0x4DD6, {0xBA, 0x47, 0xD7, 0x56, 0x88, 0x10, 0x4C, 0x46}
};

// {02754A08-9A4F-48DA-8209-51238D00278A}
inline constexpr IID kIidIWsaService = {
    0x02754A08, 0x9A4F, 0x48DA, {0x82, 0x09, 0x51, 0x23, 0x8D, 0x00, 0x27, 0x8A}
};

// {04A4E322-4148-44AF-9053-A7BEDD09178C}
inline constexpr IID kIidIVirtualMachine = {
    0x04A4E322, 0x4148, 0x44AF, {0x90, 0x53, 0xA7, 0xBE, 0xDD, 0x09, 0x17, 0x8C}
};

// {6A0E8133-9C70-4193-821F-A6FF231D5665}
inline constexpr IID kIidIVirtualMachineCallbacks = {
    0x6A0E8133, 0x9C70, 0x4193, {0x82, 0x1F, 0xA6, 0xFF, 0x23, 0x1D, 0x56, 0x65}
};

struct __declspec(uuid("6A0E8133-9C70-4193-821F-A6FF231D5665"))
    IVirtualMachineCallbacks : public IUnknown {
    virtual HRESULT __stdcall OnMachineEvent() = 0; // slot 3
};

struct __declspec(uuid("04A4E322-4148-44AF-9053-A7BEDD09178C"))
    IVirtualMachine : public IUnknown {
    virtual HRESULT __stdcall GetId(GUID* id) = 0;                       // slot 3
    virtual HRESULT __stdcall GetGuestIpAddress(BSTR* ipAddress) = 0;    // slot 4
    virtual HRESULT __stdcall GetHostIpAddress(BSTR* ipAddress) = 0;     // slot 5
    virtual HRESULT __stdcall GetNetworkModeFlag(LONG* state) = 0;       // slot 6
    virtual HRESULT __stdcall Terminate() = 0;                           // slot 7
    virtual HRESULT __stdcall StopDiagnostics() = 0;                     // slot 8
    virtual HRESULT __stdcall GetDmesgFailureResult(LONG* result) = 0;   // slot 9
};

struct __declspec(uuid("02754A08-9A4F-48DA-8209-51238D00278A"))
    IWsaService : public IUnknown {
    virtual HRESULT __stdcall StartVirtualMachine(
        uint64_t memorySizeBytes,                // p0
        const wchar_t* diagnosticsPath,          // p1 (LocalState\diagnostics)
        uint32_t fstabVersion,                   // p2 (1 or 2)
        const wchar_t* userdataVhdxPath,         // p3
        const wchar_t* metadataVhdxPath,         // p4
        const wchar_t* displayName,              // p5
        uint8_t optionalDiagnosticDataEnabled,   // p6
        uint8_t saveOptionalDiagnosticData,      // p7
        uint8_t localNetworkAccessEnabled,       // p8
        uint32_t lcdDensity,                     // p9
        const wchar_t* sharedTmpPath,            // p10
        const wchar_t* windowsUserPath,          // p11
        const wchar_t* sharedAnrPath,            // p12
        const wchar_t* sharedTombstonePath,      // p13
        uint8_t kgdbEnabled,                     // p14
        uint32_t kgdbPort,                       // p15
        uint8_t kgdbWaitEnabled,                 // p16
        IVirtualMachineCallbacks* callbacks,     // p17
        IVirtualMachine** vmOut) = 0;            // p18

    virtual HRESULT __stdcall SetOptionalDiagnosticDataEnabled(uint8_t enabled) = 0;     // slot 4
    virtual HRESULT __stdcall SetSaveOptionalDiagnosticDataEnabled(uint8_t enabled) = 0; // slot 5
    virtual HRESULT __stdcall FlushDiagnostics() = 0;                                    // slot 6
};

} // namespace openwsa::service
