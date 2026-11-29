#pragma once

#include "BootSplashWindow.h"
#include "OpenWsaTsfTextStore.h"
#include "../Common/IDisplaySink.h"

#include <Windows.h>
#include <d3d11_4.h>
#include <dcomp.h>
#include <dxgi1_5.h>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace openwsa::client {

class DisplayHost final : public IDisplaySink {
public:
    DisplayHost() = default;
    ~DisplayHost() override;

    DisplayHost(const DisplayHost&) = delete;
    DisplayHost& operator=(const DisplayHost&) = delete;

    bool Start(
        ID3D11Device5* device,
        ID3D11DeviceContext4* context,
        uint32_t displayWidth = 1920,
        uint32_t displayHeight = 1080) noexcept;
    // Standalone Consumer start for lightweight UI shell (creates own D3D11 device on matching adapter LUID).
    bool StartStandalone(
        const LUID* preferredAdapterLuid = nullptr,
        uint32_t displayWidth = 1920,
        uint32_t displayHeight = 1080) noexcept;
    void Stop() noexcept;

    void SetCallbacks(DisplayCallbacks callbacks) noexcept override;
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
    void PurgeDisplayCaches(uint64_t displayId) noexcept override;
    void ResetForGuestRestart() noexcept override;
    void SetHostClipboardText(const std::wstring& text) noexcept override;
    void SyncHostClipboardNow() noexcept override;
    void UpdateImeCursorLocation(uint64_t wsaDisplayId, float androidX, float androidY) noexcept override;

    bool PresentGskLayers(const std::vector<GskLayerDesc>& layers) noexcept override;
    static bool SelfTestMultiLayerStress(ID3D11Device5* device, ID3D11DeviceContext4* context) noexcept;
    bool PresentPixels(
        int32_t taskId,
        int32_t width,
        int32_t height,
        int32_t format,
        int32_t stride,
        const uint8_t* pixels,
        size_t size) noexcept override;

    // Single-HWND Cold-Boot Splash & In-Place Native Adoption (zero overlapping windows!):
    void StartColdBootSplash(bool resumeFromColorTiles = false) noexcept override;
    void NotifyColdBootBareReady() noexcept override;
    void StopColdBootSplash() noexcept override;
    void ClearSplashCancelSuppression() noexcept override;
    bool IsColdBootSplashActive() const noexcept override { return splashActive_.load(std::memory_order_acquire); }
    void SetFixedFocusMode(bool independent) noexcept override;
    bool IsFixedFocusMode() const noexcept { return fixedFocusMode_.load(std::memory_order_acquire); }

