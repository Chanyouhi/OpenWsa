#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>
#include <objbase.h>
#include <shobjidl.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <UserConsentVerifierInterop.h>

#include "ClientSysUiBridge.h"
#include "../Common/ClientLog.h"
#include "../Common/OpenWsaPackagePaths.h"
#include "../Common/WsaVmStateShared.h"

#include <winrt/base.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Devices.Geolocation.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Management.Core.h>
#include <winrt/Windows.Security.Credentials.UI.h>
#include <winrt/Windows.Storage.h>
#include "../Common/OpenWsaI18n.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "runtimeobject.lib")

namespace openwsa::client {

namespace {

constexpr uint16_t kSysUiTcpPort = 58532;
constexpr wchar_t const* kKeyStartupWindowsHello = L"StartupWindowsHelloEnabled";
constexpr wchar_t const* kKeyScreenReader = L"ScreenReaderEnabled";
constexpr wchar_t const* kKeyHostBridgeEnabled = L"HostBridgeEnabled";
constexpr wchar_t const* kKeyLocationSync = L"LocationSyncEnabled";
constexpr wchar_t const* kKeyLockedBackgroundPackages = L"LockedBackgroundPackages";

// Unique event context GUID to suppress echo loops when WsaClient sets Windows Master Volume.
// {B7E3C4A1-9F12-4D88-A3C5-7E2190F4B812}
constexpr GUID kOpenWsaClientVolEventGuid =
    {0xb7e3c4a1, 0x9f12, 0x4d88, {0xa3, 0xc5, 0x7e, 0x21, 0x90, 0xf4, 0xb8, 0x12}};

class ClientEndpointVolumeCallback final : public IAudioEndpointVolumeCallback {
public:
    using NotifyFn = std::function<void(int pct, bool muted)>;

    explicit ClientEndpointVolumeCallback(NotifyFn fn) : fn_(std::move(fn)) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = --ref_;
        if (r == 0) {
            delete this;
        }
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) {
            return E_POINTER;
        }
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioEndpointVolumeCallback)) {
            *ppv = static_cast<IAudioEndpointVolumeCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA pNotify) override {
        if (!pNotify) {
            return S_OK;
        }
        if (IsEqualGUID(pNotify->guidEventContext, kOpenWsaClientVolEventGuid)) {
            return S_OK;
        }
        const int pct = (std::clamp)(static_cast<int>(std::lround(pNotify->fMasterVolume * 100.0f)), 0, 100);
        const bool muted = (pNotify->bMuted != FALSE);
        if (fn_) {
            fn_(pct, muted);
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
    NotifyFn fn_;
};

class ClientAudioDeviceNotification final : public IMMNotificationClient {
public:
    using RebindFn = std::function<void()>;

    explicit ClientAudioDeviceNotification(RebindFn fn) : fn_(std::move(fn)) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = --ref_;
        if (r == 0) {
            delete this;
        }
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) {
            return E_POINTER;
        }
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *ppv = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eMultimedia && fn_) {
            fn_();
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{1};
    RebindFn fn_;
};

// Windows Radio Management Service COM API (RmSvc) — verified S_OK non-elevated on Windows 11.
constexpr CLSID CLSID_ClientRadioManagementAPI =
    {0x581333f6, 0x28db, 0x41be, {0xbc, 0x7a, 0xff, 0x20, 0x1f, 0x12, 0xf3, 0xf6}};

MIDL_INTERFACE("DB3AFBFB-08E6-46C6-AA70-BF9A34C30AB7")
IClientRadioManager : public IUnknown {
public:
    virtual HRESULT STDMETHODCALLTYPE IsRMSupported(DWORD* pdwState) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetUIRadioInstances(IUnknown** ppInstances) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSystemRadioState(int* pbEnabled, int* pbPossible, int* pReason) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSystemRadioState(int bEnabled) = 0;
    virtual HRESULT STDMETHODCALLTYPE Refresh() = 0;
    virtual HRESULT STDMETHODCALLTYPE OnHardwareSliderChange(int state, int bValid) = 0;
};

struct WinsockInit {
    WinsockInit() noexcept {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    }
};

void EnsureWinsock() noexcept {
    static WinsockInit s;
}

bool IsValidVmPacket(const openwsa::shared::VmStatePacket& pkt) noexcept {
    return pkt.magic == openwsa::shared::kVmEventMagic &&
           pkt.version == openwsa::shared::kVmEventVersion;
}

std::string ExtractGuestIp(const openwsa::shared::VmStatePacket& pkt) {
    const size_t len = strnlen(pkt.guestIp, sizeof(pkt.guestIp));
    return std::string(pkt.guestIp, len);
}

SOCKET ConnectTcpTimeout(const std::string& ip, uint16_t port, int timeoutMs) noexcept {
    EnsureWinsock();
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) {
        return INVALID_SOCKET;
    }

    u_long nonblock = 1;
    ioctlsocket(sock, FIONBIO, &nonblock);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
        closesocket(sock);
        return INVALID_SOCKET;
    }

    const int rc = connect(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    if (rc == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        if (err != WSAEWOULDBLOCK && err != WSAEINPROGRESS) {
            closesocket(sock);
            return INVALID_SOCKET;
        }
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(sock, &wfds);
        timeval tv{};
        tv.tv_sec = timeoutMs / 1000;
        tv.tv_usec = (timeoutMs % 1000) * 1000;
        if (select(0, nullptr, &wfds, nullptr, &tv) <= 0) {
            closesocket(sock);
            return INVALID_SOCKET;
        }
        int soErr = 0;
        int optLen = sizeof(soErr);
        getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &optLen);
        if (soErr != 0) {
            closesocket(sock);
            return INVALID_SOCKET;
        }
    }

    nonblock = 0;
    ioctlsocket(sock, FIONBIO, &nonblock);
    const BOOL nodelay = TRUE;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
    return sock;
}

bool SendAllRaw(SOCKET sock, const std::string& data) noexcept {
    size_t sent = 0;
    while (sent < data.size()) {
        const int n = send(sock, data.data() + sent, static_cast<int>(data.size() - sent), 0);
        if (n <= 0) {
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

void QueryWindowsHostTheme(std::wstring& outHex, bool& outDark) noexcept {
    bool darkMode = true;
    {
        DWORD val = 1;
        DWORD sz = sizeof(val);
        if (RegGetValueW(
                HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                L"AppsUseLightTheme",
                RRF_RT_REG_DWORD,
                nullptr,
                &val,
                &sz) == ERROR_SUCCESS) {
            darkMode = (val == 0);
        }
    }
    uint8_t r = 0, g = 120, b = 212;
    {
        DWORD dwmAccent = 0;
        DWORD sz = sizeof(dwmAccent);
        if (RegGetValueW(
                HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\DWM",
                L"AccentColor",
                RRF_RT_REG_DWORD,
                nullptr,
                &dwmAccent,
                &sz) == ERROR_SUCCESS) {
            r = static_cast<uint8_t>(dwmAccent & 0xFFu);
            g = static_cast<uint8_t>((dwmAccent >> 8) & 0xFFu);
            b = static_cast<uint8_t>((dwmAccent >> 16) & 0xFFu);
        } else if (RegGetValueW(
                HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\DWM",
                L"ColorizationColor",
                RRF_RT_REG_DWORD,
                nullptr,
                &dwmAccent,
                &sz) == ERROR_SUCCESS) {
            r = static_cast<uint8_t>((dwmAccent >> 16) & 0xFFu);
            g = static_cast<uint8_t>((dwmAccent >> 8) & 0xFFu);
            b = static_cast<uint8_t>(dwmAccent & 0xFFu);
        }
    }
    wchar_t hexBuf[16]{};
    swprintf_s(hexBuf, L"%02X%02X%02X", static_cast<unsigned>(r), static_cast<unsigned>(g), static_cast<unsigned>(b));
    outHex = hexBuf;
    outDark = darkMode;
}

winrt::Windows::Storage::ApplicationDataContainer OpenSharedLocalSettings() {
    try {
        return winrt::Windows::Storage::ApplicationData::Current().LocalSettings();
    } catch (...) {
    }
    try {
        const std::wstring pfn = openwsa::common::ResolveActivePackageFamilyName();
        if (!pfn.empty()) {
            auto appData = winrt::Windows::Management::Core::ApplicationDataManager::CreateForPackageFamily(pfn);
            if (appData) {
                return appData.LocalSettings();
            }
        }
    } catch (...) {
    }
    return nullptr;
}

void WriteSharedBoolSetting(const wchar_t* key, bool value) noexcept {
    try {
        auto container = OpenSharedLocalSettings();
        if (container) {
            container.Values().Insert(key, winrt::box_value(value));
        }
    } catch (...) {
    }
}

bool ReadSharedBoolSetting(const wchar_t* key, bool fallback) noexcept {
    try {
        auto container = OpenSharedLocalSettings();
        if (container) {
            auto values = container.Values();
            if (values.HasKey(key)) {
                auto obj = values.Lookup(key);
                if (auto v = obj.try_as<bool>()) {
                    return *v;
                }
                if (auto iv = obj.try_as<int32_t>()) {
                    return (*iv != 0);
                }
            }
        }
    } catch (...) {
    }
    return fallback;
}

bool ReadLocationSyncEnabled() noexcept {
    // Strictly defaults to OFF (false) for privacy; checks MSIX LocalSettings first, then HKCU fallback.
    try {
        auto container = OpenSharedLocalSettings();
        if (container) {
            auto values = container.Values();
            if (values.HasKey(kKeyLocationSync)) {
                auto obj = values.Lookup(kKeyLocationSync);
                if (auto v = obj.try_as<bool>()) {
                    return *v;
                }
                if (auto iv = obj.try_as<int32_t>()) {
                    return (*iv != 0);
                }
            }
        }
    } catch (...) {
    }
    DWORD val = 0;
    DWORD sz = sizeof(val);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\WSA",
            kKeyLocationSync,
            RRF_RT_REG_DWORD,
            nullptr,
            &val,
            &sz) == ERROR_SUCCESS) {
        return (val != 0);
    }
    return false;
}

std::string QueryWindowsLocaleTag() noexcept {
    auto normalize = [](std::string tag) -> std::string {
        for (char& c : tag) {
            if (c == '_') c = '-';
        }
        if (_stricmp(tag.c_str(), "zh-CN") == 0) return "zh-Hans-CN";
        if (_stricmp(tag.c_str(), "zh-SG") == 0) return "zh-Hans-SG";
        if (_stricmp(tag.c_str(), "zh-TW") == 0) return "zh-Hant-TW";
        if (_stricmp(tag.c_str(), "zh-HK") == 0) return "zh-Hant-HK";
        if (_stricmp(tag.c_str(), "zh-MO") == 0) return "zh-Hant-MO";
        return tag;
    };
    wchar_t localeBuf[LOCALE_NAME_MAX_LENGTH]{};
    const LANGID uiLang = GetUserDefaultUILanguage();
    if (uiLang != 0 &&
        LCIDToLocaleName(MAKELCID(uiLang, SORT_DEFAULT), localeBuf, LOCALE_NAME_MAX_LENGTH, 0) > 0) {
        return normalize(WideToUtf8(localeBuf));
    }
    if (GetUserDefaultLocaleName(localeBuf, LOCALE_NAME_MAX_LENGTH) > 0) {
        return normalize(WideToUtf8(localeBuf));
    }
    return "en-US";
}

std::wstring ReadSharedStringSetting(const wchar_t* key) noexcept {
    try {
        auto container = OpenSharedLocalSettings();
        if (container) {
            auto values = container.Values();
            if (values.HasKey(key)) {
                auto obj = values.Lookup(key);
                if (auto s = obj.try_as<winrt::hstring>()) {
                    return std::wstring(s->c_str());
                }
            }
        }
    } catch (...) {
    }
    return {};
}

void WriteSharedStringSetting(const wchar_t* key, const std::wstring& value) noexcept {
    try {
        auto container = OpenSharedLocalSettings();
        if (container) {
            container.Values().Insert(key, winrt::box_value(winrt::hstring(value)));
        }
    } catch (...) {
    }
}

bool IsValidAndroidPkgName(const std::string& pkg) noexcept {
    if (pkg.empty() || pkg.size() > 128) {
        return false;
    }
    for (unsigned char c : pkg) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_';
        if (!ok) {
            return false;
        }
    }
    return true;
}

