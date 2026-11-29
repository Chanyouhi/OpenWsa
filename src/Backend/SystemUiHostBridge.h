#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace OpenWsaSettings::Backend
{
    struct SysUiSnapshot
    {
        bool connected{ false };
        std::wstring accentHex{ L"0078D4" };
        bool darkMode{ false };
        bool airplaneMode{ false };
        bool wifiEnabled{ false };
        bool screenReader{ false };
        int volumePercent{ 100 };
        bool volumeMuted{ false };
        uint64_t pssKb{ 0 };

        // Media (Phase 3)
        std::wstring mediaPkg;
        std::wstring mediaTitle;
        std::wstring mediaArtist;
        std::wstring mediaAlbum;
        bool mediaPlaying{ false };

        // Privacy AppOps (Phase 3)
        std::vector<std::wstring> privacyMic;
        std::vector<std::wstring> privacyCam;
        std::vector<std::wstring> privacyLoc;
    };

    // Event-driven Windows Host <-> OpenWsaSystemUI (TCP 58532) bridge.
    //   - Material You accent & Dark/Light mode ALWAYS auto-follow Windows 11 silently.
    //   - Airplane Mode: TRUE bidirectional sync via Windows IRadioManager COM <-> Android Settings.Global.
    //   - Volume: TRUE bidirectional sync via Windows IAudioEndpointVolume + IAudioEndpointVolumeCallback.
    //   - Media: Android MediaSession <-> Windows 11 native SMTC.
    //   - Privacy: Android AppOps live mic/cam/location monitor.
    //   - Auth: Android BiometricPrompt <-> Windows Hello UserConsentVerifier.
    class SystemUiHostBridge
    {
    public:
        using SnapshotCallback = std::function<void(SysUiSnapshot const&)>;

        SystemUiHostBridge();
        ~SystemUiHostBridge();

        void Start(HWND hostWindow, SnapshotCallback onSnapshotChanged);
        void Stop();

        SysUiSnapshot GetSnapshot() const;

        // Always-on automatic Windows 11 theme sync (accent + dark/light)
        void NotifyWindowsTheme(std::wstring const& hexRgb, bool isDark);

        // Bidirectional controls
        void SetAirplaneModeBidirectional(bool enabled);
        void SetVolumeBidirectional(int percent, bool muted);
        void SendMediaCommand(std::wstring const& action);
        void ClearAllBackgroundLocks() { SendCommand("CLEAR_ALL_LOCKS"); }

        // Phase 4a: Trigger native Windows Hello (Face / Fingerprint / PIN) verification test
        void TestWindowsHello(std::function<void(bool verified, std::wstring statusText)> onDone);

        static bool QueryWindowsAirplaneMode() noexcept;
        static bool SetWindowsAirplaneMode(bool airplaneOn) noexcept;
        static bool QueryWindowsWifiEnabled(bool& hasWifiRadio) noexcept;
        static bool SetWindowsWifiEnabled(bool enabled) noexcept;
        static bool QueryWindowsScreenReader() noexcept;

    private:
        void WorkerLoop();
        void AirplaneWatcherLoop();
        void RunPipeSession();
        bool SendLineLocked(std::string const& line);
        bool SendCommand(std::string const& cmd);
        void HandleIncomingLine(std::string const& line);
        void EmitSnapshot();

        void InitSmtc(HWND hwnd);
        void UpdateSmtcLocked(SysUiSnapshot const& snap);
        void ShutdownSmtc();

        void InitWindowsAudioBridge();
        void ShutdownWindowsAudioBridge();
        void ApplyWindowsMasterVolume(int percent, bool muted);
        void OnWindowsMasterVolumeChanged(int percent, bool muted);

        void TriggerWindowsHelloForAuthReq(int64_t reqId, std::wstring const& title, std::wstring const& subtitle, std::wstring const& pkg);

        mutable std::mutex m_mutex;
        SysUiSnapshot m_snap;
        std::wstring m_pendingWinAccent{ L"0078D4" };
        bool m_pendingWinDark{ false };
        bool m_hasPendingWinTheme{ false };

        std::atomic<uint64_t> m_lastAndroidAirplaneMs{ 0 };
        std::atomic<uint64_t> m_lastHostAirplaneSetMs{ 0 };
        std::atomic<uint64_t> m_lastAndroidWifiMs{ 0 };
        std::atomic<uint64_t> m_lastHostWifiSetMs{ 0 };

        std::mutex m_sockMutex;
        uintptr_t m_activeSock{ static_cast<uintptr_t>(~0ull) };

        std::mutex m_cbMutex;
        SnapshotCallback m_callback;

        HWND m_hwnd{ nullptr };
        std::atomic<bool> m_stop{ false };
        void* m_stopEvent{ nullptr };
        std::thread m_workerThread;
        std::thread m_airplaneThread;

        struct SmtcImpl;
        std::unique_ptr<SmtcImpl> m_smtc;

        struct AudioBridgeImpl;
        std::unique_ptr<AudioBridgeImpl> m_audio;
    };
}
