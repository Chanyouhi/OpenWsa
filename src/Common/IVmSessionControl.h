#pragma once

#include <Windows.h>
#include <string>

namespace openwsa::client {

// Minimal control interface consumed by ClientComServer (IWsaClient / IWsaSession).
// Implemented by VmHostSession (in OpenWsaDeviceHost.exe) and DeviceHostIpcClient (in WsaClient.exe).
class IVmSessionControl {
public:
    virtual ~IVmSessionControl() = default;

    virtual HRESULT StartSessionFromEnv(bool showBootSplash, void (*onExited)()) noexcept = 0;
    virtual HRESULT Shutdown() noexcept = 0;
    virtual HRESULT RestartSessionFromEnv(void (*onExited)()) noexcept = 0;
    virtual bool ApplyDeveloperMode(bool enabled) noexcept = 0;
    virtual void SetFixedFocusMode(bool independent) noexcept = 0;
    virtual void LaunchUri(const std::wstring& uriOrPkg) noexcept = 0;
    virtual bool IsRunning() const noexcept = 0;
};

} // namespace openwsa::client
