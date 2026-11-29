#include "pch.h"
#include "CompatWsaBackend.h"

#include "WsaCom.h"
#include "WsaProcess.h"
#include "WsaSettingsStore.h"
#include "WsaBridgeClient.h"
#include "WsaAppsStore.h"

#include <dxgi1_6.h>
#include <shlobj.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.Networking.Connectivity.h>

#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unordered_map>

using namespace winrt;
using namespace winrt::Windows::Foundation;

namespace OpenWsaSettings::Backend
{
    namespace
    {
        constexpr wchar_t const* kAdbExe = L"adb.exe";
        // Win32_Process / Toolhelp report this Hyper-V VM worker without an .exe suffix.
        constexpr wchar_t const* kVmProcess = L"vmmemWSA";
        constexpr wchar_t const* kClientProcess = L"WsaClient.exe";

        std::wstring UserProfilePath()
        {
            wchar_t path[MAX_PATH]{};
            if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, SHGFP_TYPE_CURRENT, path)))
            {
                return path;
            }
            DWORD n = GetEnvironmentVariableW(L"USERPROFILE", path, MAX_PATH);
            return n > 0 && n < MAX_PATH ? std::wstring(path) : L"C:\\Users";
        }

        std::wstring NormalizeFolder(std::wstring path)
        {
            while (!path.empty() && (path.back() == L'\\' || path.back() == L'/'))
            {
                path.pop_back();
            }
            return path;
        }

        bool SameFolder(std::wstring const& a, std::wstring const& b)
        {
            return _wcsicmp(NormalizeFolder(a).c_str(), NormalizeFolder(b).c_str()) == 0;
        }

        void LogBackend(std::wstring const& text)
        {
            wchar_t temp[MAX_PATH]{};
            GetTempPathW(MAX_PATH, temp);
            std::wstring path = std::wstring(temp) + L"openwsa_backend.log";
            HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE)
            {
                std::string utf8 = winrt::to_string(text);
                utf8 += "\r\n";
                DWORD written = 0;
                WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
                CloseHandle(file);
            }
        }

        std::wstring GraphicsPreferenceName(GraphicsPreference preference)
        {
            switch (preference)
            {
            case GraphicsPreference::PowerSaving: return L"PowerSaving";
            case GraphicsPreference::SpecificGpu: return L"SpecificGpu";
            default: return L"HighPerformance";
            }
        }

        // The official client/service mirror several settings under
        // HKCU\Software\Microsoft\WSA and read the registry first. The old
        // WsaSettingsBroker did this for us; keep the mirror in-process now.
        bool WriteWsaRegistryDword(wchar_t const* name, DWORD value)
        {
            LONG rc = RegSetKeyValueW(
                HKEY_CURRENT_USER,
                L"Software\\Microsoft\\WSA",
                name,
                REG_DWORD,
                &value,
                sizeof(value));
            return rc == ERROR_SUCCESS;
        }

        bool WriteWsaRegistryQword(wchar_t const* name, ULONGLONG value)
        {
            LONG rc = RegSetKeyValueW(
                HKEY_CURRENT_USER,
                L"Software\\Microsoft\\WSA",
                name,
                REG_QWORD,
                &value,
                sizeof(value));
            return rc == ERROR_SUCCESS;
        }

        bool WriteWsaRegistryString(wchar_t const* name, std::wstring const& value)
        {
            if (value.empty())
            {
                RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\WSA", name);
                return true;
            }
            LONG rc = RegSetKeyValueW(
                HKEY_CURRENT_USER,
                L"Software\\Microsoft\\WSA",
                name,
                REG_SZ,
                value.c_str(),
                static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
            return rc == ERROR_SUCCESS;
        }

        void DeleteWsaRegistryValue(wchar_t const* name)
        {
            RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\WSA", name);
        }

        void EnsureServiceVmResumed()
        {
            if (!WaitNamedPipeW(L"\\\\.\\pipe\\OpenWsaServiceCtrl", 250))
            {
                return;
            }
            HANDLE hPipe = CreateFileW(
                L"\\\\.\\pipe\\OpenWsaServiceCtrl",
                GENERIC_READ | GENERIC_WRITE,
                0,
                nullptr,
                OPEN_EXISTING,
                0,
                nullptr);
            if (hPipe == INVALID_HANDLE_VALUE)
            {
                return;
            }
            const char cmd[] = "RESUME";
            DWORD wr = 0;
            WriteFile(hPipe, cmd, sizeof(cmd) - 1, &wr, nullptr);
            char resp[32]{};
            DWORD rd = 0;
            ReadFile(hPipe, resp, sizeof(resp) - 1, &rd, nullptr);
            CloseHandle(hPipe);
        }

        // WsaSettingsBroker used Windows.ApplicationModel.StartupTask for the
        // two package startup tasks. Run the blocking WinRT calls on a short
        // lived background thread so callers on the UI thread never deadlock.
        void SyncStartupTasks(VmLifeCycleMode mode)
        {
            std::thread([mode]()
            {
                try
                {
                    winrt::init_apartment(winrt::apartment_type::multi_threaded);
                }
                catch (...)
                {
                    // COM may already be initialized on this thread; WinRT calls
                    // still work in the common case.
                }

                auto setTask = [](wchar_t const* taskId, bool enable)
                {
                    try
                    {
                        using namespace winrt::Windows::ApplicationModel;
                        auto task = StartupTask::GetAsync(taskId).get();
                        if (enable)
                        {
                            if (task.State() != StartupTaskState::Enabled &&
                                task.State() != StartupTaskState::EnabledByPolicy)
                            {
                                task.RequestEnableAsync().get();
                            }
                        }
                        else
                        {
                            task.Disable();
                        }
                    }
                    catch (...)
                    {
                    }
                };

                setTask(L"ContinuousVirtualMachine", mode == VmLifeCycleMode::Continuous);
                setTask(L"PartiallyRunningVirtualMachine", mode == VmLifeCycleMode::PartiallyRunning);
            }).detach();
        }

        std::wstring ReadRegistryString(HKEY key, wchar_t const* name)
        {
            DWORD type = 0;
            DWORD bytes = 0;
            if (RegQueryValueExW(key, name, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS ||
                (type != REG_SZ && type != REG_EXPAND_SZ) || bytes == 0)
            {
                return L"";
            }
            std::wstring value(bytes / sizeof(wchar_t), L'\0');
            if (RegQueryValueExW(key, name, nullptr, &type,
                reinterpret_cast<LPBYTE>(value.data()), &bytes) != ERROR_SUCCESS)
            {
                return L"";
            }
            while (!value.empty() && value.back() == L'\0')
            {
                value.pop_back();
            }
            return value;
        }

        DWORD ReadRegistryDword(HKEY key, wchar_t const* name, DWORD fallback = 0)
        {
            DWORD type = 0;
            DWORD value = 0;
            DWORD bytes = sizeof(value);
            if (RegQueryValueExW(key, name, nullptr, &type,
                reinterpret_cast<LPBYTE>(&value), &bytes) != ERROR_SUCCESS ||
                type != REG_DWORD)
            {
                return fallback;
            }
            return value;
        }

        // Fallback for the old WsaSettingsBroker app-list method: the broker
        // enumerated the uninstall registry and returned AndroidPackageName /
        // DisplayName / DisplayVersion / EstimatedSize. Keep this capability
        // in-process so Settings does not depend on the black-box broker.
        // Verifies that the host side of the WSA network is ready before asking
        // the guest to revalidate. The old broker did not expose this; T5 owns
        // the host-side watchdog.
        bool ProbeDnsServer()
        {
            SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (s == INVALID_SOCKET)
            {
                return false;
            }

            DWORD timeout = 700;
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO,
                reinterpret_cast<char const*>(&timeout), sizeof(timeout));

            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(53);
            InetPtonW(AF_INET, L"172.24.192.1", &addr.sin_addr);

            // Minimal DNS query for "wsl."; any response proves the resolver
            // socket path is alive.
            static const unsigned char query[] = {
                0x12, 0x34, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00,
                0x00, 0x00, 0x00, 0x00,
                0x03, 'w', 's', 'l', 0x00,
                0x00, 0x01, 0x00, 0x01
            };

            int sent = sendto(s, reinterpret_cast<char const*>(query), sizeof(query), 0,
                reinterpret_cast<sockaddr const*>(&addr), sizeof(addr));
            char buffer[96]{};
            int received = sent > 0
                ? recvfrom(s, buffer, sizeof(buffer), 0, nullptr, nullptr)
                : -1;
            closesocket(s);
            return received > 0;
        }

        bool HostWsaNetworkReady()
        {
            ULONG size = 0;
            ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
            GetAdaptersAddresses(AF_INET, flags, nullptr, nullptr, &size);
            if (size == 0)
            {
                return false;
            }

            std::vector<BYTE> buffer(size);
            auto* addresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
            if (GetAdaptersAddresses(AF_INET, flags, nullptr, addresses, &size) != NO_ERROR)
            {
                return false;
            }

            bool wslCoreUp = false;
            for (auto* adapter = addresses; adapter; adapter = adapter->Next)
            {
                if (adapter->OperStatus == IfOperStatusUp &&
                    adapter->FriendlyName &&
                    _wcsicmp(adapter->FriendlyName, L"vEthernet (WSLCore)") == 0)
                {
                    wslCoreUp = true;
                    break;
                }
            }
            return wslCoreUp && ProbeDnsServer();
        }

        std::vector<InstalledAppInfo> LoadAppsFromUninstallRegistry()
        {
            std::unordered_map<std::wstring, InstalledAppInfo> byPkg;
            struct Root { HKEY root; wchar_t const* subkey; };
            const Root roots[] = {
                { HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall" },
                { HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall" },
                { HKEY_LOCAL_MACHINE, L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall" },
            };

            for (auto const& entry : roots)
            {
                HKEY uninstall = nullptr;
                if (RegOpenKeyExW(entry.root, entry.subkey, 0, KEY_READ, &uninstall) != ERROR_SUCCESS || !uninstall)
                {
                    continue;
                }

                DWORD index = 0;
                wchar_t subkeyName[512]{};
                DWORD nameLen = 0;
                while (true)
                {
                    nameLen = static_cast<DWORD>(_countof(subkeyName));
                    LONG rc = RegEnumKeyExW(uninstall, index++, subkeyName, &nameLen,
                        nullptr, nullptr, nullptr, nullptr);
                    if (rc == ERROR_NO_MORE_ITEMS)
                    {
                        break;
                    }
                    if (rc != ERROR_SUCCESS)
                    {
                        continue;
                    }

                    HKEY appKey = nullptr;
                    if (RegOpenKeyExW(uninstall, subkeyName, 0, KEY_READ, &appKey) != ERROR_SUCCESS || !appKey)
                    {
                        continue;
                    }

                    std::wstring package = ReadRegistryString(appKey, L"AndroidPackageName");
                    std::wstring label = ReadRegistryString(appKey, L"DisplayName");
                    std::wstring version = ReadRegistryString(appKey, L"DisplayVersion");
                    DWORD estimatedKb = ReadRegistryDword(appKey, L"EstimatedSize", 0);
                    RegCloseKey(appKey);

                    if (package.empty() || label.empty())
                    {
                        continue;
                    }

                    auto& info = byPkg[package];
                    if (info.packageName.empty())
                    {
                        info.packageName = package;
                        info.label = label;
                        info.version = version;
                        info.sizeBytes = static_cast<uint64_t>(estimatedKb) * 1024ull;
                        info.isSystem = false;
                    }
                }
                RegCloseKey(uninstall);
            }

            std::vector<InstalledAppInfo> result;
            result.reserve(byPkg.size());
            for (auto& [pkg, info] : byPkg)
            {
                result.push_back(std::move(info));
            }
            return result;
        }

    }

    class CompatWsaBackend final : public IWsaBackend
    {
    public:
        CompatWsaBackend()
        {
            m_settings.Open();
            if (!m_settings.IsOpen())
            {
                LogBackend(L"[backend] WSA LocalSettings store could not be opened");
            }
            else
            {
                LogBackend(L"[backend] WSA LocalSettings opened");
            }

            m_bridge.StartSubscriber(
                [this](bool adb, bool dev)
                {
                    const bool prevDev = m_settings.GetBool(WsaSettingsStore::KeyDeveloperMode, false);
                    const bool prevAdb = m_settings.GetBool(WsaSettingsStore::KeyAdbEnabled, false);
                    // Host-side changes made while the bridge was offline win over
                    // the stale state the guest reports on first connect.
                    const bool pendingDev = m_pendingDevToGuest.load();
                    const bool pendingAdb = m_pendingAdbToGuest.load();
                    if (!pendingDev && prevDev != dev)
                    {
                        m_settings.SetBool(WsaSettingsStore::KeyDeveloperMode, dev);
                        WriteWsaRegistryDword(L"DeveloperModeEnabled", dev ? 1u : 0u);
                        NotifyDeveloper(dev);
                    }
                    if (!pendingAdb && prevAdb != adb)
                    {
                        m_settings.SetBool(WsaSettingsStore::KeyAdbEnabled, adb);
                        WriteWsaRegistryDword(L"AdbDebugEnabled", adb ? 1u : 0u);
                        NotifyAdb(adb);
                    }
                },
                [this]()
                {
                    NotifyAppsChanged();
                },
                [this](bool connected)
                {
                    if (connected)
                    {
                        SetVmState(VmState::Running);
                        FlushPendingGuestSettings();
                        NotifyAppsChanged();
                    }
                    else
                    {
                        GetVmState();
                    }
                });

            SyncRegistryMirrorFromSettings();
            StartNetworkWatchdog();
        }

        ~CompatWsaBackend() override
        {
            StopNetworkWatchdog();
            m_bridge.StopSubscriber();
        }

        // ------------------------------------------------------------------
        // VM lifecycle
        // ------------------------------------------------------------------
        IAsyncAction StartVm() override
        {
            co_await resume_background();
            if (GetVmState() == VmState::Running)
            {
                co_return;
            }

            SetVmState(VmState::Starting);
            std::wstring error;
            if (!RunWsaClient(L"/launch wsa://com.android.settings", &error))
            {
                LogBackend(L"[vm] start failed: " + error);
                SetVmState(VmState::Stopped);
                co_return;
            }

            // Bounded transition wait. This is a one-shot start operation, not a
            // background poll. State changes are still reported to the UI.
            for (int i = 0; i < 120; ++i)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                if (IsProcessRunning(kVmProcess))
                {
                    SetVmState(VmState::Running);
                    co_return;
                }
                if (i > 20 && !IsProcessRunning(kClientProcess))
                {
                    break;
                }
            }

            LogBackend(L"[vm] start timed out");
            SetVmState(IsProcessRunning(kVmProcess) ? VmState::Running : VmState::Stopped);
        }

        IAsyncAction ShutdownVm() override
        {
            co_await resume_background();
            if (GetVmState() == VmState::Stopped && !IsProcessRunning(kClientProcess))
            {
                SetVmState(VmState::Stopped);
                co_return;
            }

            SetVmState(VmState::Stopping);
            std::wstring error;
            if (!RunWsaClient(L"/shutdown", &error))
            {
                LogBackend(L"[vm] shutdown failed: " + error);
                SetVmState(GetVmState());
                co_return;
            }

            for (int i = 0; i < 120; ++i)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                if (!IsProcessRunning(kVmProcess) && !IsWsaServiceRunning())
                {
                    for (int j = 0; j < 6 && IsProcessRunning(kClientProcess); ++j)
                    {
                        std::this_thread::sleep_for(std::chrono::milliseconds(250));
                    }
                    m_startDeadline.store(0);
                    SetVmState(VmState::Stopped);
                    co_return;
                }
            }

            LogBackend(L"[vm] shutdown timed out");
            m_startDeadline.store(0);
            SetVmState(IsProcessRunning(kVmProcess) ? VmState::Running : VmState::Stopped);
        }

        VmState GetVmState() const override
        {
            const bool vm = IsProcessRunning(kVmProcess);
            const bool client = IsProcessRunning(kClientProcess);
            const bool svc = IsWsaServiceRunning();

            if (vm)
            {
                if (m_state.load() != VmState::Stopping)
                {
                    const_cast<CompatWsaBackend*>(this)->SetVmState(VmState::Running);
                    return VmState::Running;
                }
                return VmState::Stopping;
            }

            VmState state = m_state.load();
            if (state == VmState::Stopping)
            {
                if (svc)
                {
                    return VmState::Stopping;
                }
                const_cast<CompatWsaBackend*>(this)->m_startDeadline.store(0);
                const_cast<CompatWsaBackend*>(this)->SetVmState(VmState::Stopped);
                return VmState::Stopped;
            }

            if (svc)
            {
                const_cast<CompatWsaBackend*>(this)->SetVmState(VmState::Starting);
                return VmState::Starting;
            }

            const uint64_t deadline = m_startDeadline.load();
            if (client && deadline != 0 && GetTickCount64() < deadline)
            {
                const_cast<CompatWsaBackend*>(this)->SetVmState(VmState::Starting);
                return VmState::Starting;
            }

            if (state != VmState::Stopped)
            {
                const_cast<CompatWsaBackend*>(this)->m_startDeadline.store(0);
                const_cast<CompatWsaBackend*>(this)->SetVmState(VmState::Stopped);
            }
            return VmState::Stopped;
        }

        // ------------------------------------------------------------------
        // Developer mode / ADB
        // ------------------------------------------------------------------
        IAsyncAction SetDeveloperMode(bool enabled) override
        {
            if (!enabled)
            {
                // Required order: force ADB off before developer mode off.
                m_settings.SetBool(WsaSettingsStore::KeyAdbEnabled, false);
                m_settings.SetBool(WsaSettingsStore::KeyDeveloperMode, false);
                WriteWsaRegistryDword(L"AdbDebugEnabled", 0);
            }
            else
            {
                m_settings.SetBool(WsaSettingsStore::KeyDeveloperMode, true);
            }
            WriteWsaRegistryDword(L"DeveloperModeEnabled", enabled ? 1u : 0u);
            // Hold host intent across co_await so an in-flight stale guest STATE broadcast
            // can never clobber the user's toggle before SET DEV completes.
            m_pendingDevToGuest.store(true);
            if (!enabled)
            {
                m_pendingAdbToGuest.store(true);
            }

            co_await resume_background();

            bool ok = true;
            if (!enabled)
            {
                ok = m_bridge.SetAdb(false) && ok;
            }
            ok = m_bridge.SetDev(enabled) && ok;
            const bool pushed = ok;

            if (!pushed)
            {
                // VM stopped or bridge offline: keep the host intent and push it
                // to Android as soon as the bridge comes up instead of letting
                // the guest's stale state win.
                m_pendingDevToGuest.store(true);
                if (!enabled)
                {
                    m_pendingAdbToGuest.store(true);
                }
                LogBackend(L"[devmode] bridge offline, guest sync pending");
            }
            else
            {
                m_pendingDevToGuest.store(false);
                if (!enabled)
                {
                    m_pendingAdbToGuest.store(false);
                }
            }

            std::wstring error;
            if (!Com::TrySetDeveloperMode(enabled, error))
            {
                LogBackend(L"[devmode] COM apply note: " + error);
            }
            else
            {
                LogBackend(enabled ? L"[devmode] COM applied ON" : L"[devmode] COM applied OFF");
            }

            NotifyDeveloper(enabled);
            if (!enabled)
            {
                NotifyAdb(false);
            }
        }

        bool GetDeveloperMode() override
        {
            return m_settings.GetBool(WsaSettingsStore::KeyDeveloperMode, false);
        }

        IAsyncAction SetAdbEnabled(bool enabled) override
        {
            m_settings.SetBool(WsaSettingsStore::KeyAdbEnabled, enabled);
            WriteWsaRegistryDword(L"AdbDebugEnabled", enabled ? 1u : 0u);
            // Hold host intent across co_await so an in-flight stale guest STATE broadcast
            // can never overwrite the user's toggle before SET ADB reaches WsaBridge.
            m_pendingAdbToGuest.store(true);
            co_await resume_background();
            // Always attempt direct push over 127.0.0.1:58530 (fast 600ms timeout) instead of
            // short-circuiting on m_bridge.IsConnected(), which may lag briefly after VM restarts.
            const bool pushed = m_bridge.SetAdb(enabled);
            if (pushed)
            {
                m_pendingAdbToGuest.store(false);
                LogBackend(enabled ? L"[adb] pushed ADB=1 to guest" : L"[adb] pushed ADB=0 to guest");
            }
            else
            {
                m_pendingAdbToGuest.store(true);
                LogBackend(L"[adb] bridge offline, guest sync pending");
            }
            NotifyAdb(enabled);
        }

        bool GetAdbEnabled() override
        {
            return m_settings.GetBool(WsaSettingsStore::KeyAdbEnabled, false);
        }

        // ------------------------------------------------------------------
        // Advanced settings
        // ------------------------------------------------------------------
        AdvancedOptions GetAdvancedOptions() override
        {
            AdvancedOptions options{};
            options.lifeCycle = static_cast<VmLifeCycleMode>(
                m_settings.GetInt32(WsaSettingsStore::KeyVmLifeCycleMode, 1));
            options.memoryAllocationBytes = static_cast<uint64_t>(
                m_settings.GetInt64(WsaSettingsStore::KeyVmMemoryAllocation, 0));
            options.graphics = static_cast<GraphicsPreference>(
                m_settings.GetInt32(WsaSettingsStore::KeyGraphicsPreference, 0));
            options.gpuName = m_settings.GetString(WsaSettingsStore::KeyGpuName, L"");
            options.windowFocus = m_settings.GetBool(WsaSettingsStore::KeyFixedFocusMode, false)
                ? WindowFocusMode::Independent : WindowFocusMode::Cooperative;
            options.userFolderSharing = m_settings.GetBool(WsaSettingsStore::KeyUserFolderSharing, false);
            options.customUserFolder = m_settings.GetString(WsaSettingsStore::KeyCustomSharedUserFolderPath, L"");
            options.packageVerification = m_settings.GetBool(WsaSettingsStore::KeyPackageVerification, true);
            options.vulkan = static_cast<VulkanDriver>(
                m_settings.GetInt32(WsaSettingsStore::KeyVulkanDriver, 1));
            options.localNetworkAccess = m_settings.GetBool(WsaSettingsStore::KeyLocalNetworkAccess, false);
            options.locationSync = m_settings.GetBool(WsaSettingsStore::KeyLocationSync, false);
            options.bluetoothBridge = m_settings.GetBool(WsaSettingsStore::KeyBluetoothBridge, true);
            options.mirrorHostWifi = m_settings.GetBool(WsaSettingsStore::KeyMirrorHostWifi, true);
            options.bidirectionalLanBridge = m_settings.GetBool(WsaSettingsStore::KeyBidirectionalLanBridge, false);
            options.optionalDiagnosticData = m_settings.GetBool(WsaSettingsStore::KeyOptionalDiagnosticData, false);
            options.screenReader = m_settings.GetBool(WsaSettingsStore::KeyScreenReader, false);
            return options;
        }

        IAsyncAction SetAdvancedOptions(AdvancedOptions const& options) override
        {
            SetLifeCycleModeSync(options.lifeCycle);
            SetMemoryAllocationSync(options.memoryAllocationBytes);
            SetGraphicsPreferenceSync(options.graphics, options.gpuName);
            SetWindowFocusSync(options.windowFocus);
            SetSharedUserFolderSync(options.userFolderSharing, options.customUserFolder);
            m_settings.SetBool(WsaSettingsStore::KeyPackageVerification, options.packageVerification);
            m_settings.SetInt32(WsaSettingsStore::KeyVulkanDriver, static_cast<int32_t>(options.vulkan));
            m_settings.SetBool(WsaSettingsStore::KeyLocalNetworkAccess, options.localNetworkAccess);
            m_settings.SetBool(WsaSettingsStore::KeyLocationSync, options.locationSync);
            m_settings.SetBool(WsaSettingsStore::KeyBluetoothBridge, options.bluetoothBridge);
            m_settings.SetBool(WsaSettingsStore::KeyMirrorHostWifi, options.mirrorHostWifi);
            m_settings.SetBool(WsaSettingsStore::KeyBidirectionalLanBridge, options.bidirectionalLanBridge);
            WriteWsaRegistryDword(L"BluetoothBridgeEnabled", options.bluetoothBridge ? 1u : 0u);
            WriteWsaRegistryDword(L"MirrorHostWifiEnabled", options.mirrorHostWifi ? 1u : 0u);
            WriteWsaRegistryDword(L"BidirectionalLanBridgeEnabled", options.bidirectionalLanBridge ? 1u : 0u);
            m_settings.SetBool(WsaSettingsStore::KeyOptionalDiagnosticData, options.optionalDiagnosticData);
            m_settings.SetBool(WsaSettingsStore::KeyScreenReader, options.screenReader);
            co_return;
        }

        IAsyncAction SetLifeCycleMode(VmLifeCycleMode mode) override
        {
            SetLifeCycleModeSync(mode);
            co_return;
        }

        IAsyncAction SetMemoryAllocation(uint64_t bytes) override
        {
            SetMemoryAllocationSync(bytes);
            co_return;
        }

        IAsyncAction SetGraphicsPreference(GraphicsPreference preference, std::wstring const& gpuName) override
        {
            SetGraphicsPreferenceSync(preference, gpuName);
            co_return;
        }

        IAsyncAction SetWindowFocus(WindowFocusMode mode) override
        {
            SetWindowFocusSync(mode);
            co_return;
        }

        IAsyncAction SetSharedUserFolder(bool enabled, std::wstring const& customPath) override
        {
            SetSharedUserFolderSync(enabled, customPath);
            co_return;
        }

        IAsyncAction SetPackageVerification(bool enabled) override
        {
            m_settings.SetBool(WsaSettingsStore::KeyPackageVerification, enabled);
            WriteWsaRegistryDword(L"PackageVerificationEnforced", enabled ? 1u : 0u);
            co_return;
        }

        IAsyncAction SetVulkanDriver(VulkanDriver driver) override
        {
            m_settings.SetInt32(WsaSettingsStore::KeyVulkanDriver, static_cast<int32_t>(driver));
            WriteWsaRegistryDword(L"VulkanDriver", static_cast<DWORD>(driver));
            co_return;
        }

        IAsyncAction SetLocalNetworkAccess(bool enabled) override
        {
            m_settings.SetBool(WsaSettingsStore::KeyLocalNetworkAccess, enabled);
            m_settings.SetBool(WsaSettingsStore::KeyBidirectionalLanBridge, enabled);
            WriteWsaRegistryDword(L"LocalNetworkAccessEnabled", enabled ? 1u : 0u);
            WriteWsaRegistryDword(L"BidirectionalLanBridgeEnabled", enabled ? 1u : 0u);
            co_return;
        }

        IAsyncAction SetLocationSync(bool enabled) override
        {
            m_settings.SetBool(WsaSettingsStore::KeyLocationSync, enabled);
            WriteWsaRegistryDword(L"LocationSyncEnabled", enabled ? 1u : 0u);
            co_return;
        }

        IAsyncAction SetBluetoothBridge(bool enabled) override
        {
            m_settings.SetBool(WsaSettingsStore::KeyBluetoothBridge, enabled);
            WriteWsaRegistryDword(L"BluetoothBridgeEnabled", enabled ? 1u : 0u);
            co_return;
        }

        IAsyncAction SetMirrorHostWifi(bool enabled) override
        {
            m_settings.SetBool(WsaSettingsStore::KeyMirrorHostWifi, enabled);
            WriteWsaRegistryDword(L"MirrorHostWifiEnabled", enabled ? 1u : 0u);
            co_return;
        }

        IAsyncAction SetBidirectionalLanBridge(bool enabled) override
        {
            m_settings.SetBool(WsaSettingsStore::KeyBidirectionalLanBridge, enabled);
            WriteWsaRegistryDword(L"BidirectionalLanBridgeEnabled", enabled ? 1u : 0u);
            co_return;
        }

        IAsyncAction SetScreenReader(bool enabled) override
        {
            m_settings.SetBool(WsaSettingsStore::KeyScreenReader, enabled);
            co_return;
        }

        IAsyncAction SetOptionalDiagnosticData(bool enabled) override
        {
            m_settings.SetBool(WsaSettingsStore::KeyOptionalDiagnosticData, enabled);
            WriteWsaRegistryDword(L"OptionalDiagnosticDataEnabled", enabled ? 1u : 0u);
            co_await resume_background();
            std::wstring error;
            if (!Com::ApplyOptionalDiagnosticData(error))
            {
                LogBackend(L"[diagnostics] COM apply note: " + error);
            }
        }

        std::vector<GpuAdapterInfo> GetGraphicsAdapters() override
        {
            std::vector<GpuAdapterInfo> adapters;
            winrt::com_ptr<IDXGIFactory1> factory;
            if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), factory.put_void())) || !factory)
            {
                return adapters;
            }

            for (UINT index = 0;; ++index)
            {
                winrt::com_ptr<IDXGIAdapter1> adapter;
                if (factory->EnumAdapters1(index, adapter.put()) == DXGI_ERROR_NOT_FOUND)
                {
                    break;
                }
                if (!adapter)
                {
                    break;
                }

                DXGI_ADAPTER_DESC1 desc{};
                if (FAILED(adapter->GetDesc1(&desc)))
                {
                    continue;
                }

                GpuAdapterInfo info{};
                info.name = desc.Description;
                info.dedicatedVideoMemory = desc.DedicatedVideoMemory;
                info.sharedSystemMemory = desc.SharedSystemMemory;
                info.isSoftware = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
                adapters.push_back(std::move(info));
            }
            return adapters;
        }

        std::pair<std::wstring, std::wstring> GetPreferredGpuNames() override
        {
            std::wstring highPerf;
            std::wstring powerSave;

            winrt::com_ptr<IDXGIFactory6> factory6;
            if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory6), factory6.put_void())) && factory6)
            {
                auto pickFirst = [&](DXGI_GPU_PREFERENCE pref) -> std::wstring
                {
                    for (UINT i = 0;; ++i)
                    {
                        winrt::com_ptr<IDXGIAdapter1> adapter;
                        if (factory6->EnumAdapterByGpuPreference(i, pref, __uuidof(IDXGIAdapter1), adapter.put_void()) == DXGI_ERROR_NOT_FOUND)
                            break;
                        if (!adapter) continue;
                        DXGI_ADAPTER_DESC1 desc{};
                        if (FAILED(adapter->GetDesc1(&desc))) continue;
                        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
                        return std::wstring(desc.Description);
                    }
                    return L"";
                };

                highPerf = pickFirst(DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE);
                powerSave = pickFirst(DXGI_GPU_PREFERENCE_MINIMUM_POWER);
            }

            if (highPerf.empty() || powerSave.empty())
            {
                auto all = GetGraphicsAdapters();
                for (auto const& gpu : all)
                {
                    if (gpu.isSoftware) continue;
                    if (highPerf.empty()) highPerf = gpu.name;
                    powerSave = gpu.name;
                }
            }
            return { highPerf, powerSave };
        }

        bool IsBridgeConnected() const override
        {
            return m_bridge.IsConnected();
        }

        std::vector<InstalledAppInfo> GetInstalledApps(bool includeIcons, bool* outBridgeOk = nullptr) override
        {
            std::vector<InstalledAppInfo> apps;
            bool ok = m_bridge.ListApps(includeIcons, apps);
            if (ok)
            {
                if (!includeIcons)
                {
                    auto cached = WsaAppsStore::LoadOfflineMerged();
                    std::unordered_map<std::wstring, InstalledAppInfo const*> cachedMap;
                    for (auto const& c : cached)
                        cachedMap[c.packageName] = &c;

                    bool missingOrUpdatedIcon = false;
                    for (auto& a : apps)
                    {
                        auto it = cachedMap.find(a.packageName);
                        if (it != cachedMap.end() && it->second->version == a.version && !it->second->iconBase64.empty())
                        {
                            a.iconBase64 = it->second->iconBase64;
                        }
                        else
                        {
                            missingOrUpdatedIcon = true;
                        }
                    }

                    if (missingOrUpdatedIcon)
                    {
                        std::vector<InstalledAppInfo> withIcons;
                        if (m_bridge.ListApps(true, withIcons))
                            apps = std::move(withIcons);
                    }
                }
                WsaAppsStore::SaveCache(apps);
                if (outBridgeOk) *outBridgeOk = true;
                return apps;
            }
            if (outBridgeOk) *outBridgeOk = false;

            // Authoritative offline snapshot: trust ONLY OpenWsa's own cache & OpenWsaApps shortcuts
            // (NEVER fall back to legacy Microsoft WSA Uninstall registry keys which contain stale
            // "适用于 Android 的 Windows 子系统设置" labels and broken/deleted icon paths on fresh installs!).
            return WsaAppsStore::LoadOfflineMerged();
        }

        IAsyncOperation<bool> LaunchApp(std::wstring packageName) override
        {
            if (packageName.empty()) co_return false;

            // 1A Official Win32 Foreground Handoff: OpenWsaSettings is the foreground app when the user
            // clicks "Open", so authorize WsaClient.exe to bring the launched Android window to the front.
            AllowSetForegroundWindow(ASFW_ANY);

            co_await resume_background();
            EnsureServiceVmResumed();
            const bool vmRunning = IsProcessRunning(kVmProcess);
            if (!vmRunning)
            {
                m_startDeadline.store(GetTickCount64() + 30000);
                SetVmState(VmState::Starting);
            }

            // Use exact WsaClient /launch wsa://<pkg> without trailing slash (matching Start Menu shortcuts).
            // Windows::Foundation::Uri appends '/' which causes WsaClient.exe to hang.
            std::wstring error;
            if (RunWsaClient(L"/launch wsa://" + packageName, &error))
            {
                if (vmRunning)
                    SetVmState(VmState::Running);
                co_return true;
            }

            if (m_bridge.LaunchApp(packageName))
            {
                SetVmState(VmState::Running);
                co_return true;
            }

            GetVmState();
            co_return false;
        }

        IAsyncOperation<bool> OpenAppSettings(std::wstring packageName) override
        {
            if (packageName.empty()) co_return false;
            AllowSetForegroundWindow(ASFW_ANY);

            co_await resume_background();
            std::wstring error;
            if (m_bridge.IsConnected() && m_bridge.OpenAppSettings(packageName))
            {
                RunWsaClient(L"/launch wsa://com.android.settings", &error);
                SetVmState(VmState::Running);
                co_return true;
            }

            if (!IsProcessRunning(kVmProcess))
            {
                m_startDeadline.store(GetTickCount64() + 30000);
                SetVmState(VmState::Starting);
            }

            RunWsaClient(L"/launch wsa://com.android.settings", &error);

            for (int i = 0; i < 45; ++i)
            {
                if (m_bridge.OpenAppSettings(packageName))
                {
                    RunWsaClient(L"/launch wsa://com.android.settings", &error);
                    SetVmState(VmState::Running);
                    co_return true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }
            GetVmState();
            co_return false;
        }

        IAsyncOperation<bool> ForceStopApp(std::wstring packageName) override
        {
            co_await resume_background();
            co_return m_bridge.ForceStopApp(packageName);
        }

        IAsyncOperation<bool> OpenFilesApp() override
        {
            // Resolve real installed DocumentsUI package (Android 14 uses com.google.android.documentsui)
            std::wstring pkg = L"com.google.android.documentsui";
            auto apps = WsaAppsStore::LoadOfflineMerged();
            for (auto const& a : apps)
            {
                if (a.packageName == L"com.google.android.documentsui" ||
                    a.packageName == L"com.android.documentsui")
                {
                    pkg = a.packageName;
                    break;
                }
            }
            co_return co_await LaunchApp(pkg);
        }

        IAsyncOperation<bool> OpenDevSettings() override
        {
            AllowSetForegroundWindow(ASFW_ANY);

            co_await resume_background();
            EnsureServiceVmResumed();
            std::wstring error;
            if (m_bridge.OpenDevSettings())
            {
                // Restore & focus Android Settings window if it was minimized or behind OpenWsaSettings
                RunWsaClient(L"/launch wsa://com.android.settings", &error);
                SetVmState(VmState::Running);
                co_return true;
            }

            if (!IsProcessRunning(kVmProcess))
            {
                m_startDeadline.store(GetTickCount64() + 30000);
                SetVmState(VmState::Starting);
            }

            RunWsaClient(L"/launch wsa://com.android.settings", &error);

            for (int i = 0; i < 45; ++i)
            {
                if (m_bridge.OpenDevSettings())
                {
                    RunWsaClient(L"/launch wsa://com.android.settings", &error);
                    SetVmState(VmState::Running);
                    co_return true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }
            GetVmState();
            co_return false;
        }

        // Legacy API.
        IAsyncAction ApplyOptions(VmOptions const& options) override
        {
            SetLifeCycleModeSync(options.continuousMode ? VmLifeCycleMode::Continuous : VmLifeCycleMode::OnDemand);
            if (options.memoryMb != 0)
            {
                SetMemoryAllocationSync(static_cast<uint64_t>(options.memoryMb) * 1024ull * 1024ull);
            }
            SetGraphicsPreferenceSync(options.gpu, L"");
            if (!options.sharedUserFolder.empty())
            {
                SetSharedUserFolderSync(true, options.sharedUserFolder);
            }
            co_return;
        }

        VmOptions GetOptions() override
        {
            VmOptions options{};
            options.continuousMode = m_settings.GetInt32(WsaSettingsStore::KeyVmLifeCycleMode, 1) == 0;
            uint64_t bytes = static_cast<uint64_t>(m_settings.GetInt64(WsaSettingsStore::KeyVmMemoryAllocation, 0));
            options.memoryMb = static_cast<uint32_t>(bytes / (1024ull * 1024ull));
            options.gpu = static_cast<GraphicsPreference>(
                m_settings.GetInt32(WsaSettingsStore::KeyGraphicsPreference, 0));
            options.sharedUserFolder = SharedUserFolder();
            return options;
        }

        // ------------------------------------------------------------------
        // Events
        // ------------------------------------------------------------------
        EventToken OnVmStateChanged(std::function<void(VmState)> handler) override
        {
            std::lock_guard lock(m_handlerMutex);
            return AddHandler(m_vmHandlers, std::move(handler));
        }
        void OffVmStateChanged(EventToken token) override
        {
            std::lock_guard lock(m_handlerMutex);
            RemoveHandler(m_vmHandlers, token);
        }

        EventToken OnDeveloperModeChanged(std::function<void(bool)> handler) override
        {
            std::lock_guard lock(m_handlerMutex);
            return AddHandler(m_devHandlers, std::move(handler));
        }
        void OffDeveloperModeChanged(EventToken token) override
        {
            std::lock_guard lock(m_handlerMutex);
            RemoveHandler(m_devHandlers, token);
        }

        EventToken OnAdbStateChanged(std::function<void(bool)> handler) override
        {
            std::lock_guard lock(m_handlerMutex);
            return AddHandler(m_adbHandlers, std::move(handler));
        }
        void OffAdbStateChanged(EventToken token) override
        {
            std::lock_guard lock(m_handlerMutex);
            RemoveHandler(m_adbHandlers, token);
        }

        EventToken OnAppsChanged(std::function<void()> handler) override
        {
            std::lock_guard lock(m_handlerMutex);
            return AddHandler(m_appsHandlers, std::move(handler));
        }
        void OffAppsChanged(EventToken token) override
        {
            std::lock_guard lock(m_handlerMutex);
            RemoveHandler(m_appsHandlers, token);
        }

    private:
        template <typename T>
        using HandlerMap = std::unordered_map<EventToken, std::function<T>>;

        // (HandlerMap<T> stores std::function<T>; members below use HandlerMap<VmState>
        //  and HandlerMap<bool>, so AddHandler deduces the same T.)

        template <typename T>
        static EventToken AddHandler(HandlerMap<T>& map, std::function<T> handler)
        {
            const EventToken token = ++s_nextToken;
            map.emplace(token, std::move(handler));
            return token;
        }

        template <typename T>
        static void RemoveHandler(HandlerMap<T>& map, EventToken token)
        {
            map.erase(token);
        }

        void SetVmState(VmState state)
        {
            const VmState previous = m_state.exchange(state);
            if (previous == state)
            {
                return;
            }
            if (state == VmState::Starting)
            {
                m_startDeadline.store(GetTickCount64() + 30000);
            }
            std::vector<std::function<void(VmState)>> handlers;
            {
                std::lock_guard lock(m_handlerMutex);
                for (auto const& [token, handler] : m_vmHandlers)
                {
                    handlers.push_back(handler);
                }
            }
            for (auto const& handler : handlers)
            {
                try { handler(state); } catch (...) {}
            }
        }

        void NotifyDeveloper(bool enabled)
        {
            std::vector<std::function<void(bool)>> handlers;
            {
                std::lock_guard lock(m_handlerMutex);
                for (auto const& [token, handler] : m_devHandlers)
                {
                    handlers.push_back(handler);
                }
            }
            for (auto const& handler : handlers)
            {
                try { handler(enabled); } catch (...) {}
            }
        }

        void NotifyAdb(bool enabled)
        {
            std::vector<std::function<void(bool)>> handlers;
            {
                std::lock_guard lock(m_handlerMutex);
                for (auto const& [token, handler] : m_adbHandlers)
                {
                    handlers.push_back(handler);
                }
            }
            for (auto const& handler : handlers)
            {
                try { handler(enabled); } catch (...) {}
            }
        }

        void NotifyAppsChanged()
        {
            std::vector<std::function<void()>> handlers;
            {
                std::lock_guard lock(m_handlerMutex);
                for (auto const& [token, handler] : m_appsHandlers)
                    handlers.push_back(handler);
            }
            for (auto const& handler : handlers)
            {
                try { handler(); } catch (...) {}
            }
        }

        // ------------------------------------------------------------------
        // Host/guest settings reconciliation and network self-healing
        // ------------------------------------------------------------------
        void FlushPendingGuestSettings()
        {
            if (!m_bridge.IsConnected())
            {
                return;
            }

            const bool dev = m_settings.GetBool(WsaSettingsStore::KeyDeveloperMode, false);
            const bool adb = m_settings.GetBool(WsaSettingsStore::KeyAdbEnabled, false) && dev;

            if (m_pendingDevToGuest.exchange(false))
            {
                if (m_bridge.SetDev(dev))
                {
                    LogBackend(dev ? L"[sync] pushed pending DEV=1 to guest"
                                   : L"[sync] pushed pending DEV=0 to guest");
                }
                else
                {
                    m_pendingDevToGuest.store(true);
                    LogBackend(L"[sync] pending DEV push failed, will retry");
                }
            }

            if (m_pendingAdbToGuest.exchange(false))
            {
                if (m_bridge.SetAdb(adb))
                {
                    LogBackend(adb ? L"[sync] pushed pending ADB=1 to guest"
                                   : L"[sync] pushed pending ADB=0 to guest");
                }
                else
                {
                    m_pendingAdbToGuest.store(true);
                    LogBackend(L"[sync] pending ADB push failed, will retry");
                }
            }
        }

        struct NetworkWatchState
        {
            std::mutex mutex;
            std::condition_variable cv;
            bool pending{ false };
            bool stop{ false };
        };

        void StartNetworkWatchdog()
        {
            auto state = std::make_shared<NetworkWatchState>();
            m_networkWatch = state;
            m_networkWatchdog = std::thread([this, state] { NetworkWatchdogLoop(state); });

            try
            {
                using winrt::Windows::Networking::Connectivity::NetworkInformation;
                m_networkStatusToken = NetworkInformation::NetworkStatusChanged(
                    [state](winrt::Windows::Foundation::IInspectable const&)
                    {
                        {
                            std::lock_guard lock(state->mutex);
                            state->pending = true;
                        }
                        state->cv.notify_one();
                    });
            }
            catch (...)
            {
                LogBackend(L"[netfix] NetworkStatusChanged subscribe failed");
            }
        }

        void StopNetworkWatchdog()
        {
            auto state = m_networkWatch;
            if (state)
            {
                {
                    std::lock_guard lock(state->mutex);
                    state->stop = true;
                }
                state->cv.notify_all();
            }

            if (m_networkWatchdog.joinable())
            {
                m_networkWatchdog.join();
            }

            if (m_networkStatusToken.value != 0)
            {
                try
                {
                    winrt::Windows::Networking::Connectivity::NetworkInformation::NetworkStatusChanged(
                        m_networkStatusToken);
                }
                catch (...)
                {
                }
                m_networkStatusToken = {};
            }
        }

        void NetworkWatchdogLoop(std::shared_ptr<NetworkWatchState> state)
        {
            while (true)
            {
                {
                    std::unique_lock lock(state->mutex);
                    state->cv.wait(lock, [&] { return state->stop || state->pending; });
                    if (state->stop)
                    {
                        return;
                    }
                    state->pending = false;
                }

                // Debounce adapter flaps/DHCP renew bursts before probing.
                for (int i = 0; i < 30; ++i)
                {
                    {
                        std::lock_guard lock(state->mutex);
                        if (state->stop)
                        {
                            return;
                        }
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }

                if (!m_bridge.IsConnected())
                {
                    LogBackend(L"[netfix] host network changed, guest bridge offline - skipped");
                    continue;
                }

                bool ready = HostWsaNetworkReady();
                for (int i = 0; !ready && i < 20; ++i)
                {
                    {
                        std::lock_guard lock(state->mutex);
                        if (state->stop)
                        {
                            return;
                        }
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                    ready = HostWsaNetworkReady();
                }

                if (!ready)
                {
                    LogBackend(L"[netfix] host network changed but WSLCore/172.24.192.1:53 not ready - skipped");
                    continue;
                }

                std::wstring result;
                const bool ok = m_bridge.NetFix(result);
                LogBackend(std::wstring(L"[netfix] host ready, guest revalidate ")
                    + (ok ? L"OK: " : L"FAILED: ") + result);
            }
        }

        // ------------------------------------------------------------------
        // Sync setting writers (called from background coroutines)
        // ------------------------------------------------------------------
        void SyncRegistryMirrorFromSettings()
        {
            if (!m_settings.IsOpen())
            {
                return;
            }

            WriteWsaRegistryDword(L"DeveloperModeEnabled",
                m_settings.GetBool(WsaSettingsStore::KeyDeveloperMode, false) ? 1u : 0u);
            WriteWsaRegistryDword(L"AdbDebugEnabled",
                m_settings.GetBool(WsaSettingsStore::KeyAdbEnabled, false) ? 1u : 0u);

            const auto lifeCycle = static_cast<VmLifeCycleMode>(
                m_settings.GetInt32(WsaSettingsStore::KeyVmLifeCycleMode, 1));
            WriteWsaRegistryDword(L"VMLifeCycleMode", static_cast<DWORD>(lifeCycle));

            const uint64_t memory = static_cast<uint64_t>(
                m_settings.GetInt64(WsaSettingsStore::KeyVmMemoryAllocation, 0));
            if (memory != 0)
            {
                WriteWsaRegistryQword(L"VMMemoryAllocation", memory);
            }
            else
            {
                DeleteWsaRegistryValue(L"VMMemoryAllocation");
            }

            WriteWsaRegistryDword(L"GraphicsPreference", static_cast<DWORD>(
                m_settings.GetInt32(WsaSettingsStore::KeyGraphicsPreference, 0)));
            WriteWsaRegistryString(L"GpuName",
                m_settings.GetString(WsaSettingsStore::KeyGpuName, L""));
            WriteWsaRegistryDword(L"FixedFocusModeEnabled",
                m_settings.GetBool(WsaSettingsStore::KeyFixedFocusMode, false) ? 1u : 0u);
            WriteWsaRegistryDword(L"UserFolderSharingEnabled",
                m_settings.GetBool(WsaSettingsStore::KeyUserFolderSharing, false) ? 1u : 0u);
            WriteWsaRegistryString(L"CustomSharedUserFolderPath",
                m_settings.GetString(WsaSettingsStore::KeyCustomSharedUserFolderPath, L""));
            WriteWsaRegistryDword(L"PackageVerificationEnforced",
                m_settings.GetBool(WsaSettingsStore::KeyPackageVerification, true) ? 1u : 0u);
            WriteWsaRegistryDword(L"VulkanDriver", static_cast<DWORD>(
                m_settings.GetInt32(WsaSettingsStore::KeyVulkanDriver, 1)));
            WriteWsaRegistryDword(L"LocalNetworkAccessEnabled",
                m_settings.GetBool(WsaSettingsStore::KeyLocalNetworkAccess, false) ? 1u : 0u);
            WriteWsaRegistryDword(L"LocationSyncEnabled",
                m_settings.GetBool(WsaSettingsStore::KeyLocationSync, false) ? 1u : 0u);
            WriteWsaRegistryDword(L"BluetoothBridgeEnabled",
                m_settings.GetBool(WsaSettingsStore::KeyBluetoothBridge, true) ? 1u : 0u);
            WriteWsaRegistryDword(L"MirrorHostWifiEnabled",
                m_settings.GetBool(WsaSettingsStore::KeyMirrorHostWifi, true) ? 1u : 0u);
            WriteWsaRegistryDword(L"BidirectionalLanBridgeEnabled",
                m_settings.GetBool(WsaSettingsStore::KeyBidirectionalLanBridge, false) ? 1u : 0u);
            WriteWsaRegistryDword(L"OptionalDiagnosticDataEnabled",
                m_settings.GetBool(WsaSettingsStore::KeyOptionalDiagnosticData, false) ? 1u : 0u);

            // Registry mirror values observed on the live machine.
            WriteWsaRegistryDword(L"continuousTaskState",
                lifeCycle == VmLifeCycleMode::Continuous ? 2u : 0u);
            WriteWsaRegistryDword(L"partiallyRunningTaskState",
                lifeCycle == VmLifeCycleMode::PartiallyRunning ? 2u : 0u);

            SyncStartupTasks(lifeCycle);
        }

        void SetLifeCycleModeSync(VmLifeCycleMode mode)
        {
            m_settings.SetInt32(WsaSettingsStore::KeyVmLifeCycleMode, static_cast<int32_t>(mode));
            WriteWsaRegistryDword(L"VMLifeCycleMode", static_cast<DWORD>(mode));
            WriteWsaRegistryDword(L"continuousTaskState",
                mode == VmLifeCycleMode::Continuous ? 2u : 0u);
            WriteWsaRegistryDword(L"partiallyRunningTaskState",
                mode == VmLifeCycleMode::PartiallyRunning ? 2u : 0u);
            SyncStartupTasks(mode);

            // Live-sync the lifecycle mode to running WsaClient via Named Pipe (takes effect immediately!).
            HANDLE hPipe = CreateFileW(
                L"\\\\.\\pipe\\OpenWsaClientIpc",
                GENERIC_READ | GENERIC_WRITE,
                0,
                nullptr,
                OPEN_EXISTING,
                0,
                nullptr);
            if (hPipe != INVALID_HANDLE_VALUE)
            {
                char cmd[32]{};
                const int len = snprintf(cmd, sizeof(cmd), "LIFECYCLE|%d", static_cast<int>(mode));
                if (len > 0)
                {
                    DWORD wr = 0;
                    WriteFile(hPipe, cmd, static_cast<DWORD>(len), &wr, nullptr);
                    char resp[16]{};
                    DWORD rd = 0;
                    ReadFile(hPipe, resp, sizeof(resp) - 1, &rd, nullptr);
                }
                CloseHandle(hPipe);
            }
        }

        void SetMemoryAllocationSync(uint64_t bytes)
        {
            if (bytes == 0)
            {
                m_settings.Remove(WsaSettingsStore::KeyVmMemoryAllocation);
                DeleteWsaRegistryValue(L"VMMemoryAllocation");
            }
            else
            {
                m_settings.SetInt64(WsaSettingsStore::KeyVmMemoryAllocation, static_cast<int64_t>(bytes));
                WriteWsaRegistryQword(L"VMMemoryAllocation", bytes);
            }
        }

        void SetGraphicsPreferenceSync(GraphicsPreference preference, std::wstring const& gpuName)
        {
            m_settings.SetInt32(WsaSettingsStore::KeyGraphicsPreference, static_cast<int32_t>(preference));
            WriteWsaRegistryDword(L"GraphicsPreference", static_cast<DWORD>(preference));
            if (!gpuName.empty())
            {
                m_settings.SetString(WsaSettingsStore::KeyGpuName, gpuName);
                WriteWsaRegistryString(L"GpuName", gpuName);
            }
        }

        void SetWindowFocusSync(WindowFocusMode mode)
        {
            const bool independent = mode == WindowFocusMode::Independent;
            m_settings.SetBool(WsaSettingsStore::KeyFixedFocusMode, independent);
            WriteWsaRegistryDword(L"FixedFocusModeEnabled", independent ? 1u : 0u);

            // Live-sync the focus mode to the running WsaClient host via Named Pipe (takes effect immediately!).
            HANDLE hPipe = CreateFileW(
                L"\\\\.\\pipe\\OpenWsaClientIpc",
                GENERIC_READ | GENERIC_WRITE,
                0,
                nullptr,
                OPEN_EXISTING,
                0,
                nullptr);
            if (hPipe != INVALID_HANDLE_VALUE)
            {
                const char* cmd = independent ? "FOCUS|1" : "FOCUS|0";
                DWORD wr = 0;
                WriteFile(hPipe, cmd, 7, &wr, nullptr);
                char resp[16]{};
                DWORD rd = 0;
                ReadFile(hPipe, resp, sizeof(resp) - 1, &rd, nullptr);
                CloseHandle(hPipe);
            }
        }

        std::wstring SharedUserFolder() const
        {
            std::wstring custom = m_settings.GetString(WsaSettingsStore::KeyCustomSharedUserFolderPath, L"");
            if (!custom.empty())
            {
                return custom;
            }
            return UserProfilePath();
        }

        void SetSharedUserFolderSync(bool enabled, std::wstring const& customPath)
        {
            m_settings.SetBool(WsaSettingsStore::KeyUserFolderSharing, enabled);
            WriteWsaRegistryDword(L"UserFolderSharingEnabled", enabled ? 1u : 0u);
            const std::wstring normalized = NormalizeFolder(customPath);
            if (normalized.empty() || SameFolder(normalized, UserProfilePath()))
            {
                m_settings.Remove(WsaSettingsStore::KeyCustomSharedUserFolderPath);
                DeleteWsaRegistryValue(L"CustomSharedUserFolderPath");
            }
            else
            {
                m_settings.SetString(WsaSettingsStore::KeyCustomSharedUserFolderPath, normalized);
                WriteWsaRegistryString(L"CustomSharedUserFolderPath", normalized);
            }
        }

        WsaSettingsStore m_settings;
        WsaBridgeClient m_bridge;
        std::shared_ptr<NetworkWatchState> m_networkWatch;
        winrt::event_token m_networkStatusToken{};
        std::thread m_networkWatchdog;
        std::atomic<bool> m_pendingDevToGuest{ false };
        std::atomic<bool> m_pendingAdbToGuest{ false };
        mutable std::atomic<VmState> m_state{ VmState::Unknown };
        std::atomic<uint64_t> m_startDeadline{ 0 };
        std::mutex m_handlerMutex;
        HandlerMap<void(VmState)> m_vmHandlers;
        HandlerMap<void(bool)> m_devHandlers;
        HandlerMap<void(bool)> m_adbHandlers;
        HandlerMap<void()> m_appsHandlers;
        inline static std::atomic<EventToken> s_nextToken{ 0 };
    };

    std::unique_ptr<IWsaBackend> CreateCompatWsaBackend()
    {
        return std::make_unique<CompatWsaBackend>();
    }

    std::unique_ptr<IWsaBackend> CreateOpenWsaBackend()
    {
        // Stage 2 placeholder. The UI can continue to run against the same
        // interface when the self-hosted HCS/VMM backend lands.
        return nullptr;
    }
}

