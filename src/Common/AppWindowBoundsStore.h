#pragma once

#include <Windows.h>
#include <algorithm>
#include <cstdint>
#include <string>

namespace openwsa::common {

struct SavedAppWindowBounds {
    int32_t x = 0;
    int32_t y = 0;
    int32_t clientW = 0;
    int32_t clientH = 0;
    bool hasPos = false;
    bool maximized = false;
};

inline bool IsPersistableAppPackage(const std::string& pkg) noexcept {
    if (pkg.empty() || pkg.size() > 128) {
        return false;
    }
    if (pkg == "com.android.systemui" ||
        pkg == "android" ||
        pkg == "com.microsoft.windows.redirection" ||
        pkg.find("FallbackHome") != std::string::npos) {
        return false;
    }
    for (unsigned char c : pkg) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_';
        if (!ok) {
            return false;
        }
    }
    return true;
}

inline std::wstring BuildAppWindowBoundsRegPath(const std::string& pkg) {
    std::wstring path = L"Software\\Microsoft\\WSA\\AppWindowBounds\\";
    path.reserve(path.size() + pkg.size());
    for (unsigned char c : pkg) {
        path.push_back(static_cast<wchar_t>(c));
    }
    return path;
}

inline bool LoadAppWindowBounds(const std::string& pkg, SavedAppWindowBounds& out) noexcept {
    out = {};
    if (!IsPersistableAppPackage(pkg)) {
        return false;
    }
    const std::wstring subKey = BuildAppWindowBoundsRegPath(pkg);
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS || !hKey) {
        return false;
    }
    auto readDword = [&](const wchar_t* name, DWORD& val) -> bool {
        DWORD type = 0;
        DWORD cb = sizeof(val);
        return RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<LPBYTE>(&val), &cb) == ERROR_SUCCESS &&
               type == REG_DWORD && cb == sizeof(val);
    };

    DWORD cw = 0, ch = 0, x = 0, y = 0, hasPos = 0, maximized = 0;
    const bool okW = readDword(L"ClientW", cw);
    const bool okH = readDword(L"ClientH", ch);
    const bool okX = readDword(L"X", x);
    const bool okY = readDword(L"Y", y);
    (void)readDword(L"HasPos", hasPos);
    (void)readDword(L"Maximized", maximized);
    RegCloseKey(hKey);

    if (!okW || !okH || cw < 320u || ch < 240u || cw > 7680u || ch > 4320u) {
        return false;
    }
    out.clientW = static_cast<int32_t>(cw);
    out.clientH = static_cast<int32_t>(ch);
    out.x = static_cast<int32_t>(x);
    out.y = static_cast<int32_t>(y);
    out.hasPos = (hasPos != 0) && okX && okY;
    out.maximized = (maximized != 0);
    return true;
}

inline bool SaveAppWindowBounds(const std::string& pkg, const SavedAppWindowBounds& bounds) noexcept {
    if (!IsPersistableAppPackage(pkg)) {
        return false;
    }
    if (bounds.clientW < 320 || bounds.clientH < 240 || bounds.clientW > 7680 || bounds.clientH > 4320) {
        return false;
    }
    const std::wstring subKey = BuildAppWindowBoundsRegPath(pkg);
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(
            HKEY_CURRENT_USER,
            subKey.c_str(),
            0,
            nullptr,
            REG_OPTION_NON_VOLATILE,
            KEY_SET_VALUE,
            nullptr,
            &hKey,
            nullptr) != ERROR_SUCCESS || !hKey) {
        return false;
    }
    auto writeDword = [&](const wchar_t* name, DWORD val) {
        RegSetValueExW(hKey, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    };
    writeDword(L"ClientW", static_cast<DWORD>(bounds.clientW));
    writeDword(L"ClientH", static_cast<DWORD>(bounds.clientH));
    writeDword(L"X", static_cast<DWORD>(bounds.x));
    writeDword(L"Y", static_cast<DWORD>(bounds.y));
    writeDword(L"HasPos", bounds.hasPos ? 1u : 0u);
    writeDword(L"Maximized", bounds.maximized ? 1u : 0u);
    RegCloseKey(hKey);
    return true;
}

} // namespace openwsa::common
