#pragma once

#include "IDisplaySink.h"

#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace openwsa::ipc {

inline constexpr uint32_t kDeviceHostIpcVersion = 1u;
inline constexpr uint32_t kMaxIpcPayloadBytes = 16u * 1024u * 1024u;

inline std::wstring GetDeviceHostStreamPipeName() {
    DWORD sessionId = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sessionId);
    return L"\\\\.\\pipe\\OpenWsaDeviceHost_Stream_s" + std::to_wstring(sessionId);
}

inline std::wstring GetDeviceHostRunningMutexName() {
    DWORD sessionId = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sessionId);
    return L"Local\\OpenWsaDeviceHostRunning_s" + std::to_wstring(sessionId);
}

// Pure event-driven one-way opcodes (ZERO per-frame ACK, ZERO periodic ping-pong).
enum class DhMsgType : uint32_t {
    // --- DeviceHost -> UI Shell (pure one-way pushes) ---
    ServerHello            = 1,   // Adapter LUID, display size, running/boot state
    WindowCreateOrUpdate   = 2,
    WindowFocus            = 3,
    WindowDestroy          = 4,
    RefreshAllWindowIcons  = 5,
    DestroyLayer           = 6,
    ClearLayerCaches       = 7,
    ResetForGuestRestart   = 8,
    SetHostClipboard       = 9,
    SyncHostClipboardNow   = 10,
    UpdateImeCursor        = 11,
    PresentGskLayers       = 12,  // Coalesced in sender queue: never stalls Producer/gfxstream!
    PresentPixels          = 13,
    SplashStart            = 14,
    SplashBareReady        = 15,
    SplashStop             = 16,
    SplashClearSuppression = 17,
    SetFixedFocusMode      = 18,
    SetDisplayBounds       = 19,
    SessionExited          = 20,  // VM exited cleanly -> UI shell should exit too

    // --- UI Shell -> DeviceHost (pure one-way pushes) ---
    UiHello                = 100, // uiPid, displayWidth, displayHeight
    MouseInput             = 101,
    KeyInput               = 102,
    UiWindowFocus          = 103,
    CloseTask              = 104,
    ResizeTask             = 105,
    MinimizeTask           = 106,
    DpiChanged             = 107,
    ClipboardChanged       = 108,
    ImeCommitText          = 109,
    ImeCompositionState    = 110,
    SplashUserClosed       = 111,
    StartSession           = 112, // showBootSplash + optional launchUri
    LaunchUri              = 113,
    ApplyDeveloperMode     = 114,
    UiSetFixedFocusMode    = 115,
    RestartSession         = 116,
    ShutdownSession        = 117,
    HotplugDisplay         = 118,
    UiThemeChanged         = 119, // Windows Dark/Light + Accent RGB -> Android UiMode + Material You Monet
    TouchInput             = 120, // Native Windows WM_POINTER multi-touch & stylus (up to 10 contacts)
    ImeComposingText       = 121, // Live inline IME pre-edit string (UTF-16LE + int32 cursorPos) -> setComposingText
};

#pragma pack(push, 1)
struct FrameHeader {
    uint32_t type = 0;
    uint32_t size = 0;
};

struct ServerHelloPayload {
    uint32_t version = kDeviceHostIpcVersion;
    uint32_t deviceHostPid = 0;
    uint32_t displayWidth = 1920;
    uint32_t displayHeight = 1080;
    int32_t adapterLuidHigh = 0;
    uint32_t adapterLuidLow = 0;
    uint8_t vmRunning = 0;
    uint8_t splashActive = 0;
    uint8_t fixedFocusMode = 0;
    uint8_t reserved = 0;
};

struct UiHelloPayload {
    uint32_t version = kDeviceHostIpcVersion;
    uint32_t uiPid = 0;
    uint32_t displayWidth = 1920;
    uint32_t displayHeight = 1080;
};

struct WindowCreateOrUpdateHeader {
    int32_t taskId = 0;
    uint64_t wsaDisplayId = 0;
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
    uint8_t allowShow = 1;
    uint8_t reserved[3]{};
    uint32_t titleBytes = 0;   // UTF-16LE bytes (wchar_t count * 2)
    uint32_t packageBytes = 0; // UTF-8 bytes
};

struct TaskIdPayload {
    int32_t taskId = 0;
};

struct LayerIdPayload {
    uint64_t layerId = 0;
};

struct ImeCursorPayload {
    uint64_t wsaDisplayId = 0;
    float androidX = 0.0f;
    float androidY = 0.0f;
};

struct DisplayBoundsPayload {
    uint32_t width = 1920;
    uint32_t height = 1080;
};

struct BoolPayload {
    uint8_t value = 0;
};

struct WireGskLayer {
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
    uint8_t hasCrop = 0;
    uint8_t isClientLayer = 0;
    uint8_t reserved[2]{};
};

struct PresentPixelsHeader {
    int32_t taskId = 0;
    int32_t width = 0;
    int32_t height = 0;
    int32_t format = 0;
    int32_t stride = 0;
    uint32_t pixelBytes = 0;
};

struct MouseInputPayload {
    int32_t taskId = 0;
    uint64_t wsaDisplayId = 0;
    uint32_t action = 0;
    float x = 0.0f;
    float y = 0.0f;
    uint32_t button = 0;
    uint32_t buttonsMask = 0;
    float vScroll = 0.0f;
    float hScroll = 0.0f;
};