std::set<std::string> LoadLockedPackagesFromSettings() noexcept {
    std::set<std::string> out;
    const std::string csv = WideToUtf8(ReadSharedStringSetting(kKeyLockedBackgroundPackages));
    size_t start = 0;
    while (start < csv.size()) {
        size_t comma = csv.find(',', start);
        std::string item = (comma == std::string::npos) ? csv.substr(start) : csv.substr(start, comma - start);
        if (IsValidAndroidPkgName(item)) {
            out.insert(std::move(item));
        }
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }
    return out;
}

void SaveLockedPackagesToSettings(const std::set<std::string>& pkgs) noexcept {
    std::string csv;
    for (const auto& p : pkgs) {
        if (!IsValidAndroidPkgName(p)) {
            continue;
        }
        if (!csv.empty()) {
            csv.push_back(',');
        }
        csv += p;
    }
    WriteSharedStringSetting(kKeyLockedBackgroundPackages, Utf8ToWide(csv));
}

template <typename AsyncOp>
auto AwaitWinrtPump(AsyncOp const& op) {
    while (op.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(5);
    }
    return op.GetResults();
}

std::wstring ResolveMediaProxyExePath() noexcept {
    wchar_t selfPath[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return {};
    }
    std::filesystem::path src(selfPath);
    src.replace_filename(L"OpenWsaMediaProxy.exe");
    if (GetFileAttributesW(src.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return {};
    }

    // Windows 11 ignores DESKTOP_APP_BREAKAWAY when the child EXE lives inside the MSIX package folder!
    // Mirror OpenWsaMediaProxy.exe into %LOCALAPPDATA%\OpenWsa\ (outside package root) so CreateProcessW
    // cleanly breaks out into an unpackaged process and SetCurrentProcessExplicitAppUserModelID takes effect.
    wchar_t localAppData[MAX_PATH]{};
    const DWORD ln = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (ln > 0 && ln < MAX_PATH) {
        std::error_code ec;
        const std::filesystem::path dstDir = std::filesystem::path(localAppData) / L"OpenWsa";
        std::filesystem::create_directories(dstDir, ec);
        const std::filesystem::path dst = dstDir / L"OpenWsaMediaProxy.exe";
        bool needCopy = (GetFileAttributesW(dst.c_str()) == INVALID_FILE_ATTRIBUTES);
        if (!needCopy) {
            const auto srcSz = std::filesystem::file_size(src, ec);
            const auto dstSz = ec ? 0ull : std::filesystem::file_size(dst, ec);
            const auto srcTm = ec ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(src, ec);
            const auto dstTm = ec ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(dst, ec);
            if (ec || srcSz != dstSz || srcTm != dstTm) {
                needCopy = true;
            }
        }
        if (needCopy) {
            CopyFileW(src.c_str(), dst.c_str(), FALSE);
        }
        if (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return dst.wstring();
        }
    }
    return src.wstring();
}

std::wstring ResolveAppIconFilePath(const std::wstring& pkg) noexcept {
    if (pkg.empty()) {
        return {};
    }
    wchar_t localAppData[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return {};
    }
    std::filesystem::path ico = std::filesystem::path(localAppData) / L"OpenWsa" / L"AppIcons" / (pkg + L".ico");
    if (GetFileAttributesW(ico.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return ico.wstring();
    }
    return {};
}

std::wstring ResolveMediaProxyAumid(const std::wstring& pkg) noexcept {
    if (!pkg.empty()) {
        const std::wstring candidate = L"OpenWsa.App." + pkg;
        const std::wstring parseName = L"shell:AppsFolder\\" + candidate;
        winrt::com_ptr<IShellItem> item;
        if (SUCCEEDED(SHCreateItemFromParsingName(parseName.c_str(), nullptr, IID_PPV_ARGS(item.put()))) && item) {
            return candidate;
        }
    }
    // Always fall back to a registered StartApps AUMID (OpenWsa SettingsApp) so Windows 11
    // displays "OpenWsa" instead of "未知应用"!
    const std::wstring pfn = openwsa::common::ResolveActivePackageFamilyName();
    if (!pfn.empty()) {
        return pfn + L"!SettingsApp";
    }
    return L"OpenWsa.AndroidSubsystem_17vbp758a3vdj!SettingsApp";
}

} // namespace

namespace {

std::filesystem::path ModuleDirectory() {
    wchar_t buf[MAX_PATH * 4]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(_countof(buf)));
    if (n == 0 || static_cast<size_t>(n) >= _countof(buf)) {
        return {};
    }
    return std::filesystem::path(buf).parent_path();
}

// "TTS_SAY <base64 utf-8>" payload decoder (no CRT dependency, no allocation spikes).
bool DecodeBase64(const std::string& in, std::string& out) {
    out.clear();
    unsigned int val = 0;
    int bits = -8;
    for (const char raw : in) {
        const unsigned char c = static_cast<unsigned char>(raw);
        int d;
        if (c >= 'A' && c <= 'Z') {
            d = c - 'A';
        } else if (c >= 'a' && c <= 'z') {
            d = c - 'a' + 26;
        } else if (c >= '0' && c <= '9') {
            d = c - '0' + 52;
        } else if (c == '+') {
            d = 62;
        } else if (c == '/') {
            d = 63;
        } else if (c == '=') {
            break;
        } else if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            continue;
        } else {
            return false;
        }
        val = ((val << 6) | static_cast<unsigned int>(d)) & 0xFFFFFFu;
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<char>((val >> bits) & 0xFFu));
            bits -= 8;
        }
    }
    return !out.empty();
}

} // namespace

// Tolk: speech/braille output through whatever screen reader the user already runs
// (NVDA, JAWS, SuperNova, ...) with SAPI as the fallback. Loaded lazily on the first
// real Android TTS utterance, so a user without Tolk.dll simply hears nothing new.
struct ClientSysUiBridge::TolkApi {
    HMODULE module{ nullptr };
    bool loaded{ false };
    using LoadFn = void (*)();
    using UnloadFn = void (*)();
    using OutputFn = bool (*)(const wchar_t*, bool);
    using SilenceFn = bool (*)();
    using TrySapiFn = void (*)(bool);
    using DetectFn = const wchar_t* (*)();
    LoadFn load{ nullptr };
    UnloadFn unload{ nullptr };
    OutputFn output{ nullptr };
    SilenceFn silence{ nullptr };
    TrySapiFn trySapi{ nullptr };
    DetectFn detect{ nullptr };
};

struct ClientSysUiBridge::SmtcState {
    std::mutex mutex;
    HANDLE hProcess = nullptr;
    HANDLE hStdinWrite = nullptr;
    HANDLE hStdoutRead = nullptr;
    std::thread readerThread;
    std::wstring activeAumid;
};

struct ClientSysUiBridge::AudioBridgeState {
    std::mutex mutex;
    winrt::com_ptr<IMMDeviceEnumerator> enumerator;
    winrt::com_ptr<IMMDevice> device;
    winrt::com_ptr<IAudioEndpointVolume> endpointVol;
    ClientEndpointVolumeCallback* volCallback = nullptr;
    ClientAudioDeviceNotification* devNotify = nullptr;
};

