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

inline constexpr uint32_t kGuestBluetoothBridgePort = 0x57EEu; // 22510

struct HostBluetoothRadioInfo {
    std::wstring name;
    std::wstring address;        // "AA:BB:CC:DD:EE:FF"
    uint64_t rawAddress = 0;
    uint32_t classOfDevice = 0;
    uint16_t manufacturer = 0;
    bool connectable = false;
    bool discoverable = false;
};

struct HostBluetoothDeviceInfo {
    std::wstring name;
    std::wstring address;        // "AA:BB:CC:DD:EE:FF"
    uint64_t rawAddress = 0;
    uint32_t classOfDevice = 0;
    bool connected = false;
    bool remembered = false;
    bool authenticated = false;
};

struct HostBluetoothSnapshot {
    bool apiAvailable = false;
    bool hasRadio = false;
    HostBluetoothRadioInfo primaryRadio;
    std::vector<HostBluetoothRadioInfo> radios;
    std::vector<HostBluetoothDeviceInfo> devices;
};

// Shared Windows Host Bluetooth Bridge (Mode A: zero takeover of Windows Bluetooth).
// - Dynamically loads bthprops.cpl (BluetoothAPIs) so Windows headsets/mice/keyboards stay connected.
// - Exposes radio status, paired/connected devices, on-demand inquiry scan, and AF_BTH RFCOMM relay
//   over Hyper-V HvSocket (vsock port 22510) using newline-delimited JSON RPC.
class HostBluetoothBridge final {
public:
    HostBluetoothBridge() = default;
    ~HostBluetoothBridge();

    HostBluetoothBridge(const HostBluetoothBridge&) = delete;
    HostBluetoothBridge& operator=(const HostBluetoothBridge&) = delete;

    bool Start(const GUID& vmId, uint32_t vsockPort = kGuestBluetoothBridgePort) noexcept;
    void Stop() noexcept;

    bool IsRunning() const noexcept { return running_.load(std::memory_order_acquire); }
    uint32_t VsockPort() const noexcept { return vsockPort_; }

    // Queries real Windows Bluetooth radios & devices (purely shared/non-destructive).
    HostBluetoothSnapshot QuerySnapshot(bool issueInquiry = false) const;

    // Dispatches a single JSON RPC command line (also used by offline/live self-tests).
    std::string HandleJsonCommand(const std::string& jsonLine, bool* outSwitchToRfcomm = nullptr,
                                  uint64_t* outRfcommAddr = nullptr, uint32_t* outRfcommChannel = nullptr) const;

    static std::wstring FormatMacAddress(uint64_t btAddr);
    static bool TryParseMacAddress(const std::string& text, uint64_t& outBtAddr) noexcept;
    static bool SelfTest(std::wstring* summaryOut = nullptr);

private:
    bool EnsureApiLoaded() const noexcept;
    void AcceptLoop() noexcept;
    void HandleGuestClient(SOCKET clientSock) const noexcept;
    void RunRfcommRelay(SOCKET guestSock, uint64_t btAddr, uint32_t channel) const noexcept;
    static std::string SerializeSnapshotJson(const HostBluetoothSnapshot& snap);

    mutable std::mutex apiMutex_;
    mutable HMODULE bthModule_ = nullptr;
    mutable bool apiAttempted_ = false;
    mutable void* fnFindFirstRadio_ = nullptr;
    mutable void* fnFindNextRadio_ = nullptr;
    mutable void* fnFindRadioClose_ = nullptr;
    mutable void* fnGetRadioInfo_ = nullptr;
    mutable void* fnIsConnectable_ = nullptr;
    mutable void* fnIsDiscoverable_ = nullptr;
    mutable void* fnFindFirstDevice_ = nullptr;
    mutable void* fnFindNextDevice_ = nullptr;
    mutable void* fnFindDeviceClose_ = nullptr;

    mutable std::mutex queryMutex_;
    mutable HostBluetoothSnapshot cachedSnap_{};
    mutable ULONGLONG lastQueryTickMs_ = 0;

    GUID vmId_{};
    uint32_t vsockPort_ = kGuestBluetoothBridgePort;
    SOCKET listenSock_ = INVALID_SOCKET;
    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::thread acceptThread_;
};

} // namespace openwsa::client
