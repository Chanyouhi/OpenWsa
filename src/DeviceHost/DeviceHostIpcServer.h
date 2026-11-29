#pragma once

#include "../Common/DeviceHostIpcProtocol.h"
#include "../Common/IDisplaySink.h"

#include <Windows.h>
#include <d3d11_4.h>
#include <dxgi1_5.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace openwsa::devicehost {

struct DeviceHostSessionCallbacks {
    std::function<void(bool showBootSplash, const std::wstring& launchUri)> onStartSession;
    std::function<void(const std::wstring& uri)> onLaunchUri;
    std::function<void(bool enabled)> onApplyDeveloperMode;
    std::function<void(bool independent)> onSetFixedFocusMode;
    std::function<void()> onRestartSession;
    std::function<void()> onShutdownSession;
    std::function<void(uint64_t displayId, uint32_t width, uint32_t height, uint32_t dpi, bool connected)> onHotplugDisplay;
    std::function<bool()> isVmRunning;
};

// Headless DisplaySink + zero-polling one-way Named Pipe server + 3-slot Producer VRAM Copy-Ring.
// Guarantees:
//   - gfxstream KeyedMutex Key 1 -> Key 0 is ALWAYS released locally in ~0.15ms even if UI dies or lags.
//   - ZERO per-frame ACK / ZERO periodic ping-pong polling.
//   - Instant OS kernel disconnect cleanup (ZERO zombie pipe connections).
//   - Seamless UI shell hot-reconnect (replays cached TaskWindows + latest VRAM ring frame immediately).
class DeviceHostIpcServer final : public openwsa::client::IDisplaySink {
public:
    DeviceHostIpcServer() = default;
    ~DeviceHostIpcServer() override;

    DeviceHostIpcServer(const DeviceHostIpcServer&) = delete;
    DeviceHostIpcServer& operator=(const DeviceHostIpcServer&) = delete;

    bool Start(DeviceHostSessionCallbacks sessionCbs) noexcept;
    void Stop() noexcept;

    void AttachGpu(
        ID3D11Device5* producerDevice,
        ID3D11DeviceContext4* producerContext,
        uint32_t displayWidth,
        uint32_t displayHeight) noexcept;
    void DetachGpu() noexcept;
    void PurgeDisplayCaches(uint64_t displayId) noexcept override;
    void NotifySessionExited() noexcept;
    bool IsUiConnected() const noexcept { return uiConnected_.load(std::memory_order_acquire); }

    // --- IDisplaySink ---
    void SetCallbacks(openwsa::client::DisplayCallbacks callbacks) noexcept override;
    void SetDisplayBounds(uint32_t displayWidth, uint32_t displayHeight) noexcept override;

    void CreateOrUpdateTaskWindow(
        int32_t taskId,
        uint64_t wsaDisplayId,
        int32_t left,
        int32_t top,
        int32_t right,
        int32_t bottom,
        const std::wstring& title,
        const std::string& packageName,
        bool allowShow = true) noexcept override;
    void FocusTaskWindow(int32_t taskId) noexcept override;
    void DestroyTaskWindow(int32_t taskId) noexcept override;
    void RefreshAllWindowIcons() noexcept override;
    void DestroyLayer(uint64_t layerId) noexcept override;
    void ClearLayerCaches() noexcept override;
    void ResetForGuestRestart() noexcept override;
    void SetHostClipboardText(const std::wstring& text) noexcept override;
    void SyncHostClipboardNow() noexcept override;
    void UpdateImeCursorLocation(uint64_t wsaDisplayId, float androidX, float androidY) noexcept override;

    bool PresentGskLayers(const std::vector<openwsa::client::GskLayerDesc>& layers) noexcept override;
    bool PresentPixels(
        int32_t taskId,
        int32_t width,
        int32_t height,
        int32_t format,
        int32_t stride,
        const uint8_t* pixels,
        size_t size) noexcept override;

    void StartColdBootSplash(bool resumeFromColorTiles = false) noexcept override;
    void NotifyColdBootBareReady() noexcept override;
    void StopColdBootSplash() noexcept override;
    void ClearSplashCancelSuppression() noexcept override;
    bool IsColdBootSplashActive() const noexcept override { return splashActive_.load(std::memory_order_acquire); }
    void SetFixedFocusMode(bool independent) noexcept override;

    uint64_t PresentedFrameCount() const noexcept override { return frameCount_.load(std::memory_order_acquire); }
    bool HasNonBlackFrame() const noexcept override { return nonBlackSeen_.load(std::memory_order_acquire); }

    static bool SelfTestProducerRing(ID3D11Device5* producerDevice, ID3D11DeviceContext4* producerContext) noexcept;

private:
    struct CachedSrcTex {
        uint64_t rawHandle = 0;
        ID3D11Texture2D* tex = nullptr;
        IDXGIKeyedMutex* mutex = nullptr;
        D3D11_TEXTURE2D_DESC desc{};
    };