ClientSysUiBridge::ClientSysUiBridge() {
    EnsureWinsock();
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

ClientSysUiBridge::~ClientSysUiBridge() {
    Stop();
    if (stopEvent_) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
}

bool ClientSysUiBridge::IsStartupWindowsHelloEnabled() noexcept {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool enabled = ReadSharedBoolSetting(kKeyStartupWindowsHello, false);
    if (SUCCEEDED(hr)) CoUninitialize();
    return enabled;
}

bool ClientSysUiBridge::IsWindowsHelloAvailable() noexcept {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool avail = false;
    try {
        using namespace winrt::Windows::Security::Credentials::UI;
        avail = (UserConsentVerifier::CheckAvailabilityAsync().get() ==
                 UserConsentVerifierAvailability::Available);
    } catch (...) {
    }
    if (SUCCEEDED(hr)) CoUninitialize();
    return avail;
}

bool ClientSysUiBridge::PromptWindowsHello(HWND ownerHwnd, const std::wstring& message) noexcept {
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool verified = false;
    try {
        using namespace winrt::Windows::Security::Credentials::UI;
        const auto avail = UserConsentVerifier::CheckAvailabilityAsync().get();
        if (avail != UserConsentVerifierAvailability::Available) {
            LogClientMessage(L"ClientSysUiBridge: Windows Hello unavailable (%d) -> fail-open", static_cast<int>(avail));
            if (SUCCEEDED(hrCo)) CoUninitialize();
            return true;
        }

        const std::wstring promptMsg = message.empty() ? openwsa::i18n::Tr(L"验证身份以解锁 OpenWsa") : message;
        UserConsentVerificationResult res = UserConsentVerificationResult::Canceled;
        bool invokedInterop = false;

        if (ownerHwnd && IsWindow(ownerHwnd)) {
            try {
                auto interop = winrt::get_activation_factory<UserConsentVerifier, IUserConsentVerifierInterop>();
                winrt::Windows::Foundation::IAsyncOperation<UserConsentVerificationResult> op{nullptr};
                const HRESULT hrOp = interop->RequestVerificationForWindowAsync(
                    ownerHwnd,
                    static_cast<HSTRING>(winrt::get_abi(winrt::hstring(promptMsg))),
                    winrt::guid_of<winrt::Windows::Foundation::IAsyncOperation<UserConsentVerificationResult>>(),
                    winrt::put_abi(op));
                if (SUCCEEDED(hrOp) && op) {
                    invokedInterop = true;
                    res = op.get();
                }
            } catch (...) {
            }
        }
        if (!invokedInterop) {
            res = UserConsentVerifier::RequestVerificationAsync(promptMsg).get();
        }
        verified = (res == UserConsentVerificationResult::Verified);
        LogClientMessage(L"ClientSysUiBridge: Windows Hello result=%d verified=%d (interop=%d)",
            static_cast<int>(res), verified ? 1 : 0, invokedInterop ? 1 : 0);
    } catch (...) {
        verified = false;
    }
    if (SUCCEEDED(hrCo)) CoUninitialize();
    return verified;
}

bool ClientSysUiBridge::QueryWindowsAirplaneMode() noexcept {
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool resolved = false;
    bool airplaneOn = false;
    try {
        winrt::com_ptr<IClientRadioManager> rm;
        if (SUCCEEDED(CoCreateInstance(CLSID_ClientRadioManagementAPI, nullptr,
                                       CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                                       __uuidof(IClientRadioManager), rm.put_void())) && rm) {
            int sysRadioEnabled = 1, possible = 0, reason = 0;
            if (SUCCEEDED(rm->GetSystemRadioState(&sysRadioEnabled, &possible, &reason))) {
                airplaneOn = (sysRadioEnabled == 0);
                resolved = true;
            }
        }
    } catch (...) {
    }
    if (SUCCEEDED(hrCo)) CoUninitialize();
    if (resolved) {
        return airplaneOn;
    }

    DWORD val = 0;
    DWORD cb = sizeof(val);
    const LONG rc = RegGetValueW(
        HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Control\\RadioManagement\\SystemRadioState",
        L"",
        RRF_RT_REG_DWORD,
        nullptr,
        &val,
        &cb);
    return (rc == ERROR_SUCCESS && val != 0);
}

bool ClientSysUiBridge::SetWindowsAirplaneMode(bool airplaneOn) noexcept {
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    try {
        winrt::com_ptr<IClientRadioManager> rm;
        if (SUCCEEDED(CoCreateInstance(CLSID_ClientRadioManagementAPI, nullptr,
                                       CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                                       __uuidof(IClientRadioManager), rm.put_void())) && rm) {
            ok = SUCCEEDED(rm->SetSystemRadioState(airplaneOn ? 0 : 1));
        }
    } catch (...) {
    }
    if (SUCCEEDED(hrCo)) CoUninitialize();
    return ok;
}

bool ClientSysUiBridge::QueryWindowsWifiEnabled(bool& hasWifiRadio) noexcept {
    hasWifiRadio = false;
    bool on = false;
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    try {
        using namespace winrt::Windows::Devices::Radios;
        auto radios = AwaitWinrtPump(Radio::GetRadiosAsync());
        for (const auto& r : radios) {
            if (r.Kind() == RadioKind::WiFi) {
                hasWifiRadio = true;
                if (r.State() == RadioState::On) {
                    on = true;
                    break;
                }
            }
        }
    } catch (...) {
    }
    if (SUCCEEDED(hrCo)) CoUninitialize();
    return on;
}

bool ClientSysUiBridge::SetWindowsWifiEnabled(bool enabled) noexcept {
    bool ok = false;
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    try {
        using namespace winrt::Windows::Devices::Radios;
        if (Radio::RequestAccessAsync().get() == RadioAccessStatus::Allowed) {
            auto radios = Radio::GetRadiosAsync().get();
            for (const auto& r : radios) {
                if (r.Kind() == RadioKind::WiFi) {
                    if (r.SetStateAsync(enabled ? RadioState::On : RadioState::Off).get() ==
                        RadioAccessStatus::Allowed) {
                        ok = true;
                    }
                }
            }
        }
    } catch (...) {
    }
    if (SUCCEEDED(hrCo)) CoUninitialize();
    return ok;
}

bool ClientSysUiBridge::QueryWindowsScreenReader() noexcept {
    BOOL srActive = FALSE;
    if (SystemParametersInfoW(SPI_GETSCREENREADER, 0, &srActive, 0) && srActive != FALSE) {
        return true;
    }
    DWORD running = 0;
    DWORD cb = sizeof(running);
    const LONG rc = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Narrator\\NoRoam",
        L"RunningState",
        RRF_RT_REG_DWORD,
        nullptr,
        &running,
        &cb);
    return (rc == ERROR_SUCCESS && running != 0);
}

bool ClientSysUiBridge::EnsureTolkLoaded() noexcept {
    std::lock_guard lock(tolkMutex_);
    if (!tolk_) {
        tolk_ = std::make_unique<TolkApi>();
    }
    if (tolk_->loaded) {
        return true;
    }
    if (!tolk_->module) {
        const std::filesystem::path dir = ModuleDirectory();
        std::vector<std::filesystem::path> candidates;
        if (!dir.empty()) {
            candidates.push_back(dir / L"Tolk.dll");
            candidates.push_back(dir / L"Tolk" / L"Tolk.dll");
            candidates.push_back(dir / L"tools" / L"Tolk.dll");
        }
        candidates.push_back(std::filesystem::path(L"Tolk.dll"));
        for (auto const& candidate : candidates) {
            HMODULE module = LoadLibraryExW(candidate.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            if (!module) {
                module = LoadLibraryW(candidate.c_str());
            }
            if (module) {
                tolk_->module = module;
                LogClientMessage(L"ClientSysUiBridge: Tolk loaded from '%ls'", candidate.c_str());
                break;
            }
        }
        if (!tolk_->module) {
            LogClientMessage(L"ClientSysUiBridge: Tolk.dll not found next to WsaClient.exe; "
                             L"Android TTS utterances stay silent");
            return false;
        }
        // C4191 (unsafe FARPROC -> typed pointer) is unavoidable with GetProcAddress; the
        // signatures below match Tolk.h, so silence it locally instead of project-wide.
#pragma warning(push)
#pragma warning(disable : 4191)
        tolk_->load = reinterpret_cast<TolkApi::LoadFn>(GetProcAddress(tolk_->module, "Tolk_Load"));
        tolk_->unload = reinterpret_cast<TolkApi::UnloadFn>(GetProcAddress(tolk_->module, "Tolk_Unload"));
        tolk_->output = reinterpret_cast<TolkApi::OutputFn>(GetProcAddress(tolk_->module, "Tolk_Output"));
        tolk_->silence = reinterpret_cast<TolkApi::SilenceFn>(GetProcAddress(tolk_->module, "Tolk_Silence"));
        tolk_->trySapi = reinterpret_cast<TolkApi::TrySapiFn>(GetProcAddress(tolk_->module, "Tolk_TrySAPI"));
        tolk_->detect = reinterpret_cast<TolkApi::DetectFn>(GetProcAddress(tolk_->module, "Tolk_DetectScreenReader"));
#pragma warning(pop)
        if (!tolk_->load || !tolk_->output) {
            LogClientMessage(L"ClientSysUiBridge: Tolk.dll is missing its exports, ignoring it");
            FreeLibrary(tolk_->module);
            tolk_->module = nullptr;
            return false;
        }
    }
    tolk_->load();
    if (tolk_->trySapi) {
        tolk_->trySapi(true);
    }
    tolk_->loaded = true;
    if (tolk_->detect) {
        const wchar_t* active = tolk_->detect();
        LogClientMessage(L"ClientSysUiBridge: Tolk speaks through '%ls'", active ? active : L"SAPI");
    }
    return true;
}

void ClientSysUiBridge::SpeakWithTolk(std::wstring const& text, bool interrupt) noexcept {
    if (text.empty()) {
        return;
    }
    if (!EnsureTolkLoaded()) {
        return;
    }
    std::lock_guard lock(tolkMutex_);
    if (!tolk_ || !tolk_->loaded || !tolk_->output) {
        return;
    }
    tolk_->output(text.c_str(), interrupt);
}

void ClientSysUiBridge::SilenceTolk() noexcept {
    std::lock_guard lock(tolkMutex_);
    if (tolk_ && tolk_->loaded && tolk_->silence) {
        tolk_->silence();
    }
}

void ClientSysUiBridge::UnloadTolk() noexcept {
    std::lock_guard lock(tolkMutex_);
    if (!tolk_) {
        return;
    }
    if (tolk_->loaded && tolk_->unload) {
        tolk_->unload();
    }
    if (tolk_->module) {
        FreeLibrary(tolk_->module);
    }
    tolk_.reset();
}

void ClientSysUiBridge::HandleTtsSay(std::string const& line) noexcept {
    // Protocol: "TTS_SAY <base64(utf-8 text)> [locale-tag]"
    constexpr std::size_t kPrefix = 8; // strlen("TTS_SAY ")
    if (line.size() <= kPrefix) {
        return;
    }
    const std::size_t space = line.find(' ', kPrefix);
    const std::string payload = line.substr(kPrefix, space == std::string::npos ? std::string::npos : space - kPrefix);
    std::string utf8;
    if (!DecodeBase64(payload, utf8)) {
        LogClientMessage(L"ClientSysUiBridge: TTS_SAY dropped (bad base64)");
        return;
    }
    std::wstring text = Utf8ToWide(utf8);
    if (text.empty()) {
        return;
    }
    // Queue, do not interrupt: TalkBack sends TTS_STOP when the user moves on.
    SpeakWithTolk(text, false);
    LogClientMessage(L"ClientSysUiBridge: TTS_SAY chars=%zu", text.size());
}

void ClientSysUiBridge::HotkeyLoop() noexcept {
    hotkeyThreadId_.store(GetCurrentThreadId(), std::memory_order_release);
    constexpr int kHotkeyId = 0x4F57; // 'OW'
    // Windows Subsystem for Android parity: Win + Ctrl + T toggles the Android screen reader.
    if (!RegisterHotKey(nullptr, kHotkeyId, static_cast<UINT>(MOD_WIN | MOD_CONTROL | MOD_NOREPEAT),
                        static_cast<UINT>('T'))) {
        LogClientMessage(L"ClientSysUiBridge: Win+Ctrl+T hotkey unavailable (error %lu)", GetLastError());
        hotkeyThreadId_.store(0, std::memory_order_release);
        return;
    }
    LogClientMessage(L"ClientSysUiBridge: Win+Ctrl+T toggles the Android screen reader");

    MSG msg{};
    while (!stop_.load(std::memory_order_acquire) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_HOTKEY && msg.wParam == static_cast<WPARAM>(kHotkeyId)) {
            const bool next = !ReadSharedBoolSetting(kKeyScreenReader, false);
            WriteSharedBoolSetting(kKeyScreenReader, next);
            SendCommand(next ? "SCREEN_READER 1" : "SCREEN_READER 0");
            LogClientMessage(L"ClientSysUiBridge: hotkey -> Android screen reader %d", next ? 1 : 0);
        }
    }
    UnregisterHotKey(nullptr, kHotkeyId);
    hotkeyThreadId_.store(0, std::memory_order_release);
}

