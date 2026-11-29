#pragma once

#include "HdvDeviceHost.h"

#include <Windows.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace openwsa::service {

// Descriptor segment decoded from a Virtio 1.0 split virtqueue chain.
struct VirtioSgSegment {
    uint64_t gpa = 0;
    uint32_t length = 0;
    bool writable = false;
};

// Callback interface implemented by concrete Virtio devices (Virtio-GPU, VirtioFS, etc.).
class IVirtioDeviceBackend {
public:
    virtual ~IVirtioDeviceBackend() = default;

    virtual uint16_t VirtioDeviceId() const noexcept = 0;          // e.g. 16 (0x10) GPU, 26 (0x1A) VirtioFS
    virtual uint8_t PciBaseClass() const noexcept { return 0x08u; } // 0x03 for Display, 0x08 for System Peripheral
    virtual uint8_t PciSubClass() const noexcept { return 0x80u; }
    virtual uint64_t DeviceFeatures() const noexcept = 0;          // VIRTIO_F_VERSION_1 | ...
    virtual uint16_t QueueCount() const noexcept = 0;              // e.g. 2 (controlq+cursorq / hiprio+request)
    virtual uint16_t QueueMaxSize(uint16_t queueIndex) const noexcept = 0;
    virtual uint8_t SharedMemoryBar4Id() const noexcept { return 0u; } // 0=VirtioFS DAX, 1=VirtioGPU HOST_VISIBLE
    virtual uint64_t SharedMemoryBar4SizeBytes() const noexcept { return 0; } // e.g. 2-4 GiB BAR4
    virtual bool PreferHighPriorityWorker() const noexcept { return false; }
    virtual void ReadDeviceConfig(uint32_t offset, uint32_t length, uint8_t* outBuf) const noexcept = 0;
    virtual void WriteDeviceConfig(uint32_t /*offset*/, uint32_t /*length*/, const uint8_t* /*inBuf*/) noexcept {}

    // Processes a single virtqueue descriptor chain.
    // `inData` holds all concatenated guest-readable (OUT) bytes;
    // `outData` receives device-writable (IN) response bytes.
    // Returns bytes written to `outData`.
    virtual uint32_t HandleQueueRequest(
        uint16_t queueIndex,
        const uint8_t* inData,
        uint32_t inSize,
        uint8_t* outData,
        uint32_t outCap) noexcept = 0;

    virtual void OnReset() noexcept {}
};

// Modern Virtio-PCI 1.0 transport backed by Hyper-V Device Virtualization (vmdevicehost.dll).
// Features:
//  - BAR0 (4 KiB, 64-bit): Common Cfg, ISR, Device Cfg, Notify Doorbells
//  - BAR2 (4 KiB, 64-bit): MSI-X Table & PBA (up to 8 vectors)
//  - BAR4 (optional, 64-bit): Shared Memory DAX Window (section-backed MMIO)
//  - Zero-copy virtqueue ring aperture mapping + kernel doorbell events + batched MSI-X delivery
class VirtioPciTransport final {
public:
    VirtioPciTransport(
        const HdvDeviceHostApi* hdv,
        IVirtioDeviceBackend* backend) noexcept;
    ~VirtioPciTransport();

    VirtioPciTransport(const VirtioPciTransport&) = delete;
    VirtioPciTransport& operator=(const VirtioPciTransport&) = delete;

    HRESULT Attach(HDV_HOST deviceHost, const GUID& deviceClassId, const GUID& deviceInstanceId);
    void Detach() noexcept;

    // Optional Hyper-V IVmDeviceHostExt (IID_8434F839) proxy for unprivileged user-session device hosts
    void SetDeviceHostExtProxy(IUnknown* extProxy) noexcept;

    HDV_DEVICE DeviceHandle() const noexcept { return deviceHandle_; }
    const GUID& InstanceId() const noexcept { return instanceId_; }

