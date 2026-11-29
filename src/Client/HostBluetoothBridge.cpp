#include "HostBluetoothBridge.h"
#include "HvSocketProxy.h"
#include "VmHostSession.h"

#include <bluetoothapis.h>
#include <hvsocket.h>
#include <ws2bth.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace openwsa::client {

namespace {

std::string WideToUtf8Bt(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string JsonEscapeUtf8(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const unsigned char ch : s) {
        switch (ch) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch < 0x20u) {
                char hex[8]{};
                snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned>(ch));
                out += hex;
            } else {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    return out;
}

std::string ExtractJsonStrField(const std::string& json, const char* key) {
    const std::string needle = std::string("\"") + key + "\"";
    const size_t pos = json.find(needle);
    if (pos == std::string::npos) return {};
    size_t p = pos + needle.size();
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == ':')) ++p;
    if (p >= json.size() || json[p] != '"') return {};
    ++p;
    std::string val;
    while (p < json.size() && json[p] != '"') {
        if (json[p] == '\\' && p + 1 < json.size()) {
            ++p;
        }
        val.push_back(json[p++]);
    }
    return val;
}

uint32_t ExtractJsonUintField(const std::string& json, const char* key, uint32_t fallback) {
    const std::string needle = std::string("\"") + key + "\"";
    const size_t pos = json.find(needle);
    if (pos == std::string::npos) return fallback;
    size_t p = pos + needle.size();
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == ':')) ++p;
    if (p >= json.size() || json[p] < '0' || json[p] > '9') return fallback;
    uint32_t v = 0;
    while (p < json.size() && json[p] >= '0' && json[p] <= '9') {
        v = v * 10u + static_cast<uint32_t>(json[p] - '0');
        ++p;
    }
    return v;
}

bool ExtractJsonBoolField(const std::string& json, const char* key, bool fallback) {
    const std::string needle = std::string("\"") + key + "\"";
    const size_t pos = json.find(needle);
    if (pos == std::string::npos) return fallback;
    size_t p = pos + needle.size();
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == ':')) ++p;
    if (json.compare(p, 4, "true") == 0) return true;
    if (json.compare(p, 5, "false") == 0) return false;
    return fallback;
}

void SendAllUtf8(SOCKET sock, const std::string& data) noexcept {
    size_t sentTotal = 0;
    while (sentTotal < data.size()) {
        const int n = send(sock, data.data() + sentTotal, static_cast<int>(data.size() - sentTotal), 0);
        if (n <= 0) break;
        sentTotal += static_cast<size_t>(n);
    }
}

} // namespace

HostBluetoothBridge::~HostBluetoothBridge() {
    Stop();
    std::lock_guard<std::mutex> lock(apiMutex_);
    if (bthModule_) {
        FreeLibrary(bthModule_);
        bthModule_ = nullptr;
    }
}

bool HostBluetoothBridge::EnsureApiLoaded() const noexcept {
    std::lock_guard<std::mutex> lock(apiMutex_);
    if (bthModule_) {
        return true;
    }
    if (apiAttempted_) {
        return false;
    }
    apiAttempted_ = true;

    HMODULE mod = LoadLibraryExW(L"bthprops.cpl", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod) {
        mod = LoadLibraryW(L"bthprops.cpl");
    }
    if (!mod) {
        return false;
    }

    fnFindFirstRadio_ = reinterpret_cast<void*>(GetProcAddress(mod, "BluetoothFindFirstRadio"));
    fnFindNextRadio_ = reinterpret_cast<void*>(GetProcAddress(mod, "BluetoothFindNextRadio"));
    fnFindRadioClose_ = reinterpret_cast<void*>(GetProcAddress(mod, "BluetoothFindRadioClose"));
    fnGetRadioInfo_ = reinterpret_cast<void*>(GetProcAddress(mod, "BluetoothGetRadioInfo"));
    fnIsConnectable_ = reinterpret_cast<void*>(GetProcAddress(mod, "BluetoothIsConnectable"));
    fnIsDiscoverable_ = reinterpret_cast<void*>(GetProcAddress(mod, "BluetoothIsDiscoverable"));
    fnFindFirstDevice_ = reinterpret_cast<void*>(GetProcAddress(mod, "BluetoothFindFirstDevice"));
    fnFindNextDevice_ = reinterpret_cast<void*>(GetProcAddress(mod, "BluetoothFindNextDevice"));
    fnFindDeviceClose_ = reinterpret_cast<void*>(GetProcAddress(mod, "BluetoothFindDeviceClose"));

    if (!fnFindFirstRadio_ || !fnFindRadioClose_ || !fnGetRadioInfo_ ||
        !fnFindFirstDevice_ || !fnFindNextDevice_ || !fnFindDeviceClose_) {
        FreeLibrary(mod);
        return false;
    }
    bthModule_ = mod;
    return true;
}