void ClientSysUiBridge::Start(
    std::function<HWND()> getOwnerHwnd,
    std::function<void(std::function<void()>)> postUi) noexcept {
    getOwnerHwnd_ = std::move(getOwnerHwnd);
    postUi_ = std::move(postUi);
    if (workerThread_.joinable()) {
        return;
    }
    stop_.store(false, std::memory_order_release);
    if (stopEvent_) {
        ResetEvent(stopEvent_);
    }
    workerThread_ = std::thread(&ClientSysUiBridge::WorkerLoop, this);
    watcherThread_ = std::thread(&ClientSysUiBridge::WatcherLoop, this);
    hotkeyThread_ = std::thread(&ClientSysUiBridge::HotkeyLoop, this);
    LogClientMessage(L"ClientSysUiBridge: started persistent MSIX SystemUI bridge inside WsaClient");
}

void ClientSysUiBridge::Stop() noexcept {
    stop_.store(true, std::memory_order_release);
    if (stopEvent_) {
        SetEvent(stopEvent_);
    }
    if (workerThread_.joinable()) {
        workerThread_.join();
    }
    if (watcherThread_.joinable()) {
        watcherThread_.join();
    }
    if (hotkeyThread_.joinable()) {
        const unsigned long tid = hotkeyThreadId_.load(std::memory_order_acquire);
        if (tid != 0) {
            PostThreadMessageW(tid, WM_QUIT, 0, 0);
        }
        hotkeyThread_.join();
    }
    UnloadTolk();
}

void ClientSysUiBridge::NotifyTheme(bool darkMode, uint8_t r, uint8_t g, uint8_t b) noexcept {
    wchar_t hexBuf[16]{};
    swprintf_s(hexBuf, L"%02X%02X%02X", static_cast<unsigned>(r), static_cast<unsigned>(g), static_cast<unsigned>(b));
    bool shouldSend = false;
    {
        std::lock_guard lock(stateMutex_);
        pendingHex_ = hexBuf;
        pendingDark_ = darkMode;
        hasPendingTheme_ = true;
        if (connected_ && (!hasSyncedThemeInSession_ || lastSyncedThemeHex_ != pendingHex_ || lastSyncedThemeDark_ != darkMode)) {
            shouldSend = true;
        }
    }
    if (shouldSend) {
        if (SendCommand("THEME " + WideToUtf8(hexBuf) + " " + (darkMode ? "dark" : "light"))) {
            std::lock_guard lock(stateMutex_);
            hasSyncedThemeInSession_ = true;
            lastSyncedThemeHex_ = hexBuf;
            lastSyncedThemeDark_ = darkMode;
        }
    }
}

bool ClientSysUiBridge::SendCommand(const std::string& cmd) noexcept {
    std::lock_guard lock(sockMutex_);
    const SOCKET s = static_cast<SOCKET>(activeSock_);
    if (s == INVALID_SOCKET) {
        return false;
    }
    return SendAllRaw(s, cmd + "\n");
}

void ClientSysUiBridge::InitSmtcOnWorker() noexcept {
    smtc_ = std::make_unique<SmtcState>();
    const std::wstring proxyPath = ResolveMediaProxyExePath();
    LogClientMessage(L"ClientSysUiBridge: Per-app MediaProxy SMTC bridge ready (exe='%ls')",
        proxyPath.empty() ? L"MISSING" : proxyPath.c_str());
}

void ClientSysUiBridge::ClearSmtcOnWorker() noexcept {
    if (!smtc_) {
        return;
    }
    HANDLE hProc = nullptr;
    HANDLE hIn = nullptr;
    HANDLE hOut = nullptr;
    std::thread oldReader;
    {
        std::lock_guard lock(smtc_->mutex);
        hIn = smtc_->hStdinWrite;
        smtc_->hStdinWrite = nullptr;
        hOut = smtc_->hStdoutRead;
        smtc_->hStdoutRead = nullptr;
        hProc = smtc_->hProcess;
        smtc_->hProcess = nullptr;
        smtc_->activeAumid.clear();
        oldReader = std::move(smtc_->readerThread);
    }
    if (hIn) {
        const char quitCmd[] = "QUIT\n";
        DWORD written = 0;
        WriteFile(hIn, quitCmd, static_cast<DWORD>(sizeof(quitCmd) - 1), &written, nullptr);
        CloseHandle(hIn);
    }
    if (hProc) {
        if (WaitForSingleObject(hProc, 400) == WAIT_TIMEOUT) {
            TerminateProcess(hProc, 0);
        }
        CloseHandle(hProc);
    }
    if (hOut) {
        CloseHandle(hOut);
    }
    if (oldReader.joinable()) {
        oldReader.join();
    }
}

