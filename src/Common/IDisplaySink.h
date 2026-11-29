#pragma once

#include <Windows.h>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace openwsa::client {

struct GskLayerDesc {
    uint64_t layerId = 0;
    uint64_t displayId = 0;
    uint64_t textureHandle = 0;
    uint64_t fenceHandle = 0;
    uint64_t fenceValue = 0;
    int32_t taskId = 0;
    int32_t origTaskId = 0;
    uint32_t hwcOrder = 0;
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
    float cropLeft = 0.0f;
    float cropTop = 0.0f;
    float cropRight = 0.0f;
    float cropBottom = 0.0f;
    bool hasCrop = false;
    bool isClientLayer = false;
};

struct TouchContact {
    int32_t pointerId = 0;
    float x = 0.0f;
    float y = 0.0f;
    float pressure = 1.0f;
    uint8_t toolType = 0;      // 0=Finger, 1=Pen, 2=Eraser
    uint8_t penButtonDown = 0;
    uint8_t reserved[2]{};
};

struct TouchFrame {
    static constexpr uint32_t kMaxPointers = 10u;
    int32_t taskId = 0;
    uint64_t wsaDisplayId = 0;
    uint32_t touchAction = 0;        // 0=InitialDown, 1=FinalUp, 2=IntermediateDown, 3=IntermediateUp, 4=Move, 5=Cancel
    uint32_t actionPointerIndex = 0;
    uint32_t pointerCount = 0;
    TouchContact pointers[kMaxPointers]{};
};

struct DisplayCallbacks {
    std::function<void(
        int32_t taskId,
        uint64_t wsaDisplayId,
        uint32_t action,
        float x,
        float y,
        uint32_t button,
        uint32_t buttonsMask,
        float vScroll,
        float hScroll)> onMouse;
    std::function<void(const TouchFrame& frame)> onTouch;
    std::function<void(int32_t taskId, uint32_t vk, bool down, uint32_t scanCode)> onKey;
    std::function<void(int32_t taskId, bool focused)> onFocus;
    std::function<void(int32_t taskId)> onCloseTask;
    std::function<void(
        int32_t taskId,
        uint64_t wsaDisplayId,
        int32_t left,
        int32_t top,
        int32_t right,
        int32_t bottom)> onResizeTask;
    std::function<void(int32_t taskId, bool minimized)> onMinimizeTask;
    std::function<void(
        uint32_t monitorWidth,
        uint32_t monitorHeight,
        uint32_t androidDpi,
        int32_t workLeft,
        int32_t workTop,
        int32_t workRight,
        int32_t workBottom)> onDpiChanged;
    std::function<void(const std::wstring& text)> onClipboardChanged;
    std::function<void(const std::wstring& committedText)> onImeCommitText;
    std::function<void(const std::wstring& composingText, int32_t cursorPos)> onImeComposingText;
    std::function<void(bool composing)> onImeCompositionState;
    std::function<void(int32_t adoptedTaskId)> onSplashUserClosed;
    std::function<void(bool darkMode, uint8_t accentR, uint8_t accentG, uint8_t accentB)> onThemeChanged;
};

// Pure display-sink abstraction decoupling RCM/VM device host from UI presentation shell.
// Implemented by:
//   - DisplayHost (inside lightweight WsaClient.exe UI shell)
//   - DeviceHostIpcServer (inside headless OpenWsaDeviceHost.exe)
class IDisplaySink {
public:
    virtual ~IDisplaySink() = default;

    virtual void SetCallbacks(DisplayCallbacks callbacks) noexcept = 0;
    virtual void SetDisplayBounds(uint32_t displayWidth, uint32_t displayHeight) noexcept = 0;

    virtual void CreateOrUpdateTaskWindow(
        int32_t taskId,
        uint64_t wsaDisplayId,
        int32_t left,
        int32_t top,
        int32_t right,
        int32_t bottom,
        const std::wstring& title,
        const std::string& packageName,
        bool allowShow = true) noexcept = 0;
    virtual void FocusTaskWindow(int32_t taskId) noexcept = 0;
    virtual void DestroyTaskWindow(int32_t taskId) noexcept = 0;
    virtual void RefreshAllWindowIcons() noexcept = 0;
    virtual void DestroyLayer(uint64_t layerId) noexcept = 0;
    virtual void ClearLayerCaches() noexcept = 0;
    virtual void PurgeDisplayCaches(uint64_t /*displayId*/) noexcept {}
    virtual void ResetForGuestRestart() noexcept = 0;
    virtual void SetHostClipboardText(const std::wstring& text) noexcept = 0;
    virtual void SyncHostClipboardNow() noexcept = 0;
    virtual void UpdateImeCursorLocation(uint64_t wsaDisplayId, float androidX, float androidY) noexcept = 0;

    virtual bool PresentGskLayers(const std::vector<GskLayerDesc>& layers) noexcept = 0;
    virtual bool PresentPixels(
        int32_t taskId,
        int32_t width,
        int32_t height,
        int32_t format,
        int32_t stride,
        const uint8_t* pixels,
        size_t size) noexcept = 0;

    virtual void StartColdBootSplash(bool resumeFromColorTiles = false) noexcept = 0;
    virtual void NotifyColdBootBareReady() noexcept = 0;
    virtual void StopColdBootSplash() noexcept = 0;
    virtual void ClearSplashCancelSuppression() noexcept = 0;
    virtual bool IsColdBootSplashActive() const noexcept = 0;
    virtual void SetFixedFocusMode(bool independent) noexcept = 0;

    virtual uint64_t PresentedFrameCount() const noexcept = 0;
    virtual bool HasNonBlackFrame() const noexcept = 0;
};

} // namespace openwsa::client
