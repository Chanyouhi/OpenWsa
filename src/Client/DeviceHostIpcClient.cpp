#include "DeviceHostIpcClient.h"
#include "../Common/ClientLog.h"

#include <cstring>
#include <filesystem>

namespace openwsa::client {

using namespace openwsa::ipc;

namespace {

std::filesystem::path ResolveSiblingDeviceHostExe() {
    wchar_t modPath[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, modPath, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return L"OpenWsaDeviceHost.exe";
    }
    return std::filesystem::path(modPath).parent_path() / L"OpenWsaDeviceHost.exe";
}

HANDLE OpenDeviceHostPipeOnce(DWORD waitBusyMs = 500) noexcept {
    const std::wstring pipeName = GetDeviceHostStreamPipeName();
    HANDLE h = CreateFileW(
        pipeName.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED,
        nullptr);
    if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY) {
        if (WaitNamedPipeW(pipeName.c_str(), waitBusyMs)) {
            h = CreateFileW(
                pipeName.c_str(),
                GENERIC_READ | GENERIC_WRITE,
                0,
                nullptr,
                OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED,
                nullptr);
        }
    }
    return h;
}

} // namespace

DeviceHostIpcClient::~DeviceHostIpcClient() {
    Disconnect();
}

bool DeviceHostIpcClient::IsDeviceHostRunning() noexcept {
    const std::wstring mtxName = GetDeviceHostRunningMutexName();
    HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, mtxName.c_str());
    if (h) {
        CloseHandle(h);
        return true;
    }
    return false;
}

bool DeviceHostIpcClient::SendOneShotShutdown() noexcept {
    HANDLE h = OpenDeviceHostPipeOnce(1000);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    HANDLE ioEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool ok = false;
    if (ioEv) {
        const auto msg = PackMessage(DhMsgType::ShutdownSession, nullptr, 0);
        ok = WriteExactOverlapped(h, msg.data(), static_cast<uint32_t>(msg.size()), ioEv, nullptr, 2000);
        FlushFileBuffers(h);
        CloseHandle(ioEv);
    }
    CloseHandle(h);
    return ok;
}