struct TouchContactWire {
    int32_t pointerId = 0;
    float x = 0.0f;
    float y = 0.0f;
    float pressure = 1.0f;
    uint8_t toolType = 0;
    uint8_t penButtonDown = 0;
    uint8_t reserved[2]{};
};

struct TouchInputPayload {
    int32_t taskId = 0;
    uint64_t wsaDisplayId = 0;
    uint32_t touchAction = 0;
    uint32_t actionPointerIndex = 0;
    uint32_t pointerCount = 0;
    TouchContactWire pointers[client::TouchFrame::kMaxPointers]{};
};

struct KeyInputPayload {
    int32_t taskId = 0;
    uint32_t vk = 0;
    uint32_t scanCode = 0;
    uint8_t down = 0;
    uint8_t reserved[3]{};
};

struct WindowBoolPayload {
    int32_t taskId = 0;
    uint8_t flag = 0;
    uint8_t reserved[3]{};
};

struct ResizeTaskPayload {
    int32_t taskId = 0;
    uint64_t wsaDisplayId = 0;
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
};

struct DpiChangedPayload {
    uint32_t monitorWidth = 0;
    uint32_t monitorHeight = 0;
    uint32_t androidDpi = 0;
    int32_t workLeft = 0;
    int32_t workTop = 0;
    int32_t workRight = 0;
    int32_t workBottom = 0;
};

struct StartSessionHeader {
    uint8_t showBootSplash = 1;
    uint8_t reserved[3]{};
    uint32_t launchUriBytes = 0; // UTF-16LE bytes
};

struct HotplugDisplayPayload {
    uint64_t displayId = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t dpi = 160;
    uint8_t connected = 1;
    uint8_t reserved[3]{};
};

struct ThemeSyncPayload {
    uint8_t darkMode = 0;
    uint8_t accentR = 0;
    uint8_t accentG = 120;
    uint8_t accentB = 212;
    uint32_t reserved = 0;
};
#pragma pack(pop)

// Overlapped full-read/write helpers: 0% CPU wait, instant wakeup on disconnect or stopEvent.
inline bool ReadExactOverlapped(
    HANDLE hPipe,
    void* dst,
    uint32_t len,
    HANDLE ioEvent,
    HANDLE stopEvent) noexcept {
    uint8_t* p = static_cast<uint8_t*>(dst);
    uint32_t remaining = len;
    while (remaining > 0) {
        ResetEvent(ioEvent);
        OVERLAPPED ov{};
        ov.hEvent = ioEvent;
        DWORD got = 0;
        const BOOL ok = ReadFile(hPipe, p, remaining, &got, &ov);
        if (!ok) {
            const DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                return false;
            }
            HANDLE waits[2] = {ioEvent, stopEvent};
            const DWORD nWaits = stopEvent ? 2u : 1u;
            const DWORD w = WaitForMultipleObjects(nWaits, waits, FALSE, INFINITE);
            if (w != WAIT_OBJECT_0) {
                CancelIoEx(hPipe, &ov);
                DWORD dummy = 0;
                GetOverlappedResult(hPipe, &ov, &dummy, TRUE);
                return false;
            }
            if (!GetOverlappedResult(hPipe, &ov, &got, FALSE)) {
                return false;
            }
        }
        if (got == 0) {
            return false;
        }
        p += got;
        remaining -= got;
    }
    return true;
}

inline bool WriteExactOverlapped(
    HANDLE hPipe,
    const void* src,
    uint32_t len,
    HANDLE ioEvent,
    HANDLE stopEvent,
    DWORD timeoutMs = 2000) noexcept {
    const uint8_t* p = static_cast<const uint8_t*>(src);
    uint32_t remaining = len;
    while (remaining > 0) {
        ResetEvent(ioEvent);
        OVERLAPPED ov{};
        ov.hEvent = ioEvent;
        DWORD wrote = 0;
        const BOOL ok = WriteFile(hPipe, p, remaining, &wrote, &ov);
        if (!ok) {
            const DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                return false;
            }
            HANDLE waits[2] = {ioEvent, stopEvent};
            const DWORD nWaits = stopEvent ? 2u : 1u;
            const DWORD w = WaitForMultipleObjects(nWaits, waits, FALSE, timeoutMs);
            if (w != WAIT_OBJECT_0) {
                CancelIoEx(hPipe, &ov);
                DWORD dummy = 0;
                GetOverlappedResult(hPipe, &ov, &dummy, TRUE);
                return false;
            }
            if (!GetOverlappedResult(hPipe, &ov, &wrote, FALSE)) {
                return false;
            }
        }
        if (wrote == 0) {
            return false;
        }
        p += wrote;
        remaining -= wrote;
    }
    return true;
}

inline std::vector<uint8_t> PackMessage(DhMsgType type, const void* payload, uint32_t size) {
    std::vector<uint8_t> buf(sizeof(FrameHeader) + size);
    FrameHeader hdr{};
    hdr.type = static_cast<uint32_t>(type);
    hdr.size = size;
    std::memcpy(buf.data(), &hdr, sizeof(hdr));
    if (size > 0 && payload) {
        std::memcpy(buf.data() + sizeof(hdr), payload, size);
    }
    return buf;
}

} // namespace openwsa::ipc
