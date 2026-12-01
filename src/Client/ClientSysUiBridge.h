#pragma once

#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace openwsa::client {

// Persistent, MSIX-packaged Windows 11 <-> OpenWsaSystemUI (TCP 58532) host bridge running inside WsaClient.exe.
// Runs for the entire lifetime of the OpenWSA session — even when OpenWsaSettings.exe is closed!
// Provides:
//   - Material 3 dynamic accent color & Dark/Light mode auto-sync
//   - Bidirectional Airplane Mode sync (Windows IRadioManager COM <-> Android Settings.Global)
//   - Bidirectional Wi-Fi Radio sync (WinRT RadioKind::WiFi ONLY <-> Android WifiManager)
//   - Windows Screen Reader (Narrator/NVDA/JAWS) auto-sync -> LocalSettings + Android Accessibility
//   - Native Windows 11 Taskbar Quick Settings Media Card (SMTC via MSIX-packaged MediaPlayer + silent anchor)
//   - Native Windows Hello (Face / Fingerprint / PIN) for startup unlock gate & on-demand AUTH_REQ
class ClientSysUiBridge final {
public:
    ClientSysUiBridge();
    ~ClientSysUiBridge();

    ClientSysUiBridge(const ClientSysUiBridge&) = delete;
    ClientSysUiBridge& operator=(const ClientSysUiBridge&) = delete;

    void Start(
        std::function<HWND()> getOwnerHwnd,
        std::function<void(std::function<void()>)> postUi = nullptr) noexcept;
    void Stop() noexcept;

    void NotifyTheme(bool darkMode, uint8_t r, uint8_t g, uint8_t b) noexcept;

    // Per-app background keep-alive lock (persisted in LocalSettings + synced to OpenWsaSystemUI)
    static bool IsAppBackgroundLocked(const std::string& packageName) noexcept;
    bool HasAnyLockedApps() noexcept;
    bool HasActiveMediaSession() noexcept;
    void SetAppBackgroundLock(const std::string& packageName, bool locked) noexcept;
    void RequestMemoryReclaim(const std::string& packageName = {}) noexcept;
    void NotifyWindowMinimized(const std::string& packageName) noexcept;
    void NotifyWindowRestored(const std::string& packageName) noexcept;

    // Native Android Keyguard & Screen-Timeout sync (backed by LockPatternUtils in OpenWsaSystemUI)
    using KeyguardStateCallback = std::function<void(bool secure, bool locked, uint64_t timeoutMs)>;
    void SetKeyguardStateCallback(KeyguardStateCallback cb) noexcept;
    bool HasKeyguardState() const noexcept { return hasKeyguardState_.load(std::memory_order_acquire); }
    bool IsKeyguardSecure() const noexcept { return keyguardSecure_.load(std::memory_order_acquire); }
    bool IsKeyguardLocked() const noexcept { return keyguardLocked_.load(std::memory_order_acquire); }
    uint64_t ScreenOffTimeoutMs() const noexcept { return screenOffTimeoutMs_.load(std::memory_order_acquire); }
    void RefreshKeyguardStatus() noexcept;
    void RequestShowKeyguard() noexcept;
    void RequestKeyguardLockAndShow() noexcept;
    void SendKeyguardPointer(int action, float normX, float normY) noexcept;
    void SendKeyguardKey(uint32_t vk, uint32_t codepoint) noexcept;

    // Startup Windows Hello Lockscreen Gate helpers (reads shared MSIX LocalSettings)
    static bool IsStartupWindowsHelloEnabled() noexcept;
    static bool IsWindowsHelloAvailable() noexcept;
    static bool PromptWindowsHello(HWND ownerHwnd, const std::wstring& message) noexcept;

    static bool QueryWindowsAirplaneMode() noexcept;
    static bool SetWindowsAirplaneMode(bool airplaneOn) noexcept;
    static bool QueryWindowsWifiEnabled(bool& hasWifiRadio) noexcept;
    static bool SetWindowsWifiEnabled(bool enabled) noexcept;
    static bool QueryWindowsScreenReader() noexcept;