bool DeviceHostIpcClient::SpawnDeviceHostProcess() noexcept {
    const std::filesystem::path exePath = ResolveSiblingDeviceHostExe();
    if (GetFileAttributesW(exePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        LogClientMessage(L"DeviceHostIpcClient: OpenWsaDeviceHost.exe not found at %ls", exePath.c_str());
        return false;
    }

    std::wstring cmdLine = L"\"" + exePath.wstring() + L"\" --session";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(
        exePath.c_str(),
        cmdLine.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW,
        nullptr,
        exePath.parent_path().c_str(),
        &si,
        &pi);
    if (!ok) {
        LogClientMessage(L"DeviceHostIpcClient: CreateProcessW(%ls) failed err=%lu", exePath.c_str(), GetLastError());
        return false;
    }
    LogClientMessage(L"DeviceHostIpcClient: spawned headless OpenWsaDeviceHost.exe (pid=%lu)",
        static_cast<unsigned long>(pi.dwProcessId));
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool DeviceHostIpcClient::EnsureDisplayStarted(
    const LUID* preferredLuid,
    uint32_t width,
    uint32_t height) noexcept {
    std::lock_guard lock(displayMutex_);
    if (displayStarted_) {
        if (width >= 320 && height >= 240) {
            displayHost_.SetDisplayBounds(width, height);
        }
        return true;
    }
    const uint32_t w = (width >= 320) ? width : static_cast<uint32_t>(GetSystemMetrics(SM_CXSCREEN) > 0 ? GetSystemMetrics(SM_CXSCREEN) : 1920);
    const uint32_t h = (height >= 240) ? height : static_cast<uint32_t>(GetSystemMetrics(SM_CYSCREEN) > 0 ? GetSystemMetrics(SM_CYSCREEN) : 1080);
    if (!displayHost_.StartStandalone(preferredLuid, w, h)) {
        LogClientMessage(L"DeviceHostIpcClient: DisplayHost::StartStandalone failed");
        return false;
    }
    WireDisplayCallbacks();
    displayStarted_ = true;
    return true;
}

void DeviceHostIpcClient::WireDisplayCallbacks() noexcept {
    DisplayCallbacks cbs{};
    cbs.onMouse = [this](
        int32_t taskId, uint64_t wsaDisplayId, uint32_t action,
        float x, float y, uint32_t button, uint32_t buttonsMask, float vScroll, float hScroll) {
        MouseInputPayload p{};
        p.taskId = taskId;
        p.wsaDisplayId = wsaDisplayId;
        p.action = action;
        p.x = x;
        p.y = y;
        p.button = button;
        p.buttonsMask = buttonsMask;
        p.vScroll = vScroll;
        p.hScroll = hScroll;
        // Coalesce pure hover moves (action == 7 / hover) so UI input queue never builds latency.
        const bool isHover = (action == 7u && buttonsMask == 0u && vScroll == 0.0f && hScroll == 0.0f);
        EnqueueOutbound(DhMsgType::MouseInput, PackMessage(DhMsgType::MouseInput, &p, sizeof(p)), isHover);
    };
    cbs.onTouch = [this](const TouchFrame& f) {
        TouchInputPayload p{};
        p.taskId = f.taskId;
        p.wsaDisplayId = f.wsaDisplayId;
        p.touchAction = f.touchAction;
        p.actionPointerIndex = f.actionPointerIndex;
        p.pointerCount = (f.pointerCount <= TouchFrame::kMaxPointers) ? f.pointerCount : TouchFrame::kMaxPointers;
        for (uint32_t i = 0; i < p.pointerCount; ++i) {
            p.pointers[i].pointerId = f.pointers[i].pointerId;
            p.pointers[i].x = f.pointers[i].x;
            p.pointers[i].y = f.pointers[i].y;
            p.pointers[i].pressure = f.pointers[i].pressure;
            p.pointers[i].toolType = f.pointers[i].toolType;
            p.pointers[i].penButtonDown = f.pointers[i].penButtonDown;
        }
        // Only coalesce Move (action=4); never drop Down/Up/Cancel transitions!
        const bool canCoalesce = (f.touchAction == 4u);
        EnqueueOutbound(DhMsgType::TouchInput, PackMessage(DhMsgType::TouchInput, &p, sizeof(p)), canCoalesce);
    };
    cbs.onKey = [this](int32_t taskId, uint32_t vk, bool down, uint32_t scanCode) {
        KeyInputPayload p{};
        p.taskId = taskId;
        p.vk = vk;
        p.scanCode = scanCode;
        p.down = down ? 1u : 0u;
        EnqueueOutbound(DhMsgType::KeyInput, PackMessage(DhMsgType::KeyInput, &p, sizeof(p)), false);
    };
    cbs.onFocus = [this](int32_t taskId, bool focused) {
        WindowBoolPayload p{taskId, focused ? 1u : 0u, {}};
        EnqueueOutbound(DhMsgType::UiWindowFocus, PackMessage(DhMsgType::UiWindowFocus, &p, sizeof(p)), false);
    };
    cbs.onCloseTask = [this](int32_t taskId) {
        TaskIdPayload p{taskId};
        EnqueueOutbound(DhMsgType::CloseTask, PackMessage(DhMsgType::CloseTask, &p, sizeof(p)), false);
    };
    cbs.onResizeTask = [this](
        int32_t taskId, uint64_t wsaDisplayId,
        int32_t left, int32_t top, int32_t right, int32_t bottom) {
        ResizeTaskPayload p{taskId, wsaDisplayId, left, top, right, bottom};
        EnqueueOutbound(DhMsgType::ResizeTask, PackMessage(DhMsgType::ResizeTask, &p, sizeof(p)), false);
    };
    cbs.onMinimizeTask = [this](int32_t taskId, bool minimized) {
        WindowBoolPayload p{taskId, minimized ? 1u : 0u, {}};
        EnqueueOutbound(DhMsgType::MinimizeTask, PackMessage(DhMsgType::MinimizeTask, &p, sizeof(p)), false);
    };
    cbs.onDpiChanged = [this](
        uint32_t monitorW, uint32_t monitorH, uint32_t androidDpi,
        int32_t workL, int32_t workT, int32_t workR, int32_t workB) {
        DpiChangedPayload p{monitorW, monitorH, androidDpi, workL, workT, workR, workB};
        EnqueueOutbound(DhMsgType::DpiChanged, PackMessage(DhMsgType::DpiChanged, &p, sizeof(p)), false);
    };
    cbs.onClipboardChanged = [this](const std::wstring& text) {
        const uint32_t bytes = static_cast<uint32_t>(text.size() * sizeof(wchar_t));
        EnqueueOutbound(DhMsgType::ClipboardChanged, PackMessage(DhMsgType::ClipboardChanged, text.data(), bytes), false);
    };
    cbs.onImeCommitText = [this](const std::wstring& text) {
        const uint32_t bytes = static_cast<uint32_t>(text.size() * sizeof(wchar_t));
        EnqueueOutbound(DhMsgType::ImeCommitText, PackMessage(DhMsgType::ImeCommitText, text.data(), bytes), false);
    };
    cbs.onImeComposingText = [this](const std::wstring& text, int32_t cursorPos) {
        std::vector<uint8_t> buf(sizeof(int32_t) + text.size() * sizeof(wchar_t));
        std::memcpy(buf.data(), &cursorPos, sizeof(int32_t));
        if (!text.empty()) {
            std::memcpy(buf.data() + sizeof(int32_t), text.data(), text.size() * sizeof(wchar_t));
        }
        EnqueueOutbound(DhMsgType::ImeComposingText, PackMessage(DhMsgType::ImeComposingText, buf.data(), static_cast<uint32_t>(buf.size())), false);
    };
    cbs.onImeCompositionState = [this](bool composing) {
        BoolPayload p{composing ? 1u : 0u};
        EnqueueOutbound(DhMsgType::ImeCompositionState, PackMessage(DhMsgType::ImeCompositionState, &p, sizeof(p)), false);
    };
    cbs.onSplashUserClosed = [this](int32_t adoptedTaskId) {
        TaskIdPayload p{adoptedTaskId};
        EnqueueOutbound(DhMsgType::SplashUserClosed, PackMessage(DhMsgType::SplashUserClosed, &p, sizeof(p)), false);
    };
    cbs.onThemeChanged = [this](bool darkMode, uint8_t r, uint8_t g, uint8_t b) {
        if (themeSink_) {
            themeSink_(darkMode, r, g, b);
        }
        ThemeSyncPayload p{};
        p.darkMode = darkMode ? 1u : 0u;
        p.accentR = r;
        p.accentG = g;
        p.accentB = b;
        EnqueueOutbound(DhMsgType::UiThemeChanged, PackMessage(DhMsgType::UiThemeChanged, &p, sizeof(p)), true);
    };
    displayHost_.SetCallbacks(std::move(cbs));
}

bool DeviceHostIpcClient::Connect(bool allowSpawn, void (*onSessionExited)()) noexcept {
    std::lock_guard lock(connMutex_);
    if (connected_.load(std::memory_order_acquire)) {
        if (onSessionExited) {
            onSessionExited_ = onSessionExited;
        }
        return true;
    }

    onSessionExited_ = onSessionExited;
    HANDLE hPipe = OpenDeviceHostPipeOnce(300);
    if (hPipe == INVALID_HANDLE_VALUE && allowSpawn) {
        if (!IsDeviceHostRunning()) {
            if (!SpawnDeviceHostProcess()) {
                return false;
            }
        }
        const ULONGLONG deadline = GetTickCount64() + 5000ULL;
        while (GetTickCount64() < deadline) {
            hPipe = OpenDeviceHostPipeOnce(250);
            if (hPipe != INVALID_HANDLE_VALUE) {
                break;
            }
            Sleep(25);
        }
    }

    if (hPipe == INVALID_HANDLE_VALUE) {
        LogClientMessage(L"DeviceHostIpcClient: failed to connect to OpenWsaDeviceHost stream pipe (err=%lu)", GetLastError());
        return false;
    }

    stop_.store(false, std::memory_order_release);
    shutdownRequested_.store(false, std::memory_order_release);
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    hPipe_ = hPipe;
    connected_.store(true, std::memory_order_release);

    senderThread_ = std::thread(&DeviceHostIpcClient::SenderThreadMain, this);
    readerThread_ = std::thread(&DeviceHostIpcClient::ReaderThreadMain, this);

    UiHelloPayload hello{};
    hello.version = kDeviceHostIpcVersion;
    hello.uiPid = GetCurrentProcessId();
    hello.displayWidth = static_cast<uint32_t>(GetSystemMetrics(SM_CXSCREEN) > 0 ? GetSystemMetrics(SM_CXSCREEN) : 1920);
    hello.displayHeight = static_cast<uint32_t>(GetSystemMetrics(SM_CYSCREEN) > 0 ? GetSystemMetrics(SM_CYSCREEN) : 1080);
    EnqueueOutbound(DhMsgType::UiHello, PackMessage(DhMsgType::UiHello, &hello, sizeof(hello)), false);

    LogClientMessage(L"DeviceHostIpcClient: connected to OpenWsaDeviceHost stream pipe");
    return true;
}

void DeviceHostIpcClient::Disconnect() noexcept {
    stop_.store(true, std::memory_order_release);
    connected_.store(false, std::memory_order_release);
    if (stopEvent_) {
        SetEvent(stopEvent_);
    }
    sendCv_.notify_all();

    if (readerThread_.joinable() && readerThread_.get_id() != std::this_thread::get_id()) {
        readerThread_.join();
    }
    if (senderThread_.joinable() && senderThread_.get_id() != std::this_thread::get_id()) {
        senderThread_.join();
    }
    {
        std::lock_guard lock(connMutex_);
        if (hPipe_ != INVALID_HANDLE_VALUE) {
            CloseHandle(hPipe_);
            hPipe_ = INVALID_HANDLE_VALUE;
        }
        if (stopEvent_) {
            CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
        }
    }
    {
        std::lock_guard lock(sendMutex_);
        sendQueue_.clear();
    }
    {
        std::lock_guard lock(displayMutex_);
        if (displayStarted_) {
            displayHost_.Stop();
            displayStarted_ = false;
        }
    }
}

void DeviceHostIpcClient::EnqueueOutbound(DhMsgType type, std::vector<uint8_t> packed, bool coalesceHover) noexcept {
    if (!connected_.load(std::memory_order_acquire)) {
        return;
    }
    {
        std::lock_guard lock(sendMutex_);
        if (coalesceHover && !sendQueue_.empty() && sendQueue_.back().type == DhMsgType::MouseInput) {
            // Only coalesce consecutive hover moves when the tail is also a hover move.
            if (sendQueue_.back().bytes.size() == sizeof(FrameHeader) + sizeof(MouseInputPayload)) {
                MouseInputPayload prev{};
                std::memcpy(&prev, sendQueue_.back().bytes.data() + sizeof(FrameHeader), sizeof(prev));
                if (prev.action == 7u && prev.buttonsMask == 0u && prev.vScroll == 0.0f && prev.hScroll == 0.0f) {
                    sendQueue_.back().bytes = std::move(packed);
                    sendCv_.notify_one();
                    return;
                }
            }
        }
        sendQueue_.push_back(OutboundMsg{type, std::move(packed)});
    }
    sendCv_.notify_one();
}

void DeviceHostIpcClient::SenderThreadMain() noexcept {
    HANDLE writeEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!writeEv) {
        return;
    }

    for (;;) {
        OutboundMsg msg;
        {
            std::unique_lock lock(sendMutex_);
            sendCv_.wait(lock, [&]() {
                return !sendQueue_.empty() || stop_.load(std::memory_order_acquire);
            });
            if (sendQueue_.empty()) {
                break;
            }
            msg = std::move(sendQueue_.front());
            sendQueue_.pop_front();
        }

        if (!WriteExactOverlapped(hPipe_, msg.bytes.data(), static_cast<uint32_t>(msg.bytes.size()), writeEv, stopEvent_, 3000)) {
            connected_.store(false, std::memory_order_release);
            if (stopEvent_) SetEvent(stopEvent_);
            break;
        }
        if (stop_.load(std::memory_order_acquire)) {
            break;
        }
    }

    CloseHandle(writeEv);
}

void DeviceHostIpcClient::ReaderThreadMain() noexcept {
    HANDLE readEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!readEv) {
        return;
    }

    std::vector<uint8_t> body;
    while (!stop_.load(std::memory_order_acquire)) {
        FrameHeader hdr{};
        if (!ReadExactOverlapped(hPipe_, &hdr, sizeof(hdr), readEv, stopEvent_)) {
            break;
        }
        if (hdr.size > kMaxIpcPayloadBytes) {
            break;
        }
        body.resize(hdr.size);
        if (hdr.size > 0 && !ReadExactOverlapped(hPipe_, body.data(), hdr.size, readEv, stopEvent_)) {
            break;
        }
        HandleInboundMessage(static_cast<DhMsgType>(hdr.type), body.data(), hdr.size);
    }

    CloseHandle(readEv);
    connected_.store(false, std::memory_order_release);
    vmRunning_.store(false, std::memory_order_release);
    LogClientMessage(L"DeviceHostIpcClient: DeviceHost stream closed");
    if (!stop_.load(std::memory_order_acquire) && onSessionExited_) {
        onSessionExited_();
    }
}

