#include "DeviceHostIpcServer.h"
#include "../Common/ClientLog.h"

#include <sddl.h>
#include <algorithm>
#include <cstring>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace openwsa::devicehost {

using namespace openwsa::client;
using namespace openwsa::ipc;

namespace {

DXGI_FORMAT NormalizeCopyFormat(DXGI_FORMAT fmt) noexcept {
    switch (fmt) {
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    default: return fmt;
    }
}

} // namespace

DeviceHostIpcServer::~DeviceHostIpcServer() {
    Stop();
}

bool DeviceHostIpcServer::Start(DeviceHostSessionCallbacks sessionCbs) noexcept {
    if (acceptThread_.joinable()) {
        return true;
    }
    {
        std::lock_guard lock(cbMutex_);
        sessionCbs_ = std::move(sessionCbs);
    }
    stop_.store(false, std::memory_order_release);
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stopEvent_) {
        return false;
    }
    acceptThread_ = std::thread(&DeviceHostIpcServer::AcceptThreadMain, this);
    LogClientMessage(L"DeviceHostIpcServer: listening on %ls", GetDeviceHostStreamPipeName().c_str());
    return true;
}

void DeviceHostIpcServer::Stop() noexcept {
    stop_.store(true, std::memory_order_release);
    if (stopEvent_) {
        SetEvent(stopEvent_);
    }
    {
        std::lock_guard lock(sendMutex_);
        if (activeConnStopEvent_) {
            SetEvent(activeConnStopEvent_);
        }
        sendQueue_.clear();
    }
    sendCv_.notify_all();
    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }
    if (stopEvent_) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
    DetachGpu();
}

bool DeviceHostIpcServer::InitCopyDeviceLocked(ID3D11Device5* peerDevice) noexcept {
    if (!peerDevice) {
        return false;
    }
    IDXGIDevice* peerDxgi = nullptr;
    if (FAILED(peerDevice->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&peerDxgi))) || !peerDxgi) {
        return false;
    }
    IDXGIAdapter* adapter = nullptr;
    HRESULT hr = peerDxgi->GetAdapter(&adapter);
    peerDxgi->Release();
    if (FAILED(hr) || !adapter) {
        return false;
    }

    DXGI_ADAPTER_DESC desc{};
    if (SUCCEEDED(adapter->GetDesc(&desc))) {
        adapterLuid_ = desc.AdapterLuid;
    }

    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
    };
    ID3D11Device* rawDev = nullptr;
    ID3D11DeviceContext* rawCtx = nullptr;
    D3D_FEATURE_LEVEL chosen{};
    hr = D3D11CreateDevice(
        adapter,
        D3D_DRIVER_TYPE_UNKNOWN,
        nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels,
        ARRAYSIZE(levels),
        D3D11_SDK_VERSION,
        &rawDev,
        &chosen,
        &rawCtx);
    adapter->Release();
    if (FAILED(hr) || !rawDev || !rawCtx) {
        if (rawCtx) rawCtx->Release();
        if (rawDev) rawDev->Release();
        return false;
    }

    ID3D11Multithread* mt = nullptr;
    if (SUCCEEDED(rawDev->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt))) && mt) {
        mt->SetMultithreadProtected(TRUE);
        mt->Release();
    }

    ID3D11Device5* dev5 = nullptr;
    ID3D11DeviceContext4* ctx4 = nullptr;
    const HRESULT hrDev = rawDev->QueryInterface(__uuidof(ID3D11Device5), reinterpret_cast<void**>(&dev5));
    const HRESULT hrCtx = rawCtx->QueryInterface(__uuidof(ID3D11DeviceContext4), reinterpret_cast<void**>(&ctx4));
    rawCtx->Release();
    rawDev->Release();
    if (FAILED(hrDev) || FAILED(hrCtx) || !dev5 || !ctx4) {
        if (ctx4) ctx4->Release();
        if (dev5) dev5->Release();
        return false;
    }

    copyDev_ = dev5;
    copyCtx_ = ctx4;
    LogClientMessage(
        L"DeviceHostIpcServer: initialized dedicated Producer Copy D3D11 device (luid=%ld:%lu)",
        adapterLuid_.HighPart,
        static_cast<unsigned long>(adapterLuid_.LowPart));
    return true;
}

void DeviceHostIpcServer::ReleaseLayerStateLocked(LayerCopyState& st) noexcept {
    for (auto& e : st.srcPool) {
        if (e.mutex) e.mutex->Release();
        if (e.tex) e.tex->Release();
    }
    st.srcPool.clear();
    for (auto& s : st.ring) {
        if (s.tex) {
            RetireRingTextureLocked(s.tex);
            s.tex = nullptr;
        }
        s.sharedHandle = 0;
        s.width = 0;
        s.height = 0;
        s.format = DXGI_FORMAT_UNKNOWN;
    }
    st.nextSlot = 0;
    st.lastOutHandle = 0;
}

void DeviceHostIpcServer::RetireRingTextureLocked(ID3D11Texture2D* tex) noexcept {
    if (!tex) {
        return;
    }
    // Defer releasing replaced shared ring textures so:
    //  1) In-flight IPC PresentGskLayers messages never hit OpenSharedResource E_INVALIDARG (0x80070057).
    //  2) Windows D3D11 never immediately recycles a KMT shared handle onto another window/display.
    retiredRingTextures_.push_back(RetiredRingTex{tex, GetTickCount64()});
    ReapRetiredRingTexturesLocked(false);
}

void DeviceHostIpcServer::ReapRetiredRingTexturesLocked(bool releaseAll) noexcept {
    if (releaseAll) {
        for (auto& r : retiredRingTextures_) {
            if (r.tex) {
                r.tex->Release();
            }
        }
        retiredRingTextures_.clear();
        return;
    }
    constexpr size_t kMaxRetiredRing = 32;
    constexpr uint64_t kRetireGraceMs = 2000ULL;
    const uint64_t now = GetTickCount64();
    while (!retiredRingTextures_.empty()) {
        const bool overCap = retiredRingTextures_.size() > kMaxRetiredRing;
        const bool expired = (now >= retiredRingTextures_.front().retiredTick) &&
                             ((now - retiredRingTextures_.front().retiredTick) >= kRetireGraceMs);
        if (!overCap && !expired) {
            break;
        }
        if (retiredRingTextures_.front().tex) {
            retiredRingTextures_.front().tex->Release();
        }
        retiredRingTextures_.pop_front();
    }
}

