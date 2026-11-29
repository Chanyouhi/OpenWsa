#include "HostWifiBridge.h"
#include "HvSocketProxy.h"
#include "VmHostSession.h"

#include <hvsocket.h>
#include <iphlpapi.h>
#include <wlanapi.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

#pragma comment(lib, "iphlpapi.lib")

namespace openwsa::client {

namespace {

std::string WideToUtf8Wifi(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string JsonEscapeWifi(const std::string& s) {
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

std::wstring FormatGuidLower(const GUID& g) {
    wchar_t buf[64]{};
    swprintf_s(
        buf,
        L"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        static_cast<unsigned long>(g.Data1),
        static_cast<unsigned>(g.Data2),
        static_cast<unsigned>(g.Data3),
        static_cast<unsigned>(g.Data4[0]),
        static_cast<unsigned>(g.Data4[1]),
        static_cast<unsigned>(g.Data4[2]),
        static_cast<unsigned>(g.Data4[3]),
        static_cast<unsigned>(g.Data4[4]),
        static_cast<unsigned>(g.Data4[5]),
        static_cast<unsigned>(g.Data4[6]),
        static_cast<unsigned>(g.Data4[7]));
    return buf;
}

std::string FormatBssid(const DOT11_MAC_ADDRESS& mac) {
    char buf[32]{};
    snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
        static_cast<unsigned>(mac[0]),
        static_cast<unsigned>(mac[1]),
        static_cast<unsigned>(mac[2]),
        static_cast<unsigned>(mac[3]),
        static_cast<unsigned>(mac[4]),
        static_cast<unsigned>(mac[5]));
    return buf;
}

const char* WlanStateToString(WLAN_INTERFACE_STATE st) noexcept {
    switch (st) {
    case wlan_interface_state_not_ready: return "not_ready";
    case wlan_interface_state_connected: return "connected";
    case wlan_interface_state_ad_hoc_network_formed: return "adhoc";
    case wlan_interface_state_disconnecting: return "disconnecting";
    case wlan_interface_state_disconnected: return "disconnected";
    case wlan_interface_state_associating: return "associating";
    case wlan_interface_state_discovering: return "discovering";
    case wlan_interface_state_authenticating: return "authenticating";
    default: return "unknown";
    }
}

const char* AuthAlgoToString(DOT11_AUTH_ALGORITHM auth) noexcept {
    switch (auth) {
    case DOT11_AUTH_ALGO_80211_OPEN: return "OPEN";
    case DOT11_AUTH_ALGO_80211_SHARED_KEY: return "WEP";
    case DOT11_AUTH_ALGO_WPA: return "WPA";
    case DOT11_AUTH_ALGO_WPA_PSK: return "WPA-PSK";
    case DOT11_AUTH_ALGO_RSNA: return "WPA2-Enterprise";
    case DOT11_AUTH_ALGO_RSNA_PSK: return "WPA2-PSK";
    case DOT11_AUTH_ALGO_WPA3: return "WPA3-Enterprise";
    case DOT11_AUTH_ALGO_WPA3_SAE: return "WPA3-SAE";
    default: return "OTHER";
    }
}

int32_t SignalQualityToRssiDbm(uint32_t quality) noexcept {
    const uint32_t q = (quality > 100u) ? 100u : quality;
    return -100 + static_cast<int32_t>(q / 2u);
}

bool ReadHkcuBoolOrDefault(const wchar_t* valueName, bool defaultVal) noexcept {
    DWORD data = 0;
    DWORD cb = sizeof(data);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\WSA",
            valueName,
            RRF_RT_REG_DWORD,
            nullptr,
            &data,
            &cb) != ERROR_SUCCESS) {
        return defaultVal;
    }
    return data != 0;
}

std::string ExtractCmdName(const std::string& json) {
    const size_t pos = json.find("\"cmd\"");
    if (pos == std::string::npos) return {};
    size_t p = pos + 5;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == ':')) ++p;
    if (p >= json.size() || json[p] != '"') return {};
    ++p;
    std::string out;
    while (p < json.size() && json[p] != '"') {
        out.push_back(json[p++]);
    }
    return out;
}