void DeviceHostIpcClient::HandleInboundMessage(DhMsgType type, const uint8_t* data, uint32_t size) noexcept {
    switch (type) {
    case DhMsgType::ServerHello:
        if (size >= sizeof(ServerHelloPayload)) {
            ServerHelloPayload p{};
            std::memcpy(&p, data, sizeof(p));
            vmRunning_.store(p.vmRunning != 0, std::memory_order_release);
            LUID luid{};
            luid.HighPart = p.adapterLuidHigh;
            luid.LowPart = p.adapterLuidLow;
            EnsureDisplayStarted((luid.HighPart || luid.LowPart) ? &luid : nullptr, p.displayWidth, p.displayHeight);
            displayHost_.SetFixedFocusMode(p.fixedFocusMode != 0);
            if (p.splashActive != 0 && !displayHost_.IsColdBootSplashActive()) {
                displayHost_.StartColdBootSplash(false);
            }
            LogClientMessage(
                L"DeviceHostIpcClient: ServerHello dhPid=%u vmRunning=%u display=%ux%u luid=%ld:%lu",
                p.deviceHostPid,
                static_cast<unsigned>(p.vmRunning),
                p.displayWidth,
                p.displayHeight,
                luid.HighPart,
                static_cast<unsigned long>(luid.LowPart));
        }
        break;
    case DhMsgType::WindowCreateOrUpdate:
        if (size >= sizeof(WindowCreateOrUpdateHeader)) {
            EnsureDisplayStarted();
            WindowCreateOrUpdateHeader h{};
            std::memcpy(&h, data, sizeof(h));
            if (sizeof(h) + h.titleBytes + h.packageBytes <= size && (h.titleBytes % sizeof(wchar_t)) == 0) {
                std::wstring title;
                if (h.titleBytes > 0) {
                    title.assign(reinterpret_cast<const wchar_t*>(data + sizeof(h)), h.titleBytes / sizeof(wchar_t));
                }
                std::string pkg;
                if (h.packageBytes > 0) {
                    pkg.assign(reinterpret_cast<const char*>(data + sizeof(h) + h.titleBytes), h.packageBytes);
                }
                vmRunning_.store(true, std::memory_order_release);
                displayHost_.CreateOrUpdateTaskWindow(
                    h.taskId, h.wsaDisplayId, h.left, h.top, h.right, h.bottom, title, pkg, h.allowShow != 0);
            }
        }
        break;
    case DhMsgType::WindowFocus:
        if (size >= sizeof(TaskIdPayload)) {
            TaskIdPayload p{};
            std::memcpy(&p, data, sizeof(p));
            displayHost_.FocusTaskWindow(p.taskId);
        }
        break;
    case DhMsgType::WindowDestroy:
        if (size >= sizeof(TaskIdPayload)) {
            TaskIdPayload p{};
            std::memcpy(&p, data, sizeof(p));
            displayHost_.DestroyTaskWindow(p.taskId);
        }
        break;
    case DhMsgType::RefreshAllWindowIcons:
        displayHost_.RefreshAllWindowIcons();
        break;
    case DhMsgType::DestroyLayer:
        if (size >= sizeof(LayerIdPayload)) {
            LayerIdPayload p{};
            std::memcpy(&p, data, sizeof(p));
            displayHost_.DestroyLayer(p.layerId);
        }
        break;
    case DhMsgType::ClearLayerCaches:
        displayHost_.ClearLayerCaches();
        break;
    case DhMsgType::ResetForGuestRestart:
        displayHost_.ResetForGuestRestart();
        break;
    case DhMsgType::SetHostClipboard:
        if ((size % sizeof(wchar_t)) == 0) {
            std::wstring text(reinterpret_cast<const wchar_t*>(data), size / sizeof(wchar_t));
            displayHost_.SetHostClipboardText(text);
        }
        break;
    case DhMsgType::SyncHostClipboardNow:
        displayHost_.SyncHostClipboardNow();
        break;
    case DhMsgType::UpdateImeCursor:
        if (size >= sizeof(ImeCursorPayload)) {
            ImeCursorPayload p{};
            std::memcpy(&p, data, sizeof(p));
            displayHost_.UpdateImeCursorLocation(p.wsaDisplayId, p.androidX, p.androidY);
        }
        break;
    case DhMsgType::PresentGskLayers:
        if (size >= sizeof(uint32_t)) {
            EnsureDisplayStarted();
            uint32_t count = 0;
            std::memcpy(&count, data, sizeof(count));
            if (sizeof(uint32_t) + static_cast<size_t>(count) * sizeof(WireGskLayer) <= size) {
                std::vector<GskLayerDesc> layers;
                layers.reserve(count);
                const uint8_t* ptr = data + sizeof(uint32_t);
                for (uint32_t i = 0; i < count; ++i) {
                    WireGskLayer w{};
                    std::memcpy(&w, ptr, sizeof(w));
                    ptr += sizeof(w);
                    GskLayerDesc l{};
                    l.layerId = w.layerId;
                    l.displayId = w.displayId;
                    l.textureHandle = w.textureHandle;
                    l.fenceHandle = w.fenceHandle;
                    l.fenceValue = w.fenceValue;
                    l.taskId = w.taskId;
                    l.origTaskId = w.origTaskId;
                    l.hwcOrder = w.hwcOrder;
                    l.left = w.left;
                    l.top = w.top;
                    l.right = w.right;
                    l.bottom = w.bottom;
                    l.cropLeft = w.cropLeft;
                    l.cropTop = w.cropTop;
                    l.cropRight = w.cropRight;
                    l.cropBottom = w.cropBottom;
                    l.hasCrop = w.hasCrop != 0;
                    l.isClientLayer = w.isClientLayer != 0;
                    layers.push_back(l);
                }
                displayHost_.PresentGskLayers(layers);
            }
        }
        break;
    case DhMsgType::PresentPixels:
        if (size >= sizeof(PresentPixelsHeader)) {
            EnsureDisplayStarted();
            PresentPixelsHeader h{};
            std::memcpy(&h, data, sizeof(h));
            if (sizeof(h) + h.pixelBytes <= size && h.pixelBytes > 0) {
                displayHost_.PresentPixels(
                    h.taskId, h.width, h.height, h.format, h.stride, data + sizeof(h), h.pixelBytes);
            }
        }
        break;
    case DhMsgType::SplashStart:
        if (size >= sizeof(BoolPayload)) {
            EnsureDisplayStarted();
            BoolPayload p{};
            std::memcpy(&p, data, sizeof(p));
            if (!displayHost_.IsColdBootSplashActive()) {
                displayHost_.StartColdBootSplash(p.value != 0);
            }
        }
        break;
    case DhMsgType::SplashBareReady:
        displayHost_.NotifyColdBootBareReady();
        break;
    case DhMsgType::SplashStop:
        displayHost_.StopColdBootSplash();
        break;
    case DhMsgType::SplashClearSuppression:
        displayHost_.ClearSplashCancelSuppression();
        break;
    case DhMsgType::SetFixedFocusMode:
        if (size >= sizeof(BoolPayload)) {
            BoolPayload p{};
            std::memcpy(&p, data, sizeof(p));
            displayHost_.SetFixedFocusMode(p.value != 0);
        }
        break;
    case DhMsgType::SetDisplayBounds:
        if (size >= sizeof(DisplayBoundsPayload)) {
            DisplayBoundsPayload p{};
            std::memcpy(&p, data, sizeof(p));
            displayHost_.SetDisplayBounds(p.width, p.height);
        }
        break;
    case DhMsgType::SessionExited:
        vmRunning_.store(false, std::memory_order_release);
        LogClientMessage(L"DeviceHostIpcClient: received SessionExited from OpenWsaDeviceHost");
        if (onSessionExited_) {
            onSessionExited_();
        }
        break;
    default:
        break;
    }
}

