#pragma once

#include "WslCoreAbi.h"

#include <Windows.h>
#include <cstring>
#include <string>

namespace openwsa::service {

enum class VmBackendKind {
    WslCore,
    DirectHcs,
};

// Allocates a NUL-terminated wide string on the process heap matching the
// WslCoreNetworkInfo ownership contract (freed via HeapFree(GetProcessHeap(), ...)).
inline wchar_t* AllocProcessHeapWString(const std::wstring& value) noexcept {
    const size_t bytes = (value.size() + 1) * sizeof(wchar_t);
    auto* buf = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), 0, bytes));
    if (!buf) {
        return nullptr;
    }
    std::memcpy(buf, value.c_str(), bytes);
    return buf;
}

inline void FreeWslCoreNetworkInfo(WslCoreNetworkInfo& info) noexcept {
    if (info.guestIpAddress) {
        HeapFree(GetProcessHeap(), 0, info.guestIpAddress);
        info.guestIpAddress = nullptr;
    }
    if (info.hostIpAddress) {
        HeapFree(GetProcessHeap(), 0, info.hostIpAddress);
        info.hostIpAddress = nullptr;
    }
    if (info.dnsOrMacString) {
        HeapFree(GetProcessHeap(), 0, info.dnsOrMacString);
        info.dnsOrMacString = nullptr;
    }
    info.networkModeFlag = 0;
}

// Abstract runtime backend shared by legacy WslCoreHost (wslcore.dll)
// and OpenWSA's native HcsVmHost (computecore.dll + computenetwork.dll).
class IVmRuntimeHost {
public:
    virtual ~IVmRuntimeHost() = default;

    virtual VmBackendKind BackendKind() const noexcept = 0;
    virtual const wchar_t* BackendName() const noexcept = 0;
    virtual bool IsReady() const noexcept = 0;
    virtual std::wstring PackageRoot() const = 0;

    virtual HRESULT CreateVm(
        HANDLE userToken,
        HANDLE hostProcess,
        const WslCoreCreateVmOptions* options,
        GUID* outVmId,
        WslCoreNetworkInfo* outNetworkInfo) const = 0;

    virtual HRESULT TerminateVm(const GUID* vmId) const = 0;
    virtual HRESULT NotifyPreferredInterfaceStateUpdated() const = 0;
};

} // namespace openwsa::service