void SendAllWifi(SOCKET sock, const std::string& data) noexcept {
    size_t off = 0;
    while (off < data.size()) {
        const int n = send(sock, data.data() + off, static_cast<int>(data.size() - off), 0);
        if (n <= 0) break;
        off += static_cast<size_t>(n);
    }
}

} // namespace

HostWifiBridge::~HostWifiBridge() {
    Stop();
    std::lock_guard<std::mutex> lock(apiMutex_);
    if (wlanModule_) {
        FreeLibrary(wlanModule_);
        wlanModule_ = nullptr;
    }
}

bool HostWifiBridge::EnsureApiLoaded() const noexcept {
    std::lock_guard<std::mutex> lock(apiMutex_);
    if (wlanModule_) {
        return true;
    }
    if (apiAttempted_) {
        return false;
    }
    apiAttempted_ = true;

    HMODULE mod = LoadLibraryExW(L"wlanapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod) {
        mod = LoadLibraryW(L"wlanapi.dll");
    }
    if (!mod) {
        return false;
    }

    fnOpenHandle_ = reinterpret_cast<void*>(GetProcAddress(mod, "WlanOpenHandle"));
    fnCloseHandle_ = reinterpret_cast<void*>(GetProcAddress(mod, "WlanCloseHandle"));
    fnEnumInterfaces_ = reinterpret_cast<void*>(GetProcAddress(mod, "WlanEnumInterfaces"));
    fnQueryInterface_ = reinterpret_cast<void*>(GetProcAddress(mod, "WlanQueryInterface"));
    fnGetAvailableNetworkList_ = reinterpret_cast<void*>(GetProcAddress(mod, "WlanGetAvailableNetworkList"));
    fnScan_ = reinterpret_cast<void*>(GetProcAddress(mod, "WlanScan"));
    fnFreeMemory_ = reinterpret_cast<void*>(GetProcAddress(mod, "WlanFreeMemory"));

    if (!fnOpenHandle_ || !fnCloseHandle_ || !fnEnumInterfaces_ ||
        !fnQueryInterface_ || !fnGetAvailableNetworkList_ || !fnFreeMemory_) {
        FreeLibrary(mod);
        return false;
    }
    wlanModule_ = mod;
    return true;
}

HostNetworkBridgePolicy HostWifiBridge::LoadBridgePolicy() noexcept {
    HostNetworkBridgePolicy p{};
    // Host bridges (Bluetooth, Wi-Fi status mirroring, theme, media, clipboard) are always
    // automatically enabled; only LocalNetworkAccessEnabled (LAN/firewall isolation) is toggleable.
    p.bluetoothBridgeEnabled = true;
    p.mirrorHostWifiEnabled = true;
    p.bidirectionalLanBridgeEnabled = ReadHkcuBoolOrDefault(L"LocalNetworkAccessEnabled", false);
    return p;
}

void HostWifiBridge::ProbeHostActiveUplink(bool& outUp, std::wstring& outName) noexcept {
    outUp = false;
    outName.clear();

    ULONG bufLen = 16384;
    std::vector<uint8_t> buf(bufLen);
    ULONG rc = GetAdaptersAddresses(
        AF_INET,
        GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
        nullptr,
        reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()),
        &bufLen);
    if (rc == ERROR_BUFFER_OVERFLOW) {
        buf.resize(bufLen);
        rc = GetAdaptersAddresses(
            AF_INET,
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
            nullptr,
            reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()),
            &bufLen);
    }
    if (rc != ERROR_SUCCESS) {
        return;
    }

    for (auto* a = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()); a != nullptr; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) continue;
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        const std::wstring fname = a->FriendlyName ? a->FriendlyName : L"";
        if (fname.find(L"vEthernet") != std::wstring::npos) continue;
        if (a->FirstUnicastAddress != nullptr) {
            outUp = true;
            outName = fname;
            return;
        }
    }
}