void DeviceHostIpcServer::ReleaseCopyResourcesLocked() noexcept {
    for (auto& kv : layerStates_) {
        ReleaseLayerStateLocked(kv.second);
    }
    layerStates_.clear();
    for (auto& kv : clientTargetStates_) {
        ReleaseLayerStateLocked(kv.second);
    }
    clientTargetStates_.clear();
    ReapRetiredRingTexturesLocked(true);
    if (copyCtx_) {
        copyCtx_->Release();
        copyCtx_ = nullptr;
    }
    if (copyDev_) {
        copyDev_->Release();
        copyDev_ = nullptr;
    }
    adapterLuid_ = {};
}

void DeviceHostIpcServer::AttachGpu(
    ID3D11Device5* producerDevice,
    ID3D11DeviceContext4* /*producerContext*/,
    uint32_t displayWidth,
    uint32_t displayHeight) noexcept {
    LUID attachedLuid{};
    bool ok = false;
    {
        std::lock_guard lock(gpuMutex_);
        ReleaseCopyResourcesLocked();
        if (displayWidth >= 320 && displayHeight >= 240) {
            displayWidth_.store(displayWidth, std::memory_order_release);
            displayHeight_.store(displayHeight, std::memory_order_release);
        }
        ok = InitCopyDeviceLocked(producerDevice);
        if (!ok) {
            LogClientMessage(L"DeviceHostIpcServer: InitCopyDeviceLocked failed");
        } else {
            attachedLuid = adapterLuid_;
        }
    }
    if (ok && uiConnected_.load(std::memory_order_acquire)) {
        ServerHelloPayload hello{};
        hello.version = kDeviceHostIpcVersion;
        hello.deviceHostPid = GetCurrentProcessId();
        hello.displayWidth = displayWidth_.load(std::memory_order_acquire);
        hello.displayHeight = displayHeight_.load(std::memory_order_acquire);
        hello.adapterLuidHigh = attachedLuid.HighPart;
        hello.adapterLuidLow = attachedLuid.LowPart;
        hello.vmRunning = 1u;
        hello.splashActive = splashActive_.load(std::memory_order_acquire) ? 1u : 0u;
        hello.fixedFocusMode = fixedFocusMode_.load(std::memory_order_acquire) ? 1u : 0u;
        EnqueueOutbound(DhMsgType::ServerHello, PackMessage(DhMsgType::ServerHello, &hello, sizeof(hello)), false);
    }
}

void DeviceHostIpcServer::DetachGpu() noexcept {
    std::lock_guard lock(gpuMutex_);
    ReleaseCopyResourcesLocked();
}

void DeviceHostIpcServer::PurgeDisplayCaches(uint64_t displayId) noexcept {
    {
        std::lock_guard lock(gpuMutex_);
        for (auto it = layerStates_.begin(); it != layerStates_.end(); ) {
            if ((it->first >> 48) == (displayId & 0xFFFFULL)) {
                ReleaseLayerStateLocked(it->second);
                it = layerStates_.erase(it);
            } else {
                ++it;
            }
        }
        auto ctIt = clientTargetStates_.find(displayId);
        if (ctIt != clientTargetStates_.end()) {
            ReleaseLayerStateLocked(ctIt->second);
            clientTargetStates_.erase(ctIt);
        }
    }
    {
        std::lock_guard lock(stateMutex_);
        lastPresentedByDisplay_.erase(displayId);
    }
}

void DeviceHostIpcServer::NotifySessionExited() noexcept {
    EnqueueOutbound(DhMsgType::SessionExited, PackMessage(DhMsgType::SessionExited, nullptr, 0), false);
    // Give sender thread a brief moment to flush SessionExited to UI before closing pipe.
    Sleep(30);
}

DeviceHostIpcServer::CachedSrcTex* DeviceHostIpcServer::ResolveSrcTexLocked(
    LayerCopyState& st,
    uint64_t rawHandle) noexcept {
    if (!copyDev_ || rawHandle == 0) {
        return nullptr;
    }
    for (auto& e : st.srcPool) {
        if (e.rawHandle == rawHandle && e.tex) {
            return &e;
        }
    }
    ID3D11Texture2D* tex = nullptr;
    const HRESULT hr = copyDev_->OpenSharedResource(
        reinterpret_cast<HANDLE>(static_cast<uintptr_t>(rawHandle)),
        __uuidof(ID3D11Texture2D),
        reinterpret_cast<void**>(&tex));
    if (FAILED(hr) || !tex) {
        return nullptr;
    }
    CachedSrcTex fresh{};
    fresh.rawHandle = rawHandle;
    fresh.tex = tex;
    tex->GetDesc(&fresh.desc);
    tex->QueryInterface(__uuidof(IDXGIKeyedMutex), reinterpret_cast<void**>(&fresh.mutex));

    constexpr size_t kMaxSrcPool = 4;
    if (st.srcPool.size() >= kMaxSrcPool) {
        auto& oldest = st.srcPool.front();
        if (oldest.mutex) oldest.mutex->Release();
        if (oldest.tex) oldest.tex->Release();
        st.srcPool.erase(st.srcPool.begin());
    }
    st.srcPool.push_back(fresh);
    return &st.srcPool.back();
}

uint64_t DeviceHostIpcServer::CopyToSharedRingLocked(
    LayerCopyState& st,
    ID3D11Texture2D* srcTex,
    const D3D11_TEXTURE2D_DESC& desc) noexcept {
    if (!copyDev_ || !copyCtx_ || !srcTex || desc.Width == 0 || desc.Height == 0) {
        return 0;
    }
    const uint32_t idx = st.nextSlot % 3u;
    st.nextSlot = (idx + 1u) % 3u;
    SharedRingSlot& slot = st.ring[idx];
    const DXGI_FORMAT normFmt = NormalizeCopyFormat(desc.Format);

    if (!slot.tex || slot.width != desc.Width || slot.height != desc.Height || slot.format != normFmt) {
        if (slot.tex) {
            RetireRingTextureLocked(slot.tex);
            slot.tex = nullptr;
        }
        slot.sharedHandle = 0;
        slot.width = 0;
        slot.height = 0;
        slot.format = DXGI_FORMAT_UNKNOWN;

        D3D11_TEXTURE2D_DESC td{};
        td.Width = desc.Width;
        td.Height = desc.Height;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = normFmt;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        td.MiscFlags = D3D11_RESOURCE_MISC_SHARED;

        ID3D11Texture2D* ringTex = nullptr;
        if (FAILED(copyDev_->CreateTexture2D(&td, nullptr, &ringTex)) || !ringTex) {
            return 0;
        }
        IDXGIResource* dxgiRes = nullptr;
        HANDLE sharedH = nullptr;
        if (SUCCEEDED(ringTex->QueryInterface(__uuidof(IDXGIResource), reinterpret_cast<void**>(&dxgiRes))) && dxgiRes) {
            dxgiRes->GetSharedHandle(&sharedH);
            dxgiRes->Release();
        }
        if (!sharedH) {
            ringTex->Release();
            return 0;
        }
        slot.tex = ringTex;
        slot.sharedHandle = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(sharedH));
        slot.width = desc.Width;
        slot.height = desc.Height;
        slot.format = normFmt;
    }

    copyCtx_->CopyResource(slot.tex, srcTex);
    st.lastOutHandle = slot.sharedHandle;
    return slot.sharedHandle;
}