void ClientSysUiBridge::UpdateSmtcJsonOnWorker(const std::string& rawMediaJson) noexcept {
    if (!smtc_) {
        return;
    }
    try {
        using namespace winrt::Windows::Data::Json;
        JsonObject obj = JsonObject::Parse(Utf8ToWide(rawMediaJson));
        const std::wstring pkg(obj.GetNamedString(L"pkg", L"").c_str());
        const std::wstring title(obj.GetNamedString(L"title", L"").c_str());
        if (pkg.empty() && title.empty()) {
            ClearSmtcOnWorker();
            return;
        }

        const std::wstring targetAumid = ResolveMediaProxyAumid(pkg);
        bool needSpawn = false;
        {
            std::lock_guard lock(smtc_->mutex);
            if (!smtc_->hProcess || smtc_->activeAumid != targetAumid ||
                WaitForSingleObject(smtc_->hProcess, 0) != WAIT_TIMEOUT) {
                needSpawn = true;
            }
        }

        if (needSpawn) {
            ClearSmtcOnWorker();
            const std::wstring proxyExe = ResolveMediaProxyExePath();
            if (proxyExe.empty()) {
                LogClientMessage(L"ClientSysUiBridge: OpenWsaMediaProxy.exe not found next to WsaClient.exe");
                return;
            }

            SECURITY_ATTRIBUTES sa{};
            sa.nLength = sizeof(sa);
            sa.bInheritHandle = TRUE;

            HANDLE childInRead = nullptr, parentInWrite = nullptr;
            HANDLE parentOutRead = nullptr, childOutWrite = nullptr;
            if (!CreatePipe(&childInRead, &parentInWrite, &sa, 0) ||
                !CreatePipe(&parentOutRead, &childOutWrite, &sa, 0)) {
                if (childInRead) CloseHandle(childInRead);
                if (parentInWrite) CloseHandle(parentInWrite);
                if (parentOutRead) CloseHandle(parentOutRead);
                if (childOutWrite) CloseHandle(childOutWrite);
                return;
            }
            SetHandleInformation(parentInWrite, HANDLE_FLAG_INHERIT, 0);
            SetHandleInformation(parentOutRead, HANDLE_FLAG_INHERIT, 0);

            STARTUPINFOEXW si{};
            si.StartupInfo.cb = sizeof(si);
            si.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
            si.StartupInfo.wShowWindow = SW_HIDE;
            si.StartupInfo.hStdInput = childInRead;
            si.StartupInfo.hStdOutput = childOutWrite;
            si.StartupInfo.hStdError = childOutWrite;

            SIZE_T attrSize = 0;
            InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
            std::vector<uint8_t> attrBuf(attrSize, 0);
            bool hasAttrList = false;
            DWORD breakawayPolicy = PROCESS_CREATION_DESKTOP_APP_BREAKAWAY_ENABLE_PROCESS_TREE;
            if (attrSize > 0) {
                si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
                if (InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &attrSize)) {
                    if (UpdateProcThreadAttribute(
                            si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_DESKTOP_APP_POLICY,
                            &breakawayPolicy, sizeof(breakawayPolicy), nullptr, nullptr)) {
                        hasAttrList = true;
                    } else {
                        DeleteProcThreadAttributeList(si.lpAttributeList);
                        si.lpAttributeList = nullptr;
                    }
                } else {
                    si.lpAttributeList = nullptr;
                }
            }

            std::wstring cmdLine = L"\"" + proxyExe + L"\" --aumid \"" + targetAumid + L"\"";
            PROCESS_INFORMATION pi{};
            const DWORD createFlags = CREATE_NO_WINDOW | (hasAttrList ? EXTENDED_STARTUPINFO_PRESENT : 0u);
            BOOL ok = CreateProcessW(
                proxyExe.c_str(),
                cmdLine.data(),
                nullptr,
                nullptr,
                TRUE,
                createFlags,
                nullptr,
                nullptr,
                &si.StartupInfo,
                &pi);
            if (!ok && hasAttrList) {
                // Retry without extended attribute if OS policy rejects breakaway attribute
                ok = CreateProcessW(
                    proxyExe.c_str(),
                    cmdLine.data(),
                    nullptr,
                    nullptr,
                    TRUE,
                    CREATE_NO_WINDOW,
                    nullptr,
                    nullptr,
                    &si.StartupInfo,
                    &pi);
            }
            if (hasAttrList && si.lpAttributeList) {
                DeleteProcThreadAttributeList(si.lpAttributeList);
            }
            CloseHandle(childInRead);
            CloseHandle(childOutWrite);

            if (!ok) {
                LogClientMessage(L"ClientSysUiBridge: failed to spawn OpenWsaMediaProxy.exe err=%lu", GetLastError());
                CloseHandle(parentInWrite);
                CloseHandle(parentOutRead);
                return;
            }
            CloseHandle(pi.hThread);

            {
                std::lock_guard lock(smtc_->mutex);
                smtc_->hProcess = pi.hProcess;
                smtc_->hStdinWrite = parentInWrite;
                smtc_->hStdoutRead = parentOutRead;
                smtc_->activeAumid = targetAumid;
                smtc_->readerThread = std::thread([this, hRead = parentOutRead]() {
                    std::string buf;
                    char chunk[1024];
                    DWORD n = 0;
                    while (ReadFile(hRead, chunk, sizeof(chunk), &n, nullptr) && n > 0) {
                        buf.append(chunk, n);
                        size_t nl = 0;
                        while ((nl = buf.find('\n')) != std::string::npos) {
                            std::string line = buf.substr(0, nl);
                            if (!line.empty() && line.back() == '\r') {
                                line.pop_back();
                            }
                            buf.erase(0, nl + 1);
                            if (line.rfind("CMD ", 0) == 0) {
                                SendCommand("MEDIA_CMD " + line.substr(4));
                            } else if (line.rfind("LOG ", 0) == 0) {
                                LogClientMessage(L"ClientSysUiBridge: MediaProxy %hs", line.c_str() + 4);
                            }
                        }
                    }
                });
            }
            LogClientMessage(L"ClientSysUiBridge: spawned OpenWsaMediaProxy (pid=%lu aumid='%ls' pkg='%ls')",
                pi.dwProcessId, targetAumid.c_str(), pkg.c_str());
        }

        // Attach local cached app icon path as fallback Thumbnail when video provides no cover artwork
        const std::wstring iconPath = ResolveAppIconFilePath(pkg);
        if (!iconPath.empty()) {
            obj.Insert(L"iconPath", JsonValue::CreateStringValue(iconPath));
        }

        const std::string payload = "UPDATE " + WideToUtf8(std::wstring(obj.Stringify().c_str())) + "\n";
        std::lock_guard lock(smtc_->mutex);
        if (smtc_->hStdinWrite) {
            DWORD written = 0;
            WriteFile(smtc_->hStdinWrite, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
        }
    } catch (...) {
    }
}

void ClientSysUiBridge::ShutdownSmtcOnWorker() noexcept {
    ClearSmtcOnWorker();
    smtc_.reset();
}

void ClientSysUiBridge::InitWindowsAudioOnWorker() noexcept {
    auto state = std::make_unique<AudioBridgeState>();
    try {
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       IID_PPV_ARGS(state->enumerator.put()))) && state->enumerator) {
            state->devNotify = new ClientAudioDeviceNotification([this]() {
                audioRebindNeeded_.store(true, std::memory_order_release);
            });
            state->enumerator->RegisterEndpointNotificationCallback(state->devNotify);
        }
    } catch (...) {
    }
    audio_ = std::move(state);
    RebindWindowsAudioEndpoint();
}

void ClientSysUiBridge::RebindWindowsAudioEndpoint() noexcept {
    if (!audio_) {
        return;
    }
    int curPct = -1;
    bool curMuted = false;
    {
        std::lock_guard lock(audio_->mutex);
        try {
            if (audio_->endpointVol && audio_->volCallback) {
                audio_->endpointVol->UnregisterControlChangeNotify(audio_->volCallback);
            }
        } catch (...) {
        }
        if (audio_->volCallback) {
            audio_->volCallback->Release();
            audio_->volCallback = nullptr;
        }
        audio_->endpointVol = nullptr;
        audio_->device = nullptr;

        try {
            if (audio_->enumerator &&
                SUCCEEDED(audio_->enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, audio_->device.put())) &&
                audio_->device) {
                if (SUCCEEDED(audio_->device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                                       audio_->endpointVol.put_void())) &&
                    audio_->endpointVol) {
                    float scalar = 1.0f;
                    BOOL muted = FALSE;
                    if (SUCCEEDED(audio_->endpointVol->GetMasterVolumeLevelScalar(&scalar)) &&
                        SUCCEEDED(audio_->endpointVol->GetMute(&muted))) {
                        curPct = (std::clamp)(static_cast<int>(std::lround(scalar * 100.0f)), 0, 100);
                        curMuted = (muted != FALSE);
                    }
                    audio_->volCallback = new ClientEndpointVolumeCallback([this](int pct, bool mutedNow) {
                        OnWindowsMasterVolumeChanged(pct, mutedNow);
                    });
                    audio_->endpointVol->RegisterControlChangeNotify(audio_->volCallback);
                    LogClientMessage(L"ClientSysUiBridge: bound Windows Master Volume endpoint (vol=%d%% muted=%d)",
                        curPct, curMuted ? 1 : 0);
                }
            }
        } catch (...) {
        }
    }
    if (curPct >= 0) {
        bool isConn = false;
        {
            std::lock_guard lock(stateMutex_);
            isConn = connected_;
        }
        if (isConn) {
            OnWindowsMasterVolumeChanged(curPct, curMuted);
        }
    }
}

void ClientSysUiBridge::ShutdownWindowsAudioOnWorker() noexcept {
    if (!audio_) {
        return;
    }
    {
        std::lock_guard lock(audio_->mutex);
        try {
            if (audio_->endpointVol && audio_->volCallback) {
                audio_->endpointVol->UnregisterControlChangeNotify(audio_->volCallback);
            }
        } catch (...) {
        }
        if (audio_->volCallback) {
            audio_->volCallback->Release();
            audio_->volCallback = nullptr;
        }
        try {
            if (audio_->enumerator && audio_->devNotify) {
                audio_->enumerator->UnregisterEndpointNotificationCallback(audio_->devNotify);
            }
        } catch (...) {
        }
        if (audio_->devNotify) {
            audio_->devNotify->Release();
            audio_->devNotify = nullptr;
        }
        audio_->endpointVol = nullptr;
        audio_->device = nullptr;
        audio_->enumerator = nullptr;
    }
    audio_.reset();
}

bool ClientSysUiBridge::QueryWindowsMasterVolume(int& outPct, bool& outMuted) noexcept {
    if (!audio_) {
        return false;
    }
    std::lock_guard lock(audio_->mutex);
    if (!audio_->endpointVol) {
        return false;
    }
    float scalar = 1.0f;
    BOOL muted = FALSE;
    if (SUCCEEDED(audio_->endpointVol->GetMasterVolumeLevelScalar(&scalar)) &&
        SUCCEEDED(audio_->endpointVol->GetMute(&muted))) {
        outPct = (std::clamp)(static_cast<int>(std::lround(scalar * 100.0f)), 0, 100);
        outMuted = (muted != FALSE);
        return true;
    }
    return false;
}

void ClientSysUiBridge::ApplyWindowsMasterVolume(int percent, bool muted) noexcept {
    if (!audio_) {
        return;
    }
    const int clamped = (std::clamp)(percent, 0, 100);
    const uint64_t now = GetTickCount64();
    const uint64_t lastPush = lastHostVolPushMs_.load(std::memory_order_acquire);
    if (now - lastPush < 350ULL &&
        std::abs(clamped - lastHostVolPct_.load(std::memory_order_acquire)) <= 1 &&
        muted == lastHostVolMuted_.load(std::memory_order_acquire)) {
        return;
    }
    const float scalar = static_cast<float>(clamped) / 100.0f;
    std::lock_guard lock(audio_->mutex);
    try {
        if (audio_->endpointVol) {
            audio_->endpointVol->SetMasterVolumeLevelScalar(scalar, &kOpenWsaClientVolEventGuid);
            audio_->endpointVol->SetMute(muted ? TRUE : FALSE, &kOpenWsaClientVolEventGuid);
            LogClientMessage(L"ClientSysUiBridge: Android -> Windows Master Volume %d%% muted=%d",
                clamped, muted ? 1 : 0);
        }
    } catch (...) {
    }
}

void ClientSysUiBridge::OnWindowsMasterVolumeChanged(int percent, bool muted) noexcept {
    const int clamped = (std::clamp)(percent, 0, 100);
    lastHostVolPct_.store(clamped, std::memory_order_release);
    lastHostVolMuted_.store(muted, std::memory_order_release);
    lastHostVolPushMs_.store(GetTickCount64(), std::memory_order_release);
    bool isConn = false;
    {
        std::lock_guard lock(stateMutex_);
        isConn = connected_;
    }
    if (isConn) {
        SendCommand("VOL " + std::to_string(clamped) + " " + (muted ? "1" : "0"));
    }
}

