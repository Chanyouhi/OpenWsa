#include "VirtioPciTransport.h"

#include <Objbase.h>
#include <algorithm>
#include <cstring>

namespace openwsa::service {

namespace {

// Virtio 1.0 PCI layout on BAR0 (4 KiB)
constexpr uint32_t kBar0CommonCfgOffset = 0x000u;
constexpr uint32_t kBar0CommonCfgLen = 0x040u;
constexpr uint32_t kBar0IsrOffset = 0x100u;
constexpr uint32_t kBar0IsrLen = 0x004u;
constexpr uint32_t kBar0DeviceCfgOffset = 0x200u;
constexpr uint32_t kBar0DeviceCfgLen = 0x100u;
constexpr uint32_t kBar0NotifyOffset = 0x800u;
constexpr uint32_t kBar0NotifyLen = 0x100u;
constexpr uint32_t kBar0NotifyMultiplier = 4u;

// Virtio PCI capability IDs
constexpr uint8_t kPciCapIdVendor = 0x09u;
constexpr uint8_t kPciCapIdMsix = 0x11u;

constexpr uint8_t kVirtioPciCapCommonCfg = 1u;
constexpr uint8_t kVirtioPciCapNotifyCfg = 2u;
constexpr uint8_t kVirtioPciCapIsrCfg = 3u;
constexpr uint8_t kVirtioPciCapDeviceCfg = 4u;
constexpr uint8_t kVirtioPciCapSharedMemoryCfg = 8u;

constexpr uint16_t kVirtqDescFNext = 1u;
constexpr uint16_t kVirtqDescFWrite = 2u;
constexpr uint16_t kVirtqDescFIndirect = 4u;

#pragma pack(push, 1)
struct VirtqDesc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
};

struct VirtqAvailHeader {
    uint16_t flags;
    uint16_t idx;
};

struct VirtqUsedElem {
    uint32_t id;
    uint32_t len;
};

struct VirtqUsedHeader {
    uint16_t flags;
    uint16_t idx;
};
#pragma pack(pop)

void WriteLe16(uint8_t* p, uint16_t v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

void WriteLe32(uint8_t* p, uint32_t v) noexcept {
    std::memcpy(p, &v, sizeof(v));
}

uint32_t ReadLe32(const uint8_t* p) noexcept {
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

uint64_t ReadUintFromBytes(const uint8_t* src, uint64_t len) noexcept {
    uint64_t v = 0;
    const size_t n = static_cast<size_t>((len > sizeof(v)) ? sizeof(v) : len);
    std::memcpy(&v, src, n);
    return v;
}

void WriteUintToBytes(uint8_t* dst, uint64_t len, uint64_t v) noexcept {
    const size_t n = static_cast<size_t>((len > sizeof(v)) ? sizeof(v) : len);
    std::memcpy(dst, &v, n);
}

uint32_t NextCapWrite(
    std::array<uint8_t, 256>& cfg,
    uint8_t& cursor,
    uint8_t& prevNextPtrOffset,
    uint8_t capId,
    uint8_t capLen) noexcept {
    const uint8_t off = cursor;
    cfg[prevNextPtrOffset] = off;
    cfg[off] = capId;
    cfg[off + 1] = 0;
    prevNextPtrOffset = static_cast<uint8_t>(off + 1);
    cursor = static_cast<uint8_t>((cursor + capLen + 3u) & ~3u);
    return off;
}

void WriteVirtioCap(
    std::array<uint8_t, 256>& cfg,
    uint8_t& cursor,
    uint8_t& prevNextPtrOffset,
    uint8_t cfgType,
    uint8_t bar,
    uint8_t id,
    uint32_t offset,
    uint32_t length,
    uint32_t extraU32 = 0,
    bool hasExtraU32 = false) noexcept {
    const uint8_t capLen = hasExtraU32 ? 20u : 16u;
    const uint32_t off = NextCapWrite(cfg, cursor, prevNextPtrOffset, kPciCapIdVendor, capLen);
    cfg[off + 2] = capLen;
    cfg[off + 3] = cfgType;
    cfg[off + 4] = bar;
    cfg[off + 5] = id;
    WriteLe32(&cfg[off + 8], offset);
    WriteLe32(&cfg[off + 12], length);
    if (hasExtraU32) {
        WriteLe32(&cfg[off + 16], extraU32);
    }
}

void WriteVirtioShmCap(
    std::array<uint8_t, 256>& cfg,
    uint8_t& cursor,
    uint8_t& prevNextPtrOffset,
    uint8_t bar,
    uint8_t shmid,
    uint64_t offset,
    uint64_t length) noexcept {
    const uint32_t off = NextCapWrite(cfg, cursor, prevNextPtrOffset, kPciCapIdVendor, 24u);
    cfg[off + 2] = 24u;
    cfg[off + 3] = kVirtioPciCapSharedMemoryCfg;
    cfg[off + 4] = bar;
    cfg[off + 5] = shmid;
    WriteLe32(&cfg[off + 8], static_cast<uint32_t>(offset & 0xFFFFFFFFull));
    WriteLe32(&cfg[off + 12], static_cast<uint32_t>(length & 0xFFFFFFFFull));
    WriteLe32(&cfg[off + 16], static_cast<uint32_t>(offset >> 32));
    WriteLe32(&cfg[off + 20], static_cast<uint32_t>(length >> 32));
}

std::mutex g_transportsMutex;
std::vector<VirtioPciTransport*> g_activeTransports;

} // namespace

VirtioPciTransport::VirtioPciTransport(
    const HdvDeviceHostApi* hdv,
    IVirtioDeviceBackend* backend) noexcept
    : hdv_(hdv), backend_(backend) {
    InitPciConfigSpace();
    std::lock_guard<std::mutex> lk(g_transportsMutex);
    g_activeTransports.push_back(this);
}

VirtioPciTransport::~VirtioPciTransport() {
    {
        std::lock_guard<std::mutex> lk(g_transportsMutex);
        auto it = std::find(g_activeTransports.begin(), g_activeTransports.end(), this);
        if (it != g_activeTransports.end()) {
            g_activeTransports.erase(it);
        }
    }
    Detach();
    SetDeviceHostExtProxy(nullptr);
}

void VirtioPciTransport::ClearAllApertureSlabCaches() noexcept {
    std::vector<VirtioPciTransport*> snapshot;
    {
        std::lock_guard<std::mutex> lk(g_transportsMutex);
        snapshot = g_activeTransports;
    }
    for (VirtioPciTransport* t : snapshot) {
        if (t) {
            t->ClearApertureSlabCache();
        }
    }
}

void VirtioPciTransport::SetDeviceHostExtProxy(IUnknown* extProxy) noexcept {
    if (extProxy_ == extProxy) {
        return;
    }
    if (extProxy_) {
        extProxy_->Release();
        extProxy_ = nullptr;
    }
    if (extProxy) {
        extProxy->AddRef();
        extProxy_ = extProxy;
    }
}

void VirtioPciTransport::InitPciConfigSpace() noexcept {
    pciConfig_.fill(0);
    const uint16_t devId = backend_ ? static_cast<uint16_t>(0x1040u + backend_->VirtioDeviceId()) : 0x105Au;
    const uint16_t subId = backend_ ? backend_->VirtioDeviceId() : 26u;
    const uint8_t baseClass = backend_ ? backend_->PciBaseClass() : 0x08u;
    const uint8_t subClass = backend_ ? backend_->PciSubClass() : 0x80u;

    WriteLe16(&pciConfig_[0x00], 0x1AF4u); // Red Hat / Virtio Vendor ID
    WriteLe16(&pciConfig_[0x02], devId);   // Modern Virtio PCI Device ID
    WriteLe16(&pciConfig_[0x04], 0x0006u); // Command: Memory Space + Bus Master
    WriteLe16(&pciConfig_[0x06], 0x0010u); // Status: Capabilities List present
    pciConfig_[0x08] = 0x01u;              // Revision ID (Virtio 1.0)
    pciConfig_[0x09] = 0x00u;              // ProgIf
    pciConfig_[0x0A] = subClass;           // SubClass
    pciConfig_[0x0B] = baseClass;          // BaseClass
    WriteLe16(&pciConfig_[0x2C], 0x1AF4u); // Subsystem Vendor ID
    WriteLe16(&pciConfig_[0x2E], subId);   // Subsystem Device ID

    uint8_t cursor = 0x40u;
    uint8_t prevNextPtr = 0x34u; // Capabilities Pointer

    // 1. MSI-X capability (Table at BAR2+0x000, PBA at BAR2+0x800, 8 vectors)
    {
        const uint32_t off = NextCapWrite(pciConfig_, cursor, prevNextPtr, kPciCapIdMsix, 12u);
        WriteLe16(&pciConfig_[off + 2], static_cast<uint16_t>(kMaxMsixVectors - 1u));
        WriteLe32(&pciConfig_[off + 4], 0x00000002u); // BIR=2, offset=0x000
        WriteLe32(&pciConfig_[off + 8], 0x00000802u); // BIR=2, offset=0x800
    }

    // 2. Virtio Common / Notify / ISR / Device Config capabilities on BAR0
    WriteVirtioCap(pciConfig_, cursor, prevNextPtr, kVirtioPciCapCommonCfg, 0, 0, kBar0CommonCfgOffset, kBar0CommonCfgLen);
    WriteVirtioCap(pciConfig_, cursor, prevNextPtr, kVirtioPciCapNotifyCfg, 0, 0, kBar0NotifyOffset, kBar0NotifyLen, kBar0NotifyMultiplier, true);
    WriteVirtioCap(pciConfig_, cursor, prevNextPtr, kVirtioPciCapIsrCfg, 0, 0, kBar0IsrOffset, kBar0IsrLen);
    WriteVirtioCap(pciConfig_, cursor, prevNextPtr, kVirtioPciCapDeviceCfg, 0, 0, kBar0DeviceCfgOffset, kBar0DeviceCfgLen);

    // 3. Optional Virtio Shared Memory Region (DAX / HOST_VISIBLE) capability on BAR4
    const uint64_t shmSize = backend_ ? backend_->SharedMemoryBar4SizeBytes() : 0ull;
    if (shmSize > 0) {
        const uint8_t shmId = backend_ ? backend_->SharedMemoryBar4Id() : 0u;
        WriteVirtioShmCap(pciConfig_, cursor, prevNextPtr, 4, shmId, 0, shmSize);
    }
}

void VirtioPciTransport::BuildPciConfigSpaceForTest(std::array<uint8_t, 256>& outConfig) const noexcept {
    std::lock_guard<std::mutex> lock(regMutex_);
    outConfig = pciConfig_;
}

HRESULT VirtioPciTransport::Attach(
    HDV_HOST deviceHost,
    const GUID& deviceClassId,
    const GUID& deviceInstanceId) {
    if (!hdv_ || !hdv_->IsLoaded() || !backend_ || !deviceHost) {
        return E_INVALIDARG;
    }
    if (deviceHandle_) {
        return S_OK;
    }

    instanceId_ = deviceInstanceId;
    stopping_.store(false, std::memory_order_release);
    skipExtProxyTeardown_.store(false, std::memory_order_release);
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stopEvent_) {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    HDV_PCI_DEVICE_INTERFACE iface{};
    iface.Version = HdvPciDeviceInterfaceVersion1;
    iface.Initialize = &VirtioPciTransport::CbInitialize;
    iface.Teardown = &VirtioPciTransport::CbTeardown;
    iface.SetConfiguration = &VirtioPciTransport::CbSetConfiguration;
    iface.GetDetails = &VirtioPciTransport::CbGetDetails;
    iface.Start = &VirtioPciTransport::CbStart;
    iface.Stop = &VirtioPciTransport::CbStop;
    iface.ReadConfigSpace = &VirtioPciTransport::CbReadConfigSpace;
    iface.WriteConfigSpace = &VirtioPciTransport::CbWriteConfigSpace;
    iface.ReadInterceptedMemory = &VirtioPciTransport::CbReadBar;
    iface.WriteInterceptedMemory = &VirtioPciTransport::CbWriteBar;

    const HRESULT hr = hdv_->CreateDeviceInstance(
        deviceHost,
        HdvDeviceTypePCI,
        &deviceClassId,
        &deviceInstanceId,
        &iface,
        this,
        &deviceHandle_);
    if (FAILED(hr)) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
        deviceHandle_ = nullptr;
        return hr;
    }
    return S_OK;
}

void VirtioPciTransport::Detach() noexcept {
    stopping_.store(true, std::memory_order_release);
    skipExtProxyTeardown_.store(true, std::memory_order_release);
    if (stopEvent_) {
        SetEvent(stopEvent_);
    }
    for (uint16_t i = 0; i < kMaxQueues; ++i) {
        TeardownQueue(i);
    }
    ClearApertureSlabCache();
    if (stopEvent_) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
    deviceHandle_ = nullptr;
}

HRESULT VirtioPciTransport::MapBar4Section(
    uint64_t offsetInPages,
    uint64_t lengthInPages,
    HANDLE sectionHandle,
    uint64_t sectionOffsetInPages,
    bool writable) noexcept {
    if (!hdv_ || !deviceHandle_ || !sectionHandle) {
        return E_INVALIDARG;
    }
    const HDV_MMIO_MAPPING_FLAGS flags = writable
        ? HdvMmioMappingFlagWriteable
        : HdvMmioMappingFlagNone;
    HRESULT hr = hdv_->CreateSectionBackedMmioRange(
        deviceHandle_,
        HDV_PCI_BAR4,
        offsetInPages,
        lengthInPages,
        flags,
        sectionHandle,
        sectionOffsetInPages);
    lastPublicMmioHr_.store(hr, std::memory_order_release);
    if (SUCCEEDED(hr) || !extProxy_) {
        return hr;
    }
    // Fallback via IVmDeviceHostExt (IID_8434F839) slot 6: CreateSectionBackedMmioRange
    using CreateMmioFn = HRESULT(STDMETHODCALLTYPE*)(
        IUnknown*, const GUID*, uint8_t, uint64_t, uint64_t, uint32_t, HANDLE, uint64_t);
    auto** vtbl = *reinterpret_cast<void***>(extProxy_);
    return reinterpret_cast<CreateMmioFn>(vtbl[6])(
        extProxy_,
        &instanceId_,
        static_cast<uint8_t>(HDV_PCI_BAR4),
        offsetInPages,
        lengthInPages,
        static_cast<uint32_t>(flags),
        sectionHandle,
        sectionOffsetInPages);
}

HRESULT VirtioPciTransport::UnmapBar4Section(uint64_t offsetInPages) noexcept {
    if (!hdv_ || !deviceHandle_) {
        return E_INVALIDARG;
    }
    if (skipExtProxyTeardown_.load(std::memory_order_acquire)) {
        return S_OK;
    }
    HRESULT hr = hdv_->DestroySectionBackedMmioRange(deviceHandle_, HDV_PCI_BAR4, offsetInPages);
    if (SUCCEEDED(hr) || !extProxy_) {
        return hr;
    }
    // Fallback via IVmDeviceHostExt (IID_8434F839) slot 7: DestroySectionBackedMmioRange
    using DestroyMmioFn = HRESULT(STDMETHODCALLTYPE*)(IUnknown*, const GUID*, uint8_t, uint64_t);
    auto** vtbl = *reinterpret_cast<void***>(extProxy_);
    return reinterpret_cast<DestroyMmioFn>(vtbl[7])(
        extProxy_, &instanceId_, static_cast<uint8_t>(HDV_PCI_BAR4), offsetInPages);
}

bool VirtioPciTransport::CopyWithCachedSlab(
    uint64_t slabBaseGpa,
    uint64_t slabOff,
    uint32_t chunk,
    void* hostBuf,
    bool isWrite) noexcept {
    if (!hdv_ || !deviceHandle_ || !hostBuf || chunk == 0 ||
        slabOff + static_cast<uint64_t>(chunk) > kApertureSlabSize ||
        stopping_.load(std::memory_order_acquire)) {
        return false;
    }

    // Fast path: shared_lock lets concurrent queue workers memcpy safely without blocking eviction.
    {
        std::shared_lock<std::shared_mutex> rlock(slabMutex_);
        const auto it = apertureSlabs_.find(slabBaseGpa);
        if (it != apertureSlabs_.end() && it->second.base) {
            it->second.lastUse = slabUseClock_.fetch_add(1, std::memory_order_relaxed);
            if (isWrite) {
                std::memcpy(static_cast<uint8_t*>(it->second.base) + slabOff, hostBuf, chunk);
            } else {
                std::memcpy(hostBuf, static_cast<const uint8_t*>(it->second.base) + slabOff, chunk);
            }
            return true;
        }
        if (failedSlabs_.find(slabBaseGpa) != failedSlabs_.end()) {
            return false;
        }
    }

    // Slow path: map the 2 MiB slab outside lock, then insert under unique_lock with bounded LRU eviction.
    void* mapped = nullptr;
    const HRESULT hr = hdv_->CreateGuestMemoryAperture(
        deviceHandle_,
        slabBaseGpa,
        static_cast<uint32_t>(kApertureSlabSize),
        false,
        &mapped);

    std::vector<void*> toDestroy;
    {
        std::unique_lock<std::shared_mutex> wlock(slabMutex_);
        if (FAILED(hr) || !mapped) {
            // Do NOT permanently blacklist slab on transient Hyper-V quota pressure (0x80070718);
            // simply fall back to HdvReadGuestMemory / HdvWriteGuestMemory which uses zero apertures!
            constexpr HRESULT kHrNotEnoughQuota = HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            if (hr != kHrNotEnoughQuota && hr != E_OUTOFMEMORY) {
                failedSlabs_.insert(slabBaseGpa);
            }
            return false;
        }
        auto [it, inserted] = apertureSlabs_.emplace(
            slabBaseGpa,
            SlabCacheEntry{mapped, slabUseClock_.fetch_add(1, std::memory_order_relaxed)});
        if (!inserted) {
            // Another queue thread mapped the same slab concurrently; destroy our duplicate outside lock.
            toDestroy.push_back(mapped);
            it->second.lastUse = slabUseClock_.fetch_add(1, std::memory_order_relaxed);
        }
        void* const activeBase = it->second.base;
        if (isWrite) {
            std::memcpy(static_cast<uint8_t*>(activeBase) + slabOff, hostBuf, chunk);
        } else {
            std::memcpy(hostBuf, static_cast<const uint8_t*>(activeBase) + slabOff, chunk);
        }
        // Evict oldest LRU slabs beyond kMaxCachedSlabs (64 MiB/device) while holding unique_lock
        // so zero readers can still reference any evicted slab pointer.
        while (apertureSlabs_.size() > kMaxCachedSlabs) {
            auto victim = apertureSlabs_.end();
            for (auto scan = apertureSlabs_.begin(); scan != apertureSlabs_.end(); ++scan) {
                if (scan->first == slabBaseGpa) {
                    continue;
                }
                if (victim == apertureSlabs_.end() || scan->second.lastUse < victim->second.lastUse) {
                    victim = scan;
                }
            }
            if (victim == apertureSlabs_.end()) {
                break;
            }
            if (victim->second.base) {
                toDestroy.push_back(victim->second.base);
            }
            apertureSlabs_.erase(victim);
        }
    }

    for (void* stale : toDestroy) {
        (void)hdv_->DestroyGuestMemoryAperture(deviceHandle_, stale);
    }
    return true;
}

void VirtioPciTransport::ClearApertureSlabCache() noexcept {
    std::unordered_map<uint64_t, SlabCacheEntry> slabs;
    {
        std::unique_lock<std::shared_mutex> wlock(slabMutex_);
        slabs.swap(apertureSlabs_);
        failedSlabs_.clear();
    }
    if (hdv_ && deviceHandle_) {
        for (const auto& kv : slabs) {
            if (kv.second.base) {
                (void)hdv_->DestroyGuestMemoryAperture(deviceHandle_, kv.second.base);
            }
        }
    }
}

HRESULT VirtioPciTransport::MapGuestMemoryAperture(
    uint64_t gpa,
    uint32_t length,
    bool writeProtected,
    void** outHva,
    void** outApertureBase) noexcept {
    if (outHva) *outHva = nullptr;
    if (outApertureBase) *outApertureBase = nullptr;
    if (!hdv_ || !deviceHandle_ || length == 0 || !outHva || !outApertureBase) {
        return E_INVALIDARG;
    }
    // Always map exact page range for long-lived apertures (virtqueue rings & AttachBacking) so
    // UnmapGuestMemoryAperture deterministically unpins Guest RAM when Android frees the buffer.
    const uint64_t alignedGpa = gpa & ~0xFFFull;
    const uint64_t pageOff = gpa - alignedGpa;
    const uint64_t alignedLen = (pageOff + static_cast<uint64_t>(length) + 0xFFFull) & ~0xFFFull;
    if (alignedLen == 0 || alignedLen > 0xFFFFFFFFull) {
        return E_INVALIDARG;
    }
    void* base = nullptr;
    HRESULT hr = hdv_->CreateGuestMemoryAperture(
        deviceHandle_,
        alignedGpa,
        static_cast<uint32_t>(alignedLen),
        writeProtected,
        &base);
    constexpr HRESULT kHrNotEnoughQuota = HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
    if (FAILED(hr) && (hr == kHrNotEnoughQuota || hr == E_OUTOFMEMORY)) {
        // Reclaim ALL transient 2 MiB DMA slab caches across GPU + all 5 VirtioFS transports
        // and immediately retry so VirtioGPU AttachBacking never fails under resize/app pressure!
        ClearAllApertureSlabCaches();
        base = nullptr;
        hr = hdv_->CreateGuestMemoryAperture(
            deviceHandle_,
            alignedGpa,
            static_cast<uint32_t>(alignedLen),
            writeProtected,
            &base);
    }
    if (FAILED(hr) || !base) {
        return FAILED(hr) ? hr : E_FAIL;
    }
    *outApertureBase = base;
    *outHva = static_cast<uint8_t*>(base) + pageOff;
    return S_OK;
}

void VirtioPciTransport::UnmapGuestMemoryAperture(void* apertureBase) noexcept {
    if (hdv_ && deviceHandle_ && apertureBase) {
        (void)hdv_->DestroyGuestMemoryAperture(deviceHandle_, apertureBase);
    }
}

void VirtioPciTransport::ResetDeviceState() noexcept {
    for (uint16_t i = 0; i < kMaxQueues; ++i) {
        TeardownQueue(i);
    }
    {
        std::lock_guard<std::mutex> lock(regMutex_);
        deviceFeatureSelect_ = 0;
        driverFeatureSelect_ = 0;
        driverFeatures_ = 0;
        msixConfigVector_ = kVirtioMsixNoVector;
        queueSelect_ = 0;
        deviceStatus_ = 0;
        isrStatus_.store(0, std::memory_order_release);
        for (uint16_t i = 0; i < kMaxQueues; ++i) {
            queues_[i].size = backend_ ? backend_->QueueMaxSize(i) : 0;
            queues_[i].msixVector = kVirtioMsixNoVector;
            queues_[i].enable = 0;
            queues_[i].notifyOff = i;
            queues_[i].descGpa = 0;
            queues_[i].availGpa = 0;
            queues_[i].usedGpa = 0;
            queues_[i].lastAvailIdx = 0;
        }
    }
    if (backend_) {
        backend_->OnReset();
    }
    ClearApertureSlabCache();
}

void VirtioPciTransport::ActivateQueue(uint16_t qIdx) noexcept {
    if (qIdx >= kMaxQueues || !hdv_ || !deviceHandle_) {
        return;
    }
    TeardownQueue(qIdx);

    auto& q = queues_[qIdx];
    if (q.size == 0 || q.descGpa == 0 || q.availGpa == 0 || q.usedGpa == 0) {
        return;
    }

    const uint32_t descBytes = static_cast<uint32_t>(q.size) * sizeof(VirtqDesc);
    const uint32_t availBytes = static_cast<uint32_t>(6u + 2u * q.size);
    const uint32_t usedBytes = static_cast<uint32_t>(6u + 8u * q.size);

    // Zero-copy guest memory apertures for descriptor/avail/used rings (supports unaligned rings e.g. cursorq size 64)
    (void)MapGuestMemoryAperture(q.descGpa, descBytes, true, &q.descAperture, &q.descApertureBase);
    (void)MapGuestMemoryAperture(q.availGpa, availBytes, true, &q.availAperture, &q.availApertureBase);
    (void)MapGuestMemoryAperture(q.usedGpa, usedBytes, false, &q.usedAperture, &q.usedApertureBase);

    // Kernel-level fast-path doorbell on BAR0 notify register.
    // Option C2: always try public vmdevicehost.dll RegisterDoorbell FIRST before extProxy_ fallback!
    q.doorbellEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (q.doorbellEvent) {
        const uint64_t notifyOff = static_cast<uint64_t>(kBar0NotifyOffset) +
            static_cast<uint64_t>(qIdx) * kBar0NotifyMultiplier;
        const uint64_t dbFlags =
            static_cast<uint64_t>(static_cast<uint32_t>(HDV_DOORBELL_FLAG_TRIGGER_SIZE_ANY)) |
            static_cast<uint64_t>(static_cast<uint32_t>(HDV_DOORBELL_FLAG_TRIGGER_ANY_VALUE));
        q.doorbellViaExtProxy = false;
        HRESULT hrDb = hdv_->RegisterDoorbell(
            deviceHandle_,
            HDV_PCI_BAR0,
            notifyOff,
            0,
            dbFlags,
            q.doorbellEvent);
        lastPublicDoorbellHr_.store(hrDb, std::memory_order_release);
        if (FAILED(hrDb) && extProxy_) {
            // Fallback via IVmDeviceHostExt (IID_8434F839) slot 4: RegisterDoorbell
            using RegDbFn = HRESULT(STDMETHODCALLTYPE*)(
                IUnknown*, const GUID*, uint8_t, uint64_t, uint64_t, uint64_t, HANDLE);
            auto** vtbl = *reinterpret_cast<void***>(extProxy_);
            hrDb = reinterpret_cast<RegDbFn>(vtbl[4])(
                extProxy_,
                &instanceId_,
                static_cast<uint8_t>(HDV_PCI_BAR0),
                notifyOff,
                0,
                dbFlags,
                q.doorbellEvent);
            if (SUCCEEDED(hrDb)) {
                q.doorbellViaExtProxy = true;
            }
        }
        q.doorbellRegistered = SUCCEEDED(hrDb);
        q.stopRequested.store(false, std::memory_order_release);
        q.workerThread = std::thread(&VirtioPciTransport::QueueWorkerLoop, this, qIdx);
    }
}

void VirtioPciTransport::TeardownQueue(uint16_t qIdx) noexcept {
    if (qIdx >= kMaxQueues) {
        return;
    }
    auto& q = queues_[qIdx];
    if (q.doorbellRegistered && hdv_ && deviceHandle_ && !skipExtProxyTeardown_.load(std::memory_order_acquire)) {
        const uint64_t notifyOff = static_cast<uint64_t>(kBar0NotifyOffset) +
            static_cast<uint64_t>(qIdx) * kBar0NotifyMultiplier;
        const uint64_t dbFlags =
            static_cast<uint64_t>(static_cast<uint32_t>(HDV_DOORBELL_FLAG_TRIGGER_SIZE_ANY)) |
            static_cast<uint64_t>(static_cast<uint32_t>(HDV_DOORBELL_FLAG_TRIGGER_ANY_VALUE));
        if (q.doorbellViaExtProxy && extProxy_) {
            using UnregDbFn = HRESULT(STDMETHODCALLTYPE*)(
                IUnknown*, const GUID*, uint8_t, uint64_t, uint64_t, uint64_t);
            auto** vtbl = *reinterpret_cast<void***>(extProxy_);
            (void)reinterpret_cast<UnregDbFn>(vtbl[5])(
                extProxy_,
                &instanceId_,
                static_cast<uint8_t>(HDV_PCI_BAR0),
                notifyOff,
                0,
                dbFlags);
        } else {
            (void)hdv_->UnregisterDoorbell(
                deviceHandle_,
                HDV_PCI_BAR0,
                notifyOff,
                0,
                dbFlags);
        }
        q.doorbellRegistered = false;
        q.doorbellViaExtProxy = false;
    } else if (q.doorbellRegistered) {
        q.doorbellRegistered = false;
        q.doorbellViaExtProxy = false;
    }
    q.stopRequested.store(true, std::memory_order_release);
    if (q.doorbellEvent) {
        SetEvent(q.doorbellEvent);
    }
    if (q.workerThread.joinable()) {
        q.workerThread.join();
    }
    if (q.doorbellEvent) {
        CloseHandle(q.doorbellEvent);
        q.doorbellEvent = nullptr;
    }
    if (hdv_ && deviceHandle_) {
        if (q.descApertureBase) {
            (void)hdv_->DestroyGuestMemoryAperture(deviceHandle_, q.descApertureBase);
        }
        if (q.availApertureBase) {
            (void)hdv_->DestroyGuestMemoryAperture(deviceHandle_, q.availApertureBase);
        }
        if (q.usedApertureBase) {
            (void)hdv_->DestroyGuestMemoryAperture(deviceHandle_, q.usedApertureBase);
        }
    }
    q.descApertureBase = nullptr;
    q.descAperture = nullptr;
    q.availApertureBase = nullptr;
    q.availAperture = nullptr;
    q.usedApertureBase = nullptr;
    q.usedAperture = nullptr;
}

void VirtioPciTransport::QueueWorkerLoop(uint16_t qIdx) noexcept {
    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (backend_ && backend_->PreferHighPriorityWorker()) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    }
    auto& q = queues_[qIdx];
    HANDLE handles[2] = {stopEvent_, q.doorbellEvent};
    while (!stopping_.load(std::memory_order_acquire) && !q.stopRequested.load(std::memory_order_acquire)) {
        const DWORD w = WaitForMultipleObjects(2, handles, FALSE, 16);
        if (w == WAIT_OBJECT_0 ||
            stopping_.load(std::memory_order_acquire) ||
            q.stopRequested.load(std::memory_order_acquire)) {
            break;
        }
        if (w == WAIT_OBJECT_0 + 1 || w == WAIT_TIMEOUT) {
            DrainQueueBatch(qIdx);
        }
    }
    if (SUCCEEDED(hrCom)) {
        CoUninitialize();
    }
}

