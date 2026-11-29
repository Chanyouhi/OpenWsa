#pragma once

#include "../Common/IVmSessionControl.h"
#include "WsaClientInterfaces.h"

#include <Windows.h>
#include <atomic>
#include <functional>
#include <vector>

namespace openwsa::client {

class ClientComServer final {
public:
    ClientComServer(IVmSessionControl* session, void (*stopCallback)()) noexcept;
    ~ClientComServer();

    ClientComServer(const ClientComServer&) = delete;
    ClientComServer& operator=(const ClientComServer&) = delete;

    HRESULT RegisterAll() noexcept;
    void RevokeAll() noexcept;

    void NotifyServerAddRef() noexcept;
    void NotifyServerRelease() noexcept;
    void RequestStop() noexcept;

    void SetLifeCycleCallback(std::function<void(int32_t)> cb) noexcept { lifeCycleCb_ = std::move(cb); }
    void NotifyLifeCycleMode(int32_t mode) noexcept { if (lifeCycleCb_) lifeCycleCb_(mode); }

    IVmSessionControl* Session() const noexcept { return session_; }
    void (*StopCallback() const noexcept)() { return stopCallback_; }

private:
    IVmSessionControl* session_ = nullptr;
    void (*stopCallback_)() = nullptr;
    std::function<void(int32_t)> lifeCycleCb_;
    std::vector<DWORD> cookies_;
    bool serverLockHeld_ = false;
};

} // namespace openwsa::client