void ClientSysUiBridge::TriggerWindowsHelloForAuthReq(
    int64_t reqId,
    const std::wstring& title,
    const std::wstring& subtitle,
    const std::wstring& pkg) noexcept {
    std::thread([this, reqId, title, subtitle, pkg]() {
        std::wstring msg = title.empty() ? openwsa::i18n::Tr(L"OpenWsa 生物识别验证") : title;
        if (!subtitle.empty()) {
            msg += L"\n" + subtitle;
        } else if (!pkg.empty()) {
            msg += L" (" + pkg + L")";
        }
        HWND owner = getOwnerHwnd_ ? getOwnerHwnd_() : nullptr;
        const bool ok = PromptWindowsHello(owner, msg);
        SendCommand("AUTH_RES " + std::to_string(reqId) + (ok ? " ok" : " cancel"));
    }).detach();
}

void ClientSysUiBridge::HandleIncomingLine(const std::string& line) noexcept {
    if (line.empty() || line == "PONG" || line == "OK SUB") {
        return;
    }

    if (line.rfind("AIRPLANE_CHANGED ", 0) == 0) {
        const bool enabled = (line.size() > 17 && line[17] == '1');
        const uint64_t now = GetTickCount64();
        if (now - lastHostAirplaneMs_.load(std::memory_order_acquire) < 1200ULL) {
            return;
        }
        lastAndroidAirplaneMs_.store(now, std::memory_order_release);
        std::thread([enabled]() { SetWindowsAirplaneMode(enabled); }).detach();
        return;
    }

    if (line.rfind("WIFI_CHANGED ", 0) == 0) {
        const bool enabled = (line.size() > 13 && line[13] == '1');
        const uint64_t now = GetTickCount64();
        if (now - lastHostWifiMs_.load(std::memory_order_acquire) < 1500ULL) {
            return;
        }
        lastAndroidWifiMs_.store(now, std::memory_order_release);
        std::thread([enabled]() { SetWindowsWifiEnabled(enabled); }).detach();
        return;
    }

    if (line.rfind("VOL ", 0) == 0) {
        int pct = 100, muted = 0;
        if (sscanf_s(line.c_str() + 4, "%d %d", &pct, &muted) >= 1) {
            ApplyWindowsMasterVolume(pct, muted != 0);
        }
        return;
    }

    if (line.rfind("MEDIA ", 0) == 0) {
        UpdateSmtcJsonOnWorker(line.substr(6));
        return;
    }

    if (line.rfind("KEYGUARD ", 0) == 0) {
        int sec = 0, lck = 0;
        unsigned long long tmo = 30000ULL;
        if (sscanf_s(line.c_str() + 9, "%d %d %llu", &sec, &lck, &tmo) >= 2) {
            if (tmo < 5000ULL || tmo >= 86400000ULL) {
                tmo = 30000ULL;
            }
            const bool secure = (sec != 0);
            const bool locked = secure && (lck != 0);
            keyguardSecure_.store(secure, std::memory_order_release);
            keyguardLocked_.store(locked, std::memory_order_release);
            screenOffTimeoutMs_.store(static_cast<uint64_t>(tmo), std::memory_order_release);
            hasKeyguardState_.store(true, std::memory_order_release);
            LogClientMessage(L"ClientSysUiBridge: KEYGUARD state secure=%d locked=%d timeoutMs=%llu",
                secure ? 1 : 0, locked ? 1 : 0, tmo);
            KeyguardStateCallback cb;
            {
                std::lock_guard lock(keyguardCbMutex_);
                cb = keyguardStateCb_;
            }
            if (cb) {
                cb(secure, locked, static_cast<uint64_t>(tmo));
            }
        }
        return;
    }

    if (line.rfind("AUTH_REQ ", 0) == 0) {
        try {
            using namespace winrt::Windows::Data::Json;
            JsonObject obj = JsonObject::Parse(Utf8ToWide(line.substr(9)));
            const int64_t reqId = static_cast<int64_t>(obj.GetNamedNumber(L"reqId", 0.0));
            const std::wstring title(obj.GetNamedString(L"title", L"").c_str());
            const std::wstring subtitle(obj.GetNamedString(L"subtitle", L"").c_str());
            const std::wstring pkg(obj.GetNamedString(L"pkg", L"").c_str());
            TriggerWindowsHelloForAuthReq(reqId, title, subtitle, pkg);
        } catch (...) {
        }
        return;
    }

    if (line.rfind("TTS_SAY ", 0) == 0) {
        HandleTtsSay(line);
        return;
    }

    if (line == "TTS_STOP") {
        SilenceTolk();
        return;
    }
}

void ClientSysUiBridge::SetKeyguardStateCallback(KeyguardStateCallback cb) noexcept {
    std::lock_guard lock(keyguardCbMutex_);
    keyguardStateCb_ = std::move(cb);
}

void ClientSysUiBridge::RefreshKeyguardStatus() noexcept {
    SendCommand("KEYGUARD_STATUS");
}

void ClientSysUiBridge::RequestShowKeyguard() noexcept {
    SendCommand("SHOW_KEYGUARD");
}

void ClientSysUiBridge::RequestKeyguardLockAndShow() noexcept {
    keyguardLocked_.store(true, std::memory_order_release);
    SendCommand("LOCK_NOW");
}

void ClientSysUiBridge::SendKeyguardPointer(int action, float normX, float normY) noexcept {
    const float cx = (std::clamp)(normX, 0.0f, 1.0f);
    const float cy = (std::clamp)(normY, 0.0f, 1.0f);
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "KG_PTR %d %.5f %.5f", action, static_cast<double>(cx), static_cast<double>(cy));
    SendCommand(buf);
}

void ClientSysUiBridge::SendKeyguardKey(uint32_t vk, uint32_t codepoint) noexcept {
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "KG_KEY %u %u", static_cast<unsigned>(vk), static_cast<unsigned>(codepoint));
    SendCommand(buf);
}

bool ClientSysUiBridge::IsAppBackgroundLocked(const std::string& packageName) noexcept {
    if (!IsValidAndroidPkgName(packageName)) {
        return false;
    }
    const auto pkgs = LoadLockedPackagesFromSettings();
    return pkgs.find(packageName) != pkgs.end();
}

void ClientSysUiBridge::SetAppBackgroundLock(const std::string& packageName, bool locked) noexcept {
    if (!IsValidAndroidPkgName(packageName)) {
        return;
    }
    bool isConn = false;
    {
        std::lock_guard lock(stateMutex_);
        if (lockedPackages_.empty()) {
            lockedPackages_ = LoadLockedPackagesFromSettings();
        }
        if (locked) {
            lockedPackages_.insert(packageName);
            if (pendingReclaimPkg_ == packageName) {
                pendingReclaimPkg_.clear();
                pendingReclaimDueMs_ = 0;
            }
        } else {
            lockedPackages_.erase(packageName);
        }
        SaveLockedPackagesToSettings(lockedPackages_);
        isConn = connected_;
    }
    LogClientMessage(L"ClientSysUiBridge: AppBackgroundLock pkg='%hs' locked=%d conn=%d",
        packageName.c_str(), locked ? 1 : 0, isConn ? 1 : 0);
    if (isConn) {
        SendCommand("LOCK_APP " + packageName + (locked ? " 1" : " 0"));
    }
}

void ClientSysUiBridge::RequestMemoryReclaim(const std::string& packageName) noexcept {
    bool isConn = false;
    {
        std::lock_guard lock(stateMutex_);
        isConn = connected_;
        if (!packageName.empty() && lockedPackages_.find(packageName) != lockedPackages_.end()) {
            return;
        }
    }
    if (!isConn) {
        return;
    }
    if (packageName.empty()) {
        SendCommand("RECLAIM_MEM");
    } else if (IsValidAndroidPkgName(packageName)) {
        SendCommand("RECLAIM_MEM " + packageName);
    }
}

bool ClientSysUiBridge::HasAnyLockedApps() noexcept {
    {
        std::lock_guard lock(stateMutex_);
        if (!lockedPackages_.empty()) {
            return true;
        }
    }
    return !LoadLockedPackagesFromSettings().empty();
}

bool ClientSysUiBridge::HasActiveMediaSession() noexcept {
    if (!smtc_) {
        return false;
    }
    std::lock_guard lock(smtc_->mutex);
    return smtc_->hProcess != nullptr && WaitForSingleObject(smtc_->hProcess, 0) == WAIT_TIMEOUT;
}

void ClientSysUiBridge::NotifyWindowMinimized(const std::string& packageName) noexcept {
    if (!IsValidAndroidPkgName(packageName)) {
        return;
    }
    std::lock_guard lock(stateMutex_);
    if (lockedPackages_.find(packageName) != lockedPackages_.end()) {
        return; // Locked apps are never trimmed/frozen on minimize!
    }
    pendingReclaimPkg_ = packageName;
    // 60-second desktop grace period: quick window switches never flush caches; truly parked
    // unlocked background apps gently trim graphics/UI caches after 1 minute.
    pendingReclaimDueMs_ = GetTickCount64() + 60000ULL;
}

void ClientSysUiBridge::NotifyWindowRestored(const std::string& packageName) noexcept {
    if (packageName.empty()) {
        return;
    }
    std::lock_guard lock(stateMutex_);
    if (pendingReclaimPkg_ == packageName) {
        pendingReclaimPkg_.clear();
        pendingReclaimDueMs_ = 0;
    }
}