bool VirtioPciTransport::ReadGuestBytes(uint64_t gpa, uint32_t len, uint8_t* dst) noexcept {
    if (len == 0) return true;
    if (!hdv_ || !deviceHandle_ || !dst) return false;
    if (!extProxy_ && SUCCEEDED(hdv_->ReadGuestMemory(deviceHandle_, gpa, len, dst))) {
        return true;
    }
    uint64_t curGpa = gpa;
    uint32_t copied = 0;
    uint32_t remaining = len;
    while (remaining > 0) {
        const uint64_t slabBase = curGpa & kApertureSlabMask;
        const uint64_t slabOff = curGpa - slabBase;
        const uint32_t chunk = static_cast<uint32_t>((std::min)(
            static_cast<uint64_t>(remaining), kApertureSlabSize - slabOff));
        if (!CopyWithCachedSlab(slabBase, slabOff, chunk, dst + copied, false)) {
            // Fallback for addresses near MMIO holes where a full 2 MiB slab cannot be mapped
            const uint64_t alignedGpa = curGpa & ~0xFFFull;
            const uint64_t pageOff = curGpa - alignedGpa;
            const uint64_t alignedLen = ((pageOff + chunk + 0xFFFull) & ~0xFFFull);
            void* mapped = nullptr;
            if (FAILED(hdv_->CreateGuestMemoryAperture(
                    deviceHandle_, alignedGpa, static_cast<uint32_t>(alignedLen), true, &mapped)) || !mapped) {
                return false;
            }
            std::memcpy(dst + copied, static_cast<const uint8_t*>(mapped) + pageOff, chunk);
            (void)hdv_->DestroyGuestMemoryAperture(deviceHandle_, mapped);
        }
        curGpa += chunk;
        copied += chunk;
        remaining -= chunk;
    }
    return true;
}