void DeviceHostIpcServer::SetCallbacks(DisplayCallbacks callbacks) noexcept {
    std::lock_guard lock(cbMutex_);
    displayCbs_ = std::move(callbacks);
}

void DeviceHostIpcServer::SetDisplayBounds(uint32_t displayWidth, uint32_t displayHeight) noexcept {
    if (displayWidth >= 320 && displayHeight >= 240) {
        displayWidth_.store(displayWidth, std::memory_order_release);
        displayHeight_.store(displayHeight, std::memory_order_release);
        DisplayBoundsPayload p{displayWidth, displayHeight};
        EnqueueOutbound(DhMsgType::SetDisplayBounds, PackMessage(DhMsgType::SetDisplayBounds, &p, sizeof(p)), true);
    }
}

std::vector<uint8_t> DeviceHostIpcServer::BuildWindowMsg(const WindowSnapshot& ws) {
    WindowCreateOrUpdateHeader h{};
    h.taskId = ws.taskId;
    h.wsaDisplayId = ws.wsaDisplayId;
    h.left = ws.left;
    h.top = ws.top;
    h.right = ws.right;
    h.bottom = ws.bottom;
    h.allowShow = ws.allowShow ? 1u : 0u;
    h.titleBytes = static_cast<uint32_t>(ws.title.size() * sizeof(wchar_t));
    h.packageBytes = static_cast<uint32_t>(ws.packageName.size());

    const uint32_t payloadSize = static_cast<uint32_t>(sizeof(h)) + h.titleBytes + h.packageBytes;
    std::vector<uint8_t> payload(payloadSize);
    std::memcpy(payload.data(), &h, sizeof(h));
    if (h.titleBytes > 0) {
        std::memcpy(payload.data() + sizeof(h), ws.title.data(), h.titleBytes);
    }
    if (h.packageBytes > 0) {
        std::memcpy(payload.data() + sizeof(h) + h.titleBytes, ws.packageName.data(), h.packageBytes);
    }
    return PackMessage(DhMsgType::WindowCreateOrUpdate, payload.data(), payloadSize);
}

std::vector<uint8_t> DeviceHostIpcServer::BuildPresentLayersMsg(const std::vector<GskLayerDesc>& layers) {
    const uint32_t count = static_cast<uint32_t>(layers.size());
    const uint32_t payloadSize = static_cast<uint32_t>(sizeof(uint32_t) + count * sizeof(WireGskLayer));
    std::vector<uint8_t> payload(payloadSize);
    std::memcpy(payload.data(), &count, sizeof(count));
    uint8_t* dst = payload.data() + sizeof(count);
    for (const auto& l : layers) {
        WireGskLayer w{};
        w.layerId = l.layerId;
        w.displayId = l.displayId;
        w.textureHandle = l.textureHandle;
        w.fenceHandle = 0; // Already waited/copied on Producer!
        w.fenceValue = 0;
        w.taskId = l.taskId;
        w.origTaskId = l.origTaskId;
        w.hwcOrder = l.hwcOrder;
        w.left = l.left;
        w.top = l.top;
        w.right = l.right;
        w.bottom = l.bottom;
        w.cropLeft = l.cropLeft;
        w.cropTop = l.cropTop;
        w.cropRight = l.cropRight;
        w.cropBottom = l.cropBottom;
        w.hasCrop = l.hasCrop ? 1u : 0u;
        w.isClientLayer = l.isClientLayer ? 1u : 0u;
        std::memcpy(dst, &w, sizeof(w));
        dst += sizeof(w);
    }
    return PackMessage(DhMsgType::PresentGskLayers, payload.data(), payloadSize);
}

void DeviceHostIpcServer::CreateOrUpdateTaskWindow(
    int32_t taskId,
    uint64_t wsaDisplayId,
    int32_t left,
    int32_t top,
    int32_t right,
    int32_t bottom,
    const std::wstring& title,
    const std::string& packageName,
    bool allowShow) noexcept {
    WindowSnapshot ws{};
    {
        std::lock_guard lock(stateMutex_);
        auto& entry = windows_[taskId];
        entry.taskId = taskId;
        if (wsaDisplayId != 0) entry.wsaDisplayId = wsaDisplayId;
        entry.left = left;
        entry.top = top;
        entry.right = right;
        entry.bottom = bottom;
        if (!title.empty()) entry.title = title;
        if (!packageName.empty()) entry.packageName = packageName;
        entry.allowShow = allowShow;
        ws = entry;
    }
    EnqueueOutbound(DhMsgType::WindowCreateOrUpdate, BuildWindowMsg(ws), false);
}

void DeviceHostIpcServer::FocusTaskWindow(int32_t taskId) noexcept {
    TaskIdPayload p{taskId};
    EnqueueOutbound(DhMsgType::WindowFocus, PackMessage(DhMsgType::WindowFocus, &p, sizeof(p)), false);
}

void DeviceHostIpcServer::DestroyTaskWindow(int32_t taskId) noexcept {
    {
        std::lock_guard lock(stateMutex_);
        windows_.erase(taskId);
    }
    TaskIdPayload p{taskId};
    EnqueueOutbound(DhMsgType::WindowDestroy, PackMessage(DhMsgType::WindowDestroy, &p, sizeof(p)), false);
}

void DeviceHostIpcServer::RefreshAllWindowIcons() noexcept {
    EnqueueOutbound(DhMsgType::RefreshAllWindowIcons, PackMessage(DhMsgType::RefreshAllWindowIcons, nullptr, 0), true);
}

void DeviceHostIpcServer::DestroyLayer(uint64_t layerId) noexcept {
    {
        std::lock_guard lock(gpuMutex_);
        const uint64_t maskedId = layerId & 0x0000FFFFFFFFFFFFULL;
        for (auto it = layerStates_.begin(); it != layerStates_.end(); ) {
            if ((it->first & 0x0000FFFFFFFFFFFFULL) == maskedId) {
                ReleaseLayerStateLocked(it->second);
                it = layerStates_.erase(it);
            } else {
                ++it;
            }
        }
    }
    LayerIdPayload p{layerId};
    EnqueueOutbound(DhMsgType::DestroyLayer, PackMessage(DhMsgType::DestroyLayer, &p, sizeof(p)), false);
}

