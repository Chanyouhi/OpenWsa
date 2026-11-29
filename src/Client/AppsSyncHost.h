#pragma once

#include <Windows.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace openwsa::client {

struct HostAndroidApp {
    std::string packageName;
    std::string displayName;
    std::string versionName;
    bool isLaunchable = false;
    bool isUninstallable = false;
    std::vector<uint8_t> iconPng;
};

// Synchronizes Android app list/status changes to Windows Start Menu shortcuts (.lnk) and native .ico files.
class AppsSyncHost final {
public:
    AppsSyncHost() = default;
    ~AppsSyncHost() = default;

    AppsSyncHost(const AppsSyncHost&) = delete;
    AppsSyncHost& operator=(const AppsSyncHost&) = delete;

    // Full app list sync (response to Apps::GetList). Returns count of synced launchable shortcuts.
    size_t SyncFullList(const std::vector<HostAndroidApp>& apps, bool* outAnyIconChanged = nullptr) noexcept;

    // Direct sync from WsaBridge APPS_JSON [...] response: updates Start Menu\Programs\OpenWsaApps,
    // %LOCALAPPDATA%\OpenWsa\AppIcons, and LocalState\openwsa_apps_cache.json atomically.
    size_t SyncFromWsaBridgeJson(const std::string& jsonArrayUtf8, bool* outAnyIconChanged = nullptr) noexcept;

    // Incremental install/update/uninstall sync (Apps::Status: 0=ADDED, 1=REMOVED, 2=REPLACED).
    bool ApplyStatusChange(const HostAndroidApp& app, uint32_t action) noexcept;

    static bool WritePngAsIco(const std::wstring& icoPath, const std::vector<uint8_t>& pngBytes) noexcept;
    static bool UpgradeLegacySingleFrameIco(const std::wstring& icoPath) noexcept;
    static std::wstring SanitizeFileName(const std::wstring& raw) noexcept;
    static bool SelfTest() noexcept;

private:
    struct TrackedShortcut {
        std::wstring displayName;
        std::wstring shortcutPath;
        std::wstring iconPath;
        std::string versionName;
        std::string iconHash;
    };

    std::wstring ResolveLaunchTargetExe() const noexcept;
    std::wstring GetIconsDir() const noexcept;
    std::wstring GetShortcutsDir() const noexcept;
    std::wstring GetCacheJsonPath() const noexcept;
    bool CreateOrUpdateShortcutLocked(const HostAndroidApp& app) noexcept;
    void RemoveShortcutLocked(const std::string& packageName) noexcept;
    void LoadIconHashesFromCacheLocked() noexcept;
    void SaveCacheJsonLocked() const noexcept;

    std::mutex mutex_;
    bool cacheHashesLoaded_ = false;
    std::unordered_map<std::string, TrackedShortcut> tracked_;
    std::unordered_map<std::string, std::string> cachedIconHashes_;
};

} // namespace openwsa::client