bool VirtioPciTransport::WriteGuestBytes(uint64_t gpa, uint32_t len, const uint8_t* src) noexcept {
    if (len == 0) return true;
    if (!hdv_ || !deviceHandle_ || !src) return false;
    if (!extProxy_ && SUCCEEDED(hdv_->WriteGuestMemory(deviceHandle_, gpa, len, src))) {
        return true;
    }
    uint64_t curGpa = gpa;
    uint32_t copied = 0;
    uint32_t remaining = len;
    while (remaining > 0) {
        const uint64_t slabBase = curGpa & kApertureSlabMask;
        const uint64_t slabOff = curGpa - slabBase;
        const uint32_t chunk = static_cast<uint32_t>((std::min)(
            static_cast<uint64_t>(remaining), kApertureSlabSize - slabOff));
        if (!CopyWithCachedSlab(slabBase, slabOff, chunk, const_cast<uint8_t*>(src + copied), true)) {
            const uint64_t alignedGpa = curGpa & ~0xFFFull;
            const uint64_t pageOff = curGpa - alignedGpa;
            const uint64_t alignedLen = ((pageOff + chunk + 0xFFFull) & ~0xFFFull);
            void* mapped = nullptr;
            if (FAILED(hdv_->CreateGuestMemoryAperture(
                    deviceHandle_, alignedGpa, static_cast<uint32_t>(alignedLen), false, &mapped)) || !mapped) {
                return false;
            }
            std::memcpy(static_cast<uint8_t*>(mapped) + pageOff, src + copied, chunk);
            (void)hdv_->DestroyGuestMemoryAperture(deviceHandle_, mapped);
        }
        curGpa += chunk;
        copied += chunk;
        remaining -= chunk;
    }
    return true;
}