void DeviceHostIpcServer::ClearLayerCaches() noexcept {
    {
        std::lock_guard lock(gpuMutex_);
        for (auto& kv : layerStates_) {
            ReleaseLayerStateLocked(kv.second);
        }
        layerStates_.clear();
        for (auto& kv : clientTargetStates_) {
            ReleaseLayerStateLocked(kv.second);
        }
        clientTargetStates_.clear();
    }
    {
        std::lock_guard lock(stateMutex_);
        lastPresentedByDisplay_.clear();
    }
    EnqueueOutbound(DhMsgType::ClearLayerCaches, PackMessage(DhMsgType::ClearLayerCaches, nullptr, 0), false);
}

void DeviceHostIpcServer::ResetForGuestRestart() noexcept {
    ClearLayerCaches();
    {
        std::lock_guard lock(stateMutex_);
        windows_.clear();
    }
    EnqueueOutbound(DhMsgType::ResetForGuestRestart, PackMessage(DhMsgType::ResetForGuestRestart, nullptr, 0), false);
}

void DeviceHostIpcServer::SetHostClipboardText(const std::wstring& text) noexcept {
    const uint32_t bytes = static_cast<uint32_t>(text.size() * sizeof(wchar_t));
    EnqueueOutbound(DhMsgType::SetHostClipboard, PackMessage(DhMsgType::SetHostClipboard, text.data(), bytes), true);
}

void DeviceHostIpcServer::SyncHostClipboardNow() noexcept {
    EnqueueOutbound(DhMsgType::SyncHostClipboardNow, PackMessage(DhMsgType::SyncHostClipboardNow, nullptr, 0), true);
}

void DeviceHostIpcServer::UpdateImeCursorLocation(uint64_t wsaDisplayId, float androidX, float androidY) noexcept {
    ImeCursorPayload p{wsaDisplayId, androidX, androidY};
    EnqueueOutbound(DhMsgType::UpdateImeCursor, PackMessage(DhMsgType::UpdateImeCursor, &p, sizeof(p)), true);
}

bool DeviceHostIpcServer::PresentGskLayers(const std::vector<GskLayerDesc>& layers) noexcept {
    if (layers.empty()) {
        return false;
    }

    std::vector<GskLayerDesc> outLayers = layers;
    std::vector<GskLayerDesc> replayLayers = layers;
    bool anyCopied = false;
    bool needFlush = false;

    {
        std::lock_guard lock(gpuMutex_);
        if (copyDev_ && copyCtx_) {
            std::unordered_map<uint64_t, uint64_t> rawToOutHandle;
            rawToOutHandle.reserve(layers.size());
            const bool uiAlive = uiConnected_.load(std::memory_order_acquire);

            for (size_t i = 0; i < layers.size(); ++i) {
                const auto& lyr = layers[i];
                LayerCopyState& st = lyr.isClientLayer
                    ? clientTargetStates_[lyr.displayId]
                    : layerStates_[MakeLayerKey(lyr.displayId, lyr.layerId)];
                outLayers[i].fenceHandle = 0;
                outLayers[i].fenceValue = 0;
                replayLayers[i].fenceHandle = 0;
                replayLayers[i].fenceValue = 0;

                if (lyr.textureHandle == 0) {
                    // Unchanged retained layer: pass 0 to live UI, keep lastOutHandle for reconnect replay.
                    outLayers[i].textureHandle = 0;
                    replayLayers[i].textureHandle = st.lastOutHandle;
                    continue;
                }

                const auto dupIt = rawToOutHandle.find(lyr.textureHandle);
                if (dupIt != rawToOutHandle.end()) {
                    outLayers[i].textureHandle = dupIt->second;
                    replayLayers[i].textureHandle = dupIt->second;
                    continue;
                }

                // Prefer modern WDDM 2.0+ NT shared handles via OpenSharedResource1 (opened fresh per frame
                // so Windows NT handle value recycling after ColorBuffer destroy can never hit a stale texture).
                // Fall back to cached legacy KMT OpenSharedResource if OpenSharedResource1 fails.
                ID3D11Texture2D* ntSrcTex = nullptr;
                IDXGIKeyedMutex* ntSrcMutex = nullptr;
                D3D11_TEXTURE2D_DESC srcDesc{};
                ID3D11Texture2D* srcTex = nullptr;
                IDXGIKeyedMutex* srcMutex = nullptr;

                if (SUCCEEDED(copyDev_->OpenSharedResource1(
                        reinterpret_cast<HANDLE>(static_cast<uintptr_t>(lyr.textureHandle)),
                        __uuidof(ID3D11Texture2D),
                        reinterpret_cast<void**>(&ntSrcTex))) && ntSrcTex) {
                    ntSrcTex->GetDesc(&srcDesc);
                    ntSrcTex->QueryInterface(__uuidof(IDXGIKeyedMutex), reinterpret_cast<void**>(&ntSrcMutex));
                    srcTex = ntSrcTex;
                    srcMutex = ntSrcMutex;
                } else {
                    CachedSrcTex* src = ResolveSrcTexLocked(st, lyr.textureHandle);
                    if (src && src->tex) {
                        srcTex = src->tex;
                        srcMutex = src->mutex;
                        srcDesc = src->desc;
                    }
                }
                if (!srcTex) {
                    outLayers[i].textureHandle = 0;
                    replayLayers[i].textureHandle = st.lastOutHandle;
                    continue;
                }

                ID3D11Fence* fence = nullptr;
                bool mutexAcquired = false;
                if (lyr.fenceHandle != 0) {
                    if (SUCCEEDED(copyDev_->OpenSharedFence(
                            reinterpret_cast<HANDLE>(static_cast<uintptr_t>(lyr.fenceHandle)),
                            __uuidof(ID3D11Fence),
                            reinterpret_cast<void**>(&fence))) && fence) {
                        copyCtx_->Wait(fence, lyr.fenceValue);
                    }
                } else if (srcMutex) {
                    if (srcMutex->AcquireSync(1, 0) == S_OK ||
                        srcMutex->AcquireSync(1, 4) == S_OK ||
                        srcMutex->AcquireSync(0, 0) == S_OK) {
                        mutexAcquired = true;
                    }
                }

                uint64_t outH = st.lastOutHandle;
                if (mutexAcquired || fence || !srcMutex) {
                    // Always copy to Producer 3-slot shared ring so reconnect replay has fresh VRAM even if UI died!
                    // When UI is dead, we still copy/drain at most once per frame (<0.15ms) and release Key 0 immediately.
                    (void)uiAlive;
                    const uint64_t copiedH = CopyToSharedRingLocked(st, srcTex, srcDesc);
                    if (copiedH != 0) {
                        outH = copiedH;
                        anyCopied = true;
                        needFlush = true;
                    }
                }

                if (mutexAcquired && srcMutex) {
                    srcMutex->ReleaseSync(0);
                }
                if (ntSrcMutex) {
                    ntSrcMutex->Release();
                }
                if (ntSrcTex) {
                    ntSrcTex->Release();
                }
                if (fence) {
                    copyCtx_->Signal(fence, lyr.fenceValue + 1u);
                    fence->Release();
                }

                rawToOutHandle.emplace(lyr.textureHandle, outH);
                outLayers[i].textureHandle = outH;
                replayLayers[i].textureHandle = outH;
            }

            if (needFlush) {
                copyCtx_->Flush();
            }
            if (!retiredRingTextures_.empty()) {
                ReapRetiredRingTexturesLocked(false);
            }
        }
    }

    if (anyCopied) {
        frameCount_.fetch_add(1, std::memory_order_relaxed);
        nonBlackSeen_.store(true, std::memory_order_release);
    }

    const uint64_t batchDisplayId = layers.front().displayId;
    bool hasLiveAppWindow = false;
    {
        std::lock_guard lock(stateMutex_);
        lastPresentedByDisplay_[batchDisplayId] = std::move(replayLayers);
        for (const auto& kv : windows_) {
            if (kv.first > 2 && kv.second.allowShow) {
                hasLiveAppWindow = true;
                break;
            }
        }
    }
    if (anyCopied && hasLiveAppWindow) {
        // Once an app window has presented a live frame, cold-boot splash is done;
        // a future UI shell hot-reconnect must restore windows immediately without replaying splash.
        splashActive_.store(false, std::memory_order_release);
    }

    if (uiConnected_.load(std::memory_order_acquire)) {
        EnqueueOutbound(DhMsgType::PresentGskLayers, BuildPresentLayersMsg(outLayers), true, batchDisplayId);
    }
    return true;
}

