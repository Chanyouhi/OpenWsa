#pragma once

#include "IWsaBackend.h"
#include <string>
#include <vector>

namespace OpenWsaSettings::Backend
{
    struct PendingApkEntry
    {
        std::wstring filePath;
        std::wstring displayName;
    };

    // Persists and merges Android app inventory for offline (VM stopped) rendering:
    //  1) Online WsaBridge results are saved into WSA LocalState\openwsa_apps_cache.json
    //  2) Offline mode loads the JSON cache and reconciles against Windows Start Menu
    //     WsaClient shortcuts (.lnk) and native LocalState\<pkg>.png icons.
    class WsaAppsStore
    {
    public:
        static std::wstring GetLocalStatePath();
        static bool SaveCache(std::vector<InstalledAppInfo> const& apps);
        static std::vector<InstalledAppInfo> LoadOfflineMerged();

        // Stages a real .lnk shortcut in %LOCALAPPDATA%\OpenWsa\DragShortcuts\<Label>.lnk
        // for native drag-out to Windows Desktop, and creates a direct Desktop shortcut on demand.
        static std::wstring StageDragShortcutForApp(InstalledAppInfo const& app);
        static bool CreateDesktopShortcutForApp(InstalledAppInfo const& app);

        // Persists user-reordered package sequence for the Desktop Widget grid.
        static std::vector<std::wstring> LoadWidgetOrder();
        static bool SaveWidgetOrder(std::vector<std::wstring> const& orderedPackages);

        // Persists offline-queued pending APK files (zero-boot drop queue).
        static std::vector<PendingApkEntry> LoadPendingApks();
        static bool SavePendingApks(std::vector<PendingApkEntry> const& items);

        // Installs a local .apk file to running OpenWSA via ADB (hidden process, no console window).
        static bool InstallApkViaAdb(std::wstring const& apkPath, std::wstring& outMessage);
    };
}