void VirtioPciTransport::DrainQueueBatch(uint16_t qIdx) noexcept {
    auto& q = queues_[qIdx];
    if (!q.enable || q.size == 0 || !backend_ || !hdv_ || !deviceHandle_) {
        return;
    }

    auto readAvailIdx = [&]() -> uint16_t {
        if (q.availAperture) {
            const auto* hdr = reinterpret_cast<const volatile VirtqAvailHeader*>(q.availAperture);
            return hdr->idx;
        }
        VirtqAvailHeader hdr{};
        if (!ReadGuestBytes(q.availGpa, sizeof(hdr), reinterpret_cast<uint8_t*>(&hdr))) {
            return q.lastAvailIdx;
        }
        return hdr.idx;
    };

    auto readAvailRing = [&](uint16_t slot) -> uint16_t {
        if (q.availAperture) {
            const auto* ring = reinterpret_cast<const volatile uint16_t*>(
                static_cast<const uint8_t*>(q.availAperture) + sizeof(VirtqAvailHeader));
            return ring[slot];
        }
        uint16_t head = 0;
        (void)ReadGuestBytes(
            q.availGpa + sizeof(VirtqAvailHeader) + static_cast<uint64_t>(slot) * sizeof(uint16_t),
            sizeof(head),
            reinterpret_cast<uint8_t*>(&head));
        return head;
    };

    auto readDesc = [&](uint16_t idx, VirtqDesc& outDesc) -> bool {
        if (idx >= q.size) return false;
        if (q.descAperture) {
            const auto* table = static_cast<const VirtqDesc*>(q.descAperture);
            outDesc = table[idx];
            return true;
        }
        return ReadGuestBytes(
            q.descGpa + static_cast<uint64_t>(idx) * sizeof(VirtqDesc),
            sizeof(outDesc),
            reinterpret_cast<uint8_t*>(&outDesc));
    };

    auto& inBuf = q.inBuf;
    auto& outBuf = q.outBuf;
    auto& outSegs = q.outSegs;
    bool completedAny = false;

    for (;;) {
        const uint16_t availIdx = readAvailIdx();
        std::atomic_thread_fence(std::memory_order_acquire);
        if (q.lastAvailIdx == availIdx) {
            break;
        }

        const uint16_t head = readAvailRing(static_cast<uint16_t>(q.lastAvailIdx % q.size));
        ++q.lastAvailIdx;

        inBuf.clear();
        outSegs.clear();
        uint32_t totalOutCap = 0;

        uint16_t cur = head;
        uint32_t steps = 0;
        while (steps < q.size) {
            ++steps;
            VirtqDesc d{};
            if (!readDesc(cur, d)) {
                break;
            }
            if ((d.flags & kVirtqDescFIndirect) != 0) {
                const uint32_t count = d.len / sizeof(VirtqDesc);
                std::vector<VirtqDesc> indirect(count);
                if (count > 0 && ReadGuestBytes(
                        d.addr, count * sizeof(VirtqDesc),
                        reinterpret_cast<uint8_t*>(indirect.data()))) {
                    uint16_t icur = 0;
                    uint32_t isteps = 0;
                    while (icur < count && isteps < count) {
                        ++isteps;
                        const auto& id = indirect[icur];
                        if ((id.flags & kVirtqDescFWrite) == 0) {
                            const size_t prev = inBuf.size();
                            inBuf.resize(prev + id.len);
                            (void)ReadGuestBytes(id.addr, id.len, inBuf.data() + prev);
                        } else {
                            outSegs.push_back({id.addr, id.len, true});
                            totalOutCap += id.len;
                        }
                        if ((id.flags & kVirtqDescFNext) == 0) break;
                        icur = id.next;
                    }
                }
                break;
            }

            if ((d.flags & kVirtqDescFWrite) == 0) {
                const size_t prev = inBuf.size();
                inBuf.resize(prev + d.len);
                (void)ReadGuestBytes(d.addr, d.len, inBuf.data() + prev);
            } else {
                outSegs.push_back({d.addr, d.len, true});
                totalOutCap += d.len;
            }

            if ((d.flags & kVirtqDescFNext) == 0) {
                break;
            }
            cur = d.next;
        }

        outBuf.resize(totalOutCap);
        const uint32_t written = backend_->HandleQueueRequest(
            qIdx,
            inBuf.data(),
            static_cast<uint32_t>(inBuf.size()),
            outBuf.data(),
            totalOutCap);

        const uint32_t clampedWritten = std::min<uint32_t>(written, totalOutCap);
        uint32_t offset = 0;
        for (const auto& seg : outSegs) {
            if (offset >= clampedWritten) {
                break;
            }
            const uint32_t chunk = std::min<uint32_t>(seg.length, clampedWritten - offset);
            (void)WriteGuestBytes(seg.gpa, chunk, outBuf.data() + offset);
            offset += chunk;
        }

        // Publish to used ring
        VirtqUsedElem elem{head, clampedWritten};
        if (q.usedAperture) {
            auto* uhdr = reinterpret_cast<volatile VirtqUsedHeader*>(q.usedAperture);
            const uint16_t uIdx = uhdr->idx;
            auto* ring = reinterpret_cast<VirtqUsedElem*>(
                static_cast<uint8_t*>(q.usedAperture) + sizeof(VirtqUsedHeader));
            ring[uIdx % q.size] = elem;
            std::atomic_thread_fence(std::memory_order_release);
            uhdr->idx = static_cast<uint16_t>(uIdx + 1u);
        } else {
            VirtqUsedHeader uhdr{};
            if (ReadGuestBytes(q.usedGpa, sizeof(uhdr), reinterpret_cast<uint8_t*>(&uhdr))) {
                const uint64_t elemGpa = q.usedGpa + sizeof(VirtqUsedHeader) +
                    static_cast<uint64_t>(uhdr.idx % q.size) * sizeof(VirtqUsedElem);
                (void)WriteGuestBytes(elemGpa, sizeof(elem), reinterpret_cast<const uint8_t*>(&elem));
                uhdr.idx = static_cast<uint16_t>(uhdr.idx + 1u);
                (void)WriteGuestBytes(q.usedGpa, sizeof(uhdr), reinterpret_cast<const uint8_t*>(&uhdr));
            }
        }
        completedAny = true;
    }

    if (completedAny) {
        SignalQueueInterrupt(qIdx);
    }
}

