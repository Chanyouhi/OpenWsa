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

inline constexpr uint32_t kGuestAdbVsockPort = 5555u;
inline constexpr uint16_t kDefaultHostAdbPort = 58526u;
inline constexpr uint16_t kDefaultHostBridgePort = 58530u;
inline constexpr uint32_t kGuestBridgeVsockPort = 58530u;
inline constexpr uint16_t kGuestBridgeTcpPort = 58528u;

inline GUID MakeVsockServiceId(uint32_t vsockPort) noexcept {
    // Hyper-V vsock Linux bridge template: <port>-facb-11e6-bd58-64006a7986d3
    GUID g = {
        0x00000000u, 0xFACBu, 0x11E6u, {0xBD, 0x58, 0x64, 0x00, 0x6A, 0x79, 0x86, 0xD3}
    };
    g.Data1 = vsockPort;
    return g;
}

// Native pure-loopback ADB proxy: binds ONLY 127.0.0.1:<port> and [::1]:<port> (never 0.0.0.0 or ::)
// and forwards each accepted connection directly to guest AF_HYPERV vsock:5555.
class HvSocketProxy final {
public:
    HvSocketProxy() = default;
    ~HvSocketProxy();

    HvSocketProxy(const HvSocketProxy&) = delete;
    HvSocketProxy& operator=(const HvSocketProxy&) = delete;

    bool Start(const GUID& vmId, uint16_t hostPort = kDefaultHostAdbPort, uint32_t guestVsockPort = kGuestAdbVsockPort) noexcept;
    bool StartAdbTcpTunnel(
        const GUID& vmId,
        uint16_t hostPort = kDefaultHostBridgePort,
        uint16_t guestTcpPort = kGuestBridgeTcpPort,
        uint32_t guestAdbVsockPort = kGuestAdbVsockPort) noexcept;
    void Stop() noexcept;

    static bool RunGuestAdbShell(
        const GUID& vmId,
        const std::string& command,
        std::string& outOutput,
        uint32_t timeoutMs = 2500u,
        uint32_t guestAdbVsockPort = kGuestAdbVsockPort) noexcept;

    bool IsRunning() const noexcept { return running_.load(std::memory_order_acquire); }
    uint16_t Port() const noexcept { return hostPort_; }
    bool IsIpv4LoopbackActive() const noexcept { return v4Sock_ != INVALID_SOCKET; }
    bool IsIpv6LoopbackActive() const noexcept { return v6Sock_ != INVALID_SOCKET; }

private:
    static SOCKET CreateLoopbackListenerV4(uint16_t port) noexcept;
    static SOCKET CreateLoopbackListenerV6(uint16_t port) noexcept;
    void AcceptLoop(SOCKET listener) noexcept;
    void HandleClient(SOCKET tcpClient) noexcept;
    void HandleAdbTcpTunnelClient(SOCKET tcpClient) noexcept;

    GUID vmId_{};
    uint16_t hostPort_ = kDefaultHostAdbPort;
    uint32_t guestVsockPort_ = kGuestAdbVsockPort;
    uint16_t tunnelGuestTcpPort_ = 0;
    SOCKET v4Sock_ = INVALID_SOCKET;
    SOCKET v6Sock_ = INVALID_SOCKET;
    HANDLE stopEvent_ = nullptr;
    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::thread v4Thread_;
    std::thread v6Thread_;
};

} // namespace openwsa::client