HRESULT DeviceHostIpcClient::StartSessionFromEnv(bool showBootSplash, void (*onExited)()) noexcept {
    if (!Connect(true, onExited)) {
        return E_FAIL;
    }
    EnsureDisplayStarted();
    if (showBootSplash && !vmRunning_.load(std::memory_order_acquire) && !displayHost_.IsColdBootSplashActive()) {
        displayHost_.StartColdBootSplash(false);
    }
    StartSessionHeader h{};
    h.showBootSplash = showBootSplash ? 1u : 0u;
    h.launchUriBytes = 0;
    EnqueueOutbound(DhMsgType::StartSession, PackMessage(DhMsgType::StartSession, &h, sizeof(h)), false);
    vmRunning_.store(true, std::memory_order_release);
    return S_OK;
}

HRESULT DeviceHostIpcClient::Shutdown() noexcept {
    if (shutdownRequested_.exchange(true, std::memory_order_acq_rel)) {
        return S_OK;
    }
    if (connected_.load(std::memory_order_acquire)) {
        EnqueueOutbound(DhMsgType::ShutdownSession, PackMessage(DhMsgType::ShutdownSession, nullptr, 0), false);
        // Wait briefly for OpenWsaDeviceHost to finish VM teardown and close the stream cleanly.
        const ULONGLONG deadline = GetTickCount64() + 10000ULL;
        while (connected_.load(std::memory_order_acquire) && GetTickCount64() < deadline) {
            Sleep(25);
        }
    } else {
        SendOneShotShutdown();
    }
    Disconnect();
    return S_OK;
}