    // Section-backed DAX mapping on BAR4 (offset/length in 4 KiB pages)
    HRESULT MapBar4Section(
        uint64_t offsetInPages,
        uint64_t lengthInPages,
        HANDLE sectionHandle,
        uint64_t sectionOffsetInPages,
        bool writable) noexcept;
    HRESULT UnmapBar4Section(uint64_t offsetInPages) noexcept;

    // Zero-copy guest RAM aperture mapping (handles arbitrary unaligned GPA/length)
    HRESULT MapGuestMemoryAperture(
        uint64_t gpa,
        uint32_t length,
        bool writeProtected,
        void** outHva,
        void** outApertureBase) noexcept;
    void UnmapGuestMemoryAperture(void* apertureBase) noexcept;

    // Option C2 telemetry: results of trying public vmdevicehost.dll APIs before extProxy_ fallback
    HRESULT LastPublicDoorbellHr() const noexcept { return lastPublicDoorbellHr_.load(std::memory_order_acquire); }
    HRESULT LastPublicMmioHr() const noexcept { return lastPublicMmioHr_.load(std::memory_order_acquire); }

    // Read-only introspection for offline unit verification (no Hyper-V handle required)
    void BuildPciConfigSpaceForTest(std::array<uint8_t, 256>& outConfig) const noexcept;

private:
    static constexpr uint16_t kMaxQueues = 4;
    static constexpr uint16_t kMaxMsixVectors = 8;
    static constexpr uint16_t kVirtioMsixNoVector = 0xFFFFu;

    struct MsixEntry {
        uint64_t msgAddr = 0;
        uint32_t msgData = 0;
        uint32_t vectorCtrl = 1u; // masked by default
    };

    struct VirtQueueState {
        uint16_t size = 0;
        uint16_t msixVector = kVirtioMsixNoVector;
        uint16_t enable = 0;
        uint16_t notifyOff = 0;
        uint64_t descGpa = 0;
        uint64_t availGpa = 0;
        uint64_t usedGpa = 0;
        uint16_t lastAvailIdx = 0;

        // Zero-copy host apertures mapped into guest RAM (base for Destroy, ptr = base + pageOff)
        void* descApertureBase = nullptr;
        void* descAperture = nullptr;
        void* availApertureBase = nullptr;
        void* availAperture = nullptr;
        void* usedApertureBase = nullptr;
        void* usedAperture = nullptr;

        HANDLE doorbellEvent = nullptr;
        bool doorbellRegistered = false;
        bool doorbellViaExtProxy = false;
        std::atomic<bool> stopRequested{false};
        std::thread workerThread;

        // Persistent scratch buffers to avoid per-batch heap allocations on hot GPU/FS queues
        std::vector<uint8_t> inBuf;
        std::vector<uint8_t> outBuf;
        std::vector<VirtioSgSegment> outSegs;
    };

    static constexpr uint64_t kApertureSlabShift = 21; // 2 MiB aligned Guest RAM slabs
    static constexpr uint64_t kApertureSlabSize = 1ull << kApertureSlabShift;
    static constexpr uint64_t kApertureSlabMask = ~(kApertureSlabSize - 1ull);
    static constexpr size_t kMaxCachedSlabs = 8; // Cap at 16 MiB VA per Virtio device (6 devices <= 96 MiB total; leaves ample Hyper-V aperture quota for GPU!)
    static void ClearAllApertureSlabCaches() noexcept;

    struct SlabCacheEntry {
        void* base = nullptr;
        uint64_t lastUse = 0;
    };

