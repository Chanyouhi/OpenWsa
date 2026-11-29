#pragma once

#include "DisplayHost.h"
#include "../Common/DeviceHostIpcProtocol.h"
#include "../Common/IVmSessionControl.h"

#include <Windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace openwsa::client {

// Lightweight UI-shell IPC client talking one-way event streams to OpenWsaDeviceHost.exe.
// Implements IVmSessionControl so ClientComServer & ClientMain have ZERO dependency on VmHostSession/Virtio/RCM.
class DeviceHostIpcClient final : public IVmSessionControl {
public:
    DeviceHostIpcClient() = default;
    ~DeviceHostIpcClient() override;

    DeviceHostIpcClient(const DeviceHostIpcClient&) = delete;
    DeviceHostIpcClient& operator=(const DeviceHostIpcClient&) = delete;

    // Connects to running OpenWsaDeviceHost.exe, or spawns it silently if allowSpawn == true.
    bool Connect(bool allowSpawn, void (*onSessionExited)() = nullptr) noexcept;
    void Disconnect() noexcept;

    // One-shot shutdown when UI shell is not running but OpenWsaDeviceHost.exe is alive.
    static bool SendOneShotShutdown() noexcept;
    static bool IsDeviceHostRunning() noexcept;

    // --- IVmSessionControl ---
    HRESULT StartSessionFromEnv(bool showBootSplash, void (*onExited)()) noexcept override;
    HRESULT Shutdown() noexcept override;
    HRESULT RestartSessionFromEnv(void (*onExited)()) noexcept override;
    bool ApplyDeveloperMode(bool enabled) noexcept override;
    void SetFixedFocusMode(bool independent) noexcept override;
    void LaunchUri(const std::wstring& uriOrPkg) noexcept override;
    void HotplugDisplay(uint64_t displayId, uint32_t width, uint32_t height, uint32_t dpi, bool connected) noexcept;
    bool IsRunning() const noexcept override { return connected_.load(std::memory_order_acquire) && vmRunning_.load(std::memory_order_acquire); }

    bool IsConnected() const noexcept { return connected_.load(std::memory_order_acquire); }
    DisplayHost& Display() noexcept { return displayHost_; }
    void SetThemeSink(std::function<void(bool, uint8_t, uint8_t, uint8_t)> sink) noexcept { themeSink_ = std::move(sink); }

    // Ensures DisplayHost is started locally (for instant cold-boot splash & window presentation).
    bool EnsureDisplayStarted(const LUID* preferredLuid = nullptr, uint32_t width = 0, uint32_t height = 0) noexcept;

private:
    struct OutboundMsg {
        openwsa::ipc::DhMsgType type = openwsa::ipc::DhMsgType::UiHello;
        std::vector<uint8_t> bytes;
    };

    bool SpawnDeviceHostProcess() noexcept;
    void WireDisplayCallbacks() noexcept;
    void ReaderThreadMain() noexcept;
    void SenderThreadMain() noexcept;
    void HandleInboundMessage(openwsa::ipc::DhMsgType type, const uint8_t* data, uint32_t size) noexcept;
    void EnqueueOutbound(openwsa::ipc::DhMsgType type, std::vector<uint8_t> packed, bool coalesceHover = false) noexcept;

    std::mutex connMutex_;
    HANDLE hPipe_ = INVALID_HANDLE_VALUE;
    HANDLE stopEvent_ = nullptr;
    std::atomic<bool> stop_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> vmRunning_{false};
    std::atomic<bool> shutdownRequested_{false};
    void (*onSessionExited_)() = nullptr;

    std::thread readerThread_;
    std::thread senderThread_;
    std::mutex sendMutex_;
    std::condition_variable sendCv_;
    std::deque<OutboundMsg> sendQueue_;

    std::mutex displayMutex_;
    bool displayStarted_ = false;
    DisplayHost displayHost_;
    std::function<void(bool, uint8_t, uint8_t, uint8_t)> themeSink_;
};

} // namespace openwsa::client