std::wstring HostBluetoothBridge::FormatMacAddress(uint64_t btAddr) {
    const auto* b = reinterpret_cast<const uint8_t*>(&btAddr);
    wchar_t buf[32]{};
    swprintf_s(buf, L"%02X:%02X:%02X:%02X:%02X:%02X",
        static_cast<unsigned>(b[5]),
        static_cast<unsigned>(b[4]),
        static_cast<unsigned>(b[3]),
        static_cast<unsigned>(b[2]),
        static_cast<unsigned>(b[1]),
        static_cast<unsigned>(b[0]));
    return buf;
}

bool HostBluetoothBridge::TryParseMacAddress(const std::string& text, uint64_t& outBtAddr) noexcept {
    unsigned int oct[6]{};
    if (sscanf_s(text.c_str(), "%2x:%2x:%2x:%2x:%2x:%2x",
            &oct[5], &oct[4], &oct[3], &oct[2], &oct[1], &oct[0]) != 6 &&
        sscanf_s(text.c_str(), "%2x-%2x-%2x-%2x-%2x-%2x",
            &oct[5], &oct[4], &oct[3], &oct[2], &oct[1], &oct[0]) != 6) {
        return false;
    }
    uint64_t val = 0;
    auto* b = reinterpret_cast<uint8_t*>(&val);
    for (int i = 0; i < 6; ++i) {
        b[i] = static_cast<uint8_t>(oct[i] & 0xFFu);
    }
    outBtAddr = val;
    return true;
}

