#pragma once

#include <Windows.h>
#include <unknwn.h>
#include <hypervdevicevirtualization.h>
#include <cstdint>
#include <string>

namespace openwsa::service {

// Dynamic loader for Windows vmdevicehost.dll (Hyper-V Device Virtualization API).
// Provides zero-copy guest memory apertures, fast-path doorbells, MSI-X interrupts,
// and section-backed MMIO (DAX) ranges without any dependency on closed-source wsldevicehost.dll.
class HdvDeviceHostApi final {
public:
    HdvDeviceHostApi() = default;
    ~HdvDeviceHostApi();

    HdvDeviceHostApi(const HdvDeviceHostApi&) = delete;
    HdvDeviceHostApi& operator=(const HdvDeviceHostApi&) = delete;

    HRESULT Initialize(std::wstring* errorDetail = nullptr);
    void Unload() noexcept;

    bool IsLoaded() const noexcept { return module_ != nullptr; }
    uint32_t ResolvedExportCount() const noexcept { return resolvedCount_; }

    HRESULT InitializeDeviceHost(HCS_SYSTEM computeSystem, HDV_HOST* deviceHostHandle) const noexcept;
    HRESULT InitializeDeviceHostForProxy(const GUID* vmId, IUnknown* proxy, HDV_HOST* deviceHostHandle) const noexcept;
    HRESULT TeardownDeviceHost(HDV_HOST deviceHostHandle) const noexcept;
    HRESULT ProxyDeviceHost(
        HCS_SYSTEM computeSystem,
        IUnknown* deviceHostCallback,
        DWORD clientProcessId,
        IUnknown** outProxy) const noexcept;

    HRESULT CreateDeviceInstance(
        HDV_HOST deviceHostHandle,
        HDV_DEVICE_TYPE deviceType,
        const GUID* deviceClassId,
        const GUID* deviceInstanceId,
        const void* deviceInterface,
        void* deviceContext,
        HDV_DEVICE* deviceHandle) const noexcept;

    HRESULT ReadGuestMemory(HDV_DEVICE dev, uint64_t gpa, uint32_t size, uint8_t* buffer) const noexcept;
    HRESULT WriteGuestMemory(HDV_DEVICE dev, uint64_t gpa, uint32_t size, const uint8_t* buffer) const noexcept;

    HRESULT CreateGuestMemoryAperture(
        HDV_DEVICE dev,
        uint64_t gpa,
        uint32_t size,
        bool writeProtected,
        void** mappedAddress) const noexcept;
    HRESULT DestroyGuestMemoryAperture(HDV_DEVICE dev, void* mappedAddress) const noexcept;

    HRESULT DeliverGuestInterrupt(HDV_DEVICE dev, uint64_t msiAddress, uint32_t msiData) const noexcept;

    HRESULT RegisterDoorbell(
        HDV_DEVICE dev,
        HDV_PCI_BAR_SELECTOR barIndex,
        uint64_t barOffset,
        uint64_t triggerValue,
        uint64_t flags,
        HANDLE doorbellEvent) const noexcept;
    HRESULT UnregisterDoorbell(
        HDV_DEVICE dev,
        HDV_PCI_BAR_SELECTOR barIndex,
        uint64_t barOffset,
        uint64_t triggerValue,
        uint64_t flags) const noexcept;

    HRESULT CreateSectionBackedMmioRange(
        HDV_DEVICE dev,
        HDV_PCI_BAR_SELECTOR barIndex,
        uint64_t offsetInPages,
        uint64_t lengthInPages,
        HDV_MMIO_MAPPING_FLAGS mappingFlags,
        HANDLE sectionHandle,
        uint64_t sectionOffsetInPages) const noexcept;
    HRESULT DestroySectionBackedMmioRange(
        HDV_DEVICE dev,
        HDV_PCI_BAR_SELECTOR barIndex,
        uint64_t offsetInPages) const noexcept;

private:
    struct ApiTable {
        using ProxyDeviceHostFn = HRESULT(WINAPI*)(HCS_SYSTEM, IUnknown*, DWORD, IUnknown**);
        using InitForProxyFn = HRESULT(WINAPI*)(const GUID*, IUnknown*, HDV_HOST*);
        decltype(&HdvInitializeDeviceHost) InitializeDeviceHost = nullptr;
        decltype(&HdvInitializeDeviceHostEx) InitializeDeviceHostEx = nullptr;
        InitForProxyFn InitializeDeviceHostForProxy = nullptr;
        decltype(&HdvTeardownDeviceHost) TeardownDeviceHost = nullptr;
        ProxyDeviceHostFn ProxyDeviceHost = nullptr;
        decltype(&HdvCreateDeviceInstance) CreateDeviceInstance = nullptr;
        decltype(&HdvReadGuestMemory) ReadGuestMemory = nullptr;
        decltype(&HdvWriteGuestMemory) WriteGuestMemory = nullptr;
        decltype(&HdvCreateGuestMemoryAperture) CreateGuestMemoryAperture = nullptr;
        decltype(&HdvDestroyGuestMemoryAperture) DestroyGuestMemoryAperture = nullptr;
        decltype(&HdvDeliverGuestInterrupt) DeliverGuestInterrupt = nullptr;
        decltype(&HdvRegisterDoorbell) RegisterDoorbell = nullptr;
        decltype(&HdvUnregisterDoorbell) UnregisterDoorbell = nullptr;
        decltype(&HdvCreateSectionBackedMmioRange) CreateSectionBackedMmioRange = nullptr;
        decltype(&HdvDestroySectionBackedMmioRange) DestroySectionBackedMmioRange = nullptr;
    };

    HMODULE module_ = nullptr;
    ApiTable api_{};
    uint32_t resolvedCount_ = 0;
};

} // namespace openwsa::service
