#pragma once

// OpenWsaSettings backend abstraction.
//
// Stage 1: CompatWsaBackend uses the WSA package's real LocalSettings store
//          (settings.dat), the WsaClient host command line, and the WSA COM
//          control plane. Stage 2: OpenWsaBackend talks to a self-hosted
//          HCS/VMM backend instead. The UI depends only on this interface.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <winrt/Windows.Foundation.h>

namespace OpenWsaSettings::Backend
{
    enum class VmState
    {
        Unknown,
        Stopped,
        Starting,
        Running,
        Stopping,
    };

    // Matches the original VMLifeCycleMode values in WSA LocalSettings.
    enum class VmLifeCycleMode
    {
        Continuous = 0,      // 始终分配
        OnDemand = 1,        // 按需要（默认）
        PartiallyRunning = 2 // 部分运行中
    };

    // Matches the original GraphicsPreference values in WSA LocalSettings.
    enum class GraphicsPreference
    {
        HighPerformance = 0, // 高性能（默认）
        PowerSaving = 1,     // 节能
        SpecificGpu = 2,     // 特定 GPU
    };

    enum class WindowFocusMode
    {
        Cooperative = 0, // 协作（默认） -> FixedFocusModeEnabled = false
        Independent = 1, // 独立          -> FixedFocusModeEnabled = true
    };

    // Matches the original VulkanDriverPreference values.
    enum class VulkanDriver
    {
        None = 0,
        SystemDefault = 1,
        D3D12 = 2,
    };

    struct GpuAdapterInfo
    {
        std::wstring name;
        uint64_t dedicatedVideoMemory{ 0 };
        uint64_t sharedSystemMemory{ 0 };
        bool isSoftware{ false };
    };

    struct AdvancedOptions
    {
        VmLifeCycleMode lifeCycle{ VmLifeCycleMode::OnDemand };
        uint64_t memoryAllocationBytes{ 0 };
        GraphicsPreference graphics{ GraphicsPreference::HighPerformance };
        std::wstring gpuName;
        WindowFocusMode windowFocus{ WindowFocusMode::Cooperative };
        bool userFolderSharing{ false };
        std::wstring customUserFolder;
        bool packageVerification{ true }; // unset in LocalSettings means enforced
        VulkanDriver vulkan{ VulkanDriver::SystemDefault };
        bool localNetworkAccess{ false };
        bool locationSync{ false };
        bool bluetoothBridge{ true };
        bool mirrorHostWifi{ true };
        bool bidirectionalLanBridge{ false };
        bool optionalDiagnosticData{ false };
        bool screenReader{ false };
    };

    struct InstalledAppInfo
    {
        std::wstring packageName;
        std::wstring label;
        std::wstring version;
        uint64_t sizeBytes{ 0 };
        bool isSystem{ false };
        std::wstring iconBase64;
    };

    // Legacy API kept for the Stage 2 host switch.
    struct VmOptions
    {
        bool continuousMode{ false };
        uint32_t memoryMb{ 0 };
        GraphicsPreference gpu{ GraphicsPreference::HighPerformance };
        std::wstring sharedUserFolder;
    };

    using EventToken = std::uint64_t;

    class IWsaBackend
    {
    public:
        virtual ~IWsaBackend() = default;

        // VM lifecycle.
        virtual winrt::Windows::Foundation::IAsyncAction StartVm() = 0;
        virtual winrt::Windows::Foundation::IAsyncAction ShutdownVm() = 0;
        virtual VmState GetVmState() const = 0;

        // Developer / ADB control.
        virtual winrt::Windows::Foundation::IAsyncAction SetDeveloperMode(bool enabled) = 0;
        virtual bool GetDeveloperMode() = 0;

        virtual winrt::Windows::Foundation::IAsyncAction SetAdbEnabled(bool enabled) = 0;
        virtual bool GetAdbEnabled() = 0;

        // Advanced settings (all read/write the real WSA LocalSettings store).
        virtual AdvancedOptions GetAdvancedOptions() = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetAdvancedOptions(AdvancedOptions const& options) = 0;

        virtual winrt::Windows::Foundation::IAsyncAction SetLifeCycleMode(VmLifeCycleMode mode) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetMemoryAllocation(uint64_t bytes) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetGraphicsPreference(GraphicsPreference preference, std::wstring const& gpuName) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetWindowFocus(WindowFocusMode mode) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetSharedUserFolder(bool enabled, std::wstring const& customPath) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetPackageVerification(bool enabled) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetVulkanDriver(VulkanDriver driver) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetLocalNetworkAccess(bool enabled) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetLocationSync(bool enabled) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetBluetoothBridge(bool enabled) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetMirrorHostWifi(bool enabled) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetBidirectionalLanBridge(bool enabled) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetScreenReader(bool enabled) = 0;
        virtual winrt::Windows::Foundation::IAsyncAction SetOptionalDiagnosticData(bool enabled) = 0;

        virtual std::vector<GpuAdapterInfo> GetGraphicsAdapters() = 0;
        virtual std::pair<std::wstring, std::wstring> GetPreferredGpuNames() = 0;

        // Guest Android apps & WsaBridge control (Stage 2/3 AndroidBridge).
        virtual bool IsBridgeConnected() const = 0;
        virtual std::vector<InstalledAppInfo> GetInstalledApps(bool includeIcons, bool* outBridgeOk = nullptr) = 0;
        virtual winrt::Windows::Foundation::IAsyncOperation<bool> LaunchApp(std::wstring packageName) = 0;
        virtual winrt::Windows::Foundation::IAsyncOperation<bool> OpenAppSettings(std::wstring packageName) = 0;
        virtual winrt::Windows::Foundation::IAsyncOperation<bool> ForceStopApp(std::wstring packageName) = 0;
        virtual winrt::Windows::Foundation::IAsyncOperation<bool> OpenFilesApp() = 0;
        virtual winrt::Windows::Foundation::IAsyncOperation<bool> OpenDevSettings() = 0;

        // Legacy API kept for the Stage 2 host switch.
        virtual winrt::Windows::Foundation::IAsyncAction ApplyOptions(VmOptions const& options) = 0;
        virtual VmOptions GetOptions() = 0;

        // Events. Return a token that can be used to unsubscribe.
        virtual EventToken OnVmStateChanged(std::function<void(VmState)> handler) = 0;
        virtual void OffVmStateChanged(EventToken token) = 0;

        virtual EventToken OnDeveloperModeChanged(std::function<void(bool)> handler) = 0;
        virtual void OffDeveloperModeChanged(EventToken token) = 0;

        virtual EventToken OnAdbStateChanged(std::function<void(bool)> handler) = 0;
        virtual void OffAdbStateChanged(EventToken token) = 0;

        virtual EventToken OnAppsChanged(std::function<void()> handler) = 0;
        virtual void OffAppsChanged(EventToken token) = 0;
    };

    std::unique_ptr<IWsaBackend> CreateCompatWsaBackend();
    std::unique_ptr<IWsaBackend> CreateOpenWsaBackend();
}