HostBluetoothSnapshot HostBluetoothBridge::QuerySnapshot(bool issueInquiry) const {
    std::lock_guard<std::mutex> queryLock(queryMutex_);
    const ULONGLONG nowMs = GetTickCount64();
    if (!issueInquiry && lastQueryTickMs_ != 0 && (nowMs - lastQueryTickMs_) < 500ull) {
        return cachedSnap_;
    }

    HostBluetoothSnapshot snap{};
    if (!EnsureApiLoaded()) {
        cachedSnap_ = snap;
        lastQueryTickMs_ = nowMs;
        return snap;
    }
    snap.apiAvailable = true;

    using FnFindFirstRadio = decltype(&BluetoothFindFirstRadio);
    using FnFindNextRadio = decltype(&BluetoothFindNextRadio);
    using FnFindRadioClose = decltype(&BluetoothFindRadioClose);
    using FnGetRadioInfo = decltype(&BluetoothGetRadioInfo);
    using FnIsConnectable = decltype(&BluetoothIsConnectable);
    using FnIsDiscoverable = decltype(&BluetoothIsDiscoverable);
    using FnFindFirstDevice = decltype(&BluetoothFindFirstDevice);
    using FnFindNextDevice = decltype(&BluetoothFindNextDevice);
    using FnFindDeviceClose = decltype(&BluetoothFindDeviceClose);

    auto pFindFirstRadio = reinterpret_cast<FnFindFirstRadio>(fnFindFirstRadio_);
    auto pFindNextRadio = reinterpret_cast<FnFindNextRadio>(fnFindNextRadio_);
    auto pFindRadioClose = reinterpret_cast<FnFindRadioClose>(fnFindRadioClose_);
    auto pGetRadioInfo = reinterpret_cast<FnGetRadioInfo>(fnGetRadioInfo_);
    auto pIsConnectable = reinterpret_cast<FnIsConnectable>(fnIsConnectable_);
    auto pIsDiscoverable = reinterpret_cast<FnIsDiscoverable>(fnIsDiscoverable_);
    auto pFindFirstDevice = reinterpret_cast<FnFindFirstDevice>(fnFindFirstDevice_);
    auto pFindNextDevice = reinterpret_cast<FnFindNextDevice>(fnFindNextDevice_);
    auto pFindDeviceClose = reinterpret_cast<FnFindDeviceClose>(fnFindDeviceClose_);

    HANDLE firstRadioHandle = nullptr;
    BLUETOOTH_FIND_RADIO_PARAMS radioParams{};
    radioParams.dwSize = sizeof(radioParams);

    HANDLE radioHandle = nullptr;
    HBLUETOOTH_RADIO_FIND hRadioFind = pFindFirstRadio(&radioParams, &radioHandle);
    if (hRadioFind) {
        do {
            if (radioHandle) {
                BLUETOOTH_RADIO_INFO info{};
                info.dwSize = sizeof(info);
                if (pGetRadioInfo(radioHandle, &info) == ERROR_SUCCESS) {
                    HostBluetoothRadioInfo r{};
                    r.name = info.szName;
                    r.rawAddress = info.address.ullLong;
                    r.address = FormatMacAddress(info.address.ullLong);
                    r.classOfDevice = info.ulClassofDevice;
                    r.manufacturer = info.manufacturer;
                    r.connectable = pIsConnectable ? (pIsConnectable(radioHandle) != FALSE) : true;
                    r.discoverable = pIsDiscoverable ? (pIsDiscoverable(radioHandle) != FALSE) : false;
                    snap.radios.push_back(std::move(r));
                }
                if (!firstRadioHandle) {
                    firstRadioHandle = radioHandle;
                } else {
                    CloseHandle(radioHandle);
                }
                radioHandle = nullptr;
            }
        } while (pFindNextRadio && pFindNextRadio(hRadioFind, &radioHandle));
        pFindRadioClose(hRadioFind);
    }

    if (!snap.radios.empty()) {
        snap.hasRadio = true;
        snap.primaryRadio = snap.radios.front();
    }

    if (firstRadioHandle) {
        BLUETOOTH_DEVICE_SEARCH_PARAMS devParams{};
        devParams.dwSize = sizeof(devParams);
        devParams.fReturnAuthenticated = TRUE;
        devParams.fReturnRemembered = TRUE;
        devParams.fReturnConnected = TRUE;
        devParams.fReturnUnknown = issueInquiry ? TRUE : FALSE;
        devParams.fIssueInquiry = issueInquiry ? TRUE : FALSE;
        devParams.cTimeoutMultiplier = issueInquiry ? 2 : 0; // ~2.56s inquiry if requested
        devParams.hRadio = firstRadioHandle;

        BLUETOOTH_DEVICE_INFO devInfo{};
        devInfo.dwSize = sizeof(devInfo);
        HBLUETOOTH_DEVICE_FIND hDevFind = pFindFirstDevice(&devParams, &devInfo);
        if (hDevFind) {
            do {
                HostBluetoothDeviceInfo d{};
                d.name = devInfo.szName;
                d.rawAddress = devInfo.Address.ullLong;
                d.address = FormatMacAddress(devInfo.Address.ullLong);
                d.classOfDevice = devInfo.ulClassofDevice;
                d.connected = (devInfo.fConnected != FALSE);
                d.remembered = (devInfo.fRemembered != FALSE);
                d.authenticated = (devInfo.fAuthenticated != FALSE);
                snap.devices.push_back(std::move(d));

                std::memset(&devInfo, 0, sizeof(devInfo));
                devInfo.dwSize = sizeof(devInfo);
            } while (pFindNextDevice(hDevFind, &devInfo));
            pFindDeviceClose(hDevFind);
        }
        CloseHandle(firstRadioHandle);
    }

    cachedSnap_ = snap;
    lastQueryTickMs_ = GetTickCount64();
    return snap;
}

std::string HostBluetoothBridge::SerializeSnapshotJson(const HostBluetoothSnapshot& snap) {
    std::string j;
    j.reserve(1024);
    j += "{\"ok\":true,\"apiAvailable\":";
    j += snap.apiAvailable ? "true" : "false";
    j += ",\"hasRadio\":";
    j += snap.hasRadio ? "true" : "false";
    if (snap.hasRadio) {
        j += ",\"radio\":{\"name\":\"";
        j += JsonEscapeUtf8(WideToUtf8Bt(snap.primaryRadio.name));
        j += "\",\"address\":\"";
        j += JsonEscapeUtf8(WideToUtf8Bt(snap.primaryRadio.address));
        j += "\",\"cod\":" + std::to_string(snap.primaryRadio.classOfDevice);
        j += ",\"manufacturer\":" + std::to_string(snap.primaryRadio.manufacturer);
        j += ",\"connectable\":";
        j += snap.primaryRadio.connectable ? "true" : "false";
        j += ",\"discoverable\":";
        j += snap.primaryRadio.discoverable ? "true" : "false";
        j += "}";
    }
    j += ",\"devices\":[";
    for (size_t i = 0; i < snap.devices.size(); ++i) {
        if (i > 0) j += ",";
        const auto& d = snap.devices[i];
        j += "{\"name\":\"";
        j += JsonEscapeUtf8(WideToUtf8Bt(d.name));
        j += "\",\"address\":\"";
        j += JsonEscapeUtf8(WideToUtf8Bt(d.address));
        j += "\",\"cod\":" + std::to_string(d.classOfDevice);
        j += ",\"connected\":";
        j += d.connected ? "true" : "false";
        j += ",\"paired\":";
        j += (d.remembered || d.authenticated) ? "true" : "false";
        j += ",\"authenticated\":";
        j += d.authenticated ? "true" : "false";
        j += "}";
    }
    j += "]}\n";
    return j;
}