void VirtioPciTransport::SignalQueueInterrupt(uint16_t qIdx) noexcept {
    if (!hdv_ || !deviceHandle_) {
        return;
    }
    isrStatus_.fetch_or(0x1u, std::memory_order_release);

    uint64_t addr = 0;
    uint32_t data = 0;
    bool fire = false;
    {
        std::lock_guard<std::mutex> lock(regMutex_);
        if (msixEnabled_ && !msixFunctionMask_ && qIdx < kMaxQueues) {
            const uint16_t vec = queues_[qIdx].msixVector;
            if (vec < kMaxMsixVectors && (msixTable_[vec].vectorCtrl & 1u) == 0 && msixTable_[vec].msgAddr != 0) {
                addr = msixTable_[vec].msgAddr;
                data = msixTable_[vec].msgData;
                fire = true;
            }
        }
    }
    if (fire) {
        (void)hdv_->DeliverGuestInterrupt(deviceHandle_, addr, data);
    }
}

// ============================================================================
// HDV_PCI_DEVICE_INTERFACE static callbacks
// ============================================================================

HRESULT CALLBACK VirtioPciTransport::CbInitialize(void* ctx) {
    auto* self = static_cast<VirtioPciTransport*>(ctx);
    if (!self) return E_POINTER;
    self->ResetDeviceState();
    return S_OK;
}