bool DeviceHostIpcServer::PresentPixels(
    int32_t taskId,
    int32_t width,
    int32_t height,
    int32_t format,
    int32_t stride,
    const uint8_t* pixels,
    size_t size) noexcept {
    if (!pixels || size == 0 || size > kMaxIpcPayloadBytes - sizeof(PresentPixelsHeader)) {
        return false;
    }
    frameCount_.fetch_add(1, std::memory_order_relaxed);
    nonBlackSeen_.store(true, std::memory_order_release);
    if (!uiConnected_.load(std::memory_order_acquire)) {
        return true;
    }
    PresentPixelsHeader h{};
    h.taskId = taskId;
    h.width = width;
    h.height = height;
    h.format = format;
    h.stride = stride;
    h.pixelBytes = static_cast<uint32_t>(size);
    std::vector<uint8_t> payload(sizeof(h) + size);
    std::memcpy(payload.data(), &h, sizeof(h));
    std::memcpy(payload.data() + sizeof(h), pixels, size);
    EnqueueOutbound(DhMsgType::PresentPixels, PackMessage(DhMsgType::PresentPixels, payload.data(), static_cast<uint32_t>(payload.size())), true);
    return true;
}

void DeviceHostIpcServer::StartColdBootSplash(bool resumeFromColorTiles) noexcept {
    splashActive_.store(true, std::memory_order_release);
    BoolPayload p{resumeFromColorTiles ? 1u : 0u};
    EnqueueOutbound(DhMsgType::SplashStart, PackMessage(DhMsgType::SplashStart, &p, sizeof(p)), false);
}

void DeviceHostIpcServer::NotifyColdBootBareReady() noexcept {
    EnqueueOutbound(DhMsgType::SplashBareReady, PackMessage(DhMsgType::SplashBareReady, nullptr, 0), true);
}

void DeviceHostIpcServer::StopColdBootSplash() noexcept {
    splashActive_.store(false, std::memory_order_release);
    EnqueueOutbound(DhMsgType::SplashStop, PackMessage(DhMsgType::SplashStop, nullptr, 0), true);
}

void DeviceHostIpcServer::ClearSplashCancelSuppression() noexcept {
    EnqueueOutbound(DhMsgType::SplashClearSuppression, PackMessage(DhMsgType::SplashClearSuppression, nullptr, 0), true);
}

void DeviceHostIpcServer::SetFixedFocusMode(bool independent) noexcept {
    fixedFocusMode_.store(independent, std::memory_order_release);
    BoolPayload p{independent ? 1u : 0u};
    EnqueueOutbound(DhMsgType::SetFixedFocusMode, PackMessage(DhMsgType::SetFixedFocusMode, &p, sizeof(p)), true);
}

void DeviceHostIpcServer::EnqueueOutbound(DhMsgType type, std::vector<uint8_t> packed, bool coalesceByType, uint64_t coalesceKey) noexcept {
    if (!uiConnected_.load(std::memory_order_acquire)) {
        return;
    }
    {
        std::lock_guard lock(sendMutex_);
        if (!uiConnected_.load(std::memory_order_acquire)) {
            return;
        }
        if (coalesceByType) {
            for (auto& existing : sendQueue_) {
                if (existing.type == type && existing.coalesceKey == coalesceKey) {
                    existing.bytes = std::move(packed);
                    sendCv_.notify_one();
                    return;
                }
            }
        }
        // Bounded safety cap: never grow unbounded if UI freezes.
        constexpr size_t kMaxQueue = 256;
        if (sendQueue_.size() >= kMaxQueue) {
            for (auto it = sendQueue_.begin(); it != sendQueue_.end(); ++it) {
                if (it->type == DhMsgType::PresentGskLayers || it->type == DhMsgType::PresentPixels) {
                    sendQueue_.erase(it);
                    break;
                }
            }
        }
        sendQueue_.push_back(OutboundMsg{type, coalesceKey, std::move(packed)});
    }
    sendCv_.notify_one();
}