    uint64_t PresentedFrameCount() const noexcept override { return frameCount_.load(std::memory_order_acquire); }
    uint32_t LastWidth() const noexcept { return lastWidth_.load(std::memory_order_acquire); }
    uint32_t LastHeight() const noexcept { return lastHeight_.load(std::memory_order_acquire); }
    bool HasNonBlackFrame() const noexcept override { return nonBlackSeen_.load(std::memory_order_acquire); }
    uint32_t ShownWindowCount() const noexcept { return shownWindowCount_.load(std::memory_order_acquire); }
    size_t ActiveWindowCount() const noexcept;
    size_t OpenAppWindowCount() const noexcept;
    void ConfigureKeyguardWindowCallbacks(
        std::function<void()> onAllAppWindowsClosedFn,
        std::function<void()> onKeyguardClosedFn) noexcept;
    void ConfigureKeyguardInputCallbacks(
        std::function<void(int, float, float)> onKeyguardPtrFn,
        std::function<void(uint32_t, uint32_t)> onKeyguardKeyFn) noexcept;
    // Immediately detach Keyguard task on unlock: if expectApp==true, adopt its HWND in-place for the
    // incoming App with smooth morph + Google 4-color rainbow bottom-up wave reveal; else close it immediately.
    void BeginKeyguardUnlockHandoff(bool expectApp, const std::string& targetPackage = {}) noexcept;
    HWND FindTaskWindow(int32_t taskId) const noexcept;
    // Restores (unminimizes) and brings to front an already-open window for packageName.
    // Returns true if an existing window was found and restored/focused (avoiding duplicate Android launch on Display 0).
    bool RestoreAndFocusPackage(const std::string& packageName) noexcept;
    // Windows Hello startup lockscreen gate (runs between cold-boot splash and first app reveal).
    void ConfigureStartupHelloGate(
        bool required,
        std::function<bool(HWND)> verifyFn,
        std::function<void()> onCanceled) noexcept;
    // Interactive 4-tile Boot Menu callback (Bootloader / Recovery / PowerOff selected during splash).
    void ConfigureSplashBootMenuCallback(std::function<void(SplashBootChoice)> cb) noexcept;
    // Per-window titlebar background-lock button callbacks (unlocked <-> locked next to Minimize).
    void ConfigureAppLockCallbacks(
        std::function<bool(const std::string&)> isLockedFn,
        std::function<void(const std::string&, bool)> onLockChangedFn,
        std::function<void(const std::string&)> onUnlockedMinimizeFn,
        std::function<void(const std::string&)> onWindowRestoredFn = nullptr) noexcept;
    HWND GetActiveWindowForDialog() const noexcept;
    void PostUiCallback(std::function<void()> fn) noexcept;
    ID3D11Device5* ConsumerDevice() const noexcept { return device_; }
    ID3D11DeviceContext4* ConsumerContext() const noexcept { return context_; }

private:
    struct TaskWindow {
        int32_t taskId = 0;
        std::atomic<uint64_t> wsaDisplayId{0};
        std::atomic<uint64_t> hwcDisplayId{0};
        // Authoritative Shell task bounds (never shrunk by a single dirty sub-layer):
        std::atomic<int32_t> shellLeft{0};
        std::atomic<int32_t> shellTop{0};
        std::atomic<int32_t> shellRight{0};
        std::atomic<int32_t> shellBottom{0};
        // Active Android coordinate bounds used for pointer mapping:
        std::atomic<int32_t> androidLeft{0};
        std::atomic<int32_t> androidTop{0};
        std::atomic<int32_t> androidRight{0};
        std::atomic<int32_t> androidBottom{0};
        std::atomic<uint32_t> scWidth{0};
        std::atomic<uint32_t> scHeight{0};
        std::atomic<bool> shown{false};
        std::atomic<bool> allowShow{true};
        std::atomic<bool> pendingSplashMorph{false};
        std::atomic<bool> revealActive{false};
        std::atomic<bool> minimized{false};
        std::atomic<bool> customTitlebar{false};
        std::atomic<uint32_t> cachedDpi{96};
        std::atomic<uint64_t> lastUserResizeTick{0};
        std::atomic<bool> resizeGateActive{false};
        std::atomic<uint32_t> resizeGateTargetW{0};
        std::atomic<uint32_t> resizeGateTargetH{0};
        std::atomic<uint32_t> resizeGatePrevW{0};
        std::atomic<uint32_t> resizeGatePrevH{0};
        std::atomic<uint64_t> resizeGateStartTick{0};

        // Protected by scMutex:
        std::mutex scMutex;
        HWND hwnd = nullptr;
        IDXGISwapChain1* swapChain = nullptr;
        IDCompositionTarget* dcompTarget = nullptr;
        IDCompositionVisual* dcompVisual = nullptr;
        IDCompositionScaleTransform* dcompScale = nullptr;
        IDCompositionEffectGroup* dcompEffect = nullptr;
        HANDLE frameLatencyWaitable = nullptr;
        uint32_t scFlags = 0;
        bool allowTearing = false;
        DXGI_FORMAT scFormat = DXGI_FORMAT_UNKNOWN;
        uint32_t allocatedScW = 0;
        uint32_t allocatedScH = 0;
        ID3D11Texture2D* canvasTex = nullptr;
        ID3D11ShaderResourceView* canvasSrv = nullptr;
        ID3D11RenderTargetView* canvasRtv = nullptr;
        uint32_t canvasW = 0;
        uint32_t canvasH = 0;
        DXGI_FORMAT canvasFmt = DXGI_FORMAT_UNKNOWN;
        int64_t revealStartQpc = 0;
        bool revealDarkTheme = false;

        // Protected by DisplayHost::layerCacheMutex_:
        std::unordered_map<uint64_t, GskLayerDesc> retainedTaskLayers;

