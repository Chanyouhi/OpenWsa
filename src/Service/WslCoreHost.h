#pragma once

#include "IVmRuntimeHost.h"
#include "WslCoreAbi.h"
#include <string>

namespace openwsa::service {

class WslCoreHost final : public IVmRuntimeHost {
public:
    WslCoreHost() = default;
    ~WslCoreHost() override;

    WslCoreHost(const WslCoreHost&) = delete;
    WslCoreHost& operator=(const WslCoreHost&) = delete;

    // Loads wslcore.dll with LOAD_WITH_ALTERED_SEARCH_PATH so sibling runtime DLLs and
    // dirname(wslcore.dll)\Tools\ kernel assets resolve properly.
    HRESULT Initialize(const wchar_t* wslCorePath, std::wstring* errorDetail = nullptr);
    void Unload();

    bool IsLoaded() const noexcept { return m_module != nullptr; }
    const std::wstring& LoadedPath() const noexcept { return m_loadedPath; }

    // IVmRuntimeHost
    VmBackendKind BackendKind() const noexcept override { return VmBackendKind::WslCore; }
    const wchar_t* BackendName() const noexcept override { return L"WslCore (wslcore.dll)"; }
    bool IsReady() const noexcept override { return IsLoaded(); }
    std::wstring PackageRoot() const override;

    HRESULT CreateVm(
        HANDLE userToken,
        HANDLE hostProcess,
        const WslCoreCreateVmOptions* options,
        GUID* outVmId,
        WslCoreNetworkInfo* outNetworkInfo) const override;

    HRESULT TerminateVm(const GUID* vmId) const override;
    HRESULT NotifyPreferredInterfaceStateUpdated() const override;

    static void FreeNetworkInfo(WslCoreNetworkInfo& info) noexcept;

private:
    HMODULE m_module = nullptr;
    std::wstring m_loadedPath;
    PfnWslCoreCreateVm m_createVm = nullptr;
    PfnWslCoreTerminateVm m_terminateVm = nullptr;
    PfnWslCoreClientPreferredInterfaceStateUpdated m_interfaceUpdated = nullptr;
};

} // namespace openwsa::service