void ClientSysUiBridge::WatcherLoop() noexcept {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    HKEY hAirKey = nullptr;
    RegOpenKeyExW(
        HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Control\\RadioManagement\\SystemRadioState",
        0, KEY_NOTIFY | KEY_QUERY_VALUE, &hAirKey);

    HKEY hNarKey = nullptr;
    RegOpenKeyExW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Narrator\\NoRoam",
        0, KEY_NOTIFY | KEY_QUERY_VALUE, &hNarKey);

    HANDLE airEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE narEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    bool lastAir = QueryWindowsAirplaneMode();
    bool hasWifi = false;
    bool lastWifi = QueryWindowsWifiEnabled(hasWifi);
    bool lastSr = QueryWindowsScreenReader();
    WriteSharedBoolSetting(kKeyScreenReader, lastSr);
    std::string lastLocale = QueryWindowsLocaleTag();
    bool wasLocSyncOn = false;
    bool locAccessChecked = false;
    bool locAccessAllowed = false;
    uint64_t lastLocPollMs = 0;
    uint64_t lastLocDeniedMs = 0;

    while (!stop_.load(std::memory_order_acquire)) {
        if (hAirKey && airEvt) {
            ResetEvent(airEvt);
            RegNotifyChangeKeyValue(hAirKey, FALSE, REG_NOTIFY_CHANGE_LAST_SET, airEvt, TRUE);
        }
        if (hNarKey && narEvt) {
            ResetEvent(narEvt);
            RegNotifyChangeKeyValue(hNarKey, FALSE, REG_NOTIFY_CHANGE_LAST_SET, narEvt, TRUE);
        }

        HANDLE waits[3]{stopEvent_};
        DWORD waitCount = 1u;
        if (hAirKey && airEvt) waits[waitCount++] = airEvt;
        if (hNarKey && narEvt) waits[waitCount++] = narEvt;
        const DWORD rc = WaitForMultipleObjects(waitCount, waits, FALSE, 1000);
        if (rc == WAIT_OBJECT_0) {
            break;
        }

        bool isConn = false;
        {
            std::lock_guard lock(stateMutex_);
            isConn = connected_;
        }

        const bool curAir = QueryWindowsAirplaneMode();
        if (curAir != lastAir) {
            lastAir = curAir;
            const uint64_t now = GetTickCount64();
            if (now - lastAndroidAirplaneMs_.load(std::memory_order_acquire) >= 1200ULL) {
                lastHostAirplaneMs_.store(now, std::memory_order_release);
                if (isConn) {
                    SendCommand(curAir ? "AIRPLANE 1" : "AIRPLANE 0");
                }
            }
        }

        bool curHasWifi = false;
        const bool curWifi = QueryWindowsWifiEnabled(curHasWifi);
        if (curHasWifi && (!hasWifi || curWifi != lastWifi)) {
            hasWifi = true;
            lastWifi = curWifi;
            const uint64_t now = GetTickCount64();
            if (now - lastAndroidWifiMs_.load(std::memory_order_acquire) >= 1500ULL) {
                lastHostWifiMs_.store(now, std::memory_order_release);
                if (isConn) {
                    SendCommand(curWifi ? "WIFI 1" : "WIFI 0");
                }
            }
        }

        const bool curSr = QueryWindowsScreenReader();
        if (curSr != lastSr) {
            lastSr = curSr;
            WriteSharedBoolSetting(kKeyScreenReader, curSr);
            if (isConn) {
                SendCommand(curSr ? "SCREEN_READER 1" : "SCREEN_READER 0");
            }
        }

        const std::string curLocale = QueryWindowsLocaleTag();
        if (!curLocale.empty() && curLocale != lastLocale) {
            lastLocale = curLocale;
            if (isConn) {
                SendCommand("LOCALE " + curLocale);
                LogClientMessage(L"ClientSysUiBridge: Windows UI locale changed -> synced '%hs'", curLocale.c_str());
            }
        }

        // Windows -> Android Location Sync (strictly gated by user toggle, default OFF!)
        const bool locSyncOn = ReadLocationSyncEnabled();
        if (!locSyncOn) {
            if (wasLocSyncOn) {
                wasLocSyncOn = false;
                locAccessChecked = false;
                locAccessAllowed = false;
                lastLocPollMs = 0;
                if (isConn) {
                    SendCommand("LOC_OFF");
                }
                LogClientMessage(L"ClientSysUiBridge: Windows Location Sync toggled OFF");
            }
        } else if (isConn) {
            const uint64_t nowTick = GetTickCount64();
            const bool firstEnable = !wasLocSyncOn;
            if (firstEnable) {
                wasLocSyncOn = true;
                lastLocPollMs = 0;
                LogClientMessage(L"ClientSysUiBridge: Windows Location Sync toggled ON");
            }
            if (firstEnable || (nowTick - lastLocPollMs >= 5000ULL)) {
                lastLocPollMs = nowTick;
                try {
                    using namespace winrt::Windows::Devices::Geolocation;
                    if (!locAccessChecked || (!locAccessAllowed && (nowTick - lastLocDeniedMs >= 30000ULL))) {
                        auto accOp = Geolocator::RequestAccessAsync();
                        if (accOp.wait_for(std::chrono::seconds(3)) == winrt::Windows::Foundation::AsyncStatus::Completed) {
                            locAccessAllowed = (accOp.GetResults() == GeolocationAccessStatus::Allowed);
                        } else {
                            locAccessAllowed = false;
                        }
                        locAccessChecked = true;
                        if (!locAccessAllowed) {
                            lastLocDeniedMs = nowTick;
                            LogClientMessage(L"ClientSysUiBridge: Windows Location access denied/unavailable");
                        }
                    }
                    if (locAccessAllowed) {
                        Geolocator locator;
                        locator.DesiredAccuracy(PositionAccuracy::Default);
                        auto posOp = locator.GetGeopositionAsync(
                            winrt::Windows::Foundation::TimeSpan(std::chrono::seconds(5)),
                            winrt::Windows::Foundation::TimeSpan(std::chrono::seconds(4)));
                        if (posOp.wait_for(std::chrono::seconds(4)) == winrt::Windows::Foundation::AsyncStatus::Completed) {
                            auto pos = posOp.GetResults();
                            if (pos && pos.Coordinate()) {
                                auto coord = pos.Coordinate();
                                auto pt = coord.Point().Position();
                                const double lat = pt.Latitude;
                                const double lon = pt.Longitude;
                                const double alt = pt.Altitude;
                                const double acc = coord.Accuracy();
                                const double spd = coord.Speed() ? coord.Speed().Value() : 0.0;
                                const double hdg = coord.Heading() ? coord.Heading().Value() : 0.0;
                                FILETIME ft{};
                                GetSystemTimeAsFileTime(&ft);
                                ULARGE_INTEGER uli{};
                                uli.LowPart = ft.dwLowDateTime;
                                uli.HighPart = ft.dwHighDateTime;
                                const int64_t epochMs = static_cast<int64_t>((uli.QuadPart - 116444736000000000ULL) / 10000ULL);
                                char locCmd[256]{};
                                std::snprintf(
                                    locCmd, sizeof(locCmd),
                                    "LOC %.7f %.7f %.2f %.2f %.2f %.2f %lld",
                                    lat, lon, alt, acc, spd, hdg,
                                    static_cast<long long>(epochMs));
                                SendCommand(locCmd);
                            }
                        }
                    }
                } catch (...) {
                }
            }
        }

        // Smart idle / post-minimize memory reclaim (strictly skips Locked packages)
        if (isConn) {
            const uint64_t nowTick = GetTickCount64();
            std::string reclaimPkg;
            bool doSingleReclaim = false;
            bool doBootReclaim = false;
            {
                std::lock_guard lock(stateMutex_);
                if (pendingReclaimDueMs_ != 0 && nowTick >= pendingReclaimDueMs_) {
                    reclaimPkg = std::move(pendingReclaimPkg_);
                    pendingReclaimPkg_.clear();
                    pendingReclaimDueMs_ = 0;
                    if (!reclaimPkg.empty() && lockedPackages_.find(reclaimPkg) == lockedPackages_.end()) {
                        doSingleReclaim = true;
                    }
                }
                if (bootReclaimDueMs_ != 0 && nowTick >= bootReclaimDueMs_) {
                    bootReclaimDueMs_ = 0;
                    doBootReclaim = true;
                }
            }
            if (doSingleReclaim) {
                LogClientMessage(L"ClientSysUiBridge: gentle post-minimize reclaim for unlocked pkg='%hs'", reclaimPkg.c_str());
                SendCommand("RECLAIM_MEM " + reclaimPkg);
            }
            if (doBootReclaim) {
                LogClientMessage(L"ClientSysUiBridge: post-boot settle reclaim -> trimming unused background caches");
                SendCommand("RECLAIM_MEM");
            }
        }
    }

    if (narEvt) CloseHandle(narEvt);
    if (hNarKey) RegCloseKey(hNarKey);
    if (airEvt) CloseHandle(airEvt);
    if (hAirKey) RegCloseKey(hAirKey);
    winrt::uninit_apartment();
}

void ClientSysUiBridge::WorkerLoop() noexcept {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    InitSmtcOnWorker();
    InitWindowsAudioOnWorker();
    while (!stop_.load(std::memory_order_acquire)) {
        RunPipeSession();
        if (stop_.load(std::memory_order_acquire)) {
            break;
        }
        if (WaitForSingleObject(stopEvent_, 800) == WAIT_OBJECT_0) {
            break;
        }
    }
    ShutdownWindowsAudioOnWorker();
    ShutdownSmtcOnWorker();
    winrt::uninit_apartment();
}