        // UI-thread only:
        uint32_t buttonsMask = 0;
        std::unordered_map<uint32_t, uint32_t> pressedKeys; // outVk -> outScan (released on focus loss)
        uint32_t lastDpi = 96;
        std::atomic<bool> resizing{false};
        bool hasUserResized = false;
        bool startMaximized = false;
        bool imeComposing = false;
        float imeCursorX = -1.0f;
        float imeCursorY = -1.0f;
        bool rawCaptureActive = false;
        float rawVirtX = 0.0f;
        float rawVirtY = 0.0f;
        uint64_t lastLiveResizeSendTick = 0;
        int32_t liveDragPendingW = 0;
        int32_t liveDragPendingH = 0;
        int64_t lastHoverSendQpc = 0;
        int64_t lastDragSendQpc = 0;
        int64_t lastKgMoveSendQpc = 0;
        int64_t lastRawMouseBtnQpc = 0;
        int64_t lastLeftDownQpc = 0;
        float leftDownX = 0.0f;
        float leftDownY = 0.0f;
        bool leftDragUnlocked = false;
        bool mouseTracked = false;
        bool hoverActive = false;
        float lastHoverX = 0.0f;
        float lastHoverY = 0.0f;
        bool wheelHoverFollowup = false;
        bool wheelHoverParity = false;
        int32_t lastSentW = 0;
        int32_t lastSentH = 0;
        bool pendingHeightSettle = false;
        int32_t settleLeft = 0;
        int32_t settleTop = 0;
        int32_t settleRight = 0;
        int32_t settleBottom = 0;
        std::wstring title;
        std::string packageName;
        HICON hIconSmall = nullptr;
        HICON hIconBig = nullptr;
        bool usesBrandIcon = false;
        bool bgLocked = false;
        bool androidMinimized = false;
        float lockAnimT = 0.0f;       // 0.0 = unlocked (shackle up), 1.0 = locked (shackle down)
        float lockAnimStartT = 0.0f;
        float lockAnimTargetT = 0.0f;
        int64_t lockAnimStartQpc = 0;
        bool lockAnimActive = false;
        enum class TitleBarBtn : uint8_t { None = 0, Back, Lock, Min, Max, Close };
        TitleBarBtn tbHoveredBtn = TitleBarBtn::None;
        TitleBarBtn tbPressedBtn = TitleBarBtn::None;
        bool ncMouseTracked = false;
        bool windowActive = true;
        struct ActiveTouchContact {
            uint32_t winPointerId = 0;
            int32_t androidSlot = 0;
            float x = 0.0f;
            float y = 0.0f;
            float pressure = 1.0f;
            uint8_t toolType = 0;      // 0=Finger, 1=Pen, 2=Eraser
            uint8_t penButtonDown = 0;
        };
        std::vector<ActiveTouchContact> activeTouches;
        std::shared_ptr<TsfWindowContext> tsfCtx;
    };

    struct CachedTexEntry {
        uint64_t handle = 0;
        ID3D11Texture2D* tex = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
        IDXGIKeyedMutex* mutex = nullptr;
        D3D11_TEXTURE2D_DESC desc{};
    };

    struct RetainedLayerState {
        uint64_t lastHandle = 0;
        std::vector<CachedTexEntry> pool; // up to 4 triple-buffered handles for this layer_id
        // Private VRAM snapshot updated ONLY while holding Key 1 on fresh export.
        // Allows multi-layer Z-ordered compositing of unchanged sibling layers (e.g. SurfaceView
        // while mouse hovers Main#35) with ZERO IDXGIKeyedMutex Key-0 contention against gfxstream!
        ID3D11Texture2D* snapshotTex = nullptr;
        ID3D11ShaderResourceView* snapshotSrv = nullptr;
        uint32_t snapshotW = 0;
        uint32_t snapshotH = 0;
        DXGI_FORMAT snapshotFmt = DXGI_FORMAT_UNKNOWN;
        bool hasSnapshot = false;
    };

    enum class UiCmdType {
        CreateOrUpdate,
        Show,
        Focus,
        RestoreAndFocus,
        Destroy,
        SetClipboard,
        SyncClipboard,
        UpdateImePos,
        RefreshIcons,
        StartSplash,
        SplashAppReady,
        SplashBareReady,
        StopSplash,
        KeyguardUnlockHandoff,
        StartupHelloResult,
        InvokeCallback,
        ResetAll,
        Shutdown,
    };

    struct UiCommand {
        UiCmdType type = UiCmdType::Show;
        int32_t taskId = 0;
        uint64_t wsaDisplayId = 0;
        int32_t left = 0;
        int32_t top = 0;
        int32_t right = 0;
        int32_t bottom = 0;
        float cursorX = 0.0f;
        float cursorY = 0.0f;
        bool allowShow = true;
        bool resumeSplash = false;
        std::wstring title;
        std::string packageName;
        std::function<void()> callback;
    };