void DeviceHostIpcServer::ReplayStateToNewUi() noexcept {
    std::vector<WindowSnapshot> winSnap;
    std::vector<std::pair<uint64_t, std::vector<GskLayerDesc>>> frameSnaps;
    size_t totalReplayLayers = 0;
    {
        std::lock_guard lock(stateMutex_);
        winSnap.reserve(windows_.size());
        for (const auto& kv : windows_) {
            winSnap.push_back(kv.second);
        }
        frameSnaps.reserve(lastPresentedByDisplay_.size());
        for (const auto& kv : lastPresentedByDisplay_) {
            if (!kv.second.empty()) {
                totalReplayLayers += kv.second.size();
                frameSnaps.push_back(kv);
            }
        }
    }

    ServerHelloPayload hello{};
    hello.version = kDeviceHostIpcVersion;
    hello.deviceHostPid = GetCurrentProcessId();
    hello.displayWidth = displayWidth_.load(std::memory_order_acquire);
    hello.displayHeight = displayHeight_.load(std::memory_order_acquire);
    {
        std::lock_guard gpuLock(gpuMutex_);
        hello.adapterLuidHigh = adapterLuid_.HighPart;
        hello.adapterLuidLow = adapterLuid_.LowPart;
    }
    {
        std::lock_guard cbLock(cbMutex_);
        hello.vmRunning = (sessionCbs_.isVmRunning && sessionCbs_.isVmRunning()) ? 1u : 0u;
    }
    // Never replay cold-boot splash when live app windows already exist (instant hot-reconnect!).
    const bool replaySplash = splashActive_.load(std::memory_order_acquire) && winSnap.empty();
    hello.splashActive = replaySplash ? 1u : 0u;
    hello.fixedFocusMode = fixedFocusMode_.load(std::memory_order_acquire) ? 1u : 0u;
    EnqueueOutbound(DhMsgType::ServerHello, PackMessage(DhMsgType::ServerHello, &hello, sizeof(hello)), false);

    for (const auto& ws : winSnap) {
        EnqueueOutbound(DhMsgType::WindowCreateOrUpdate, BuildWindowMsg(ws), false);
    }
    for (const auto& fs : frameSnaps) {
        EnqueueOutbound(DhMsgType::PresentGskLayers, BuildPresentLayersMsg(fs.second), false, fs.first);
    }
    LogClientMessage(
        L"DeviceHostIpcServer: replayed state to UI (vmRunning=%u windows=%zu displays=%zu replayLayers=%zu)",
        static_cast<unsigned>(hello.vmRunning),
        winSnap.size(),
        frameSnaps.size(),
        totalReplayLayers);
}

void DeviceHostIpcServer::AcceptThreadMain() noexcept {
    PSECURITY_DESCRIPTOR sd = nullptr;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;AU)",
            SDDL_REVISION_1,
            &sd,
            nullptr)) {
        sa.lpSecurityDescriptor = sd;
    }

    const std::wstring pipeName = GetDeviceHostStreamPipeName();
    std::thread activeSessionThread;

    while (!stop_.load(std::memory_order_acquire)) {
        HANDLE hPipe = CreateNamedPipeW(
            pipeName.c_str(),
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            2, // Allow incoming reconnect to immediately replace any stale slot!
            256 * 1024,
            256 * 1024,
            0,
            sd ? &sa : nullptr);
        if (hPipe == INVALID_HANDLE_VALUE) {
            WaitForSingleObject(stopEvent_, 100);
            continue;
        }

        HANDLE connEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        OVERLAPPED ov{};
        ov.hEvent = connEvent;
        BOOL connected = ConnectNamedPipe(hPipe, &ov);
        if (!connected) {
            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING && connEvent) {
                HANDLE waits[2] = {connEvent, stopEvent_};
                const DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                if (w == WAIT_OBJECT_0) {
                    DWORD dummy = 0;
                    connected = GetOverlappedResult(hPipe, &ov, &dummy, FALSE);
                } else {
                    CancelIoEx(hPipe, &ov);
                    DWORD dummy = 0;
                    GetOverlappedResult(hPipe, &ov, &dummy, TRUE);
                }
            } else if (err == ERROR_PIPE_CONNECTED) {
                connected = TRUE;
            }
        }
        if (connEvent) {
            CloseHandle(connEvent);
        }

        if (!connected || stop_.load(std::memory_order_acquire)) {
            CloseHandle(hPipe);
            continue;
        }

        // Single active UI slot: immediately tear down any prior UI connection (ZERO zombie connections!).
        if (activeSessionThread.joinable()) {
            {
                std::lock_guard lock(sendMutex_);
                if (activeConnStopEvent_) {
                    SetEvent(activeConnStopEvent_);
                }
            }
            sendCv_.notify_all();
            activeSessionThread.join();
        }

        activeSessionThread = std::thread(&DeviceHostIpcServer::RunConnectedSession, this, hPipe);
    }

    if (activeSessionThread.joinable()) {
        {
            std::lock_guard lock(sendMutex_);
            if (activeConnStopEvent_) {
                SetEvent(activeConnStopEvent_);
            }
        }
        sendCv_.notify_all();
        activeSessionThread.join();
    }

    if (sd) {
        LocalFree(sd);
    }
}

void DeviceHostIpcServer::SenderThreadMain(HANDLE hPipe, HANDLE connStopEvent) noexcept {
    HANDLE writeEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!writeEv) {
        return;
    }

    for (;;) {
        OutboundMsg msg;
        {
            std::unique_lock lock(sendMutex_);
            sendCv_.wait(lock, [&]() {
                return !sendQueue_.empty() ||
                       WaitForSingleObject(connStopEvent, 0) == WAIT_OBJECT_0 ||
                       stop_.load(std::memory_order_acquire);
            });
            if (sendQueue_.empty()) {
                break;
            }
            msg = std::move(sendQueue_.front());
            sendQueue_.pop_front();
        }

        if (!WriteExactOverlapped(hPipe, msg.bytes.data(), static_cast<uint32_t>(msg.bytes.size()), writeEv, connStopEvent, 3000)) {
            SetEvent(connStopEvent);
            break;
        }
        if (WaitForSingleObject(connStopEvent, 0) == WAIT_OBJECT_0 || stop_.load(std::memory_order_acquire)) {
            break;
        }
    }

    CloseHandle(writeEv);
}

