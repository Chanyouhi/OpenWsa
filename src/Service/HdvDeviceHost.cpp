#include "HdvDeviceHost.h"

namespace openwsa::service {

namespace {

template <typename Fn>
bool ResolveHdvProc(HMODULE mod, const char* name, Fn& out, uint32_t& count) noexcept {
    out = reinterpret_cast<Fn>(GetProcAddress(mod, name));
    if (out != nullptr) {
        ++count;
        return true;
    }
    return false;
}

} // namespace

HdvDeviceHostApi::~HdvDeviceHostApi() {
    Unload();
}

HRESULT HdvDeviceHostApi::Initialize(std::wstring* errorDetail) {
    if (module_ != nullptr) {
        return S_OK;
    }

    HMODULE mod = LoadLibraryExW(L"vmdevicehost.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod) {
        mod = LoadLibraryW(L"vmdevicehost.dll");
    }
    if (!mod) {
        const DWORD err = GetLastError();
        if (errorDetail) {
            *errorDetail = L"Failed to load vmdevicehost.dll (err=" + std::to_wstring(err) + L")";
        }
        return HRESULT_FROM_WIN32(err);
    }

    ApiTable t{};
    uint32_t count = 0;
    const bool ok =
        ResolveHdvProc(mod, "HdvInitializeDeviceHost", t.InitializeDeviceHost, count) &&
        ResolveHdvProc(mod, "HdvInitializeDeviceHostEx", t.InitializeDeviceHostEx, count) &&
        ResolveHdvProc(mod, "HdvTeardownDeviceHost", t.TeardownDeviceHost, count) &&
        ResolveHdvProc(mod, "HdvCreateDeviceInstance", t.CreateDeviceInstance, count) &&
        ResolveHdvProc(mod, "HdvReadGuestMemory", t.ReadGuestMemory, count) &&
        ResolveHdvProc(mod, "HdvWriteGuestMemory", t.WriteGuestMemory, count) &&
        ResolveHdvProc(mod, "HdvCreateGuestMemoryAperture", t.CreateGuestMemoryAperture, count) &&
        ResolveHdvProc(mod, "HdvDestroyGuestMemoryAperture", t.DestroyGuestMemoryAperture, count) &&
        ResolveHdvProc(mod, "HdvDeliverGuestInterrupt", t.DeliverGuestInterrupt, count) &&
        ResolveHdvProc(mod, "HdvRegisterDoorbell", t.RegisterDoorbell, count) &&
        ResolveHdvProc(mod, "HdvUnregisterDoorbell", t.UnregisterDoorbell, count) &&
        ResolveHdvProc(mod, "HdvCreateSectionBackedMmioRange", t.CreateSectionBackedMmioRange, count) &&
        ResolveHdvProc(mod, "HdvDestroySectionBackedMmioRange", t.DestroySectionBackedMmioRange, count);
    (void)ResolveHdvProc(mod, "HdvProxyDeviceHost", t.ProxyDeviceHost, count);
    (void)ResolveHdvProc(mod, "HdvInitializeDeviceHostForProxy", t.InitializeDeviceHostForProxy, count);

    if (!ok) {
        FreeLibrary(mod);
        if (errorDetail) {
            *errorDetail = L"Missing required Hdv* exports in vmdevicehost.dll (resolved=" +
                std::to_wstring(count) + L"/13)";
        }
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }

    module_ = mod;
    api_ = t;
    resolvedCount_ = count;
    return S_OK;
}

void HdvDeviceHostApi::Unload() noexcept {
    api_ = ApiTable{};
    resolvedCount_ = 0;
    if (module_) {
        FreeLibrary(module_);
        module_ = nullptr;
    }
}

HRESULT HdvDeviceHostApi::InitializeDeviceHost(HCS_SYSTEM computeSystem, HDV_HOST* deviceHostHandle) const noexcept {
    if (api_.InitializeDeviceHostEx) {
        return api_.InitializeDeviceHostEx(computeSystem, HdvDeviceHostFlagNone, deviceHostHandle);
    }
    if (!api_.InitializeDeviceHost) return OLE_E_BLANK;
    return api_.InitializeDeviceHost(computeSystem, deviceHostHandle);
}

HRESULT HdvDeviceHostApi::InitializeDeviceHostForProxy(
    const GUID* vmId,
    IUnknown* proxy,
    HDV_HOST* deviceHostHandle) const noexcept {
    if (!api_.InitializeDeviceHostForProxy) return OLE_E_BLANK;
    return api_.InitializeDeviceHostForProxy(vmId, proxy, deviceHostHandle);
}

HRESULT HdvDeviceHostApi::TeardownDeviceHost(HDV_HOST deviceHostHandle) const noexcept {
    if (!api_.TeardownDeviceHost) return OLE_E_BLANK;
    return api_.TeardownDeviceHost(deviceHostHandle);
}

HRESULT HdvDeviceHostApi::ProxyDeviceHost(
    HCS_SYSTEM computeSystem,
    IUnknown* deviceHostCallback,
    DWORD clientProcessId,
    IUnknown** outProxy) const noexcept {
    if (!api_.ProxyDeviceHost) return OLE_E_BLANK;
    return api_.ProxyDeviceHost(computeSystem, deviceHostCallback, clientProcessId, outProxy);
}

HRESULT HdvDeviceHostApi::CreateDeviceInstance(
    HDV_HOST deviceHostHandle,
    HDV_DEVICE_TYPE deviceType,
    const GUID* deviceClassId,
    const GUID* deviceInstanceId,
    const void* deviceInterface,
    void* deviceContext,
    HDV_DEVICE* deviceHandle) const noexcept {
    if (!api_.CreateDeviceInstance) return OLE_E_BLANK;
    return api_.CreateDeviceInstance(
        deviceHostHandle, deviceType, deviceClassId, deviceInstanceId,
        deviceInterface, deviceContext, deviceHandle);
}

HRESULT HdvDeviceHostApi::ReadGuestMemory(HDV_DEVICE dev, uint64_t gpa, uint32_t size, uint8_t* buffer) const noexcept {
    if (!api_.ReadGuestMemory) return OLE_E_BLANK;
    return api_.ReadGuestMemory(dev, gpa, size, buffer);
}

HRESULT HdvDeviceHostApi::WriteGuestMemory(HDV_DEVICE dev, uint64_t gpa, uint32_t size, const uint8_t* buffer) const noexcept {
    if (!api_.WriteGuestMemory) return OLE_E_BLANK;
    return api_.WriteGuestMemory(dev, gpa, size, buffer);
}

HRESULT HdvDeviceHostApi::CreateGuestMemoryAperture(
    HDV_DEVICE dev,
    uint64_t gpa,
    uint32_t size,
    bool writeProtected,
    void** mappedAddress) const noexcept {
    if (!api_.CreateGuestMemoryAperture) return OLE_E_BLANK;
    return api_.CreateGuestMemoryAperture(dev, gpa, size, writeProtected ? TRUE : FALSE, mappedAddress);
}

HRESULT HdvDeviceHostApi::DestroyGuestMemoryAperture(HDV_DEVICE dev, void* mappedAddress) const noexcept {
    if (!api_.DestroyGuestMemoryAperture) return OLE_E_BLANK;
    return api_.DestroyGuestMemoryAperture(dev, mappedAddress);
}

HRESULT HdvDeviceHostApi::DeliverGuestInterrupt(HDV_DEVICE dev, uint64_t msiAddress, uint32_t msiData) const noexcept {
    if (!api_.DeliverGuestInterrupt) return OLE_E_BLANK;
    return api_.DeliverGuestInterrupt(dev, msiAddress, msiData);
}

HRESULT HdvDeviceHostApi::RegisterDoorbell(
    HDV_DEVICE dev,
    HDV_PCI_BAR_SELECTOR barIndex,
    uint64_t barOffset,
    uint64_t triggerValue,
    uint64_t flags,
    HANDLE doorbellEvent) const noexcept {
    if (!api_.RegisterDoorbell) return OLE_E_BLANK;
    return api_.RegisterDoorbell(dev, barIndex, barOffset, triggerValue, flags, doorbellEvent);
}

HRESULT HdvDeviceHostApi::UnregisterDoorbell(
    HDV_DEVICE dev,
    HDV_PCI_BAR_SELECTOR barIndex,
    uint64_t barOffset,
    uint64_t triggerValue,
    uint64_t flags) const noexcept {
    if (!api_.UnregisterDoorbell) return OLE_E_BLANK;
    return api_.UnregisterDoorbell(dev, barIndex, barOffset, triggerValue, flags);
}

HRESULT HdvDeviceHostApi::CreateSectionBackedMmioRange(
    HDV_DEVICE dev,
    HDV_PCI_BAR_SELECTOR barIndex,
    uint64_t offsetInPages,
    uint64_t lengthInPages,
    HDV_MMIO_MAPPING_FLAGS mappingFlags,
    HANDLE sectionHandle,
    uint64_t sectionOffsetInPages) const noexcept {
    if (!api_.CreateSectionBackedMmioRange) return OLE_E_BLANK;
    return api_.CreateSectionBackedMmioRange(
        dev, barIndex, offsetInPages, lengthInPages, mappingFlags, sectionHandle, sectionOffsetInPages);
}

HRESULT HdvDeviceHostApi::DestroySectionBackedMmioRange(
    HDV_DEVICE dev,
    HDV_PCI_BAR_SELECTOR barIndex,
    uint64_t offsetInPages) const noexcept {
    if (!api_.DestroySectionBackedMmioRange) return OLE_E_BLANK;
    return api_.DestroySectionBackedMmioRange(dev, barIndex, offsetInPages);
}

} // namespace openwsa::service
