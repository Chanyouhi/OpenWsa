#include "pch.h"
#include "../Common/OpenWsaI18n.h"
#include "SystemUiHostBridge.h"
#include "WsaSettingsStore.h"
#include "../Common/WsaVmStateShared.h"

#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <SystemMediaTransportControlsInterop.h>
#include <winsvc.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Security.Credentials.UI.h>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

using namespace winrt::Windows::Data::Json;
using namespace winrt::Windows::Media;
using namespace winrt::Windows::Security::Credentials::UI;

namespace OpenWsaSettings::Backend
{
    namespace
    {
        constexpr uint16_t kSysUiTcpPort = 58532;

        // Unique event context GUID to suppress echo loops when OpenWsa sets Windows master volume.
        // {A6F9E1C2-4B73-4F2A-9D81-2C6E5B0A3147}
        constexpr GUID kOpenWsaVolEventGuid =
            { 0xa6f9e1c2, 0x4b73, 0x4f2a, { 0x9d, 0x81, 0x2c, 0x6e, 0x5b, 0x0a, 0x31, 0x47 } };

        // Windows Radio Management Service COM API (RmSvc) — verified S_OK non-elevated on Windows 11.
        constexpr CLSID CLSID_WsaRadioManagementAPI =
            { 0x581333f6, 0x28db, 0x41be, { 0xbc, 0x7a, 0xff, 0x20, 0x1f, 0x12, 0xf3, 0xf6 } };

        MIDL_INTERFACE("DB3AFBFB-08E6-46C6-AA70-BF9A34C30AB7")
        IWsaRadioManager : public IUnknown
        {
        public:
            virtual HRESULT STDMETHODCALLTYPE IsRMSupported(DWORD* pdwState) = 0;
            virtual HRESULT STDMETHODCALLTYPE GetUIRadioInstances(IUnknown** ppInstances) = 0;
            virtual HRESULT STDMETHODCALLTYPE GetSystemRadioState(int* pbEnabled, int* pbPossible, int* pReason) = 0;
            virtual HRESULT STDMETHODCALLTYPE SetSystemRadioState(int bEnabled) = 0;
            virtual HRESULT STDMETHODCALLTYPE Refresh() = 0;
            virtual HRESULT STDMETHODCALLTYPE OnHardwareSliderChange(int state, int bValid) = 0;
        };

        struct WsaNetInit
        {
            WsaNetInit()
            {
                WSADATA wsa{};
                WSAStartup(MAKEWORD(2, 2), &wsa);
            }
        };

        void EnsureWsaNet()
        {
            static WsaNetInit s;
        }

        bool IsValidVmPacket(openwsa::shared::VmStatePacket const& pkt) noexcept
        {
            return pkt.magic == openwsa::shared::kVmEventMagic &&
                   pkt.version == openwsa::shared::kVmEventVersion;
        }

        std::string ExtractGuestIp(openwsa::shared::VmStatePacket const& pkt)
        {
            size_t len = strnlen(pkt.guestIp, sizeof(pkt.guestIp));
            return std::string(pkt.guestIp, len);
        }

        SOCKET ConnectTcpTimeout(std::string const& ip, uint16_t port, int timeoutMs)
        {
            EnsureWsaNet();
            SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (sock == INVALID_SOCKET)
                return INVALID_SOCKET;

            u_long nonblock = 1;
            ioctlsocket(sock, FIONBIO, &nonblock);

            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(port);
            if (inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1)
            {
                closesocket(sock);
                return INVALID_SOCKET;
            }

            int rc = connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
            if (rc == SOCKET_ERROR)
            {
                int err = WSAGetLastError();
                if (err != WSAEWOULDBLOCK && err != WSAEINPROGRESS)
                {
                    closesocket(sock);
                    return INVALID_SOCKET;
                }
                fd_set wfds;
                FD_ZERO(&wfds);
                FD_SET(sock, &wfds);
                timeval tv{};
                tv.tv_sec = timeoutMs / 1000;
                tv.tv_usec = (timeoutMs % 1000) * 1000;
                if (select(0, nullptr, &wfds, nullptr, &tv) <= 0)
                {
                    closesocket(sock);
                    return INVALID_SOCKET;
                }
                int soErr = 0;
                int optLen = sizeof(soErr);
                getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &optLen);
                if (soErr != 0)
                {
                    closesocket(sock);
                    return INVALID_SOCKET;
                }
            }