void DeviceHostIpcServer::RunConnectedSession(HANDLE hPipe) noexcept {
    HANDLE connStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE readEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!connStopEvent || !readEv) {
        if (connStopEvent) CloseHandle(connStopEvent);
        if (readEv) CloseHandle(readEv);
        DisconnectNamedPipe(hPipe);
        CloseHandle(hPipe);
        return;
    }

    {
        std::lock_guard lock(sendMutex_);
        sendQueue_.clear();
        activeConnStopEvent_ = connStopEvent;
        uiConnected_.store(true, std::memory_order_release);
    }

    LogClientMessage(L"DeviceHostIpcServer: UI shell connected");
    std::thread senderThread(&DeviceHostIpcServer::SenderThreadMain, this, hPipe, connStopEvent);

    // Push ServerHello + replay any live windows & latest VRAM frames immediately (zero round-trip wait!).
    ReplayStateToNewUi();

    // Pure blocking event-driven reader: 0% CPU when idle, instant wakeup on UI crash/exit (ERROR_BROKEN_PIPE).
    std::vector<uint8_t> body;
    while (!stop_.load(std::memory_order_acquire) && WaitForSingleObject(connStopEvent, 0) != WAIT_OBJECT_0) {
        FrameHeader hdr{};
        if (!ReadExactOverlapped(hPipe, &hdr, sizeof(hdr), readEv, connStopEvent)) {
            break;
        }
        if (hdr.size > kMaxIpcPayloadBytes) {
            LogClientMessage(L"DeviceHostIpcServer: oversized inbound msg type=%u size=%u; disconnecting UI",
                hdr.type, hdr.size);
            break;
        }
        body.resize(hdr.size);
        if (hdr.size > 0 && !ReadExactOverlapped(hPipe, body.data(), hdr.size, readEv, connStopEvent)) {
            break;
        }
        HandleInboundMessage(static_cast<DhMsgType>(hdr.type), body.data(), hdr.size);
    }

    // Tear down connection cleanly: ZERO zombie state.
    uiConnected_.store(false, std::memory_order_release);
    SetEvent(connStopEvent);
    {
        std::lock_guard lock(sendMutex_);
        sendQueue_.clear();
        if (activeConnStopEvent_ == connStopEvent) {
            activeConnStopEvent_ = nullptr;
        }
    }
    sendCv_.notify_all();
    if (senderThread.joinable()) {
        senderThread.join();
    }

    DisconnectNamedPipe(hPipe);
    CloseHandle(hPipe);
    CloseHandle(readEv);
    CloseHandle(connStopEvent);
    LogClientMessage(L"DeviceHostIpcServer: UI shell disconnected cleanly (VM & GPU remain alive)");
}

void DeviceHostIpcServer::HandleInboundMessage(DhMsgType type, const uint8_t* data, uint32_t size) noexcept {
    DisplayCallbacks dcbs;
    DeviceHostSessionCallbacks scbs;
    {
        std::lock_guard lock(cbMutex_);
        dcbs = displayCbs_;
        scbs = sessionCbs_;
    }

    switch (type) {
    case DhMsgType::UiHello:
        if (size >= sizeof(UiHelloPayload)) {
            UiHelloPayload p{};
            std::memcpy(&p, data, sizeof(p));
            LogClientMessage(L"DeviceHostIpcServer: UiHello uiPid=%u display=%ux%u",
                p.uiPid, p.displayWidth, p.displayHeight);
        }
        break;
    case DhMsgType::MouseInput:
        if (size >= sizeof(MouseInputPayload) && dcbs.onMouse) {
            MouseInputPayload p{};
            std::memcpy(&p, data, sizeof(p));
            dcbs.onMouse(p.taskId, p.wsaDisplayId, p.action, p.x, p.y, p.button, p.buttonsMask, p.vScroll, p.hScroll);
        }
        break;
    case DhMsgType::TouchInput:
        if (size >= sizeof(TouchInputPayload) && dcbs.onTouch) {
            TouchInputPayload p{};
            std::memcpy(&p, data, sizeof(p));
            client::TouchFrame f{};
            f.taskId = p.taskId;
            f.wsaDisplayId = p.wsaDisplayId;
            f.touchAction = p.touchAction;
            f.actionPointerIndex = p.actionPointerIndex;
            f.pointerCount = (p.pointerCount <= client::TouchFrame::kMaxPointers) ? p.pointerCount : client::TouchFrame::kMaxPointers;
            for (uint32_t i = 0; i < f.pointerCount; ++i) {
                f.pointers[i].pointerId = p.pointers[i].pointerId;
                f.pointers[i].x = p.pointers[i].x;
                f.pointers[i].y = p.pointers[i].y;
                f.pointers[i].pressure = p.pointers[i].pressure;
                f.pointers[i].toolType = p.pointers[i].toolType;
                f.pointers[i].penButtonDown = p.pointers[i].penButtonDown;
            }
            dcbs.onTouch(f);
        }
        break;
    case DhMsgType::KeyInput:
        if (size >= sizeof(KeyInputPayload) && dcbs.onKey) {
            KeyInputPayload p{};
            std::memcpy(&p, data, sizeof(p));
            dcbs.onKey(p.taskId, p.vk, p.down != 0, p.scanCode);
        }
        break;
    case DhMsgType::UiWindowFocus:
        if (size >= sizeof(WindowBoolPayload) && dcbs.onFocus) {
            WindowBoolPayload p{};
            std::memcpy(&p, data, sizeof(p));
            dcbs.onFocus(p.taskId, p.flag != 0);
        }
        break;
    case DhMsgType::CloseTask:
        if (size >= sizeof(TaskIdPayload) && dcbs.onCloseTask) {
            TaskIdPayload p{};
            std::memcpy(&p, data, sizeof(p));
            dcbs.onCloseTask(p.taskId);
        }
        break;
    case DhMsgType::ResizeTask:
        if (size >= sizeof(ResizeTaskPayload) && dcbs.onResizeTask) {
            ResizeTaskPayload p{};
            std::memcpy(&p, data, sizeof(p));
            dcbs.onResizeTask(p.taskId, p.wsaDisplayId, p.left, p.top, p.right, p.bottom);
        }
        break;
    case DhMsgType::MinimizeTask:
        if (size >= sizeof(WindowBoolPayload) && dcbs.onMinimizeTask) {
            WindowBoolPayload p{};
            std::memcpy(&p, data, sizeof(p));
            dcbs.onMinimizeTask(p.taskId, p.flag != 0);
        }
        break;
    case DhMsgType::DpiChanged:
        if (size >= sizeof(DpiChangedPayload) && dcbs.onDpiChanged) {
            DpiChangedPayload p{};
            std::memcpy(&p, data, sizeof(p));
            dcbs.onDpiChanged(p.monitorWidth, p.monitorHeight, p.androidDpi, p.workLeft, p.workTop, p.workRight, p.workBottom);
        }
        break;
    case DhMsgType::ClipboardChanged:
        if (dcbs.onClipboardChanged && (size % sizeof(wchar_t)) == 0) {
            std::wstring text(reinterpret_cast<const wchar_t*>(data), size / sizeof(wchar_t));
            dcbs.onClipboardChanged(text);
        }
        break;
    case DhMsgType::ImeCommitText:
        if (dcbs.onImeCommitText && (size % sizeof(wchar_t)) == 0) {
            std::wstring text(reinterpret_cast<const wchar_t*>(data), size / sizeof(wchar_t));
            dcbs.onImeCommitText(text);
        }
        break;
    case DhMsgType::ImeComposingText:
        if (dcbs.onImeComposingText && size >= sizeof(int32_t) && ((size - sizeof(int32_t)) % sizeof(wchar_t)) == 0) {
            int32_t cursorPos = 0;
            std::memcpy(&cursorPos, data, sizeof(int32_t));
            const size_t charCount = (size - sizeof(int32_t)) / sizeof(wchar_t);
            std::wstring text;
            if (charCount > 0) {
                text.assign(reinterpret_cast<const wchar_t*>(data + sizeof(int32_t)), charCount);
            }
            dcbs.onImeComposingText(text, cursorPos);
        }
        break;
    case DhMsgType::ImeCompositionState:
        if (size >= sizeof(BoolPayload) && dcbs.onImeCompositionState) {
            BoolPayload p{};
            std::memcpy(&p, data, sizeof(p));
            dcbs.onImeCompositionState(p.value != 0);
        }
        break;
    case DhMsgType::SplashUserClosed:
        if (size >= sizeof(TaskIdPayload)) {
            splashActive_.store(false, std::memory_order_release);
            if (dcbs.onSplashUserClosed) {
                TaskIdPayload p{};
                std::memcpy(&p, data, sizeof(p));
                dcbs.onSplashUserClosed(p.taskId);
            }
        }
        break;
    case DhMsgType::UiThemeChanged:
        if (size >= sizeof(ThemeSyncPayload) && dcbs.onThemeChanged) {
            ThemeSyncPayload p{};
            std::memcpy(&p, data, sizeof(p));
            dcbs.onThemeChanged(p.darkMode != 0, p.accentR, p.accentG, p.accentB);
        }
        break;
    case DhMsgType::StartSession:
        if (size >= sizeof(StartSessionHeader) && scbs.onStartSession) {
            StartSessionHeader h{};
            std::memcpy(&h, data, sizeof(h));
            std::wstring uri;
            if (h.launchUriBytes > 0 &&
                sizeof(h) + h.launchUriBytes <= size &&
                (h.launchUriBytes % sizeof(wchar_t)) == 0) {
                uri.assign(reinterpret_cast<const wchar_t*>(data + sizeof(h)), h.launchUriBytes / sizeof(wchar_t));
            }
            scbs.onStartSession(h.showBootSplash != 0, uri);
        }
        break;
    case DhMsgType::LaunchUri:
        if (scbs.onLaunchUri && (size % sizeof(wchar_t)) == 0) {
            std::wstring uri(reinterpret_cast<const wchar_t*>(data), size / sizeof(wchar_t));
            scbs.onLaunchUri(uri);
        }
        break;
    case DhMsgType::ApplyDeveloperMode:
        if (size >= sizeof(BoolPayload) && scbs.onApplyDeveloperMode) {
            BoolPayload p{};
            std::memcpy(&p, data, sizeof(p));
            scbs.onApplyDeveloperMode(p.value != 0);
        }
        break;
    case DhMsgType::UiSetFixedFocusMode:
        if (size >= sizeof(BoolPayload) && scbs.onSetFixedFocusMode) {
            BoolPayload p{};
            std::memcpy(&p, data, sizeof(p));
            scbs.onSetFixedFocusMode(p.value != 0);
        }
        break;
    case DhMsgType::RestartSession:
        if (scbs.onRestartSession) {
            scbs.onRestartSession();
        }
        break;
    case DhMsgType::ShutdownSession:
        if (scbs.onShutdownSession) {
            scbs.onShutdownSession();
        }
        break;
    case DhMsgType::HotplugDisplay:
        if (size >= sizeof(HotplugDisplayPayload) && scbs.onHotplugDisplay) {
            HotplugDisplayPayload p{};
            std::memcpy(&p, data, sizeof(p));
            scbs.onHotplugDisplay(p.displayId, p.width, p.height, p.dpi, p.connected != 0);
        }
        break;
    default:
        break;
    }
}