    void WindowThreadMain() noexcept;
    void PostUiCommand(UiCommand cmd) noexcept;
    void DrainUiCommands() noexcept;
    void ExecuteCreateOrUpdate(const UiCommand& cmd) noexcept;
    void ExecuteShow(int32_t taskId) noexcept;
    void ExecuteFocus(int32_t taskId) noexcept;
    void ExecuteRestoreAndFocus(int32_t taskId) noexcept;
    void ExecuteDestroy(int32_t taskId) noexcept;
    void ExecuteSetClipboard(const std::wstring& text) noexcept;
    void ExecuteUpdateImePos(uint64_t wsaDisplayId, float androidX, float androidY) noexcept;
    void ExecuteStartSplash(bool resumeFromColorTiles) noexcept;
    void ExecuteSplashAppReady(int32_t taskId) noexcept;
    void ExecuteSplashBareReady() noexcept;
    void ExecuteStopSplash() noexcept;
    void ExecuteKeyguardUnlockHandoff(bool expectApp, const std::string& targetPackage) noexcept;
    void ExecuteCancelSplashByUser() noexcept;
    void TriggerStartupHelloPromptIfNeeded(HWND ownerHwnd) noexcept;
    void ExecuteStartupHelloResult(bool verified) noexcept;
    void TransitionAdoptedWindowToNativeReveal() noexcept;
    void TickSplashAndRevealOnUiThread(int64_t& lastTickQpc) noexcept;
    bool InitRevealShader() noexcept;
    void ReleaseRevealShader() noexcept;
    bool InitCompositorPipeline() noexcept;
    void ReleaseCompositorPipeline() noexcept;
    bool DrawLayerToCanvasLocked(
        TaskWindow& win,
        ID3D11ShaderResourceView* srcSrv,
        float u0,
        float v0,
        float u1,
        float v1,
        int32_t dstX,
        int32_t dstY,
        int32_t dstW,
        int32_t dstH,
        uint32_t targetW,
        uint32_t targetH,
        bool forceOpaque) noexcept;
    bool UpdateLayerSnapshotLocked(RetainedLayerState& st, ID3D11Texture2D* srcTex, const D3D11_TEXTURE2D_DESC& srcDesc) noexcept;
    static void ReleaseLayerSnapshot(RetainedLayerState& st) noexcept;
    bool PresentRevealFrameLocked(TaskWindow& win, float progress) noexcept;
    void HandleHostClipboardUpdate(bool forceSync = false) noexcept;
    void HandleHostThemeChanged(bool forceNotify = false) noexcept;
    void ApplyImeWindowPosition(HWND hwnd, const std::shared_ptr<TaskWindow>& win) noexcept;
    bool ComputeImeCaretScreenRect(HWND hwnd, const std::shared_ptr<TaskWindow>& win, RECT& outScreenRect) noexcept;
    void AttachTsfToWindow(HWND hwnd, const std::shared_ptr<TaskWindow>& win) noexcept;
    void DestroyAllWindowsOnUiThread() noexcept;

    bool InitDedicatedD3D11(ID3D11Device5* peerDevice) noexcept;
    bool InitDedicatedD3D11ByLuid(const LUID* preferredAdapterLuid) noexcept;
    void NoteDeviceRemovedIfNeeded(HRESULT hr, const wchar_t* site) noexcept;
    bool RecoverD3D11DeviceLocked(const std::unordered_map<int32_t, std::shared_ptr<TaskWindow>>& knownWindows) noexcept;
    bool EnsureSwapChainLocked(TaskWindow& win, uint32_t width, uint32_t height, DXGI_FORMAT format) noexcept;
    bool BlitSrvToBackBufferLocked(ID3D11Texture2D* backBuf, ID3D11ShaderResourceView* srcSrv, uint32_t srcW, uint32_t srcH, uint32_t dstW, uint32_t dstH, bool darkTheme) noexcept;
    bool IsGrowMarginPureBlackLocked(ID3D11Texture2D* tex, uint32_t texW, uint32_t texH, uint32_t prevW, uint32_t prevH) noexcept;
    bool PresentScaledCanvasForWindowSizeLocked(TaskWindow& win, uint32_t dstW, uint32_t dstH) noexcept;
    bool PrecreateSwapChainForRevealLocked(TaskWindow& win, uint32_t width, uint32_t height, DXGI_FORMAT format) noexcept;
    bool BindPrecreatedDCompTargetLocked(TaskWindow& win) noexcept;
    void UpdateVisualScaleLocked(TaskWindow& win) noexcept;
    void ReleaseSwapChainLocked(TaskWindow& win) noexcept;
    bool EnsureCanvasLocked(TaskWindow& win, uint32_t width, uint32_t height, DXGI_FORMAT format) noexcept;
    void ReleaseCanvasLocked(TaskWindow& win) noexcept;
    CachedTexEntry* ResolveCachedTextureLocked(uint64_t displayId, uint64_t layerId, bool isClientLayer, uint64_t& inOutHandle) noexcept;
    CachedTexEntry* ResolveDrainTextureLocked(uint64_t handle) noexcept;
    void SampleFrameNonBlack(ID3D11Texture2D* tex, uint32_t width, uint32_t height, bool forceSaveLast) noexcept;
    void SendResizeForWindow(const std::shared_ptr<TaskWindow>& win, int32_t clientW, int32_t clientH, bool force = false) noexcept;
    void SaveTaskWindowBounds(HWND hwnd, const TaskWindow& win) noexcept;
    void HandleRawInput(HWND hwnd, const std::shared_ptr<TaskWindow>& win, HRAWINPUT hRawInput) noexcept;
    void SetRawMouseCapture(HWND hwnd, const std::shared_ptr<TaskWindow>& win, bool enable) noexcept;