void CALLBACK VirtioPciTransport::CbTeardown(void* ctx) {
    auto* self = static_cast<VirtioPciTransport*>(ctx);
    if (self) {
        self->skipExtProxyTeardown_.store(true, std::memory_order_release);
        self->ResetDeviceState();
    }
}

HRESULT CALLBACK VirtioPciTransport::CbSetConfiguration(void* /*ctx*/, UINT32 /*count*/, const LPCWSTR* /*values*/) {
    return S_OK;
}

HRESULT CALLBACK VirtioPciTransport::CbGetDetails(
    void* ctx,
    PHDV_PCI_PNP_ID pnpId,
    UINT32 barCount,
    UINT32* probedBars) {
    auto* self = static_cast<VirtioPciTransport*>(ctx);
    if (!self || !pnpId) return E_POINTER;

    const uint16_t devId = self->backend_ ? static_cast<uint16_t>(0x1040u + self->backend_->VirtioDeviceId()) : 0x105Au;
    const uint16_t subId = self->backend_ ? self->backend_->VirtioDeviceId() : 26u;

    pnpId->VendorID = 0x1AF4u;
    pnpId->DeviceID = devId;
    pnpId->RevisionID = 0x01u;
    pnpId->ProgIf = 0x00u;
    pnpId->SubClass = self->backend_ ? self->backend_->PciSubClass() : 0x80u;
    pnpId->BaseClass = self->backend_ ? self->backend_->PciBaseClass() : 0x08u;
    pnpId->SubVendorID = 0x1AF4u;
    pnpId->SubSystemID = subId;

    if (probedBars && barCount >= 6) {
        // BAR0+BAR1: 64-bit MMIO, 4 KiB
        probedBars[0] = 0xFFFFF004u;
        probedBars[1] = 0xFFFFFFFFu;
        // BAR2+BAR3: 64-bit MMIO, 4 KiB (MSI-X)
        probedBars[2] = 0xFFFFF004u;
        probedBars[3] = 0xFFFFFFFFu;
        // BAR4+BAR5: optional 64-bit prefetchable DAX window (must be power of 2)
        const uint64_t shmSize = self->backend_ ? self->backend_->SharedMemoryBar4SizeBytes() : 0ull;
        if (shmSize > 0) {
            const uint64_t mask = ~(shmSize - 1ull);
            probedBars[4] = static_cast<uint32_t>((mask & 0xFFFFFFF0ull) | 0x0Cull); // 64-bit + prefetchable
            probedBars[5] = static_cast<uint32_t>(mask >> 32);
        } else {
            probedBars[4] = 0u;
            probedBars[5] = 0u;
        }
    }
    return S_OK;
}