bool DeviceHostIpcServer::SelfTestProducerRing(
    ID3D11Device5* producerDevice,
    ID3D11DeviceContext4* producerContext) noexcept {
    if (!producerDevice || !producerContext) {
        return false;
    }

    // Create a simulated gfxstream KMT KeyedMutex texture
    D3D11_TEXTURE2D_DESC td{};
    td.Width = 256;
    td.Height = 256;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

    ID3D11Texture2D* srcTex = nullptr;
    if (FAILED(producerDevice->CreateTexture2D(&td, nullptr, &srcTex)) || !srcTex) {
        return false;
    }
    IDXGIKeyedMutex* srcKm = nullptr;
    IDXGIResource* srcRes = nullptr;
    HANDLE rawH = nullptr;
    if (FAILED(srcTex->QueryInterface(__uuidof(IDXGIKeyedMutex), reinterpret_cast<void**>(&srcKm))) || !srcKm ||
        FAILED(srcTex->QueryInterface(__uuidof(IDXGIResource), reinterpret_cast<void**>(&srcRes))) || !srcRes ||
        FAILED(srcRes->GetSharedHandle(&rawH)) || !rawH) {
        if (srcRes) srcRes->Release();
        if (srcKm) srcKm->Release();
        srcTex->Release();
        return false;
    }
    srcRes->Release();

    DeviceHostIpcServer srv;
    srv.AttachGpu(producerDevice, producerContext, 1920, 1080);

    // Pump 60 simulated frames with NO UI connected (proves gfxstream Key 0 is ALWAYS returned with 0 stall!)
    bool ok = true;
    for (int f = 0; f < 60; ++f) {
        if (srcKm->AcquireSync(0, 50) != S_OK) {
            ok = false;
            break;
        }
        srcKm->ReleaseSync(1);

        GskLayerDesc lyr{};
        lyr.layerId = 42;
        lyr.textureHandle = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(rawH));
        lyr.taskId = 7;
        lyr.left = 0;
        lyr.top = 0;
        lyr.right = 256;
        lyr.bottom = 256;
        srv.PresentGskLayers({lyr});
    }
    // Verify Key 0 is immediately available after the last frame!
    if (ok && srcKm->AcquireSync(0, 50) == S_OK) {
        srcKm->ReleaseSync(0);
    } else {
        ok = false;
    }

    const uint64_t frames = srv.PresentedFrameCount();
    srv.DetachGpu();
    srcKm->Release();
    srcTex->Release();
    return ok && frames == 60u;
}

} // namespace openwsa::devicehost