    // ---- Windows-voice speech bridge -------------------------------------------------
    // Android's TTS engine (org.openwsa.tts) forwards every utterance it is actually asked
    // to speak; we say it through Tolk, i.e. with the voice of the screen reader the user is
    // already running (NVDA / JAWS / SuperNova) or SAPI as a fallback. Same idea as WSA's
    // "TalkBack speaks through Windows voices", but routed to Tolk instead of old SAPI.
    void SpeakWithTolk(std::wstring const& text, bool interrupt) noexcept;
    void SilenceTolk() noexcept;
    void UnloadTolk() noexcept;

private:
    bool EnsureTolkLoaded() noexcept;
    void HandleTtsSay(std::string const& line) noexcept;
    void HotkeyLoop() noexcept;

private:
    void WorkerLoop() noexcept;
    void WatcherLoop() noexcept;
    void RunPipeSession() noexcept;
    void HandleIncomingLine(const std::string& line) noexcept;
    bool SendCommand(const std::string& cmd) noexcept;

    void InitSmtcOnWorker() noexcept;
    void UpdateSmtcJsonOnWorker(const std::string& rawMediaJson) noexcept;
    void ClearSmtcOnWorker() noexcept;
    void ShutdownSmtcOnWorker() noexcept;

    void InitWindowsAudioOnWorker() noexcept;
    void RebindWindowsAudioEndpoint() noexcept;
    void ShutdownWindowsAudioOnWorker() noexcept;
    bool QueryWindowsMasterVolume(int& outPct, bool& outMuted) noexcept;
    void ApplyWindowsMasterVolume(int percent, bool muted) noexcept;
    void OnWindowsMasterVolumeChanged(int percent, bool muted) noexcept;

    void TriggerWindowsHelloForAuthReq(
        int64_t reqId,
        const std::wstring& title,
        const std::wstring& subtitle,
        const std::wstring& pkg) noexcept;

    std::function<HWND()> getOwnerHwnd_;
    std::function<void(std::function<void()>)> postUi_;
    std::atomic<bool> stop_{false};
    HANDLE stopEvent_ = nullptr;
    std::thread workerThread_;
    std::thread watcherThread_;
    std::thread hotkeyThread_;
    std::atomic<unsigned long> hotkeyThreadId_{ 0 };
    std::atomic<bool> hotkeyActive_{ false };

    struct TolkApi;
    std::mutex tolkMutex_;
    std::unique_ptr<TolkApi> tolk_;

    std::mutex stateMutex_;
    std::wstring pendingHex_{L"0078D4"};
    bool pendingDark_ = true;
    bool hasPendingTheme_ = false;
    bool hasSyncedThemeInSession_ = false;
    std::wstring lastSyncedThemeHex_;
    bool lastSyncedThemeDark_ = true;
    bool bootReclaimScheduledInSession_ = false;
    bool connected_ = false;
    std::set<std::string> lockedPackages_;
    std::string pendingReclaimPkg_;
    uint64_t pendingReclaimDueMs_ = 0;
    uint64_t bootReclaimDueMs_ = 0;

    std::mutex sockMutex_;
    uintptr_t activeSock_ = static_cast<uintptr_t>(~0ull);

    std::atomic<uint64_t> lastAndroidAirplaneMs_{0};
    std::atomic<uint64_t> lastHostAirplaneMs_{0};
    std::atomic<uint64_t> lastAndroidWifiMs_{0};
    std::atomic<uint64_t> lastHostWifiMs_{0};
    std::atomic<uint64_t> lastHostVolPushMs_{0};
    std::atomic<int> lastHostVolPct_{-1};
    std::atomic<bool> lastHostVolMuted_{false};
    std::atomic<bool> audioRebindNeeded_{false};

    std::atomic<bool> hasKeyguardState_{false};
    std::atomic<bool> keyguardSecure_{false};
    std::atomic<bool> keyguardLocked_{false};
    std::atomic<uint64_t> screenOffTimeoutMs_{30000ULL};
    std::mutex keyguardCbMutex_;
    KeyguardStateCallback keyguardStateCb_;

    struct SmtcState;
    std::unique_ptr<SmtcState> smtc_;

    struct AudioBridgeState;
    std::unique_ptr<AudioBridgeState> audio_;
};

} // namespace openwsa::client