    static LRESULT CALLBACK MsgWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK TaskWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleTaskMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept;
    static int GetTitleBarHeight(HWND hwnd, const TaskWindow& win) noexcept;
    static bool GetAndroidContentRect(HWND hwnd, const TaskWindow& win, RECT& outRc) noexcept;
    static TaskWindow::TitleBarBtn HitTestTitleBarButton(int x, int y, int clientW, int titleBarH, UINT dpi) noexcept;
    void InvalidateTitlebar(HWND hwnd, const TaskWindow& win) noexcept;
    void PaintCustomTitlebar(HDC hdc, HWND hwnd, const std::shared_ptr<TaskWindow>& win, int w, int h) noexcept;
    void SyncTitlebarLockButton(const std::shared_ptr<TaskWindow>& win, bool forceRedraw = false) noexcept;
    void DestroyTitlebarLockButton(TaskWindow& win) noexcept;

    ID3D11Device5* device_ = nullptr;         // dedicated adapter-matched device (or borrowed fallback)
    ID3D11DeviceContext4* context_ = nullptr;
    std::mutex dcompMutex_;
    IDCompositionDevice* dcompDevice_ = nullptr;
    bool ownsDevice_ = false;
    LUID preferredLuid_{};
    std::atomic<bool> deviceLost_{false};
    std::mutex d3dContextMutex_;

    // Protected by layerCacheMutex_:
    std::mutex layerCacheMutex_;
    std::unordered_map<uint64_t, RetainedLayerState> layerCache_;
    std::unordered_map<uint64_t, std::vector<CachedTexEntry>> clientTargetCacheByDisplay_;
    std::vector<CachedTexEntry> hiddenDrainCache_;

    // Perf telemetry (Composition thread only):
    uint64_t perfWindowStartTick_ = 0;
    uint64_t perfTotalPresentUs_ = 0;
    uint64_t perfMaxPresentUs_ = 0;
    uint32_t perfFrameCount_ = 0;
    uint32_t perfDirectBlitCount_ = 0;
    uint32_t perfKm1_ = 0;
    uint32_t perfKm0_ = 0;
    uint32_t perfKmMiss_ = 0;
    uint32_t perfKmHidden_ = 0;

    int64_t qpcFreq_ = 10000000;
    bool timerPeriodActive_ = false;
    bool rawInputRegistered_ = false;
    bool dxgiTearingSupported_ = false;

    mutable std::mutex callbackMutex_;
    DisplayCallbacks callbacks_;

    mutable std::mutex windowsMutex_;
    std::unordered_map<int32_t, std::shared_ptr<TaskWindow>> windows_;

    // UI-thread only lookup:
    std::unordered_map<HWND, std::shared_ptr<TaskWindow>> hwndMap_;

    std::mutex cmdMutex_;
    std::deque<UiCommand> cmdQueue_;

    std::thread windowThread_;
    HANDLE readyEvent_ = nullptr;
    HWND msgHwnd_ = nullptr;

    static uint64_t MakeLayerKey(uint64_t displayId, uint64_t layerId) noexcept {
        return ((displayId & 0xFFFFULL) << 48) | (layerId & 0x0000FFFFFFFFFFFFULL);
    }