HRESULT DeviceHostIpcClient::RestartSessionFromEnv(void (*onExited)()) noexcept {
    if (!Connect(true, onExited)) {
        return E_FAIL;
    }
    EnqueueOutbound(DhMsgType::RestartSession, PackMessage(DhMsgType::RestartSession, nullptr, 0), false);
    return S_OK;
}

bool DeviceHostIpcClient::ApplyDeveloperMode(bool enabled) noexcept {
    if (!connected_.load(std::memory_order_acquire)) {
        return true;
    }
    BoolPayload p{enabled ? 1u : 0u};
    EnqueueOutbound(DhMsgType::ApplyDeveloperMode, PackMessage(DhMsgType::ApplyDeveloperMode, &p, sizeof(p)), false);
    return true;
}

void DeviceHostIpcClient::SetFixedFocusMode(bool independent) noexcept {
    displayHost_.SetFixedFocusMode(independent);
    if (connected_.load(std::memory_order_acquire)) {
        BoolPayload p{independent ? 1u : 0u};
        EnqueueOutbound(DhMsgType::UiSetFixedFocusMode, PackMessage(DhMsgType::UiSetFixedFocusMode, &p, sizeof(p)), false);
    }
}

void DeviceHostIpcClient::LaunchUri(const std::wstring& uriOrPkg) noexcept {
    // Fast-path: if the user clicked an app that ALREADY has a live Windows HWND (including minimized!),
    // immediately restore & focus that window instead of sending a duplicate LAUNCH to Android Display 0
    // (which would yank the task off its dedicated per-window VirtualDisplay back onto 1920x1080 Display 0!).
    {
        std::wstring pkg = uriOrPkg;
        if (pkg.rfind(L"wsa://", 0) == 0 || pkg.rfind(L"WSA://", 0) == 0) {
            pkg = pkg.substr(6);
        } else if (pkg.find(L"://") != std::wstring::npos) {
            pkg.clear(); // deeplink URI: always forward to Android
        }
        const size_t cut = pkg.find_first_of(L"/?#");
        if (cut != std::wstring::npos) {
            pkg.resize(cut);
        }
        if (!pkg.empty() && pkg.find(L'.') != std::wstring::npos) {
            std::string pkgUtf8;
            pkgUtf8.reserve(pkg.size());
            bool validPkg = true;
            for (wchar_t ch : pkg) {
                if ((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                    (ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L'_') {
                    pkgUtf8.push_back(static_cast<char>(ch));
                } else {
                    validPkg = false;
                    break;
                }
            }
            if (validPkg && !pkgUtf8.empty()) {
                if (displayHost_.RestoreAndFocusPackage(pkgUtf8)) {
                    return;
                }
                // Debounce rapid double-clicks on the same package (< 900ms) while cold-launching
                // so a 2nd LAUNCH never races with VirtualDisplay binding and yanks the task back to Display 0.
                static std::mutex s_debounceMutex;
                static std::string s_lastPkg;
                static ULONGLONG s_lastTick = 0;
                const ULONGLONG nowTick = GetTickCount64();
                {
                    std::lock_guard dlock(s_debounceMutex);
                    if (s_lastPkg == pkgUtf8 && (nowTick - s_lastTick) < 900ULL) {
                        LogClientMessage(L"DeviceHostIpcClient::LaunchUri: debounced duplicate rapid click for '%hs'", pkgUtf8.c_str());
                        return;
                    }
                    s_lastPkg = pkgUtf8;
                    s_lastTick = nowTick;
                }
            }
        }
    }

    if (!Connect(true, onSessionExited_)) {
        return;
    }
    EnsureDisplayStarted();
    const uint32_t bytes = static_cast<uint32_t>(uriOrPkg.size() * sizeof(wchar_t));
    EnqueueOutbound(DhMsgType::LaunchUri, PackMessage(DhMsgType::LaunchUri, uriOrPkg.data(), bytes), false);
}

void DeviceHostIpcClient::HotplugDisplay(
    uint64_t displayId,
    uint32_t width,
    uint32_t height,
    uint32_t dpi,
    bool connected) noexcept {
    if (!connected_.load(std::memory_order_acquire)) {
        return;
    }
    HotplugDisplayPayload p{};
    p.displayId = displayId;
    p.width = width;
    p.height = height;
    p.dpi = dpi;
    p.connected = connected ? 1u : 0u;
    EnqueueOutbound(DhMsgType::HotplugDisplay, PackMessage(DhMsgType::HotplugDisplay, &p, sizeof(p)), false);
}

} // namespace openwsa::client
