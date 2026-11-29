#pragma once

#include <Windows.h>
#include <cstdint>
#include <cstdio>
#include <string>

namespace openwsa::common {

inline std::string NormalizeAndroidLocaleTag(std::string tag) noexcept {
    for (char& c : tag) {
        if (c == '_') c = '-';
    }
    if (_stricmp(tag.c_str(), "zh-CN") == 0) return "zh-Hans-CN";
    if (_stricmp(tag.c_str(), "zh-SG") == 0) return "zh-Hans-SG";
    if (_stricmp(tag.c_str(), "zh-TW") == 0) return "zh-Hant-TW";
    if (_stricmp(tag.c_str(), "zh-HK") == 0) return "zh-Hant-HK";
    if (_stricmp(tag.c_str(), "zh-MO") == 0) return "zh-Hant-MO";
    return tag;
}

inline std::string QueryHostLocaleUtf8() noexcept {
    wchar_t localeName[LOCALE_NAME_MAX_LENGTH]{};
    if (GetUserDefaultLocaleName(localeName, LOCALE_NAME_MAX_LENGTH) > 0 && localeName[0] != L'\0') {
        const int n = WideCharToMultiByte(CP_UTF8, 0, localeName, -1, nullptr, 0, nullptr, nullptr);
        if (n > 1) {
            std::string out(static_cast<size_t>(n - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, localeName, -1, out.data(), n - 1, nullptr, nullptr);
            return NormalizeAndroidLocaleTag(std::move(out));
        }
    }
    return "zh-Hans-CN";
}

inline std::string QueryHostIanaTimeZoneUtf8() noexcept {
    DYNAMIC_TIME_ZONE_INFORMATION dtzi{};
    const DWORD tzState = GetDynamicTimeZoneInformation(&dtzi);
    if (tzState != TIME_ZONE_ID_INVALID && dtzi.TimeZoneKeyName[0] != L'\0') {
        // Use Windows 10/11 system icu.dll (ucal_getTimeZoneIDForWindowsID) to map any Windows
        // TimeZoneKeyName (e.g. "China Standard Time") directly to its standard IANA ID ("Asia/Shanghai").
        using FnWinIdToIana = int32_t(__cdecl*)(
            const wchar_t* winid,
            int32_t len,
            const char* region,
            wchar_t* id,
            int32_t idCapacity,
            int32_t* status);

        HMODULE icuMod = LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!icuMod) {
            icuMod = LoadLibraryW(L"icu.dll");
        }
        if (icuMod) {
            auto fn = reinterpret_cast<FnWinIdToIana>(GetProcAddress(icuMod, "ucal_getTimeZoneIDForWindowsID"));
            if (fn) {
                char iso2Region[8]{};
                const GEOID geoId = GetUserGeoID(GEOCLASS_NATION);
                if (geoId != GEOID_NOT_AVAILABLE) {
                    wchar_t geoWide[8]{};
                    if (GetGeoInfoW(geoId, GEO_ISO2, geoWide, 8, 0) > 0 && geoWide[0] != L'\0') {
                        WideCharToMultiByte(CP_UTF8, 0, geoWide, -1, iso2Region, sizeof(iso2Region), nullptr, nullptr);
                    }
                }
                wchar_t ianaWide[128]{};
                int32_t status = 0;
                const int32_t len = fn(
                    dtzi.TimeZoneKeyName,
                    -1,
                    iso2Region[0] ? iso2Region : nullptr,
                    ianaWide,
                    static_cast<int32_t>(std::size(ianaWide) - 1),
                    &status);
                if (status <= 0 && len > 0 && ianaWide[0] != L'\0') {
                    ianaWide[len] = L'\0';
                    const int n = WideCharToMultiByte(CP_UTF8, 0, ianaWide, len, nullptr, 0, nullptr, nullptr);
                    if (n > 0) {
                        std::string out(static_cast<size_t>(n), '\0');
                        WideCharToMultiByte(CP_UTF8, 0, ianaWide, len, out.data(), n, nullptr, nullptr);
                        FreeLibrary(icuMod);
                        return out;
                    }
                }
            }
            FreeLibrary(icuMod);
        }

        // Fallback table for common Windows time zones if icu.dll is unavailable.
        const std::wstring key(dtzi.TimeZoneKeyName);
        if (key == L"China Standard Time") return "Asia/Shanghai";
        if (key == L"Taipei Standard Time") return "Asia/Taipei";
        if (key == L"Singapore Standard Time") return "Asia/Singapore";
        if (key == L"Tokyo Standard Time") return "Asia/Tokyo";
        if (key == L"Korea Standard Time") return "Asia/Seoul";
        if (key == L"GMT Standard Time") return "Europe/London";
        if (key == L"W. Europe Standard Time") return "Europe/Berlin";
        if (key == L"Central European Standard Time") return "Europe/Warsaw";
        if (key == L"Eastern Standard Time") return "America/New_York";
        if (key == L"Central Standard Time") return "America/Chicago";
        if (key == L"Mountain Standard Time") return "America/Denver";
        if (key == L"Pacific Standard Time") return "America/Los_Angeles";
        if (key == L"AUS Eastern Standard Time") return "Australia/Sydney";
        if (key == L"UTC") return "Etc/UTC";
    }

    // Last-resort Etc/GMT fallback from current UTC bias (minutes west of UTC: UTC+8 -> Bias=-480 -> Etc/GMT-8).
    TIME_ZONE_INFORMATION tzi{};
    const DWORD st = GetTimeZoneInformation(&tzi);
    LONG totalBias = tzi.Bias;
    if (st == TIME_ZONE_ID_DAYLIGHT) {
        totalBias += tzi.DaylightBias;
    } else if (st == TIME_ZONE_ID_STANDARD) {
        totalBias += tzi.StandardBias;
    }
    if (totalBias % 60 == 0) {
        const LONG hrs = totalBias / 60;
        if (hrs == 0) return "Etc/UTC";
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "Etc/GMT%+ld", hrs);
        return buf;
    }
    return "UTC";
}

} // namespace openwsa::common
