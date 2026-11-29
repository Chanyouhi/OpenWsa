#include "HvSocketProxy.h"

#include <hvsocket.h>
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <string>
#include <utility>

#pragma comment(lib, "ws2_32.lib")

namespace openwsa::client {

namespace {

constexpr uint32_t kAdbCnxn = 0x4e584e43u; // "CNXN"
constexpr uint32_t kAdbOpen = 0x4e45504fu; // "OPEN"
constexpr uint32_t kAdbOkay = 0x59414b4fu; // "OKAY"
constexpr uint32_t kAdbClse = 0x45534c43u; // "CLSE"
constexpr uint32_t kAdbWrte = 0x45545257u; // "WRTE"
constexpr uint32_t kAdbVersion = 0x01000001u;
constexpr uint32_t kAdbMaxData = 262144u;

struct AdbPacketHeader {
    uint32_t command;
    uint32_t arg0;
    uint32_t arg1;
    uint32_t dataLength;
    uint32_t dataCheck;
    uint32_t magic;
};
static_assert(sizeof(AdbPacketHeader) == 24, "AdbPacketHeader must be 24 bytes");

bool SendExact(SOCKET s, const void* buf, size_t len) noexcept {
    const auto* p = static_cast<const char*>(buf);
    size_t sent = 0;
    while (sent < len) {
        const int w = send(s, p + sent, static_cast<int>(len - sent), 0);
        if (w <= 0) {
            return false;
        }
        sent += static_cast<size_t>(w);
    }
    return true;
}

bool RecvExact(SOCKET s, void* buf, size_t len) noexcept {
    auto* p = static_cast<char*>(buf);
    size_t got = 0;
    while (got < len) {
        const int r = recv(s, p + got, static_cast<int>(len - got), 0);
        if (r <= 0) {
            return false;
        }
        got += static_cast<size_t>(r);
    }
    return true;
}

bool SendAdbPacket(SOCKET hv, uint32_t cmd, uint32_t arg0, uint32_t arg1, const void* payload, uint32_t len) noexcept {
    uint32_t sum = 0;
    const auto* bytes = static_cast<const uint8_t*>(payload);
    for (uint32_t i = 0; i < len; ++i) {
        sum += bytes[i];
    }
    AdbPacketHeader hdr{};
    hdr.command = cmd;
    hdr.arg0 = arg0;
    hdr.arg1 = arg1;
    hdr.dataLength = len;
    hdr.dataCheck = sum;
    hdr.magic = cmd ^ 0xFFFFFFFFu;
    if (!SendExact(hv, &hdr, sizeof(hdr))) {
        return false;
    }
    if (len > 0 && !SendExact(hv, payload, len)) {
        return false;
    }
    return true;
}

bool RecvAdbPacket(SOCKET hv, AdbPacketHeader& hdr, std::vector<uint8_t>& payload) noexcept {
    if (!RecvExact(hv, &hdr, sizeof(hdr))) {
        return false;
    }
    if (hdr.magic != (hdr.command ^ 0xFFFFFFFFu) || hdr.dataLength > 1024u * 1024u) {
        return false;
    }
    payload.resize(hdr.dataLength);
    if (hdr.dataLength > 0 && !RecvExact(hv, payload.data(), hdr.dataLength)) {
        return false;
    }
    return true;
}

void CloseSocketSafe(SOCKET& s) noexcept {
    if (s != INVALID_SOCKET) {
        closesocket(s);
        s = INVALID_SOCKET;
    }
}

void RelayHalf(SOCKET from, SOCKET to, const std::atomic<bool>& stop, bool halfCloseDest) noexcept {
    char buf[16384];
    while (!stop.load(std::memory_order_acquire)) {
        const int n = recv(from, buf, static_cast<int>(sizeof(buf)), 0);
        if (n <= 0) {
            break;
        }
        int sent = 0;
        while (sent < n) {
            const int w = send(to, buf + sent, n - sent, 0);
            if (w <= 0) {
                return;
            }
            sent += w;
        }
    }
    if (halfCloseDest) {
        shutdown(to, SD_SEND);
    }
}

SOCKET ConnectHvSocket(const GUID& vmId, uint32_t vsockPort) noexcept {
    SOCKET hv = socket(AF_HYPERV, SOCK_STREAM, HV_PROTOCOL_RAW);
    if (hv == INVALID_SOCKET) {
        return INVALID_SOCKET;
    }

    SOCKADDR_HV addr{};
    addr.Family = AF_HYPERV;
    addr.Reserved = 0;
    addr.VmId = vmId;
    addr.ServiceId = MakeVsockServiceId(vsockPort);

    if (connect(hv, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        closesocket(hv);
        return INVALID_SOCKET;
    }
    return hv;
}

} // namespace

HvSocketProxy::~HvSocketProxy() {
    Stop();
}

SOCKET HvSocketProxy::CreateLoopbackListenerV4(uint16_t port) noexcept {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        return INVALID_SOCKET;
    }

