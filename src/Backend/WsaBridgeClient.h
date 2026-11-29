#pragma once

#include "IWsaBackend.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace OpenWsaSettings::Backend
{
    // Event-driven client for com.android.server.adb.WsaBridge running inside guest system_server.
    // Receives VM lifecycle & guestIp updates from OpenWsaService via Named Pipe (zero IP scan, zero PING heartbeat).
    class WsaBridgeClient
    {
    public:
        using StateCallback = std::function<void(bool adbEnabled, bool devEnabled)>;
        using AppsChangedCallback = std::function<void()>;
        using ConnectionCallback = std::function<void(bool connected)>;

        WsaBridgeClient();
        ~WsaBridgeClient();

        void StartSubscriber(
            StateCallback onStateChanged,
            AppsChangedCallback onAppsChanged = nullptr,
            ConnectionCallback onConnectionChanged = nullptr);
        void StopSubscriber();

        bool IsConnected() const noexcept { return m_connected.load(); }

        bool QueryState(bool& outAdb, bool& outDev);
        bool SetAdb(bool enabled);
        bool SetDev(bool enabled);
        bool NetFix(std::wstring& outResult);

        bool ListApps(bool includeIcons, std::vector<InstalledAppInfo>& outApps);
        bool ForceStopApp(std::wstring const& packageName);
        bool OpenAppSettings(std::wstring const& packageName);
        bool LaunchApp(std::wstring const& packageName);
        bool OpenDevSettings();
        bool SendSysUiCommand(std::string const& cmd, std::string& outLine, int timeoutMs = 4000);

    private:
        bool EnsureGuestIp(std::string& outIp);
        bool SendCommand(std::string const& cmd, std::string& outLine, int timeoutMs = 4000);
        void SubscriberThreadMain();
        bool WaitForWsaServiceRunning() const noexcept;
        void RunPipeSession();

        static bool TryReadServiceVmStateOnce(std::string& outIp, bool& outRunning) noexcept;

        std::mutex m_ipMutex;
        std::string m_cachedIp;

        std::mutex m_cbMutex;
        StateCallback m_stateCallback;
        AppsChangedCallback m_appsChangedCallback;
        ConnectionCallback m_connectionCallback;

        std::atomic<bool> m_stop{ false };
        std::atomic<bool> m_connected{ false };
        void* m_stopEvent{ nullptr };
        std::thread m_subThread;
    };
}