HostWifiBridgeSnapshot HostWifiBridge::QuerySnapshot(bool triggerActiveScan) const {
    const ULONGLONG nowMs = GetTickCount64();
    if (!triggerActiveScan) {
        std::lock_guard<std::mutex> cacheLock(cacheMutex_);
        if (lastQueryTickMs_ != 0 && (nowMs - lastQueryTickMs_) < 500ull) {
            HostWifiBridgeSnapshot copy = cachedSnap_;
            copy.policy = LoadBridgePolicy();
            return copy;
        }
    }

    std::lock_guard<std::mutex> queryLock(queryMutex_);
    const ULONGLONG lockedNow = GetTickCount64();
    if (!triggerActiveScan) {
        std::lock_guard<std::mutex> cacheLock(cacheMutex_);
        if (lastQueryTickMs_ != 0 && (lockedNow - lastQueryTickMs_) < 500ull) {
            HostWifiBridgeSnapshot copy = cachedSnap_;
            copy.policy = LoadBridgePolicy();
            return copy;
        }
    }

    // Cooldown active RF scans (minimum 2s) so USB/PCIe Wi-Fi drivers across all user hardware
    // never stall or drop connections under concurrent scan bursts.
    const bool allowActiveScan = triggerActiveScan &&
        (lastActiveScanTickMs_ == 0 || (lockedNow - lastActiveScanTickMs_) >= 2000ull);
    if (allowActiveScan) {
        lastActiveScanTickMs_ = lockedNow;
    }

    HostWifiBridgeSnapshot snap{};
    snap.policy = LoadBridgePolicy();
    ProbeHostActiveUplink(snap.hasActiveHostUplink, snap.activeUplinkName);

    if (!EnsureApiLoaded()) {
        std::lock_guard<std::mutex> cacheLock(cacheMutex_);
        cachedSnap_ = snap;
        lastQueryTickMs_ = GetTickCount64();
        return snap;
    }

    using FnOpenHandle = decltype(&WlanOpenHandle);
    using FnCloseHandle = decltype(&WlanCloseHandle);
    using FnEnumInterfaces = decltype(&WlanEnumInterfaces);
    using FnQueryInterface = decltype(&WlanQueryInterface);
    using FnGetAvail = decltype(&WlanGetAvailableNetworkList);
    using FnScan = decltype(&WlanScan);
    using FnFreeMemory = decltype(&WlanFreeMemory);

    auto pOpenHandle = reinterpret_cast<FnOpenHandle>(fnOpenHandle_);
    auto pCloseHandle = reinterpret_cast<FnCloseHandle>(fnCloseHandle_);
    auto pEnumInterfaces = reinterpret_cast<FnEnumInterfaces>(fnEnumInterfaces_);
    auto pQueryInterface = reinterpret_cast<FnQueryInterface>(fnQueryInterface_);
    auto pGetAvail = reinterpret_cast<FnGetAvail>(fnGetAvailableNetworkList_);
    auto pScan = reinterpret_cast<FnScan>(fnScan_);
    auto pFreeMemory = reinterpret_cast<FnFreeMemory>(fnFreeMemory_);

    DWORD negotiated = 0;
    HANDLE clientHandle = nullptr;
    if (pOpenHandle(2, nullptr, &negotiated, &clientHandle) != ERROR_SUCCESS || !clientHandle) {
        return snap;
    }
    snap.wlanApiAvailable = true;

    PWLAN_INTERFACE_INFO_LIST ifList = nullptr;
    if (pEnumInterfaces(clientHandle, nullptr, &ifList) == ERROR_SUCCESS && ifList) {
        for (DWORD i = 0; i < ifList->dwNumberOfItems; ++i) {
            const WLAN_INTERFACE_INFO& info = ifList->InterfaceInfo[i];
            HostWifiInterfaceSnapshot ifs{};
            ifs.interfaceGuid = info.InterfaceGuid;
            ifs.guidString = FormatGuidLower(info.InterfaceGuid);
            ifs.description = info.strInterfaceDescription;
            ifs.state = WlanStateToString(info.isState);
            ifs.connected = (info.isState == wlan_interface_state_connected);

            // Optional non-destructive RF scan on this WLAN interface only (cooldown-protected)
            if (allowActiveScan && pScan) {
                (void)pScan(clientHandle, &info.InterfaceGuid, nullptr, nullptr, nullptr);
                Sleep(1200);
            }

            if (ifs.connected) {
                DWORD connSize = 0;
                PWLAN_CONNECTION_ATTRIBUTES connAttr = nullptr;
                WLAN_OPCODE_VALUE_TYPE opType = wlan_opcode_value_type_invalid;
                if (pQueryInterface(
                        clientHandle,
                        &info.InterfaceGuid,
                        wlan_intf_opcode_current_connection,
                        nullptr,
                        &connSize,
                        reinterpret_cast<PVOID*>(&connAttr),
                        &opType) == ERROR_SUCCESS &&
                    connAttr) {
                    const auto& assoc = connAttr->wlanAssociationAttributes;
                    const size_t ssidLen = std::min<size_t>(assoc.dot11Ssid.uSSIDLength, DOT11_SSID_MAX_LENGTH);
                    ifs.ssid.assign(reinterpret_cast<const char*>(assoc.dot11Ssid.ucSSID), ssidLen);
                    ifs.bssid = FormatBssid(assoc.dot11Bssid);
                    ifs.signalQuality = assoc.wlanSignalQuality;
                    ifs.rssiDbm = SignalQualityToRssiDbm(assoc.wlanSignalQuality);
                    ifs.rxRateKbps = assoc.ulRxRate;
                    ifs.txRateKbps = assoc.ulTxRate;
                    pFreeMemory(connAttr);
                }

                DWORD chanSize = 0;
                ULONG* chanPtr = nullptr;
                WLAN_OPCODE_VALUE_TYPE chType = wlan_opcode_value_type_invalid;
                if (pQueryInterface(
                        clientHandle,
                        &info.InterfaceGuid,
                        wlan_intf_opcode_channel_number,
                        nullptr,
                        &chanSize,
                        reinterpret_cast<PVOID*>(&chanPtr),
                        &chType) == ERROR_SUCCESS &&
                    chanPtr) {
                    const ULONG ch = *chanPtr;
                    if (ch >= 1 && ch <= 13) {
                        ifs.channelFreqKhz = (2407u + ch * 5u) * 1000u;
                    } else if (ch == 14) {
                        ifs.channelFreqKhz = 2484000u;
                    } else if (ch >= 36 && ch <= 177) {
                        ifs.channelFreqKhz = (5000u + ch * 5u) * 1000u;
                    }
                    pFreeMemory(chanPtr);
                }
            }

            PWLAN_AVAILABLE_NETWORK_LIST netList = nullptr;
            if (pGetAvail(
                    clientHandle,
                    &info.InterfaceGuid,
                    WLAN_AVAILABLE_NETWORK_INCLUDE_ALL_ADHOC_PROFILES |
                        WLAN_AVAILABLE_NETWORK_INCLUDE_ALL_MANUAL_HIDDEN_PROFILES,
                    nullptr,
                    &netList) == ERROR_SUCCESS &&
                netList) {
                for (DWORD n = 0; n < netList->dwNumberOfItems; ++n) {
                    const WLAN_AVAILABLE_NETWORK& net = netList->Network[n];
                    const size_t len = std::min<size_t>(net.dot11Ssid.uSSIDLength, DOT11_SSID_MAX_LENGTH);
                    std::string ssid(reinterpret_cast<const char*>(net.dot11Ssid.ucSSID), len);
                    if (ssid.empty()) {
                        continue; // skip unnamed hidden placeholders
                    }
                    // Deduplicate identical SSID entries keeping highest signal quality
                    bool merged = false;
                    for (auto& existing : ifs.availableNetworks) {
                        if (existing.ssid == ssid) {
                            if (net.wlanSignalQuality > existing.signalQuality) {
                                existing.signalQuality = net.wlanSignalQuality;
                                existing.rssiDbm = SignalQualityToRssiDbm(net.wlanSignalQuality);
                            }
                            existing.currentlyConnected = existing.currentlyConnected ||
                                ((net.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0);
                            merged = true;
                            break;
                        }
                    }
                    if (!merged) {
                        HostWifiNetworkItem item{};
                        item.ssid = std::move(ssid);
                        item.signalQuality = net.wlanSignalQuality;
                        item.rssiDbm = SignalQualityToRssiDbm(net.wlanSignalQuality);
                        item.securityEnabled = (net.bSecurityEnabled != FALSE);
                        item.connectable = (net.bNetworkConnectable != FALSE);
                        item.currentlyConnected = ((net.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0);
                        item.authAlgo = AuthAlgoToString(net.dot11DefaultAuthAlgorithm);
                        ifs.availableNetworks.push_back(std::move(item));
                    }
                }
                pFreeMemory(netList);
            }

            std::sort(
                ifs.availableNetworks.begin(),
                ifs.availableNetworks.end(),
                [](const HostWifiNetworkItem& a, const HostWifiNetworkItem& b) {
                    return a.signalQuality > b.signalQuality;
                });

            snap.interfaces.push_back(std::move(ifs));
        }
        pFreeMemory(ifList);
    }

    pCloseHandle(clientHandle, nullptr);
    snap.hasWifiAdapter = !snap.interfaces.empty();
    {
        std::lock_guard<std::mutex> cacheLock(cacheMutex_);
        cachedSnap_ = snap;
        lastQueryTickMs_ = GetTickCount64();
    }
    return snap;
}

std::string HostWifiBridge::SerializeSnapshotJson(const HostWifiBridgeSnapshot& snap) {
    std::string j;
    j.reserve(1024);
    j += "{\"ok\":true,\"wlanApiAvailable\":";
    j += snap.wlanApiAvailable ? "true" : "false";
    j += ",\"hasWifiAdapter\":";
    j += snap.hasWifiAdapter ? "true" : "false";
    j += ",\"hostUplinkUp\":";
    j += snap.hasActiveHostUplink ? "true" : "false";
    j += ",\"hostUplinkName\":\"";
    j += JsonEscapeWifi(WideToUtf8Wifi(snap.activeUplinkName));
    j += "\",\"policy\":{\"bluetoothBridge\":";
    j += snap.policy.bluetoothBridgeEnabled ? "true" : "false";
    j += ",\"mirrorHostWifi\":";
    j += snap.policy.mirrorHostWifiEnabled ? "true" : "false";
    j += ",\"bidirectionalLan\":";
    j += snap.policy.bidirectionalLanBridgeEnabled ? "true" : "false";
    j += "},\"interfaces\":[";

    for (size_t i = 0; i < snap.interfaces.size(); ++i) {
        if (i > 0) j += ",";
        const auto& ifs = snap.interfaces[i];
        j += "{\"guid\":\"";
        j += JsonEscapeWifi(WideToUtf8Wifi(ifs.guidString));
        j += "\",\"description\":\"";
        j += JsonEscapeWifi(WideToUtf8Wifi(ifs.description));
        j += "\",\"state\":\"";
        j += ifs.state;
        j += "\",\"connected\":";
        j += ifs.connected ? "true" : "false";
        j += ",\"ssid\":\"";
        j += JsonEscapeWifi(ifs.ssid);
        j += "\",\"bssid\":\"";
        j += JsonEscapeWifi(ifs.bssid);
        j += "\",\"signalQuality\":" + std::to_string(ifs.signalQuality);
        j += ",\"rssiDbm\":" + std::to_string(ifs.rssiDbm);
        j += ",\"rxRateKbps\":" + std::to_string(ifs.rxRateKbps);
        j += ",\"txRateKbps\":" + std::to_string(ifs.txRateKbps);
        j += ",\"freqKhz\":" + std::to_string(ifs.channelFreqKhz);
        j += ",\"networks\":[";
        for (size_t n = 0; n < ifs.availableNetworks.size(); ++n) {
            if (n > 0) j += ",";
            const auto& ap = ifs.availableNetworks[n];
            j += "{\"ssid\":\"";
            j += JsonEscapeWifi(ap.ssid);
            j += "\",\"signalQuality\":" + std::to_string(ap.signalQuality);
            j += ",\"rssiDbm\":" + std::to_string(ap.rssiDbm);
            j += ",\"security\":";
            j += ap.securityEnabled ? "true" : "false";
            j += ",\"auth\":\"";
            j += ap.authAlgo;
            j += "\",\"connected\":";
            j += ap.currentlyConnected ? "true" : "false";
            j += "}";
        }
        j += "]}";
    }
    j += "]}\n";
    return j;
}

std::string HostWifiBridge::HandleJsonCommand(const std::string& jsonLine) const {
    const std::string cmd = ExtractCmdName(jsonLine);
    if (cmd == "PING") {
        return "{\"ok\":true,\"proto\":\"openwsa-wifi-v1\"}\n";
    }
    if (cmd == "GET_STATUS" || cmd == "LIST_NETWORKS" || cmd == "GET_NETWORK_MODE") {
        return SerializeSnapshotJson(QuerySnapshot(false));
    }
    if (cmd == "SCAN") {
        return SerializeSnapshotJson(QuerySnapshot(true));
    }
    return "{\"ok\":false,\"error\":\"unknown_cmd\"}\n";
}

bool HostWifiBridge::Start(const GUID& vmId, uint32_t vsockPort) noexcept {
    Stop();
    vmId_ = vmId;
    vsockPort_ = vsockPort;
    stop_.store(false, std::memory_order_release);

    const HostWifiBridgeSnapshot snap = QuerySnapshot(false);
    LogClientMessage(
        L"[HostWifiBridge] Init: wlanApi=%u wifiAdapters=%zu hostUplink=%u (%ls) port=%u",
        snap.wlanApiAvailable ? 1u : 0u,
        snap.interfaces.size(),
        snap.hasActiveHostUplink ? 1u : 0u,
        snap.activeUplinkName.c_str(),
        vsockPort_);

    SOCKET s = socket(AF_HYPERV, SOCK_STREAM, HV_PROTOCOL_RAW);
    if (s == INVALID_SOCKET) {
        LogClientMessage(L"[HostWifiBridge] socket(AF_HYPERV) failed wsa=%d", WSAGetLastError());
        return false;
    }

    SOCKADDR_HV addr{};
    addr.Family = AF_HYPERV;
    addr.VmId = vmId_;
    addr.ServiceId = MakeVsockServiceId(vsockPort_);
    if (bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(s, SOMAXCONN) != 0) {
        LogClientMessage(L"[HostWifiBridge] bind/listen vsock:%u failed wsa=%d", vsockPort_, WSAGetLastError());
        closesocket(s);
        return false;
    }

    listenSock_ = s;
    running_.store(true, std::memory_order_release);
    acceptThread_ = std::thread(&HostWifiBridge::AcceptLoop, this);
    return true;
}

void HostWifiBridge::Stop() noexcept {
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

void HostWifiBridge::AcceptLoop() noexcept {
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

void HostWifiBridge::HandleGuestClient(SOCKET clientSock) const noexcept {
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
            SendAllWifi(clientSock, HandleJsonCommand(line));
        }
        if (lineBuf.size() > 16384) {
            break;
        }
    }
}

bool HostWifiBridge::SelfTest(std::wstring* summaryOut) {
    HostWifiBridge bridge;
    const std::string ping = bridge.HandleJsonCommand("{\"cmd\":\"PING\"}");
    if (ping.find("\"openwsa-wifi-v1\"") == std::string::npos) {
        return false;
    }

    const HostWifiBridgeSnapshot snap = bridge.QuerySnapshot(false);
    const std::string statusJson = bridge.HandleJsonCommand("{\"cmd\":\"GET_STATUS\"}");
    if (statusJson.find("\"ok\":true") == std::string::npos) {
        return false;
    }

    if (summaryOut) {
        size_t apCount = 0;
        std::wstring firstDesc = L"(none)";
        if (!snap.interfaces.empty()) {
            firstDesc = snap.interfaces.front().description;
            apCount = snap.interfaces.front().availableNetworks.size();
        }
        wchar_t buf[512]{};
        swprintf_s(
            buf,
            L"wlanApi=%u adapters=%zu first=%ls visibleAPs=%zu uplink=%ls",
            snap.wlanApiAvailable ? 1u : 0u,
            snap.interfaces.size(),
            firstDesc.c_str(),
            apCount,
            snap.hasActiveHostUplink ? snap.activeUplinkName.c_str() : L"(none)");
        *summaryOut = buf;
    }
    return true;
}

} // namespace openwsa::client