HRESULT CALLBACK VirtioPciTransport::CbStart(void* /*ctx*/) {
    return S_OK;
}

void CALLBACK VirtioPciTransport::CbStop(void* ctx) {
    auto* self = static_cast<VirtioPciTransport*>(ctx);
    if (self) {
        self->skipExtProxyTeardown_.store(true, std::memory_order_release);
        self->ResetDeviceState();
    }
}

HRESULT CALLBACK VirtioPciTransport::CbReadConfigSpace(void* ctx, UINT32 offset, UINT32* value) {
    auto* self = static_cast<VirtioPciTransport*>(ctx);
    if (!self || !value) return E_POINTER;
    if (offset + 4 > self->pciConfig_.size()) {
        *value = 0;
        return S_OK;
    }
    std::lock_guard<std::mutex> lock(self->regMutex_);
    *value = ReadLe32(&self->pciConfig_[offset]);
    return S_OK;
}

HRESULT CALLBACK VirtioPciTransport::CbWriteConfigSpace(void* ctx, UINT32 offset, UINT32 value) {
    auto* self = static_cast<VirtioPciTransport*>(ctx);
    if (!self) return E_POINTER;
    if (offset + 4 > self->pciConfig_.size()) {
        return S_OK;
    }
    std::lock_guard<std::mutex> lock(self->regMutex_);
    // Track MSI-X control register at cap 0x40 + 2 (bits 31=enable, 30=function mask in dword 0x40)
    if (offset == 0x40u) {
        const uint16_t ctrl = static_cast<uint16_t>(value >> 16);
        self->msixEnabled_ = (ctrl & 0x8000u) != 0;
        self->msixFunctionMask_ = (ctrl & 0x4000u) != 0;
        const uint16_t kept = static_cast<uint16_t>((ctrl & 0xC000u) | (kMaxMsixVectors - 1u));
        WriteLe16(&self->pciConfig_[0x42], kept);
    } else if (offset == 0x04u) {
        WriteLe16(&self->pciConfig_[0x04], static_cast<uint16_t>(value & 0xFFFFu));
    }
    return S_OK;
}

HRESULT CALLBACK VirtioPciTransport::CbReadBar(
    void* ctx,
    HDV_PCI_BAR_SELECTOR bar,
    UINT64 offset,
    UINT64 length,
    BYTE* value) {
    auto* self = static_cast<VirtioPciTransport*>(ctx);
    if (!self || !value) return E_POINTER;
    if (bar == HDV_PCI_BAR0) return self->ReadBar0(offset, length, value);
    if (bar == HDV_PCI_BAR2) return self->ReadBar2(offset, length, value);
    std::memset(value, 0, static_cast<size_t>(length));
    return S_OK;
}

HRESULT CALLBACK VirtioPciTransport::CbWriteBar(
    void* ctx,
    HDV_PCI_BAR_SELECTOR bar,
    UINT64 offset,
    UINT64 length,
    const BYTE* value) {
    auto* self = static_cast<VirtioPciTransport*>(ctx);
    if (!self || !value) return E_POINTER;
    if (bar == HDV_PCI_BAR0) return self->WriteBar0(offset, length, value);
    if (bar == HDV_PCI_BAR2) return self->WriteBar2(offset, length, value);
    return S_OK;
}

HRESULT VirtioPciTransport::ReadBar0(uint64_t offset, uint64_t length, uint8_t* value) noexcept {
    std::memset(value, 0, static_cast<size_t>(length));

    if (offset >= kBar0IsrOffset && offset < kBar0IsrOffset + kBar0IsrLen) {
        const uint8_t isr = isrStatus_.exchange(0, std::memory_order_acq_rel);
        WriteUintToBytes(value, length, isr);
        return S_OK;
    }

    if (offset >= kBar0DeviceCfgOffset && offset < kBar0DeviceCfgOffset + kBar0DeviceCfgLen) {
        if (backend_) {
            backend_->ReadDeviceConfig(
                static_cast<uint32_t>(offset - kBar0DeviceCfgOffset),
                static_cast<uint32_t>(length),
                value);
        }
        return S_OK;
    }

    if (offset < kBar0CommonCfgLen) {
        std::lock_guard<std::mutex> lock(regMutex_);
        const uint64_t features = backend_ ? backend_->DeviceFeatures() : (1ull << 32);
        const uint16_t numQueues = backend_ ? std::min<uint16_t>(backend_->QueueCount(), kMaxQueues) : 0;
        const uint16_t qSel = (queueSelect_ < kMaxQueues) ? queueSelect_ : 0u;
        uint64_t out = 0;

        switch (offset) {
        case 0x00: out = deviceFeatureSelect_; break;
        case 0x04: out = (deviceFeatureSelect_ == 0) ? (features & 0xFFFFFFFFull) : (features >> 32); break;
        case 0x08: out = driverFeatureSelect_; break;
        case 0x0C: out = (driverFeatureSelect_ == 0) ? (driverFeatures_ & 0xFFFFFFFFull) : (driverFeatures_ >> 32); break;
        case 0x10: out = msixConfigVector_; break;
        case 0x12: out = numQueues; break;
        case 0x14: out = deviceStatus_; break;
        case 0x15: out = configGeneration_; break;
        case 0x16: out = queueSelect_; break;
        case 0x18: out = queues_[qSel].size; break;
        case 0x1A: out = queues_[qSel].msixVector; break;
        case 0x1C: out = queues_[qSel].enable; break;
        case 0x1E: out = queues_[qSel].notifyOff; break;
        case 0x20: out = queues_[qSel].descGpa & 0xFFFFFFFFull; break;
        case 0x24: out = queues_[qSel].descGpa >> 32; break;
        case 0x28: out = queues_[qSel].availGpa & 0xFFFFFFFFull; break;
        case 0x2C: out = queues_[qSel].availGpa >> 32; break;
        case 0x30: out = queues_[qSel].usedGpa & 0xFFFFFFFFull; break;
        case 0x34: out = queues_[qSel].usedGpa >> 32; break;
        default: break;
        }
        WriteUintToBytes(value, length, out);
    }
    return S_OK;
}