            nonblock = 0;
            ioctlsocket(sock, FIONBIO, &nonblock);
            BOOL nodelay = TRUE;
            setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char const*>(&nodelay), sizeof(nodelay));
            return sock;
        }

        bool SendAllRaw(SOCKET sock, std::string const& data)
        {
            size_t sent = 0;
            while (sent < data.size())
            {
                int n = send(sock, data.data() + sent, static_cast<int>(data.size() - sent), 0);
                if (n <= 0) return false;
                sent += static_cast<size_t>(n);
            }
            return true;
        }

        std::wstring Utf8ToWide(std::string const& s)
        {
            if (s.empty()) return L"";
            return std::wstring(winrt::to_hstring(s).c_str());
        }

        std::string WideToUtf8(std::wstring const& s)
        {
            if (s.empty()) return "";
            return std::string(winrt::to_string(s));
        }
    }

    struct SystemUiHostBridge::SmtcImpl
    {
        winrt::Microsoft::UI::Dispatching::DispatcherQueue dq{ nullptr };
        SystemMediaTransportControls smtc{ nullptr };
        winrt::event_token btnToken{};
    };

    class EndpointVolumeCallbackImpl final : public IAudioEndpointVolumeCallback
    {
    public:
        using NotifyFn = std::function<void(int pct, bool muted)>;

        explicit EndpointVolumeCallbackImpl(NotifyFn fn) : m_fn(std::move(fn)) {}

        ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
        ULONG STDMETHODCALLTYPE Release() override
        {
            ULONG r = --m_ref;
            if (r == 0) delete this;
            return r;
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
        {
            if (!ppv) return E_POINTER;
            if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioEndpointVolumeCallback))
            {
                *ppv = static_cast<IAudioEndpointVolumeCallback*>(this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }

        HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA pNotify) override
        {
            if (!pNotify) return S_OK;
            if (IsEqualGUID(pNotify->guidEventContext, kOpenWsaVolEventGuid))
                return S_OK; // Ignore our own echo
            int pct = std::clamp(static_cast<int>(std::lround(pNotify->fMasterVolume * 100.0f)), 0, 100);
            bool muted = (pNotify->bMuted != FALSE);
            if (m_fn) m_fn(pct, muted);
            return S_OK;
        }

    private:
        std::atomic<ULONG> m_ref{ 1 };
        NotifyFn m_fn;
    };

    struct SystemUiHostBridge::AudioBridgeImpl
    {
        std::mutex mutex;
        winrt::com_ptr<IMMDeviceEnumerator> enumerator;
        winrt::com_ptr<IMMDevice> device;
        winrt::com_ptr<IAudioEndpointVolume> endpointVol;
        EndpointVolumeCallbackImpl* callback{ nullptr };
    };

    SystemUiHostBridge::SystemUiHostBridge()
    {
        EnsureWsaNet();
        m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    SystemUiHostBridge::~SystemUiHostBridge()
    {
        Stop();
        if (m_stopEvent)
        {
            CloseHandle(static_cast<HANDLE>(m_stopEvent));
            m_stopEvent = nullptr;
        }
    }

    bool SystemUiHostBridge::QueryWindowsAirplaneMode() noexcept
    {
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        bool resolved = false;
        bool airplaneOn = false;
        try
        {
            winrt::com_ptr<IWsaRadioManager> rm;
            if (SUCCEEDED(CoCreateInstance(CLSID_WsaRadioManagementAPI, nullptr, CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                                           __uuidof(IWsaRadioManager), rm.put_void())) && rm)
            {
                int sysRadioEnabled = 1, possible = 0, reason = 0;
                if (SUCCEEDED(rm->GetSystemRadioState(&sysRadioEnabled, &possible, &reason)))
                {
                    // sysRadioEnabled == 0 means Airplane Mode ON!
                    airplaneOn = (sysRadioEnabled == 0);
                    resolved = true;
                }
            }
        }
        catch (...) {}
        if (SUCCEEDED(hrCo)) CoUninitialize();

        if (resolved)
            return airplaneOn;

        // Registry fallback
        DWORD val = 0;
        DWORD cb = sizeof(val);
        LONG rc = RegGetValueW(
            HKEY_LOCAL_MACHINE,
            L"SYSTEM\\CurrentControlSet\\Control\\RadioManagement\\SystemRadioState",
            L"",
            RRF_RT_REG_DWORD,
            nullptr,
            &val,
            &cb);
        return (rc == ERROR_SUCCESS && val != 0);
    }

    bool SystemUiHostBridge::SetWindowsAirplaneMode(bool airplaneOn) noexcept
    {
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        bool ok = false;
        try
        {
            winrt::com_ptr<IWsaRadioManager> rm;
            if (SUCCEEDED(CoCreateInstance(CLSID_WsaRadioManagementAPI, nullptr, CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                                           __uuidof(IWsaRadioManager), rm.put_void())) && rm)
            {
                // SetSystemRadioState: 1 = radios enabled (Airplane OFF), 0 = radios disabled (Airplane ON)
                HRESULT hr = rm->SetSystemRadioState(airplaneOn ? 0 : 1);
                ok = SUCCEEDED(hr);
            }
        }
        catch (...) {}
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return ok;
    }

    bool SystemUiHostBridge::QueryWindowsScreenReader() noexcept
    {
        // Official Windows Screen Reader API (Narrator, NVDA, JAWS, etc.)
        BOOL srActive = FALSE;
        if (SystemParametersInfoW(SPI_GETSCREENREADER, 0, &srActive, 0) && srActive != FALSE)
            return true;

        // Secondary check for Windows 11 Narrator live running state
        DWORD running = 0;
        DWORD cb = sizeof(running);
        LONG rc = RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Narrator\\NoRoam",
            L"RunningState",
            RRF_RT_REG_DWORD,
            nullptr,
            &running,
            &cb);
        return (rc == ERROR_SUCCESS && running != 0);
    }

    bool SystemUiHostBridge::QueryWindowsWifiEnabled(bool& hasWifiRadio) noexcept
    {
        hasWifiRadio = false;
        bool on = false;
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        try
        {
            using namespace winrt::Windows::Devices::Radios;
            auto radios = Radio::GetRadiosAsync().get();
            for (auto const& r : radios)
            {
                if (r.Kind() == RadioKind::WiFi)
                {
                    hasWifiRadio = true;
                    if (r.State() == RadioState::On)
                    {
                        on = true;
                        break;
                    }
                }
            }
        }
        catch (...) {}
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return on;
    }

    bool SystemUiHostBridge::SetWindowsWifiEnabled(bool enabled) noexcept
    {
        bool ok = false;
        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        try
        {
            using namespace winrt::Windows::Devices::Radios;
            auto access = Radio::RequestAccessAsync().get();
            if (access == RadioAccessStatus::Allowed)
            {
                auto radios = Radio::GetRadiosAsync().get();
                for (auto const& r : radios)
                {
                    if (r.Kind() == RadioKind::WiFi)
                    {
                        auto res = r.SetStateAsync(enabled ? RadioState::On : RadioState::Off).get();
                        if (res == RadioAccessStatus::Allowed)
                            ok = true;
                    }
                }
            }
        }
        catch (...) {}
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return ok;
    }

    void SystemUiHostBridge::Start(HWND hostWindow, SnapshotCallback onSnapshotChanged)
    {
        {
            std::lock_guard lock(m_cbMutex);
            m_callback = std::move(onSnapshotChanged);
        }
        m_hwnd = hostWindow;
        InitSmtc(hostWindow);
        // Note: Android WSA enforces fixed 100% volume (mUseFixedVolume=true) so Windows master volume
        // and Volume Mixer control all audio cleanly with zero double attenuation.

        const bool initialAir = QueryWindowsAirplaneMode();
        const bool initialSr = QueryWindowsScreenReader();
        {
            std::lock_guard lock(m_mutex);
            m_snap.airplaneMode = initialAir;
            m_snap.screenReader = initialSr;
        }
        try
        {
            WsaSettingsStore store;
            store.SetBool(WsaSettingsStore::KeyScreenReader, initialSr);
        }
        catch (...) {}
        EmitSnapshot();

        if (m_workerThread.joinable())
            return;

        m_stop = false;
        if (m_stopEvent)
            ResetEvent(static_cast<HANDLE>(m_stopEvent));

        m_workerThread = std::thread([this]() { WorkerLoop(); });
        m_airplaneThread = std::thread([this]() { AirplaneWatcherLoop(); });
    }

    void SystemUiHostBridge::Stop()
    {
        m_stop = true;
        if (m_stopEvent)
            SetEvent(static_cast<HANDLE>(m_stopEvent));
        if (m_workerThread.joinable())
            m_workerThread.join();
        if (m_airplaneThread.joinable())
            m_airplaneThread.join();
        ShutdownWindowsAudioBridge();
        ShutdownSmtc();
    }

    SysUiSnapshot SystemUiHostBridge::GetSnapshot() const
    {
        std::lock_guard lock(m_mutex);
        return m_snap;
    }

    void SystemUiHostBridge::NotifyWindowsTheme(std::wstring const& hexRgb, bool isDark)
    {
        bool connected = false;
        {
            std::lock_guard lock(m_mutex);
            m_pendingWinAccent = hexRgb;
            m_pendingWinDark = isDark;
            m_hasPendingWinTheme = true;
            m_snap.accentHex = hexRgb;
            m_snap.darkMode = isDark;
            connected = m_snap.connected;
        }
        if (connected)
        {
            SendCommand("THEME " + WideToUtf8(hexRgb) + " " + (isDark ? "dark" : "light"));
        }
    }

    void SystemUiHostBridge::SetAirplaneModeBidirectional(bool enabled)
    {
        m_lastHostAirplaneSetMs = GetTickCount64();
        {
            std::lock_guard lock(m_mutex);
            m_snap.airplaneMode = enabled;
        }
        EmitSnapshot();
        SendCommand(enabled ? "AIRPLANE 1" : "AIRPLANE 0");
        std::thread([enabled]() {
            SetWindowsAirplaneMode(enabled);
        }).detach();
    }

    void SystemUiHostBridge::SetVolumeBidirectional(int percent, bool muted)
    {
        int clamped = std::clamp(percent, 0, 100);
        {
            std::lock_guard lock(m_mutex);
            m_snap.volumePercent = clamped;
            m_snap.volumeMuted = muted;
        }
        ApplyWindowsMasterVolume(clamped, muted);
        SendCommand("VOL " + std::to_string(clamped) + " " + (muted ? "1" : "0"));
        EmitSnapshot();
    }

    void SystemUiHostBridge::SendMediaCommand(std::wstring const& action)
    {
        if (!action.empty())
        {
            SendCommand("MEDIA_CMD " + WideToUtf8(action));
        }
    }

    void SystemUiHostBridge::TestWindowsHello(std::function<void(bool verified, std::wstring statusText)> onDone)
    {
        std::thread([cb = std::move(onDone)]() {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            bool ok = false;
            std::wstring text = openwsa::i18n::Tr(L"Windows Hello 不可用");
            try
            {
                auto avail = UserConsentVerifier::CheckAvailabilityAsync().get();
                if (avail != UserConsentVerifierAvailability::Available)
                {
                    text = openwsa::i18n::Tr(L"此设备未配置 Windows Hello（PIN/指纹/人脸）");
                }
                else
                {
                    auto res = UserConsentVerifier::RequestVerificationAsync(
                        openwsa::i18n::Tr(L"OpenWsa 请求通过 Windows Hello 验证你的身份")).get();
                    if (res == UserConsentVerificationResult::Verified)
                    {
                        ok = true;
                        text = openwsa::i18n::Tr(L"Windows Hello 身份验证成功");
                    }
                    else if (res == UserConsentVerificationResult::Canceled)
                    {
                        text = openwsa::i18n::Tr(L"用户取消了 Windows Hello 验证");
                    }
                    else
                    {
                        text = openwsa::i18n::Tr(L"Windows Hello 验证未通过");
                    }
                }
            }
            catch (...)
            {
                text = openwsa::i18n::Tr(L"Windows Hello 调用异常");
            }
            winrt::uninit_apartment();
            if (cb) cb(ok, text);
        }).detach();
    }

    void SystemUiHostBridge::TriggerWindowsHelloForAuthReq(
        int64_t reqId, std::wstring const& title, std::wstring const& subtitle, std::wstring const& pkg)
    {
        std::thread([this, reqId, title, subtitle, pkg]() {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            std::string verdict = "cancel";
            try
            {
                auto avail = UserConsentVerifier::CheckAvailabilityAsync().get();
                if (avail == UserConsentVerifierAvailability::Available)
                {
                    std::wstring msg = openwsa::i18n::Tr(L"OpenWsa 生物识别验证");
                    if (!title.empty()) msg = title;
                    if (!subtitle.empty()) msg += L"\n" + subtitle;
                    else if (!pkg.empty()) msg += L" (" + pkg + L")";

                    auto res = UserConsentVerifier::RequestVerificationAsync(msg).get();
                    if (res == UserConsentVerificationResult::Verified)
                        verdict = "ok";
                    else if (res == UserConsentVerificationResult::Canceled)
                        verdict = "cancel";
                    else
                        verdict = "fail";
                }
                else
                {
                    verdict = "fail";
                }
            }
            catch (...)
            {
                verdict = "fail";
            }
            winrt::uninit_apartment();
            SendCommand("AUTH_RES " + std::to_string(reqId) + " " + verdict);
        }).detach();
    }

    void SystemUiHostBridge::InitWindowsAudioBridge()
    {
        m_audio = std::make_unique<AudioBridgeImpl>();
        try
        {
            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                           IID_PPV_ARGS(m_audio->enumerator.put()))) && m_audio->enumerator)
            {
                if (SUCCEEDED(m_audio->enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, m_audio->device.put())) && m_audio->device)
                {
                    if (SUCCEEDED(m_audio->device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                                            m_audio->endpointVol.put_void())) && m_audio->endpointVol)
                    {
                        float scalar = 1.0f;
                        BOOL muted = FALSE;
                        if (SUCCEEDED(m_audio->endpointVol->GetMasterVolumeLevelScalar(&scalar)) &&
                            SUCCEEDED(m_audio->endpointVol->GetMute(&muted)))
                        {
                            std::lock_guard lock(m_mutex);
                            m_snap.volumePercent = std::clamp(static_cast<int>(std::lround(scalar * 100.0f)), 0, 100);
                            m_snap.volumeMuted = (muted != FALSE);
                        }

                        m_audio->callback = new EndpointVolumeCallbackImpl([this](int pct, bool mutedNow) {
                            OnWindowsMasterVolumeChanged(pct, mutedNow);
                        });
                        m_audio->endpointVol->RegisterControlChangeNotify(m_audio->callback);
                    }
                }
            }
        }
        catch (...) {}
    }

    void SystemUiHostBridge::ShutdownWindowsAudioBridge()
    {
        if (!m_audio) return;
        std::lock_guard lock(m_audio->mutex);
        try
        {
            if (m_audio->endpointVol && m_audio->callback)
            {
                m_audio->endpointVol->UnregisterControlChangeNotify(m_audio->callback);
            }
        }
        catch (...) {}
        if (m_audio->callback)
        {
            m_audio->callback->Release();
            m_audio->callback = nullptr;
        }
        m_audio->endpointVol = nullptr;
        m_audio->device = nullptr;
        m_audio->enumerator = nullptr;
        m_audio.reset();
    }

    void SystemUiHostBridge::ApplyWindowsMasterVolume(int percent, bool muted)
    {
        if (!m_audio) return;
        float scalar = std::clamp(percent, 0, 100) / 100.0f;
        std::lock_guard lock(m_audio->mutex);
        try
        {
            if (m_audio->endpointVol)
            {
                m_audio->endpointVol->SetMasterVolumeLevelScalar(scalar, &kOpenWsaVolEventGuid);
                m_audio->endpointVol->SetMute(muted ? TRUE : FALSE, &kOpenWsaVolEventGuid);
            }
        }
        catch (...) {}
    }

    void SystemUiHostBridge::OnWindowsMasterVolumeChanged(int percent, bool muted)
    {
        {
            std::lock_guard lock(m_mutex);
            m_snap.volumePercent = percent;
            m_snap.volumeMuted = muted;
        }
        SendCommand("VOL " + std::to_string(percent) + " " + (muted ? "1" : "0"));
        EmitSnapshot();
    }

    void SystemUiHostBridge::InitSmtc(HWND hwnd)
    {
        if (!hwnd) return;
        try
        {
            auto dq = winrt::Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
            auto interop = winrt::get_activation_factory<SystemMediaTransportControls, ISystemMediaTransportControlsInterop>();
            SystemMediaTransportControls smtc{ nullptr };
            HRESULT hr = interop->GetForWindow(hwnd, winrt::guid_of<SystemMediaTransportControls>(), winrt::put_abi(smtc));
            if (SUCCEEDED(hr) && smtc)
            {
                m_smtc = std::make_unique<SmtcImpl>();
                m_smtc->dq = dq;
                m_smtc->smtc = smtc;
                smtc.IsEnabled(false);
                smtc.IsPlayEnabled(true);
                smtc.IsPauseEnabled(true);
                smtc.IsNextEnabled(true);
                smtc.IsPreviousEnabled(true);
                smtc.IsStopEnabled(true);
                m_smtc->btnToken = smtc.ButtonPressed([this](SystemMediaTransportControls const&, SystemMediaTransportControlsButtonPressedEventArgs const& args)
                {
                    switch (args.Button())
                    {
                    case SystemMediaTransportControlsButton::Play:
                        SendMediaCommand(L"play");
                        break;
                    case SystemMediaTransportControlsButton::Pause:
                        SendMediaCommand(L"pause");
                        break;
                    case SystemMediaTransportControlsButton::Next:
                        SendMediaCommand(L"next");
                        break;
                    case SystemMediaTransportControlsButton::Previous:
                        SendMediaCommand(L"prev");
                        break;
                    case SystemMediaTransportControlsButton::Stop:
                        SendMediaCommand(L"stop");
                        break;
                    default:
                        break;
                    }
                });
            }
        }
        catch (...) {}
    }

    void SystemUiHostBridge::UpdateSmtcLocked(SysUiSnapshot const& snap)
    {
        if (!m_smtc || !m_smtc->smtc) return;
        auto applyOnUi = [smtc = m_smtc->smtc,
                          pkg = snap.mediaPkg,
                          title = snap.mediaTitle,
                          artist = snap.mediaArtist,
                          album = snap.mediaAlbum,
                          playing = snap.mediaPlaying]() {
            try
            {
                if (pkg.empty() && title.empty())
                {
                    smtc.IsEnabled(false);
                    smtc.PlaybackStatus(MediaPlaybackStatus::Stopped);
                    return;
                }
                smtc.IsEnabled(true);
                smtc.PlaybackStatus(playing ? MediaPlaybackStatus::Playing : MediaPlaybackStatus::Paused);
                auto updater = smtc.DisplayUpdater();
                updater.Type(MediaPlaybackType::Music);
                auto props = updater.MusicProperties();
                props.Title(title.empty() ? pkg : title);
                props.Artist(artist.empty() ? L"OpenWsa Android" : artist);
                props.AlbumTitle(album);
                updater.Update();
            }
            catch (...) {}
        };

        if (m_smtc->dq && !m_smtc->dq.HasThreadAccess())
        {
            try { m_smtc->dq.TryEnqueue(std::move(applyOnUi)); } catch (...) {}
        }
        else
        {
            applyOnUi();
        }
    }

    void SystemUiHostBridge::ShutdownSmtc()
    {
        if (!m_smtc) return;
        try
        {
            if (m_smtc->smtc)
            {
                m_smtc->smtc.ButtonPressed(m_smtc->btnToken);
                m_smtc->smtc.IsEnabled(false);
            }
        }
        catch (...) {}
        m_smtc.reset();
    }

    bool SystemUiHostBridge::SendLineLocked(std::string const& line)
    {
        SOCKET s = static_cast<SOCKET>(m_activeSock);
        if (s == INVALID_SOCKET)
            return false;
        return SendAllRaw(s, line + "\n");
    }

    bool SystemUiHostBridge::SendCommand(std::string const& cmd)
    {
        std::lock_guard lock(m_sockMutex);
        return SendLineLocked(cmd);
    }

    void SystemUiHostBridge::EmitSnapshot()
    {
        SysUiSnapshot copy;
        {
            std::lock_guard lock(m_mutex);
            copy = m_snap;
        }
        SnapshotCallback cb;
        {
            std::lock_guard lock(m_cbMutex);
            cb = m_callback;
        }
        if (cb) cb(copy);
    }

    void SystemUiHostBridge::HandleIncomingLine(std::string const& line)
    {
        if (line.empty() || line == "PONG" || line == "OK SUB")
            return;

        if (line.rfind("STATUS ", 0) == 0)
        {
            try
            {
                JsonObject obj = JsonObject::Parse(Utf8ToWide(line.substr(7)));
                {
                    std::lock_guard lock(m_mutex);
                    m_snap.accentHex = std::wstring(obj.GetNamedString(L"accent", L"0078D4").c_str());
                    m_snap.darkMode = obj.GetNamedBoolean(L"dark", false);
                    m_snap.airplaneMode = obj.GetNamedBoolean(L"airplane", false);
                    m_snap.pssKb = static_cast<uint64_t>(obj.GetNamedNumber(L"pssKb", 0.0));
                    // Note: volumePercent & volumeMuted are owned by live Windows IAudioEndpointVolume!
                }
                EmitSnapshot();
            }
            catch (...) {}
            return;
        }

        if (line.rfind("AIRPLANE_CHANGED ", 0) == 0)
        {
            bool enabled = (line.size() > 17 && line[17] == '1');
            uint64_t now = GetTickCount64();
            if (now - m_lastHostAirplaneSetMs.load() < 1200)
                return;
            m_lastAndroidAirplaneMs = now;
            {
                std::lock_guard lock(m_mutex);
                m_snap.airplaneMode = enabled;
            }
            EmitSnapshot();
            // Propagate Android-initiated Airplane Mode toggle BACK to real Windows 11 Airplane Mode!
            std::thread([enabled]() {
                SetWindowsAirplaneMode(enabled);
            }).detach();
            return;
        }

        if (line.rfind("WIFI_CHANGED ", 0) == 0)
        {
            bool enabled = (line.size() > 13 && line[13] == '1');
            uint64_t now = GetTickCount64();
            if (now - m_lastHostWifiSetMs.load() < 1500)
                return;
            m_lastAndroidWifiMs = now;
            {
                std::lock_guard lock(m_mutex);
                m_snap.wifiEnabled = enabled;
            }
            EmitSnapshot();
            // Propagate Android-initiated Wi-Fi toggle BACK to Windows Wi-Fi radio (strictly Wi-Fi only; never touches Ethernet/USB tethering!)
            std::thread([enabled]() {
                SetWindowsWifiEnabled(enabled);
            }).detach();
            return;
        }

        if (line.rfind("VOL ", 0) == 0)
        {
            int pct = 100, muted = 0;
            if (sscanf_s(line.c_str() + 4, "%d %d", &pct, &muted) >= 1)
            {
                pct = std::clamp(pct, 0, 100);
                {
                    std::lock_guard lock(m_mutex);
                    m_snap.volumePercent = pct;
                    m_snap.volumeMuted = (muted != 0);
                }
                ApplyWindowsMasterVolume(pct, muted != 0);
                EmitSnapshot();
            }
            return;
        }

        if (line.rfind("MEDIA ", 0) == 0)
        {
            try
            {
                JsonObject obj = JsonObject::Parse(Utf8ToWide(line.substr(6)));
                SysUiSnapshot snapCopy;
                {
                    std::lock_guard lock(m_mutex);
                    m_snap.mediaPkg = std::wstring(obj.GetNamedString(L"pkg", L"").c_str());
                    m_snap.mediaTitle = std::wstring(obj.GetNamedString(L"title", L"").c_str());
                    m_snap.mediaArtist = std::wstring(obj.GetNamedString(L"artist", L"").c_str());
                    m_snap.mediaAlbum = std::wstring(obj.GetNamedString(L"album", L"").c_str());
                    m_snap.mediaPlaying = obj.GetNamedBoolean(L"playing", false);
                    snapCopy = m_snap;
                }
                UpdateSmtcLocked(snapCopy);
                EmitSnapshot();
            }
            catch (...) {}
            return;
        }

        if (line.rfind("PRIVACY ", 0) == 0)
        {
            try
            {
                JsonObject obj = JsonObject::Parse(Utf8ToWide(line.substr(8)));
                auto readArr = [&](wchar_t const* key) -> std::vector<std::wstring> {
                    std::vector<std::wstring> out;
                    if (obj.HasKey(key))
                    {
                        auto arr = obj.GetNamedArray(key);
                        for (uint32_t i = 0; i < arr.Size(); ++i)
                            out.emplace_back(arr.GetStringAt(i).c_str());
                    }
                    return out;
                };
                auto mic = readArr(L"android:record_audio");
                auto cam = readArr(L"android:camera");
                auto loc1 = readArr(L"android:fine_location");
                auto loc2 = readArr(L"android:coarse_location");
                for (auto& s : loc2)
                {
                    if (std::find(loc1.begin(), loc1.end(), s) == loc1.end())
                        loc1.push_back(std::move(s));
                }
                {
                    std::lock_guard lock(m_mutex);
                    m_snap.privacyMic = std::move(mic);
                    m_snap.privacyCam = std::move(cam);
                    m_snap.privacyLoc = std::move(loc1);
                }
                EmitSnapshot();
            }
            catch (...) {}
            return;
        }

        if (line.rfind("AUTH_REQ ", 0) == 0)
        {
            try
            {
                JsonObject obj = JsonObject::Parse(Utf8ToWide(line.substr(9)));
                int64_t reqId = static_cast<int64_t>(obj.GetNamedNumber(L"reqId", 0.0));
                std::wstring title(obj.GetNamedString(L"title", L"").c_str());
                std::wstring subtitle(obj.GetNamedString(L"subtitle", L"").c_str());
                std::wstring pkg(obj.GetNamedString(L"pkg", L"").c_str());
                TriggerWindowsHelloForAuthReq(reqId, title, subtitle, pkg);
            }
            catch (...) {}
            return;
        }
    }

    void SystemUiHostBridge::AirplaneWatcherLoop()
    {
        HKEY hKey = nullptr;
        RegOpenKeyExW(
            HKEY_LOCAL_MACHINE,
            L"SYSTEM\\CurrentControlSet\\Control\\RadioManagement\\SystemRadioState",
            0, KEY_NOTIFY | KEY_QUERY_VALUE, &hKey);

        HKEY hNarratorKey = nullptr;
        RegOpenKeyExW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Narrator\\NoRoam",
            0, KEY_NOTIFY | KEY_QUERY_VALUE, &hNarratorKey);

        HANDLE regEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE narEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE stopEvt = static_cast<HANDLE>(m_stopEvent);
        bool lastState = QueryWindowsAirplaneMode();
        bool hasWifi = false;
        bool lastWifi = QueryWindowsWifiEnabled(hasWifi);
        bool lastSr = QueryWindowsScreenReader();

        while (!m_stop.load())
        {
            if (hKey && regEvt)
            {
                ResetEvent(regEvt);
                RegNotifyChangeKeyValue(hKey, FALSE, REG_NOTIFY_CHANGE_LAST_SET, regEvt, TRUE);
            }
            if (hNarratorKey && narEvt)
            {
                ResetEvent(narEvt);
                RegNotifyChangeKeyValue(hNarratorKey, FALSE, REG_NOTIFY_CHANGE_LAST_SET, narEvt, TRUE);
            }

            HANDLE waits[3]{ stopEvt };
            DWORD waitCount = 1u;
            if (hKey && regEvt) waits[waitCount++] = regEvt;
            if (hNarratorKey && narEvt) waits[waitCount++] = narEvt;
            // Instant wakeup on Airplane / Narrator registry events, plus 1s safety check via IRadioManager, WinRT Wi-Fi Radio & SPI_GETSCREENREADER!
            DWORD rc = WaitForMultipleObjects(waitCount, waits, FALSE, 1000);
            if (rc == WAIT_OBJECT_0)
                break;

            bool cur = QueryWindowsAirplaneMode();
            if (cur != lastState)
            {
                lastState = cur;
                uint64_t now = GetTickCount64();
                if (now - m_lastAndroidAirplaneMs.load() >= 1200)
                {
                    m_lastHostAirplaneSetMs = now;
                    bool connected = false;
                    {
                        std::lock_guard lock(m_mutex);
                        m_snap.airplaneMode = cur;
                        connected = m_snap.connected;
                    }
                    EmitSnapshot();
                    if (connected)
                    {
                        SendCommand(cur ? "AIRPLANE 1" : "AIRPLANE 0");
                    }
                }
            }

            bool curHasWifi = false;
            bool curWifi = QueryWindowsWifiEnabled(curHasWifi);
            if (curHasWifi && (!hasWifi || curWifi != lastWifi))
            {
                hasWifi = true;
                lastWifi = curWifi;
                uint64_t now = GetTickCount64();
                if (now - m_lastAndroidWifiMs.load() >= 1500)
                {
                    m_lastHostWifiSetMs = now;
                    bool connected = false;
                    {
                        std::lock_guard lock(m_mutex);
                        m_snap.wifiEnabled = curWifi;
                        connected = m_snap.connected;
                    }
                    EmitSnapshot();
                    if (connected)
                    {
                        SendCommand(curWifi ? "WIFI 1" : "WIFI 0");
                    }
                }
            }

            bool curSr = QueryWindowsScreenReader();
            if (curSr != lastSr)
            {
                lastSr = curSr;
                bool connected = false;
                {
                    std::lock_guard lock(m_mutex);
                    m_snap.screenReader = curSr;
                    connected = m_snap.connected;
                }
                try
                {
                    WsaSettingsStore store;
                    store.SetBool(WsaSettingsStore::KeyScreenReader, curSr);
                }
                catch (...) {}
                EmitSnapshot();
                if (connected)
                {
                    SendCommand(curSr ? "SCREEN_READER 1" : "SCREEN_READER 0");
                }
            }
        }

        if (narEvt) CloseHandle(narEvt);
        if (hNarratorKey) RegCloseKey(hNarratorKey);
        if (regEvt) CloseHandle(regEvt);
        if (hKey) RegCloseKey(hKey);
    }

    void SystemUiHostBridge::WorkerLoop()
    {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        HANDLE stopEvt = static_cast<HANDLE>(m_stopEvent);
        while (!m_stop.load())
        {
            RunPipeSession();
            if (m_stop.load())
                break;
            if (WaitForSingleObject(stopEvt, 1000) == WAIT_OBJECT_0)
                break;
        }
        winrt::uninit_apartment();
    }

    void SystemUiHostBridge::RunPipeSession()
    {
        HANDLE stopEvt = static_cast<HANDLE>(m_stopEvent);
        HANDLE pipe = INVALID_HANDLE_VALUE;
        for (int tries = 0; tries < 4 && !m_stop.load(); ++tries)
        {
            pipe = CreateFileW(
                openwsa::shared::kVmEventsPipeName,
                GENERIC_READ | FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
            if (pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED)
            {
                pipe = CreateFileW(
                    openwsa::shared::kVmEventsPipeName,
                    GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
            }
            if (pipe != INVALID_HANDLE_VALUE)
                break;
            if (GetLastError() == ERROR_PIPE_BUSY)
            {
                WaitNamedPipeW(openwsa::shared::kVmEventsPipeName, 200);
                continue;
            }
            if (WaitForSingleObject(stopEvt, 250) == WAIT_OBJECT_0)
                return;
        }

        // CRITICAL: Never get stuck forever with pipe == INVALID_HANDLE_VALUE when OpenWsaSettings
        // starts BEFORE OpenWsaDeviceHost! Return quickly so WorkerLoop() re-attaches as soon as
        // OpenWsaDeviceHost creates \\.\pipe\OpenWsaVmEvents_v1 and publishes the live guestIp.
        if (pipe == INVALID_HANDLE_VALUE)
            return;

        HANDLE pipeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        WSAEVENT sockEvent = WSACreateEvent();
        if (!pipeEvent || sockEvent == WSA_INVALID_EVENT)
        {
            if (pipeEvent) CloseHandle(pipeEvent);
            if (sockEvent != WSA_INVALID_EVENT) WSACloseEvent(sockEvent);
            if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
            return;
        }

        if (pipe != INVALID_HANDLE_VALUE)
        {
            DWORD mode = PIPE_READMODE_MESSAGE;
            SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);
        }

        bool vmRunning = (pipe == INVALID_HANDLE_VALUE);
        std::string targetIp;
        SOCKET sock = INVALID_SOCKET;
        std::string sockBuf;

        auto dropSocket = [&]() {
            {
                std::lock_guard lock(m_sockMutex);
                if (sock != INVALID_SOCKET)
                {
                    WSAEventSelect(sock, sockEvent, 0);
                    closesocket(sock);
                    sock = INVALID_SOCKET;
                    m_activeSock = static_cast<uintptr_t>(INVALID_SOCKET);
                    WSAResetEvent(sockEvent);
                }
            }
            sockBuf.clear();
            bool wasConn = false;
            {
                std::lock_guard lock(m_mutex);
                wasConn = m_snap.connected;
                m_snap.connected = false;
                m_snap.mediaPkg.clear();
                m_snap.mediaTitle.clear();
                m_snap.mediaArtist.clear();
                m_snap.mediaPlaying = false;
                m_snap.privacyMic.clear();
                m_snap.privacyCam.clear();
                m_snap.privacyLoc.clear();
            }
            if (wasConn)
            {
                UpdateSmtcLocked(GetSnapshot());
                EmitSnapshot();
            }
        };

        openwsa::shared::VmStatePacket pkt{};
        OVERLAPPED pipeOv{};
        bool readPending = false;
        bool pipeOpen = (pipe != INVALID_HANDLE_VALUE);

        auto issuePipeRead = [&]() -> bool {
            while (pipeOpen && !readPending)
            {
                ResetEvent(pipeEvent);
                pipeOv = {};
                pipeOv.hEvent = pipeEvent;
                DWORD bytesRead = 0;
                if (ReadFile(pipe, &pkt, sizeof(pkt), &bytesRead, &pipeOv))
                {
                    if (bytesRead == sizeof(pkt) && IsValidVmPacket(pkt))
                    {
                        vmRunning = (pkt.running != 0);
                        targetIp = vmRunning ? ExtractGuestIp(pkt) : std::string();
                    }
                    continue;
                }
                if (GetLastError() == ERROR_IO_PENDING)
                {
                    readPending = true;
                    return true;
                }
                pipeOpen = false;
                return false;
            }
            return true;
        };

        while (!m_stop.load())
        {
            if (pipe != INVALID_HANDLE_VALUE && !issuePipeRead())
                break;

            if (!vmRunning && sock != INVALID_SOCKET)
                dropSocket();

            if (vmRunning && sock == INVALID_SOCKET)
            {
                SOCKET s = INVALID_SOCKET;
                if (!targetIp.empty())
                {
                    s = ConnectTcpTimeout(targetIp, kSysUiTcpPort, 350);
                }
                if (s == INVALID_SOCKET)
                {
                    s = ConnectTcpTimeout("127.0.0.1", kSysUiTcpPort, 250);
                }
                if (s != INVALID_SOCKET)
                {
                    if (SendAllRaw(s, "SUB\n") &&
                        WSAEventSelect(s, sockEvent, FD_READ | FD_CLOSE) == 0)
                    {
                        {
                            std::lock_guard lock(m_sockMutex);
                            sock = s;
                            m_activeSock = static_cast<uintptr_t>(s);
                        }
                        sockBuf.clear();

                        bool hasTheme = false;
                        std::wstring winHex;
                        bool winDark = false;
                        {
                            std::lock_guard lock(m_mutex);
                            m_snap.connected = true;
                            hasTheme = m_hasPendingWinTheme;
                            winHex = m_pendingWinAccent;
                            winDark = m_pendingWinDark;
                        }
                        EmitSnapshot();

                        // Always auto-follow Windows 11 theme, Airplane Mode, Wi-Fi Radio, and Screen Reader on connect!
                        if (hasTheme && !winHex.empty())
                        {
                            SendCommand("THEME " + WideToUtf8(winHex) + " " + (winDark ? "dark" : "light"));
                        }
                        bool winAir = QueryWindowsAirplaneMode();
                        m_lastHostAirplaneSetMs = GetTickCount64();
                        SendCommand(winAir ? "AIRPLANE 1" : "AIRPLANE 0");

                        bool hasWifi = false;
                        bool winWifi = QueryWindowsWifiEnabled(hasWifi);
                        if (hasWifi)
                        {
                            m_lastHostWifiSetMs = GetTickCount64();
                            SendCommand(winWifi ? "WIFI 1" : "WIFI 0");
                        }

                        bool winSr = QueryWindowsScreenReader();
                        SendCommand(winSr ? "SCREEN_READER 1" : "SCREEN_READER 0");
                    }
                    else
                    {
                        closesocket(s);
                    }
                }
            }

            HANDLE waits[3]{};
            DWORD waitCount = 0;
            waits[waitCount++] = stopEvt;
            DWORD pipeIdx = 99, sockIdx = 99;
            if (pipeOpen)
            {
                pipeIdx = waitCount;
                waits[waitCount++] = pipeEvent;
            }
            if (sock != INVALID_SOCKET)
            {
                sockIdx = waitCount;
                waits[waitCount++] = sockEvent;
            }

            const DWORD timeoutMs = (vmRunning && sock == INVALID_SOCKET) ? 800u : 2500u;
            const DWORD rc = WaitForMultipleObjects(waitCount, waits, FALSE, timeoutMs);
            if (rc == WAIT_OBJECT_0)
                break;

            if (pipeIdx < 99 && rc == WAIT_OBJECT_0 + pipeIdx && readPending)
            {
                DWORD bytesRead = 0;
                if (GetOverlappedResult(pipe, &pipeOv, &bytesRead, FALSE))
                {
                    readPending = false;
                    if (bytesRead == sizeof(pkt) && IsValidVmPacket(pkt))
                    {
                        vmRunning = (pkt.running != 0);
                        targetIp = vmRunning ? ExtractGuestIp(pkt) : std::string();
                    }
                }
                else
                {
                    readPending = false;
                    pipeOpen = false;
                    break;
                }
            }

            if (sockIdx < 99 && sock != INVALID_SOCKET && WaitForSingleObject(sockEvent, 0) == WAIT_OBJECT_0)
            {
                WSANETWORKEVENTS netEvents{};
                WSAEnumNetworkEvents(sock, sockEvent, &netEvents);

                char chunk[2048]{};
                bool closeSock = false;
                while (true)
                {
                    int n = recv(sock, chunk, sizeof(chunk), 0);
                    if (n > 0)
                    {
                        sockBuf.append(chunk, static_cast<size_t>(n));
                        size_t pos = 0;
                        while ((pos = sockBuf.find('\n')) != std::string::npos)
                        {
                            std::string line = sockBuf.substr(0, pos);
                            if (!line.empty() && line.back() == '\r')
                                line.pop_back();
                            sockBuf.erase(0, pos + 1);
                            HandleIncomingLine(line);
                        }
                    }
                    else if (n == 0)
                    {
                        closeSock = true;
                        break;
                    }
                    else
                    {
                        if (WSAGetLastError() != WSAEWOULDBLOCK)
                            closeSock = true;
                        break;
                    }
                }
                if (closeSock || (netEvents.lNetworkEvents & FD_CLOSE))
                {
                    dropSocket();
                }
            }
        }

        if (readPending && pipe != INVALID_HANDLE_VALUE)
            CancelIoEx(pipe, &pipeOv);
        dropSocket();
        CloseHandle(pipeEvent);
        WSACloseEvent(sockEvent);
        if (pipe != INVALID_HANDLE_VALUE)
            CloseHandle(pipe);
    }
}
