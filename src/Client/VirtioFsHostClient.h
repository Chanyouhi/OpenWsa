#pragma once

#include "VirtioGpuDevice.h"
#include "../Service/HdvDeviceHost.h"
#include "../Service/VirtioFsEngine.h"
#include "../Service/VirtioPciTransport.h"

#include <Windows.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace openwsa::client {

// Unified in-process user-session OpenWSA Virtio Device Host (Phase 2 — Option A + Option C probe).
// Eliminates BOTH closed-source wsldevicehost.dll AND the Phase 1 `--virtiofs-host` child process:
//   - Runs a single background pipe server inside WsaClient.exe on \\.\pipe\OpenWsaVirtioHost_s<sessionId>.
//   - Obtains ONE clean HDV_HOST (probing public HcsOpenComputeSystem + HdvInitializeDeviceHost first
//     as Option C1 verification, falling back seamlessly to HdvInitializeDeviceHostForProxy).
//   - Hosts BOTH OpenWsaVirtioGpu (0x1AF4/0x1050, BAR4 4GiB) AND all 5 OpenWsaVirtioFs + DAX shares
//     on the exact same HDV_HOST in the interactive user session with zero DCOM / CLSID activation.
class VirtioFsHostClient final {
public:
    VirtioFsHostClient() = default;
    ~VirtioFsHostClient();

    VirtioFsHostClient(const VirtioFsHostClient&) = delete;
    VirtioFsHostClient& operator=(const VirtioFsHostClient&) = delete;

    // Starts the unified in-process pipe listener hosting OpenWsaVirtioGpu + OpenWsaVirtioFs.
    bool Start(VirtioGpuDevice* gpuDevice = nullptr) noexcept;
    void Stop() noexcept;

    // Legacy CLI stub (Phase 1 helper process is no longer needed in Phase 2).
    int RunDedicatedServer(DWORD /*parentPid*/) noexcept { return 0; }

private:
    struct HostedVirtioFs {
        std::unique_ptr<openwsa::service::VirtioFsEngine> engine;
        std::unique_ptr<openwsa::service::VirtioPciTransport> transport;
    };

    void ServerThreadMain() noexcept;
    void HandlePipeClient(HANDLE pipe) noexcept;
    void TeardownDevicesLocked() noexcept;

    VirtioGpuDevice* gpuDevice_ = nullptr;
    HANDLE stopEvent_ = nullptr;
    std::atomic<bool> running_{false};
    std::thread serverThread_;

    openwsa::service::HdvDeviceHostApi hdv_;
    mutable std::mutex mutex_;
    HCS_SYSTEM publicHcsSys_ = nullptr;
    HMODULE computeCoreMod_ = nullptr;
    HDV_HOST hdvHost_ = nullptr;
    IUnknown* devHostProxy_ = nullptr;
    IUnknown* devHostExtProxy_ = nullptr;
    std::unique_ptr<openwsa::service::VirtioPciTransport> gpuTransport_;
    std::vector<HostedVirtioFs> devices_;
};

} // namespace openwsa::client
