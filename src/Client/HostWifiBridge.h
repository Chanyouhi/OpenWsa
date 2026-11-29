#pragma once

#include <WinSock2.h>
#include <ws2tcpip.h>
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace openwsa::client {

inline constexpr uint32_t kGuestWifiBridgePort = 0x57EFu; // 22511

struct HostWifiNetworkItem {
    std::string ssid;
    uint32_t signalQuality = 0;  // 0..100
    int32_t rssiDbm = -100;      // estimated dBm (-100 + quality/2)
    bool securityEnabled = false;
    bool connectable = false;
    bool currentlyConnected = false;
    std::string authAlgo;
};

struct HostWifiInterfaceSnapshot {
    GUID interfaceGuid{};
    std::wstring guidString;
    std::wstring description;
    std::string state;           // "connected", "disconnected", "associating", etc.
    bool connected = false;
    std::string ssid;
    std::string bssid;
    uint32_t signalQuality = 0;
    int32_t rssiDbm = -100;
    uint32_t rxRateKbps = 0;
    uint32_t txRateKbps = 0;
    uint32_t channelFreqKhz = 0;
    std::vector<HostWifiNetworkItem> availableNetworks;
};

struct HostNetworkBridgePolicy {
    bool bluetoothBridgeEnabled = true;
    bool mirrorHostWifiEnabled = true;
    bool bidirectionalLanBridgeEnabled = false; // strictly opt-in
};

struct HostWifiBridgeSnapshot {
    bool wlanApiAvailable = false;
    bool hasWifiAdapter = false;
    bool hasActiveHostUplink = false;           // true when Ethernet/UsbNcm or Wi-Fi is Up
    std::wstring activeUplinkName;
    HostNetworkBridgePolicy policy;
    std::vector<HostWifiInterfaceSnapshot> interfaces;
};

// Strictly read-only / non-destructive Windows Wi-Fi & Network State Bridge.
// HARD SAFETY INVARIANT: NEVER disables, disconnects, or modifies ANY Windows network adapter
// (ensuring the host UWP/UsbNcm Internet uplink remains 100% untouched).
// Dynamically loads wlanapi.dll and exposes live Wi-Fi status, AP scan results, and optional
// bidirectional network policy to Android virt_wifi / WsaBridge over HvSocket port 22511.
class HostWifiBridge final {
public:
    HostWifiBridge() = default;
    ~HostWifiBridge();

    HostWifiBridge(const HostWifiBridge&) = delete;
    HostWifiBridge& operator=(const HostWifiBridge&) = delete;

    bool Start(const GUID& vmId, uint32_t vsockPort = kGuestWifiBridgePort) noexcept;
    void Stop() noexcept;

    bool IsRunning() const noexcept { return running_.load(std::memory_order_acquire); }
    uint32_t VsockPort() const noexcept { return vsockPort_; }

    // Queries live Windows WLAN adapters + available APs (purely read-only; triggerActiveScan
    // only issues an RF passive/active scan on WLAN adapters without altering any connection).
    HostWifiBridgeSnapshot QuerySnapshot(bool triggerActiveScan = false) const;

    static HostNetworkBridgePolicy LoadBridgePolicy() noexcept;
    std::string HandleJsonCommand(const std::string& jsonLine) const;
    static bool SelfTest(std::wstring* summaryOut = nullptr);

private:
    bool EnsureApiLoaded() const noexcept;
    void AcceptLoop() noexcept;
    void HandleGuestClient(SOCKET clientSock) const noexcept;
    static void ProbeHostActiveUplink(bool& outUp, std::wstring& outName) noexcept;
    static std::string SerializeSnapshotJson(const HostWifiBridgeSnapshot& snap);

    mutable std::mutex apiMutex_;
    mutable HMODULE wlanModule_ = nullptr;
    mutable bool apiAttempted_ = false;
    mutable void* fnOpenHandle_ = nullptr;
    mutable void* fnCloseHandle_ = nullptr;
    mutable void* fnEnumInterfaces_ = nullptr;
    mutable void* fnQueryInterface_ = nullptr;
    mutable void* fnGetAvailableNetworkList_ = nullptr;
    mutable void* fnScan_ = nullptr;
    mutable void* fnFreeMemory_ = nullptr;

    mutable std::mutex queryMutex_;
    mutable std::mutex cacheMutex_;
    mutable HostWifiBridgeSnapshot cachedSnap_{};
    mutable ULONGLONG lastQueryTickMs_ = 0;
    mutable ULONGLONG lastActiveScanTickMs_ = 0;

    GUID vmId_{};
    uint32_t vsockPort_ = kGuestWifiBridgePort;
    SOCKET listenSock_ = INVALID_SOCKET;
    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::thread acceptThread_;
};

} // namespace openwsa::client