    void InitPciConfigSpace() noexcept;
    void ResetDeviceState() noexcept;
    void ActivateQueue(uint16_t qIdx) noexcept;
    void TeardownQueue(uint16_t qIdx) noexcept;
    void QueueWorkerLoop(uint16_t qIdx) noexcept;
    void DrainQueueBatch(uint16_t qIdx) noexcept;
    void SignalQueueInterrupt(uint16_t qIdx) noexcept;
    bool CopyWithCachedSlab(uint64_t slabBaseGpa, uint64_t slabOff, uint32_t chunk, void* hostBuf, bool isWrite) noexcept;
    void ClearApertureSlabCache() noexcept;
    bool ReadGuestBytes(uint64_t gpa, uint32_t len, uint8_t* dst) noexcept;
    bool WriteGuestBytes(uint64_t gpa, uint32_t len, const uint8_t* src) noexcept;

    // HDV_PCI_DEVICE_INTERFACE callbacks
    static HRESULT CALLBACK CbInitialize(void* ctx);
    static void CALLBACK CbTeardown(void* ctx);
    static HRESULT CALLBACK CbSetConfiguration(void* ctx, UINT32 count, const LPCWSTR* values);
    static HRESULT CALLBACK CbGetDetails(void* ctx, PHDV_PCI_PNP_ID pnpId, UINT32 barCount, UINT32* probedBars);
    static HRESULT CALLBACK CbStart(void* ctx);
    static void CALLBACK CbStop(void* ctx);
    static HRESULT CALLBACK CbReadConfigSpace(void* ctx, UINT32 offset, UINT32* value);
    static HRESULT CALLBACK CbWriteConfigSpace(void* ctx, UINT32 offset, UINT32 value);
    static HRESULT CALLBACK CbReadBar(void* ctx, HDV_PCI_BAR_SELECTOR bar, UINT64 offset, UINT64 length, BYTE* value);
    static HRESULT CALLBACK CbWriteBar(void* ctx, HDV_PCI_BAR_SELECTOR bar, UINT64 offset, UINT64 length, const BYTE* value);

    HRESULT ReadBar0(uint64_t offset, uint64_t length, uint8_t* value) noexcept;
    HRESULT WriteBar0(uint64_t offset, uint64_t length, const uint8_t* value) noexcept;
    HRESULT ReadBar2(uint64_t offset, uint64_t length, uint8_t* value) noexcept;
    HRESULT WriteBar2(uint64_t offset, uint64_t length, const uint8_t* value) noexcept;

    const HdvDeviceHostApi* hdv_ = nullptr;
    IVirtioDeviceBackend* backend_ = nullptr;
    HDV_DEVICE deviceHandle_ = nullptr;
    IUnknown* extProxy_ = nullptr;
    GUID instanceId_{};

    mutable std::mutex regMutex_;
    std::array<uint8_t, 256> pciConfig_{};
    uint32_t deviceFeatureSelect_ = 0;
    uint32_t driverFeatureSelect_ = 0;
    uint64_t driverFeatures_ = 0;
    uint16_t msixConfigVector_ = kVirtioMsixNoVector;
    uint16_t queueSelect_ = 0;
    uint8_t deviceStatus_ = 0;
    uint8_t configGeneration_ = 0;
    std::atomic<uint8_t> isrStatus_{0};
    bool msixEnabled_ = false;
    bool msixFunctionMask_ = false;

    std::array<MsixEntry, kMaxMsixVectors> msixTable_{};
    std::array<VirtQueueState, kMaxQueues> queues_{};

    // Bounded LRU 2 MiB Guest RAM aperture cache (protected by shared_mutex for zero-UAF eviction):
    // eliminates per-descriptor Hyper-V MMIO remap storms while capping pinned VA to 64 MiB/device.
    std::shared_mutex slabMutex_;
    std::unordered_map<uint64_t, SlabCacheEntry> apertureSlabs_;
    std::unordered_set<uint64_t> failedSlabs_;
    std::atomic<uint64_t> slabUseClock_{1};

    HANDLE stopEvent_ = nullptr;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> skipExtProxyTeardown_{false};
    std::atomic<HRESULT> lastPublicDoorbellHr_{E_NOTIMPL};
    std::atomic<HRESULT> lastPublicMmioHr_{E_NOTIMPL};
};

} // namespace openwsa::service