    std::atomic<uint32_t> displayWidth_{1920};
    std::atomic<uint32_t> displayHeight_{1080};
    std::atomic<uint64_t> primaryWsaDisplayId_{0};
    std::atomic<bool> running_{false};
    std::atomic<uint64_t> frameCount_{0};
    std::atomic<uint32_t> lastWidth_{0};
    std::atomic<uint32_t> lastHeight_{0};
    std::atomic<bool> nonBlackSeen_{false};
    std::atomic<uint32_t> shownWindowCount_{0};
    std::atomic<bool> splashActive_{false};
    std::atomic<int32_t> splashAdoptedTaskId_{0};
    std::atomic<int64_t> splashCancelSuppressUntilQpc_{0};
    std::atomic<bool> fixedFocusMode_{false};

    // UI-thread only single-HWND splash & in-place adoption state:
    HWND splashHwnd_ = nullptr;
    HICON splashIconSmall_ = nullptr;
    HICON splashIconBig_ = nullptr;
    bool creatingSplashHwnd_ = false;
    std::unique_ptr<ColdBootSplashSession> splashSession_;
    bool splashAdoptedNotified_ = false;
    int64_t splashAppReadyDueQpc_ = 0;
    int64_t splashDragLastTickQpc_ = 0;
    int32_t splashAppReadyTaskId_ = 0;
    RECT adoptedOuterRect_{};
    RECT adoptedVisualRect_{};
    RECT adoptedClientRect_{};
    std::shared_ptr<TaskWindow> revealWin_;
    // In-place Keyguard -> App handoff state (UI thread only):
    HWND kgHandoffHwnd_ = nullptr;
    std::shared_ptr<TaskWindow> kgHandoffWin_;
    RECT kgHandoffStartRect_{};
    RECT kgHandoffTargetRect_{};
    int64_t kgHandoffDeadlineQpc_ = 0;
    int64_t kgHandoffMorphStartQpc_ = 0;
    bool kgHandoffMorphActive_ = false;
    bool kgHandoffAppAdopted_ = false;
    bool kgHandoffFrameSnapped_ = false;
    // Suppresses stale in-flight Shell UpdateWindow resurrections right after user clicks [X] (WM_CLOSE)
    std::unordered_map<int32_t, int64_t> userClosedSuppressUntilQpc_;

    // D3D11 Live HLSL Bottom-Up Diffusion Reveal Shader (protected by d3dContextMutex_):
    ID3D11VertexShader* revealVs_ = nullptr;
    ID3D11PixelShader* revealPs_ = nullptr;
    ID3D11Buffer* revealCb_ = nullptr;
    ID3D11SamplerState* revealSampler_ = nullptr;

    // D3D11 GPU Multi-Layer Alpha Compositor (SurfaceView + premultiplied View overlays, protected by d3dContextMutex_):
    ID3D11VertexShader* compVs_ = nullptr;
    ID3D11PixelShader* compPs_ = nullptr;
    ID3D11Buffer* compCb_ = nullptr;
    ID3D11SamplerState* compSampler_ = nullptr;
    ID3D11BlendState* compBlendOpaque_ = nullptr;
    ID3D11BlendState* compBlendPremul_ = nullptr;
    ID3D11RasterizerState* compRastScissor_ = nullptr;
    std::atomic<uint32_t> lastSavedW_{0};
    std::atomic<uint32_t> lastSavedH_{0};
    std::atomic<DWORD> lastAppliedClipSeq_{0};
    OpenWsaTsfManager tsfMgr_;
    bool themeBaselineInit_ = false;
    bool lastThemeDark_ = false;
    uint32_t lastAccentRgb_ = 0x0078D4u;

    // Startup Windows Hello lockscreen gate state:
    std::atomic<bool> startupHelloRequired_{false};
    std::atomic<bool> startupHelloUnlocked_{true};
    std::atomic<bool> startupHelloPromptActive_{false};
    std::mutex helloMutex_;
    std::function<bool(HWND)> startupHelloVerifyFn_;
    std::function<void()> startupHelloCanceledFn_;
    std::function<void(SplashBootChoice)> splashBootMenuCb_;
    std::function<bool(const std::string&)> appLockQueryFn_;
    std::function<void(const std::string&, bool)> appLockChangedFn_;
    std::function<void(const std::string&)> appUnlockedMinimizeFn_;
    std::function<void(const std::string&)> appWindowRestoredFn_;
    std::function<void()> onAllAppWindowsClosedFn_;
    std::function<void()> onKeyguardClosedFn_;
    std::function<void(int, float, float)> onKeyguardPtrFn_;
    std::function<void(uint32_t, uint32_t)> onKeyguardKeyFn_;
};

} // namespace openwsa::client