std::string HostBluetoothBridge::HandleJsonCommand(
    const std::string& jsonLine,
    bool* outSwitchToRfcomm,
    uint64_t* outRfcommAddr,
    uint32_t* outRfcommChannel) const {
    if (outSwitchToRfcomm) *outSwitchToRfcomm = false;
    const std::string cmd = ExtractJsonStrField(jsonLine, "cmd");
    if (cmd == "PING") {
        return "{\"ok\":true,\"proto\":\"openwsa-bt-v1\"}\n";
    }
    if (cmd == "GET_STATUS" || cmd == "LIST_DEVICES") {
        const bool inquiry = ExtractJsonBoolField(jsonLine, "inquiry", false);
        return SerializeSnapshotJson(QuerySnapshot(inquiry));
    }
    if (cmd == "RFCOMM_CONNECT") {
        const std::string addrStr = ExtractJsonStrField(jsonLine, "address");
        const uint32_t ch = ExtractJsonUintField(jsonLine, "channel", 1u);
        uint64_t btAddr = 0;
        if (!TryParseMacAddress(addrStr, btAddr) || ch == 0 || ch > 30) {
            return "{\"ok\":false,\"error\":\"invalid_address_or_channel\"}\n";
        }
        if (outSwitchToRfcomm) *outSwitchToRfcomm = true;
        if (outRfcommAddr) *outRfcommAddr = btAddr;
        if (outRfcommChannel) *outRfcommChannel = ch;
        return "{\"ok\":true,\"mode\":\"rfcomm_relay\"}\n";
    }
    return "{\"ok\":false,\"error\":\"unknown_cmd\"}\n";
}

bool HostBluetoothBridge::Start(const GUID& vmId, uint32_t vsockPort) noexcept {
    Stop();
    vmId_ = vmId;
    vsockPort_ = vsockPort;
    stop_.store(false, std::memory_order_release);

    const HostBluetoothSnapshot snap = QuerySnapshot(false);
    LogClientMessage(
        L"[HostBluetoothBridge] Init: api=%u radio=%u (%ls %ls) devices=%zu port=%u",
        snap.apiAvailable ? 1u : 0u,
        snap.hasRadio ? 1u : 0u,
        snap.hasRadio ? snap.primaryRadio.name.c_str() : L"(none)",
        snap.hasRadio ? snap.primaryRadio.address.c_str() : L"",
        snap.devices.size(),
        vsockPort_);

    SOCKET s = socket(AF_HYPERV, SOCK_STREAM, HV_PROTOCOL_RAW);
    if (s == INVALID_SOCKET) {
        LogClientMessage(L"[HostBluetoothBridge] socket(AF_HYPERV) failed wsa=%d", WSAGetLastError());
        return false;
    }

    SOCKADDR_HV addr{};
    addr.Family = AF_HYPERV;
    addr.VmId = vmId_;
    addr.ServiceId = MakeVsockServiceId(vsockPort_);
    if (bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(s, SOMAXCONN) != 0) {
        LogClientMessage(L"[HostBluetoothBridge] bind/listen vsock:%u failed wsa=%d", vsockPort_, WSAGetLastError());
        closesocket(s);
        return false;
    }

    listenSock_ = s;
    running_.store(true, std::memory_order_release);
    acceptThread_ = std::thread(&HostBluetoothBridge::AcceptLoop, this);
    return true;
}

void HostBluetoothBridge::Stop() noexcept {
    stop_.store(true, std::memory_order_release);
    running_.store(false, std::memory_order_release);
    if (listenSock_ != INVALID_SOCKET) {
        closesocket(listenSock_);
        listenSock_ = INVALID_SOCKET;
    }
    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }
}