    BOOL reuse = TRUE;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);

    if (bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR ||
        listen(s, SOMAXCONN) == SOCKET_ERROR) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

SOCKET HvSocketProxy::CreateLoopbackListenerV6(uint16_t port) noexcept {
    SOCKET s = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        return INVALID_SOCKET;
    }

    DWORD v6only = 1;
    setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&v6only), sizeof(v6only));
    BOOL reuse = TRUE;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in6 addr{};
    addr.sin6_family = AF_INET6;
    addr.sin6_addr = in6addr_loopback;
    addr.sin6_port = htons(port);

    if (bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR ||
        listen(s, SOMAXCONN) == SOCKET_ERROR) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

bool HvSocketProxy::Start(const GUID& vmId, uint16_t hostPort, uint32_t guestVsockPort) noexcept {
    Stop();

    vmId_ = vmId;
    hostPort_ = hostPort;
    guestVsockPort_ = guestVsockPort;
    tunnelGuestTcpPort_ = 0;
    stop_.store(false, std::memory_order_release);
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    v4Sock_ = CreateLoopbackListenerV4(hostPort_);
    v6Sock_ = CreateLoopbackListenerV6(hostPort_);
    if (!stopEvent_ || (v4Sock_ == INVALID_SOCKET && v6Sock_ == INVALID_SOCKET)) {
        Stop();
        return false;
    }

    running_.store(true, std::memory_order_release);
    if (v4Sock_ != INVALID_SOCKET) {
        v4Thread_ = std::thread([this]() { AcceptLoop(v4Sock_); });
    }
    if (v6Sock_ != INVALID_SOCKET) {
        v6Thread_ = std::thread([this]() { AcceptLoop(v6Sock_); });
    }
    return true;
}

bool HvSocketProxy::StartAdbTcpTunnel(
    const GUID& vmId,
    uint16_t hostPort,
    uint16_t guestTcpPort,
    uint32_t guestAdbVsockPort) noexcept {
    Stop();

    vmId_ = vmId;
    hostPort_ = hostPort;
    guestVsockPort_ = guestAdbVsockPort;
    tunnelGuestTcpPort_ = guestTcpPort;
    stop_.store(false, std::memory_order_release);
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    v4Sock_ = CreateLoopbackListenerV4(hostPort_);
    v6Sock_ = CreateLoopbackListenerV6(hostPort_);
    if (!stopEvent_ || (v4Sock_ == INVALID_SOCKET && v6Sock_ == INVALID_SOCKET)) {
        Stop();
        return false;
    }

    running_.store(true, std::memory_order_release);
    if (v4Sock_ != INVALID_SOCKET) {
        v4Thread_ = std::thread([this]() { AcceptLoop(v4Sock_); });
    }
    if (v6Sock_ != INVALID_SOCKET) {
        v6Thread_ = std::thread([this]() { AcceptLoop(v6Sock_); });
    }
    return true;
}

void HvSocketProxy::Stop() noexcept {
    stop_.store(true, std::memory_order_release);
    if (stopEvent_) {
        SetEvent(stopEvent_);
    }
    CloseSocketSafe(v4Sock_);
    CloseSocketSafe(v6Sock_);
    if (v4Thread_.joinable()) {
        v4Thread_.join();
    }
    if (v6Thread_.joinable()) {
        v6Thread_.join();
    }
    if (stopEvent_) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
    running_.store(false, std::memory_order_release);
}

void HvSocketProxy::AcceptLoop(SOCKET listener) noexcept {
    WSAEVENT acceptEvt = WSACreateEvent();
    if (acceptEvt == WSA_INVALID_EVENT) {
        return;
    }
    WSAEventSelect(listener, acceptEvt, FD_ACCEPT);
    HANDLE waits[2] = {stopEvent_, acceptEvt};

    while (!stop_.load(std::memory_order_acquire)) {
        const DWORD rc = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (rc == WAIT_OBJECT_0 || rc == WAIT_FAILED) {
            break;
        }
        WSANETWORKEVENTS nev{};
        WSAEnumNetworkEvents(listener, acceptEvt, &nev);
        for (;;) {
            SOCKET client = accept(listener, nullptr, nullptr);
            if (client == INVALID_SOCKET) {
                break;
            }
            u_long blocking = 0;
            WSAEventSelect(client, nullptr, 0);
            ioctlsocket(client, FIONBIO, &blocking);
            std::thread([this, client]() {
                if (tunnelGuestTcpPort_ != 0) {
                    HandleAdbTcpTunnelClient(client);
                } else {
                    HandleClient(client);
                }
            }).detach();
        }
    }
    WSACloseEvent(acceptEvt);
}