HRESULT VirtioPciTransport::WriteBar0(uint64_t offset, uint64_t length, const uint8_t* value) noexcept {
    const uint64_t val = ReadUintFromBytes(value, length);

    // Fallback MMIO notify if doorbell was not registered
    if (offset >= kBar0NotifyOffset && offset < kBar0NotifyOffset + kBar0NotifyLen) {
        const uint16_t qIdx = static_cast<uint16_t>((offset - kBar0NotifyOffset) / kBar0NotifyMultiplier);
        if (qIdx < kMaxQueues && queues_[qIdx].doorbellEvent) {
            SetEvent(queues_[qIdx].doorbellEvent);
        }
        return S_OK;
    }

    if (offset >= kBar0DeviceCfgOffset && offset < kBar0DeviceCfgOffset + kBar0DeviceCfgLen) {
        if (backend_) {
            backend_->WriteDeviceConfig(
                static_cast<uint32_t>(offset - kBar0DeviceCfgOffset),
                static_cast<uint32_t>(length),
                value);
        }
        return S_OK;
    }

    if (offset < kBar0CommonCfgLen) {
        bool needReset = false;
        uint16_t queueToActivate = 0xFFFFu;

        {
            std::lock_guard<std::mutex> lock(regMutex_);
            const uint16_t qSel = (queueSelect_ < kMaxQueues) ? queueSelect_ : 0u;
            switch (offset) {
            case 0x00: deviceFeatureSelect_ = static_cast<uint32_t>(val); break;
            case 0x08: driverFeatureSelect_ = static_cast<uint32_t>(val); break;
            case 0x0C:
                if (driverFeatureSelect_ == 0) {
                    driverFeatures_ = (driverFeatures_ & 0xFFFFFFFF00000000ull) | (val & 0xFFFFFFFFull);
                } else {
                    driverFeatures_ = (driverFeatures_ & 0xFFFFFFFFull) | ((val & 0xFFFFFFFFull) << 32);
                }
                break;
            case 0x10: msixConfigVector_ = static_cast<uint16_t>(val); break;
            case 0x14:
                deviceStatus_ = static_cast<uint8_t>(val);
                if (deviceStatus_ == 0) {
                    needReset = true;
                }
                break;
            case 0x16: queueSelect_ = static_cast<uint16_t>(val); break;
            case 0x18:
                if (backend_) {
                    queues_[qSel].size = std::min<uint16_t>(static_cast<uint16_t>(val), backend_->QueueMaxSize(qSel));
                }
                break;
            case 0x1A: queues_[qSel].msixVector = static_cast<uint16_t>(val); break;
            case 0x1C:
                queues_[qSel].enable = static_cast<uint16_t>(val);
                if (queues_[qSel].enable != 0) {
                    queueToActivate = qSel;
                }
                break;
            case 0x20:
                queues_[qSel].descGpa = (queues_[qSel].descGpa & 0xFFFFFFFF00000000ull) | (val & 0xFFFFFFFFull);
                break;
            case 0x24:
                queues_[qSel].descGpa = (queues_[qSel].descGpa & 0xFFFFFFFFull) | ((val & 0xFFFFFFFFull) << 32);
                break;
            case 0x28:
                queues_[qSel].availGpa = (queues_[qSel].availGpa & 0xFFFFFFFF00000000ull) | (val & 0xFFFFFFFFull);
                break;
            case 0x2C:
                queues_[qSel].availGpa = (queues_[qSel].availGpa & 0xFFFFFFFFull) | ((val & 0xFFFFFFFFull) << 32);
                break;
            case 0x30:
                queues_[qSel].usedGpa = (queues_[qSel].usedGpa & 0xFFFFFFFF00000000ull) | (val & 0xFFFFFFFFull);
                break;
            case 0x34:
                queues_[qSel].usedGpa = (queues_[qSel].usedGpa & 0xFFFFFFFFull) | ((val & 0xFFFFFFFFull) << 32);
                break;
            default: break;
            }
        }

        if (needReset) {
            ResetDeviceState();
        } else if (queueToActivate != 0xFFFFu) {
            ActivateQueue(queueToActivate);
        }
    }
    return S_OK;
}

HRESULT VirtioPciTransport::ReadBar2(uint64_t offset, uint64_t length, uint8_t* value) noexcept {
    std::memset(value, 0, static_cast<size_t>(length));
    std::lock_guard<std::mutex> lock(regMutex_);
    if (offset < kMaxMsixVectors * 16ull) {
        const size_t idx = static_cast<size_t>(offset / 16ull);
        const uint64_t field = offset % 16ull;
        uint64_t out = 0;
        if (field == 0) out = msixTable_[idx].msgAddr & 0xFFFFFFFFull;
        else if (field == 4) out = msixTable_[idx].msgAddr >> 32;
        else if (field == 8) out = msixTable_[idx].msgData;
        else if (field == 12) out = msixTable_[idx].vectorCtrl;
        WriteUintToBytes(value, length, out);
    }
    return S_OK;
}

HRESULT VirtioPciTransport::WriteBar2(uint64_t offset, uint64_t length, const uint8_t* value) noexcept {
    const uint64_t val = ReadUintFromBytes(value, length);
    std::lock_guard<std::mutex> lock(regMutex_);
    if (offset < kMaxMsixVectors * 16ull) {
        const size_t idx = static_cast<size_t>(offset / 16ull);
        const uint64_t field = offset % 16ull;
        if (field == 0) {
            msixTable_[idx].msgAddr = (msixTable_[idx].msgAddr & 0xFFFFFFFF00000000ull) | (val & 0xFFFFFFFFull);
        } else if (field == 4) {
            msixTable_[idx].msgAddr = (msixTable_[idx].msgAddr & 0xFFFFFFFFull) | ((val & 0xFFFFFFFFull) << 32);
        } else if (field == 8) {
            msixTable_[idx].msgData = static_cast<uint32_t>(val);
        } else if (field == 12) {
            msixTable_[idx].vectorCtrl = static_cast<uint32_t>(val);
        }
    }
    return S_OK;
}

} // namespace openwsa::service