void HostBluetoothBridge::AcceptLoop() noexcept {
    while (!stop_.load(std::memory_order_acquire)) {
        SOCKET client = accept(listenSock_, nullptr, nullptr);
        if (client == INVALID_SOCKET) {
            if (stop_.load(std::memory_order_acquire)) {
                break;
            }
            Sleep(50);
            continue;
        }
        std::thread([this, client]() {
            HandleGuestClient(client);
            closesocket(client);
        }).detach();
    }
}

void HostBluetoothBridge::HandleGuestClient(SOCKET clientSock) const noexcept {
    std::string lineBuf;
    char chunk[1024];
    while (!stop_.load(std::memory_order_acquire)) {
        const int n = recv(clientSock, chunk, sizeof(chunk), 0);
        if (n <= 0) {
            break;
        }
        lineBuf.append(chunk, static_cast<size_t>(n));
        size_t nl = std::string::npos;
        while ((nl = lineBuf.find('\n')) != std::string::npos) {
            std::string line = lineBuf.substr(0, nl);
            lineBuf.erase(0, nl + 1);
            if (line.empty()) continue;

            bool switchToRfcomm = false;
            uint64_t btAddr = 0;
            uint32_t btChan = 1;
            const std::string reply = HandleJsonCommand(line, &switchToRfcomm, &btAddr, &btChan);
            SendAllUtf8(clientSock, reply);
            if (switchToRfcomm) {
                RunRfcommRelay(clientSock, btAddr, btChan);
                return;
            }
        }
        if (lineBuf.size() > 16384) {
            break;
        }
    }
}

void HostBluetoothBridge::RunRfcommRelay(SOCKET guestSock, uint64_t btAddr, uint32_t channel) const noexcept {
    SOCKET btSock = socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM);
    if (btSock == INVALID_SOCKET) {
        return;
    }

    SOCKADDR_BTH sa{};
    sa.addressFamily = AF_BTH;
    sa.btAddr = btAddr;
    sa.port = channel;
    if (connect(btSock, reinterpret_cast<const sockaddr*>(&sa), sizeof(sa)) != 0) {
        LogClientMessage(L"[HostBluetoothBridge] RFCOMM connect(%ls ch=%u) failed wsa=%d",
            FormatMacAddress(btAddr).c_str(), channel, WSAGetLastError());
        closesocket(btSock);
        return;
    }

    auto pump = [](SOCKET from, SOCKET to) {
        char buf[4096];
        for (;;) {
            const int n = recv(from, buf, sizeof(buf), 0);
            if (n <= 0) break;
            int off = 0;
            while (off < n) {
                const int w = send(to, buf + off, n - off, 0);
                if (w <= 0) return;
                off += w;
            }
        }
    };

    std::thread t(pump, btSock, guestSock);
    pump(guestSock, btSock);
    shutdown(btSock, SD_BOTH);
    shutdown(guestSock, SD_BOTH);
    if (t.joinable()) t.join();
    closesocket(btSock);
}

bool HostBluetoothBridge::SelfTest(std::wstring* summaryOut) {
    uint64_t parsed = 0;
    if (!TryParseMacAddress("9C:DE:F0:D6:D0:11", parsed) ||
        FormatMacAddress(parsed) != L"9C:DE:F0:D6:D0:11") {
        return false;
    }

    HostBluetoothBridge bridge;
    const std::string ping = bridge.HandleJsonCommand("{\"cmd\":\"PING\"}");
    if (ping.find("\"openwsa-bt-v1\"") == std::string::npos) {
        return false;
    }

    const HostBluetoothSnapshot snap = bridge.QuerySnapshot(false);
    const std::string statusJson = bridge.HandleJsonCommand("{\"cmd\":\"GET_STATUS\"}");
    if (statusJson.find("\"ok\":true") == std::string::npos) {
        return false;
    }

    if (summaryOut) {
        wchar_t buf[512]{};
        swprintf_s(
            buf,
            L"api=%u radio=%ls (%ls) pairedDevices=%zu",
            snap.apiAvailable ? 1u : 0u,
            snap.hasRadio ? snap.primaryRadio.name.c_str() : L"(none)",
            snap.hasRadio ? snap.primaryRadio.address.c_str() : L"-",
            snap.devices.size());
        *summaryOut = buf;
    }
    return true;
}

} // namespace openwsa::client
