#pragma once

#include <Windows.h>
#include <filesystem>
#include <string>

namespace openwsa::common {

inline constexpr const wchar_t* kLegacyWsaPfn =
    L"MicrosoftCorporationII.WindowsSubsystemForAndroid_8wekyb3d8bbwe";
inline constexpr const wchar_t* kOpenWsaPackageNamePrefix =
    L"OpenWsa.AndroidSubsystem_";

// Resolves the active OpenWSA Package Family Name dynamically:
//   1. GetCurrentPackageFamilyName() when running with MSIX package identity (works for BOTH
//      OpenWsa.AndroidSubsystem_* and legacy MicrosoftCorporationII.WindowsSubsystemForAndroid_8wekyb3d8bbwe).
//   2. Scans %LOCALAPPDATA%\Packages\ for an existing OpenWsa.AndroidSubsystem_* data folder.
//   3. Falls back to legacy MicrosoftCorporationII.WindowsSubsystemForAndroid_8wekyb3d8bbwe.
inline std::wstring ResolveActivePackageFamilyName() {
    using FnGetCurrentPfn = LONG(WINAPI*)(UINT32*, PWSTR);
    if (HMODULE k32 = GetModuleHandleW(L"kernel32.dll")) {
        if (auto fn = reinterpret_cast<FnGetCurrentPfn>(GetProcAddress(k32, "GetCurrentPackageFamilyName"))) {
            UINT32 len = 0;
            if (fn(&len, nullptr) == ERROR_INSUFFICIENT_BUFFER && len > 1 && len < 260) {
                std::wstring pfn(len - 1, L'\0');
                if (fn(&len, pfn.data()) == ERROR_SUCCESS && !pfn.empty()) {
                    return pfn;
                }
            }
        }
    }

    wchar_t localAppData[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::error_code ec;
        const std::filesystem::path pkgsDir = std::filesystem::path(localAppData) / L"Packages";
        if (std::filesystem::exists(pkgsDir, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(pkgsDir, ec)) {
                if (!entry.is_directory(ec)) continue;
                const std::wstring name = entry.path().filename().wstring();
                if (name.rfind(kOpenWsaPackageNamePrefix, 0) == 0) {
                    return name;
                }
            }
        }
    }

    return kLegacyWsaPfn;
}

inline std::filesystem::path ResolvePackageRootDataDir() {
    const std::wstring pfn = ResolveActivePackageFamilyName();
    wchar_t localAppData[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return std::filesystem::path(L"C:\\Users\\Default\\AppData\\Local\\Packages") / pfn;
    }
    const std::wstring lad(localAppData, n);
    const std::wstring pkgSuffix = std::wstring(L"Packages\\") + pfn;
    const size_t pos = lad.find(pkgSuffix);
    if (pos != std::wstring::npos) {
        // Already running under packaged LocalAppData redirection.
        return std::filesystem::path(lad.substr(0, pos + pkgSuffix.size()));
    }
    return std::filesystem::path(lad) / pkgSuffix;
}

} // namespace openwsa::common
