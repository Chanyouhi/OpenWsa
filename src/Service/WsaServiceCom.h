#pragma once

#include "IVmRuntimeHost.h"
#include "WsaServiceInterfaces.h"

#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <memory>

namespace openwsa::service {

struct VmExitContext;

class OpenWsaVirtualMachine final : public IVirtualMachine {
public:
    OpenWsaVirtualMachine(
        const IVmRuntimeHost* runtimeHost,
        const GUID& vmId,
        const WslCoreNetworkInfo& networkInfo,
        VmExitContext* exitContext) noexcept;
    ~OpenWsaVirtualMachine();

    OpenWsaVirtualMachine(const OpenWsaVirtualMachine&) = delete;
    OpenWsaVirtualMachine& operator=(const OpenWsaVirtualMachine&) = delete;

    // IUnknown
    HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override;
    ULONG __stdcall AddRef() override;
    ULONG __stdcall Release() override;

    // IVirtualMachine
    HRESULT __stdcall GetId(GUID* id) override;
    HRESULT __stdcall GetGuestIpAddress(BSTR* ipAddress) override;
    HRESULT __stdcall GetHostIpAddress(BSTR* ipAddress) override;
    HRESULT __stdcall GetNetworkModeFlag(LONG* state) override;
    HRESULT __stdcall Terminate() override;
    HRESULT __stdcall StopDiagnostics() override;
    HRESULT __stdcall GetDmesgFailureResult(LONG* result) override;

private:
    std::atomic<ULONG> refCount_{1};
    const IVmRuntimeHost* runtimeHost_ = nullptr;
    GUID vmId_{};
    WslCoreNetworkInfo networkInfo_{};
    VmExitContext* exitContext_ = nullptr;
    std::atomic<bool> terminated_{false};
};

class OpenWsaServiceImpl final : public IWsaService {
public:
    explicit OpenWsaServiceImpl(const IVmRuntimeHost* runtimeHost) noexcept;
    ~OpenWsaServiceImpl();

    OpenWsaServiceImpl(const OpenWsaServiceImpl&) = delete;
    OpenWsaServiceImpl& operator=(const OpenWsaServiceImpl&) = delete;

    // IUnknown
    HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override;
    ULONG __stdcall AddRef() override;
    ULONG __stdcall Release() override;

    // IWsaService
    HRESULT __stdcall StartVirtualMachine(
        uint64_t memorySizeBytes,
        const wchar_t* diagnosticsPath,
        uint32_t fstabVersion,
        const wchar_t* userdataVhdxPath,
        const wchar_t* metadataVhdxPath,
        const wchar_t* displayName,
        uint8_t optionalDiagnosticDataEnabled,
        uint8_t saveOptionalDiagnosticData,
        uint8_t localNetworkAccessEnabled,
        uint32_t lcdDensity,
        const wchar_t* sharedTmpPath,
        const wchar_t* windowsUserPath,
        const wchar_t* sharedAnrPath,
        const wchar_t* sharedTombstonePath,
        uint8_t kgdbEnabled,
        uint32_t kgdbPort,
        uint8_t kgdbWaitEnabled,
        IVirtualMachineCallbacks* callbacks,
        IVirtualMachine** vmOut) override;

    HRESULT __stdcall SetOptionalDiagnosticDataEnabled(uint8_t enabled) override;
    HRESULT __stdcall SetSaveOptionalDiagnosticDataEnabled(uint8_t enabled) override;
    HRESULT __stdcall FlushDiagnostics() override;

private:
    std::atomic<ULONG> refCount_{1};
    const IVmRuntimeHost* runtimeHost_ = nullptr;
    std::atomic<bool> optionalDiagEnabled_{false};
    std::atomic<bool> saveOptionalDiagEnabled_{false};
};

class WsaServiceClassFactory final : public IClassFactory {
public:
    explicit WsaServiceClassFactory(const IVmRuntimeHost* runtimeHost) noexcept;
    ~WsaServiceClassFactory() = default;

    WsaServiceClassFactory(const WsaServiceClassFactory&) = delete;
    WsaServiceClassFactory& operator=(const WsaServiceClassFactory&) = delete;

    // IUnknown
    HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override;
    ULONG __stdcall AddRef() override;
    ULONG __stdcall Release() override;

    // IClassFactory
    HRESULT __stdcall CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override;
    HRESULT __stdcall LockServer(BOOL fLock) override;

private:
    std::atomic<ULONG> refCount_{1};
    const IVmRuntimeHost* runtimeHost_ = nullptr;
};

void SetServiceStopCallback(void (*callback)()) noexcept;
void AddRefServiceProcess() noexcept;
void ReleaseServiceProcess() noexcept;
class VmEventServer;
void SetVmEventServer(VmEventServer* server) noexcept;
void LogServiceMessage(const wchar_t* format, ...);

} // namespace openwsa::service
