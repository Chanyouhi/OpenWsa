#include "WslCoreHost.h"

#include <filesystem>

namespace openwsa::service {

namespace {

HRESULT HResultFromLastError() noexcept {
    const DWORD err = GetLastError();
    return err == 0 ? E_FAIL : HRESULT_FROM_WIN32(err);
}

} // namespace

WslCoreHost::~WslCoreHost() {
    Unload();
}

HRESULT WslCoreHost::Initialize(const wchar_t* wslCorePath, std::wstring* errorDetail) {
    if (m_module != nullptr) {
        return S_OK;
    }

    std::wstring targetPath = (wslCorePath && *wslCorePath)
        ? std::wstring(wslCorePath)
        : std::wstring(L"D:\\WSABuilds\\WSA\\wslcore.dll");

    // WsaService.exe uses LoadLibraryExW(path, nullptr, 0x1000) / LOAD_LIBRARY_SEARCH_DEFAULT_DIRS
    // plus LOAD_WITH_ALTERED_SEARCH_PATH (0x8) works cleanly when targetPath is absolute.
    HMODULE mod = LoadLibraryExW(targetPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!mod) {
        mod = LoadLibraryExW(targetPath.c_str(), nullptr, 0);
    }
    if (!mod) {
        const HRESULT hr = HResultFromLastError();
        if (errorDetail) {
            *errorDetail = L"LoadLibraryExW failed for " + targetPath;
        }
        return hr;
    }

    auto createVm = reinterpret_cast<PfnWslCoreCreateVm>(GetProcAddress(mod, "CreateVm"));
    auto terminateVm = reinterpret_cast<PfnWslCoreTerminateVm>(GetProcAddress(mod, "TerminateVm"));
    auto ifaceUpdated = reinterpret_cast<PfnWslCoreClientPreferredInterfaceStateUpdated>(
        GetProcAddress(mod, "ClientPreferredInterfaceStateUpdated"));

    if (!createVm || !terminateVm) {
        FreeLibrary(mod);
        if (errorDetail) {
            *errorDetail = L"Missing required exports (CreateVm/TerminateVm) in " + targetPath;
        }
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }

    m_module = mod;
    m_loadedPath = std::move(targetPath);
    m_createVm = createVm;
    m_terminateVm = terminateVm;
    m_interfaceUpdated = ifaceUpdated;
    return S_OK;
}

void WslCoreHost::Unload() {
    m_createVm = nullptr;
    m_terminateVm = nullptr;
    m_interfaceUpdated = nullptr;
    m_loadedPath.clear();
    if (m_module) {
        FreeLibrary(m_module);
        m_module = nullptr;
    }
}

HRESULT WslCoreHost::CreateVm(
    HANDLE userToken,
    HANDLE hostProcess,
    const WslCoreCreateVmOptions* options,
    GUID* outVmId,
    WslCoreNetworkInfo* outNetworkInfo) const {
    if (!m_createVm) {
        return OLE_E_BLANK;
    }
    if (!options || !outVmId) {
        return E_INVALIDARG;
    }
    return m_createVm(userToken, hostProcess, options, outVmId, outNetworkInfo);
}

HRESULT WslCoreHost::TerminateVm(const GUID* vmId) const {
    if (!m_terminateVm) {
        return OLE_E_BLANK;
    }
    if (!vmId) {
        return E_INVALIDARG;
    }
    return m_terminateVm(vmId);
}

HRESULT WslCoreHost::NotifyPreferredInterfaceStateUpdated() const {
    if (!m_interfaceUpdated) {
        return E_NOTIMPL;
    }
    return m_interfaceUpdated();
}

std::wstring WslCoreHost::PackageRoot() const {
    if (m_loadedPath.empty()) {
        return {};
    }
    return std::filesystem::path(m_loadedPath).parent_path().wstring();
}

void WslCoreHost::FreeNetworkInfo(WslCoreNetworkInfo& info) noexcept {
    FreeWslCoreNetworkInfo(info);
}

} // namespace openwsa::service
