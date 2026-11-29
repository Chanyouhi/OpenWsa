#pragma once

#include <cstdint>
#include <string>

#include "../Common/OpenWsaPackagePaths.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Management.Core.h>
#include <winrt/Windows.Storage.h>

namespace OpenWsaSettings::Backend
{
    // Reads/writes the real OpenWSA LocalSettings container (settings.dat).
    //
    // Works with both the independent OpenWsa.AndroidSubsystem_* identity and
    // the legacy MicrosoftCorporationII.WindowsSubsystemForAndroid_8wekyb3d8bbwe identity.
    class WsaSettingsStore
    {
    public:
        static std::wstring ActivePackageFamilyName()
        {
            return openwsa::common::ResolveActivePackageFamilyName();
        }

        // LocalSettings keys verified against the original WsaSettings.exe / WsaClient.exe.
        static constexpr wchar_t const* KeyDeveloperMode = L"DeveloperModeEnabled";
        static constexpr wchar_t const* KeyAdbEnabled = L"AdbDebugEnabled";
        static constexpr wchar_t const* KeyVmLifeCycleMode = L"VMLifeCycleMode";
        static constexpr wchar_t const* KeyVmMemoryAllocation = L"VMMemoryAllocation";
        static constexpr wchar_t const* KeyVmMemorySizeGB = L"VMMemorySizeGB";
        static constexpr wchar_t const* KeyGraphicsPreference = L"GraphicsPreference";
        static constexpr wchar_t const* KeyGpuName = L"GpuName";
        static constexpr wchar_t const* KeyFixedFocusMode = L"FixedFocusModeEnabled";
        static constexpr wchar_t const* KeyUserFolderSharing = L"UserFolderSharingEnabled";
        static constexpr wchar_t const* KeySharedUserFolderPath = L"SharedUserFolderPath";
        static constexpr wchar_t const* KeyCustomSharedUserFolderPath = L"CustomSharedUserFolderPath";
        static constexpr wchar_t const* KeyPackageVerification = L"PackageVerificationEnforced";
        static constexpr wchar_t const* KeyVulkanDriver = L"VulkanDriver";
        static constexpr wchar_t const* KeyLocalNetworkAccess = L"LocalNetworkAccessEnabled";
        static constexpr wchar_t const* KeyLocationSync = L"LocationSyncEnabled";
        static constexpr wchar_t const* KeyBluetoothBridge = L"BluetoothBridgeEnabled";
        static constexpr wchar_t const* KeyMirrorHostWifi = L"MirrorHostWifiEnabled";
        static constexpr wchar_t const* KeyBidirectionalLanBridge = L"BidirectionalLanBridgeEnabled";
        static constexpr wchar_t const* KeyOptionalDiagnosticData = L"OptionalDiagnosticDataEnabled";
        static constexpr wchar_t const* KeyScreenReader = L"ScreenReaderEnabled";
        static constexpr wchar_t const* KeyStartupWindowsHello = L"StartupWindowsHelloEnabled";
        static constexpr wchar_t const* KeyHostBridgeEnabled = L"HostBridgeEnabled";

        // OpenWSA Desktop Widget settings.
        static constexpr wchar_t const* KeyDesktopWidgetEnabled = L"DesktopWidgetEnabled";
        static constexpr wchar_t const* KeyDesktopWidgetMode = L"DesktopWidgetMode";          // 0=FolderBox, 1=FloatingOrb
        static constexpr wchar_t const* KeyDesktopWidgetBackdrop = L"DesktopWidgetBackdrop";  // 0=Acrylic, 1=LiquidGlass, 2=Mica
        static constexpr wchar_t const* KeyDesktopWidgetCols = L"DesktopWidgetCols";          // 2..6 (default 3)
        static constexpr wchar_t const* KeyDesktopWidgetRows = L"DesktopWidgetRows";          // 2..6 (default 3)
        static constexpr wchar_t const* KeyDesktopWidgetIconSize = L"DesktopWidgetIconSize";  // 0=Small, 1=Medium, 2=Large(no label)
        static constexpr wchar_t const* KeyDesktopWidgetTopMost = L"DesktopWidgetTopMost";    // false=Desktop bottom, true=AlwaysOnTop
        static constexpr wchar_t const* KeyDesktopWidgetPosX = L"DesktopWidgetPosX";
        static constexpr wchar_t const* KeyDesktopWidgetPosY = L"DesktopWidgetPosY";
        static constexpr wchar_t const* KeyDesktopWidgetOrbSide = L"DesktopWidgetOrbSide";    // 0=Right, 1=Left
        static constexpr wchar_t const* KeyDesktopWidgetOrbY = L"DesktopWidgetOrbY";

        bool Open();
        bool IsOpen() const noexcept { return m_container != nullptr; }

        bool GetBool(winrt::hstring const& key, bool fallback) const;
        int32_t GetInt32(winrt::hstring const& key, int32_t fallback) const;
        int64_t GetInt64(winrt::hstring const& key, int64_t fallback) const;
        std::wstring GetString(winrt::hstring const& key, std::wstring const& fallback) const;

        void SetBool(winrt::hstring const& key, bool value);
        void SetInt32(winrt::hstring const& key, int32_t value);
        void SetInt64(winrt::hstring const& key, int64_t value);
        void SetString(winrt::hstring const& key, std::wstring const& value);
        void Remove(winrt::hstring const& key);

    private:
        winrt::Windows::Storage::ApplicationDataContainer m_container{ nullptr };
    };
}