    struct SharedRingSlot {
        ID3D11Texture2D* tex = nullptr;
        uint64_t sharedHandle = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    };

    struct LayerCopyState {
        std::vector<CachedSrcTex> srcPool;
        SharedRingSlot ring[3]{};
        uint32_t nextSlot = 0;
        uint64_t lastOutHandle = 0;
    };

    struct WindowSnapshot {
        int32_t taskId = 0;
        uint64_t wsaDisplayId = 0;
        int32_t left = 0;
        int32_t top = 0;
        int32_t right = 0;
        int32_t bottom = 0;
        std::wstring title;
        std::string packageName;
        bool allowShow = true;
    };

    struct OutboundMsg {
        openwsa::ipc::DhMsgType type = openwsa::ipc::DhMsgType::ServerHello;
        uint64_t coalesceKey = 0;
        std::vector<uint8_t> bytes;
    };

    struct RetiredRingTex {
        ID3D11Texture2D* tex = nullptr;
        uint64_t retiredTick = 0;
    };

    bool InitCopyDeviceLocked(ID3D11Device5* peerDevice) noexcept;
    void ReleaseCopyResourcesLocked() noexcept;
    void ReleaseLayerStateLocked(LayerCopyState& st) noexcept;
    void RetireRingTextureLocked(ID3D11Texture2D* tex) noexcept;
    void ReapRetiredRingTexturesLocked(bool releaseAll) noexcept;
    CachedSrcTex* ResolveSrcTexLocked(LayerCopyState& st, uint64_t rawHandle) noexcept;
    uint64_t CopyToSharedRingLocked(LayerCopyState& st, ID3D11Texture2D* srcTex, const D3D11_TEXTURE2D_DESC& desc) noexcept;

    void AcceptThreadMain() noexcept;
    void RunConnectedSession(HANDLE hPipe) noexcept;
    void SenderThreadMain(HANDLE hPipe, HANDLE connStopEvent) noexcept;
    void HandleInboundMessage(openwsa::ipc::DhMsgType type, const uint8_t* data, uint32_t size) noexcept;
    void EnqueueOutbound(openwsa::ipc::DhMsgType type, std::vector<uint8_t> packed, bool coalesceByType = false, uint64_t coalesceKey = 0) noexcept;
    void ReplayStateToNewUi() noexcept;

    static uint64_t MakeLayerKey(uint64_t displayId, uint64_t layerId) noexcept {
        return ((displayId & 0xFFFFULL) << 48) | (layerId & 0x0000FFFFFFFFFFFFULL);
    }

    static std::vector<uint8_t> BuildWindowMsg(const WindowSnapshot& ws);
    static std::vector<uint8_t> BuildPresentLayersMsg(const std::vector<openwsa::client::GskLayerDesc>& layers);

    std::atomic<bool> stop_{false};
    HANDLE stopEvent_ = nullptr;
    std::thread acceptThread_;
    std::atomic<bool> uiConnected_{false};

    // Active connection queue (coalesces PresentGskLayers so Producer never stalls)
    std::mutex sendMutex_;
    std::condition_variable sendCv_;
    std::deque<OutboundMsg> sendQueue_;
    HANDLE activeConnStopEvent_ = nullptr;

    mutable std::mutex cbMutex_;
    openwsa::client::DisplayCallbacks displayCbs_;
    DeviceHostSessionCallbacks sessionCbs_;

    // Producer D3D11 Copy-Ring (protected by gpuMutex_)
    std::mutex gpuMutex_;
    ID3D11Device5* copyDev_ = nullptr;
    ID3D11DeviceContext4* copyCtx_ = nullptr;
    LUID adapterLuid_{};
    std::unordered_map<uint64_t, LayerCopyState> layerStates_;
    std::unordered_map<uint64_t, LayerCopyState> clientTargetStates_;
    std::deque<RetiredRingTex> retiredRingTextures_;

    // Reconnect snapshot state (protected by stateMutex_)
    mutable std::mutex stateMutex_;
    std::unordered_map<int32_t, WindowSnapshot> windows_;
    std::unordered_map<uint64_t, std::vector<openwsa::client::GskLayerDesc>> lastPresentedByDisplay_;
    std::atomic<uint32_t> displayWidth_{1920};
    std::atomic<uint32_t> displayHeight_{1080};
    std::atomic<bool> splashActive_{false};
    std::atomic<bool> fixedFocusMode_{false};
    std::atomic<uint64_t> frameCount_{0};
    std::atomic<bool> nonBlackSeen_{false};
};

} // namespace openwsa::devicehost