void ClientSysUiBridge::RunPipeSession() noexcept {
    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (int tries = 0; tries < 4 && !stop_.load(std::memory_order_acquire); ++tries) {
        pipe = CreateFileW(
            openwsa::shared::kVmEventsPipeName,
            GENERIC_READ | FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED) {
            pipe = CreateFileW(
                openwsa::shared::kVmEventsPipeName,
                GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        }
        if (pipe != INVALID_HANDLE_VALUE) {
            break;
        }
        if (GetLastError() == ERROR_PIPE_BUSY) {
            WaitNamedPipeW(openwsa::shared::kVmEventsPipeName, 200);
            continue;
        }
        if (WaitForSingleObject(stopEvent_, 200) == WAIT_OBJECT_0) {
            return;
        }
    }
    if (pipe == INVALID_HANDLE_VALUE) {
        return;
    }

    DWORD mode = PIPE_READMODE_MESSAGE;
    SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);

    HANDLE pipeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    WSAEVENT sockEvent = WSACreateEvent();
    if (!pipeEvent || sockEvent == WSA_INVALID_EVENT) {
        if (pipeEvent) CloseHandle(pipeEvent);
        if (sockEvent != WSA_INVALID_EVENT) WSACloseEvent(sockEvent);
        CloseHandle(pipe);
        return;
    }

    bool vmRunning = false;
    std::string targetIp;
    SOCKET sock = INVALID_SOCKET;
    std::string sockBuf;

    auto dropSocket = [&]() {
        {
            std::lock_guard lock(sockMutex_);
            if (sock != INVALID_SOCKET) {
                WSAEventSelect(sock, sockEvent, 0);
                closesocket(sock);
                sock = INVALID_SOCKET;
                activeSock_ = static_cast<uintptr_t>(INVALID_SOCKET);
                WSAResetEvent(sockEvent);
            }
        }
        sockBuf.clear();
        {
            std::lock_guard lock(stateMutex_);
            connected_ = false;
        }
        ClearSmtcOnWorker();
    };

    openwsa::shared::VmStatePacket pkt{};
    OVERLAPPED pipeOv{};
    bool readPending = false;
    bool pipeOpen = true;

    auto issuePipeRead = [&]() -> bool {
        while (pipeOpen && !readPending) {
            ResetEvent(pipeEvent);
            pipeOv = {};
            pipeOv.hEvent = pipeEvent;
            DWORD bytesRead = 0;
            if (ReadFile(pipe, &pkt, sizeof(pkt), &bytesRead, &pipeOv)) {
                if (bytesRead == sizeof(pkt) && IsValidVmPacket(pkt)) {
                    vmRunning = (pkt.running != 0);
                    targetIp = vmRunning ? ExtractGuestIp(pkt) : std::string();
                }
                continue;
            }
            if (GetLastError() == ERROR_IO_PENDING) {
                readPending = true;
                return true;
            }
            pipeOpen = false;
            return false;
        }
        return true;
    };

    while (!stop_.load(std::memory_order_acquire)) {
        if (audioRebindNeeded_.exchange(false, std::memory_order_acq_rel)) {
            RebindWindowsAudioEndpoint();
        }
        if (!issuePipeRead()) {
            break;
        }
        if (!vmRunning) {
            if (sock != INVALID_SOCKET) {
                dropSocket();
            }
            hasKeyguardState_.store(false, std::memory_order_release);
            keyguardLocked_.store(false, std::memory_order_release);
            std::lock_guard lock(stateMutex_);
            hasSyncedThemeInSession_ = false;
            lastSyncedThemeHex_.clear();
            bootReclaimScheduledInSession_ = false;
            bootReclaimDueMs_ = 0;
        }

        if (vmRunning && !targetIp.empty() && sock == INVALID_SOCKET) {
            SOCKET s = ConnectTcpTimeout(targetIp, kSysUiTcpPort, 350);
            if (s != INVALID_SOCKET) {
                if (SendAllRaw(s, "SUB\n") && WSAEventSelect(s, sockEvent, FD_READ | FD_CLOSE) == 0) {
                    {
                        std::lock_guard lock(sockMutex_);
                        sock = s;
                        activeSock_ = static_cast<uintptr_t>(s);
                    }
                    sockBuf.clear();
                    std::wstring hex;
                    bool dark = true;
                    bool hasTheme = false;
                    bool alreadySyncedSame = false;
                    {
                        std::lock_guard lock(stateMutex_);
                        connected_ = true;
                        hex = pendingHex_;
                        dark = pendingDark_;
                        hasTheme = hasPendingTheme_;
                        alreadySyncedSame = hasSyncedThemeInSession_ && hasTheme &&
                            lastSyncedThemeHex_ == hex && lastSyncedThemeDark_ == dark;
                    }
                    LogClientMessage(L"ClientSysUiBridge: connected to OpenWsaSystemUI %hs:%u",
                        targetIp.c_str(), static_cast<unsigned>(kSysUiTcpPort));

                    if (!hasTheme || hex.empty()) {
                        QueryWindowsHostTheme(hex, dark);
                        std::lock_guard lock(stateMutex_);
                        pendingHex_ = hex;
                        pendingDark_ = dark;
                        hasPendingTheme_ = true;
                        hasTheme = true;
                        alreadySyncedSame = hasSyncedThemeInSession_ &&
                            lastSyncedThemeHex_ == hex && lastSyncedThemeDark_ == dark;
                    }
                    if (hasTheme && !hex.empty() && !alreadySyncedSame) {
                        if (SendCommand("THEME " + WideToUtf8(hex) + " " + (dark ? "dark" : "light"))) {
                            std::lock_guard lock(stateMutex_);
                            hasSyncedThemeInSession_ = true;
                            lastSyncedThemeHex_ = hex;
                            lastSyncedThemeDark_ = dark;
                        }
                        LogClientMessage(L"ClientSysUiBridge: synced Windows theme -> OpenWsaSystemUI (#%ls %ls)",
                            hex.c_str(), dark ? L"dark" : L"light");
                    }
                    const bool winAir = QueryWindowsAirplaneMode();
                    lastHostAirplaneMs_.store(GetTickCount64(), std::memory_order_release);
                    SendCommand(winAir ? "AIRPLANE 1" : "AIRPLANE 0");

                    bool hasWifi = false;
                    const bool winWifi = QueryWindowsWifiEnabled(hasWifi);
                    if (hasWifi) {
                        lastHostWifiMs_.store(GetTickCount64(), std::memory_order_release);
                        SendCommand(winWifi ? "WIFI 1" : "WIFI 0");
                    }

                    const bool winSr = QueryWindowsScreenReader();
                    SendCommand(winSr ? "SCREEN_READER 1" : "SCREEN_READER 0");

                    const std::string hostLocale = QueryWindowsLocaleTag();
                    if (!hostLocale.empty()) {
                        SendCommand("LOCALE " + hostLocale);
                        LogClientMessage(L"ClientSysUiBridge: synced Windows locale -> OpenWsaSystemUI ('%hs')", hostLocale.c_str());
                    }

                    int winVolPct = 100;
                    bool winVolMuted = false;
                    if (QueryWindowsMasterVolume(winVolPct, winVolMuted)) {
                        lastHostVolPct_.store(winVolPct, std::memory_order_release);
                        lastHostVolMuted_.store(winVolMuted, std::memory_order_release);
                        lastHostVolPushMs_.store(GetTickCount64(), std::memory_order_release);
                        SendCommand("VOL " + std::to_string(winVolPct) + " " + (winVolMuted ? "1" : "0"));
                        LogClientMessage(L"ClientSysUiBridge: synced initial Windows Master Volume -> Android (%d%% muted=%d)",
                            winVolPct, winVolMuted ? 1 : 0);
                    }

                    // Replay persisted background-locked packages to OpenWsaSystemUI & schedule one post-boot trim per VM session
                    std::vector<std::string> replayLocked;
                    {
                        std::lock_guard lock(stateMutex_);
                        lockedPackages_ = LoadLockedPackagesFromSettings();
                        replayLocked.assign(lockedPackages_.begin(), lockedPackages_.end());
                        if (!bootReclaimScheduledInSession_) {
                            bootReclaimScheduledInSession_ = true;
                            bootReclaimDueMs_ = GetTickCount64() + 25000ULL;
                        }
                    }
                    for (const auto& pkg : replayLocked) {
                        SendCommand("LOCK_APP " + pkg + " 1");
                    }
                    if (!replayLocked.empty()) {
                        LogClientMessage(L"ClientSysUiBridge: replayed %zu locked background apps", replayLocked.size());
                    }
                } else {
                    closesocket(s);
                }
            }
        }

        HANDLE waits[3]{stopEvent_};
        DWORD waitCount = 1u;
        DWORD pipeIdx = 99u, sockIdx = 99u;
        if (pipeOpen) {
            pipeIdx = waitCount;
            waits[waitCount++] = pipeEvent;
        }
        if (sock != INVALID_SOCKET) {
            sockIdx = waitCount;
            waits[waitCount++] = sockEvent;
        }

        const DWORD timeoutMs = (vmRunning && sock == INVALID_SOCKET) ? 700u : 2500u;
        const DWORD rc = MsgWaitForMultipleObjects(waitCount, waits, FALSE, timeoutMs, QS_ALLINPUT);
        if (rc == WAIT_OBJECT_0) {
            break;
        }
        if (rc == WAIT_OBJECT_0 + waitCount) {
            MSG wmsg{};
            while (PeekMessageW(&wmsg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&wmsg);
                DispatchMessageW(&wmsg);
            }
            continue;
        }

        if (pipeIdx < 99u && rc == WAIT_OBJECT_0 + pipeIdx && readPending) {
            DWORD bytesRead = 0;
            if (GetOverlappedResult(pipe, &pipeOv, &bytesRead, FALSE)) {
                readPending = false;
                if (bytesRead == sizeof(pkt) && IsValidVmPacket(pkt)) {
                    vmRunning = (pkt.running != 0);
                    targetIp = vmRunning ? ExtractGuestIp(pkt) : std::string();
                }
            } else {
                readPending = false;
                pipeOpen = false;
                break;
            }
        }

        if (sockIdx < 99u && sock != INVALID_SOCKET && WaitForSingleObject(sockEvent, 0) == WAIT_OBJECT_0) {
            WSANETWORKEVENTS netEvents{};
            WSAEnumNetworkEvents(sock, sockEvent, &netEvents);
            char chunk[2048]{};
            bool closeSock = false;
            while (true) {
                const int n = recv(sock, chunk, sizeof(chunk), 0);
                if (n > 0) {
                    sockBuf.append(chunk, static_cast<size_t>(n));
                    size_t pos = 0;
                    while ((pos = sockBuf.find('\n')) != std::string::npos) {
                        std::string line = sockBuf.substr(0, pos);
                        if (!line.empty() && line.back() == '\r') {
                            line.pop_back();
                        }
                        sockBuf.erase(0, pos + 1);
                        HandleIncomingLine(line);
                    }
                } else if (n == 0) {
                    closeSock = true;
                    break;
                } else {
                    if (WSAGetLastError() != WSAEWOULDBLOCK) {
                        closeSock = true;
                    }
                    break;
                }
            }
            if (closeSock || (netEvents.lNetworkEvents & FD_CLOSE)) {
                dropSocket();
            }
        }
    }

    if (readPending) {
        CancelIoEx(pipe, &pipeOv);
    }
    dropSocket();
    CloseHandle(pipeEvent);
    WSACloseEvent(sockEvent);
    CloseHandle(pipe);
}

} // namespace openwsa::client