void HvSocketProxy::HandleClient(SOCKET tcpClient) noexcept {
    BOOL nodelay = TRUE;
    setsockopt(tcpClient, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

    SOCKET hv = ConnectHvSocket(vmId_, guestVsockPort_);
    if (hv == INVALID_SOCKET) {
        closesocket(tcpClient);
        return;
    }

    // Do NOT call shutdown(hv, SD_SEND) on AF_HYPERV (can stall VMBus teardown on short-lived connections).
    // Once guest closes hv, close tcpClient immediately so the upstream thread exits cleanly instead of hanging join().
    std::thread up([this, tcpClient, hv]() { RelayHalf(tcpClient, hv, stop_, false); });
    RelayHalf(hv, tcpClient, stop_, true);
    closesocket(tcpClient);
    up.join();

    closesocket(hv);
}

void HvSocketProxy::HandleAdbTcpTunnelClient(SOCKET tcpClient) noexcept {
    BOOL nodelay = TRUE;
    setsockopt(tcpClient, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

    SOCKET hv = ConnectHvSocket(vmId_, guestVsockPort_);
    if (hv == INVALID_SOCKET) {
        closesocket(tcpClient);
        return;
    }

    // 1. ADB CNXN handshake (ro.adb.secure=0 in OpenWsa guest, no RSA challenge)
    static constexpr char kCnxnBanner[] = "host::";
    if (!SendAdbPacket(hv, kAdbCnxn, kAdbVersion, kAdbMaxData, kCnxnBanner, sizeof(kCnxnBanner))) {
        closesocket(hv);
        closesocket(tcpClient);
        return;
    }

    AdbPacketHeader hdr{};
    std::vector<uint8_t> payload;
    uint32_t maxChunk = 32768u;
    bool cnxnOk = false;
    for (int i = 0; i < 8; ++i) {
        if (!RecvAdbPacket(hv, hdr, payload)) {
            break;
        }
        if (hdr.command == kAdbCnxn) {
            if (hdr.arg1 > 0 && hdr.arg1 < maxChunk) {
                maxChunk = hdr.arg1;
            }
            cnxnOk = true;
            break;
        }
    }
    if (!cnxnOk) {
        closesocket(hv);
        closesocket(tcpClient);
        return;
    }

    // 2. OPEN tcp:<tunnelGuestTcpPort_>\0
    const uint32_t localId = 1u;
    uint32_t remoteId = 0u;
    const std::string target = "tcp:" + std::to_string(tunnelGuestTcpPort_);
    if (!SendAdbPacket(hv, kAdbOpen, localId, 0u, target.c_str(), static_cast<uint32_t>(target.size() + 1))) {
        closesocket(hv);
        closesocket(tcpClient);
        return;
    }

    bool openOk = false;
    for (int i = 0; i < 16; ++i) {
        if (!RecvAdbPacket(hv, hdr, payload)) {
            break;
        }
        if (hdr.command == kAdbOkay && hdr.arg1 == localId) {
            remoteId = hdr.arg0;
            openOk = true;
            break;
        }
        if (hdr.command == kAdbClse && hdr.arg1 == localId) {
            break;
        }
    }
    if (!openOk || remoteId == 0u) {
        closesocket(hv);
        closesocket(tcpClient);
        return;
    }

    // 3. Full-duplex relay between tcpClient and ADB stream (localId <-> remoteId)
    std::mutex hvSendMtx;
    std::mutex flowMtx;
    std::condition_variable flowCv;
    bool canSend = true;
    std::atomic<bool> closed{false};

    std::thread up([&]() {
        std::vector<char> buf(maxChunk);
        while (!stop_.load(std::memory_order_acquire) && !closed.load(std::memory_order_acquire)) {
            const int n = recv(tcpClient, buf.data(), static_cast<int>(buf.size()), 0);
            if (n <= 0) {
                break;
            }
            {
                std::unique_lock lk(flowMtx);
                flowCv.wait(lk, [&]() {
                    return canSend || closed.load(std::memory_order_acquire) || stop_.load(std::memory_order_acquire);
                });
                if (closed.load(std::memory_order_acquire) || stop_.load(std::memory_order_acquire)) {
                    break;
                }
                canSend = false;
            }
            std::lock_guard sendLk(hvSendMtx);
            if (!SendAdbPacket(hv, kAdbWrte, localId, remoteId, buf.data(), static_cast<uint32_t>(n))) {
                break;
            }
        }
        {
            std::lock_guard sendLk(hvSendMtx);
            (void)SendAdbPacket(hv, kAdbClse, localId, remoteId, nullptr, 0u);
        }
        shutdown(hv, SD_SEND);
    });

    while (!stop_.load(std::memory_order_acquire)) {
        if (!RecvAdbPacket(hv, hdr, payload)) {
            break;
        }
        if (hdr.command == kAdbWrte && hdr.arg1 == localId) {
            if (!payload.empty() && !SendExact(tcpClient, payload.data(), payload.size())) {
                break;
            }
            std::lock_guard sendLk(hvSendMtx);
            if (!SendAdbPacket(hv, kAdbOkay, localId, remoteId, nullptr, 0u)) {
                break;
            }
        } else if (hdr.command == kAdbOkay && hdr.arg1 == localId) {
            {
                std::lock_guard lk(flowMtx);
                canSend = true;
            }
            flowCv.notify_all();
        } else if (hdr.command == kAdbClse && hdr.arg1 == localId) {
            break;
        }
    }

    closed.store(true, std::memory_order_release);
    flowCv.notify_all();
    shutdown(tcpClient, SD_BOTH);
    up.join();

    closesocket(hv);
    closesocket(tcpClient);
}

bool HvSocketProxy::RunGuestAdbShell(
    const GUID& vmId,
    const std::string& command,
    std::string& outOutput,
    uint32_t timeoutMs,
    uint32_t guestAdbVsockPort) noexcept {
    outOutput.clear();
    if (command.empty()) {
        return false;
    }

    SOCKET hv = ConnectHvSocket(vmId, guestAdbVsockPort);
    if (hv == INVALID_SOCKET) {
        return false;
    }

    const DWORD tv = (timeoutMs > 0) ? static_cast<DWORD>(timeoutMs) : 2500u;
    setsockopt(hv, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    setsockopt(hv, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));

    constexpr char kHostBanner[] = "host::";
    if (!SendAdbPacket(hv, kAdbCnxn, kAdbVersion, kAdbMaxData, kHostBanner, static_cast<uint32_t>(sizeof(kHostBanner)))) {
        closesocket(hv);
        return false;
    }

    AdbPacketHeader hdr{};
    std::vector<uint8_t> payload;
    if (!RecvAdbPacket(hv, hdr, payload) || hdr.command != kAdbCnxn) {
        closesocket(hv);
        return false;
    }

    constexpr uint32_t kLocalId = 1u;
    std::string dest = "shell:" + command;
    dest.push_back('\0');
    if (!SendAdbPacket(hv, kAdbOpen, kLocalId, 0u, dest.data(), static_cast<uint32_t>(dest.size()))) {
        closesocket(hv);
        return false;
    }

    uint32_t remoteId = 0u;
    bool opened = false;
    bool completed = false;
    constexpr size_t kMaxOutputBytes = 512u * 1024u;

    for (int iter = 0; iter < 512; ++iter) {
        if (!RecvAdbPacket(hv, hdr, payload)) {
            break;
        }
        if (hdr.command == kAdbOkay && hdr.arg1 == kLocalId) {
            remoteId = hdr.arg0;
            opened = true;
        } else if (hdr.command == kAdbWrte && hdr.arg1 == kLocalId) {
            if (remoteId == 0u) {
                remoteId = hdr.arg0;
            }
            if (!payload.empty() && outOutput.size() < kMaxOutputBytes) {
                const size_t avail = kMaxOutputBytes - outOutput.size();
                const size_t take = (std::min)(avail, payload.size());
                outOutput.append(reinterpret_cast<const char*>(payload.data()), take);
            }
            if (!SendAdbPacket(hv, kAdbOkay, kLocalId, remoteId, nullptr, 0u)) {
                break;
            }
        } else if (hdr.command == kAdbClse && hdr.arg1 == kLocalId) {
            if (remoteId != 0u) {
                (void)SendAdbPacket(hv, kAdbClse, kLocalId, remoteId, nullptr, 0u);
            }
            completed = opened;
            break;
        }
    }

    closesocket(hv);
    return completed;
}

} // namespace openwsa::client
