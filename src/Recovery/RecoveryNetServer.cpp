#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include "RecoveryNetServer.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#pragma comment(lib, "ws2_32.lib")

namespace openwsa::recovery {
namespace {

constexpr uint32_t kAdbCnxn = 0x4e584e43u; // "CNXN"
constexpr uint32_t kAdbOpen = 0x4e45504fu; // "OPEN"
constexpr uint32_t kAdbOkay = 0x59414b4fu; // "OKAY"
constexpr uint32_t kAdbClse = 0x45534c43u; // "CLSE"
constexpr uint32_t kAdbWrte = 0x45545257u; // "WRTE"
constexpr uint32_t kAdbVersion = 0x01000001u;
constexpr uint32_t kAdbMaxData = 256u * 1024u;

#pragma pack(push, 1)
struct AdbMsg {
    uint32_t command;
    uint32_t arg0;
    uint32_t arg1;
    uint32_t dataLength;
    uint32_t dataCheck;
    uint32_t magic;
};
#pragma pack(pop)

std::wstring Utf8ToW(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string WToUtf8(const std::wstring& ws) {
    if (ws.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), out.data(), n, nullptr, nullptr);
    return out;
}

bool RecvExact(SOCKET s, void* buf, size_t len) noexcept {
    char* p = static_cast<char*>(buf);
    size_t got = 0;
    while (got < len) {
        const int chunk = static_cast<int>((std::min)(len - got, static_cast<size_t>(65536)));
        const int r = recv(s, p + got, chunk, 0);
        if (r <= 0) return false;
        got += static_cast<size_t>(r);
    }
    return true;
}

bool SendExact(SOCKET s, const void* buf, size_t len) noexcept {
    const char* p = static_cast<const char*>(buf);
    size_t sent = 0;
    while (sent < len) {
        const int chunk = static_cast<int>((std::min)(len - sent, static_cast<size_t>(65536)));
        const int r = send(s, p + sent, chunk, 0);
        if (r <= 0) return false;
        sent += static_cast<size_t>(r);
    }
    return true;
}

uint64_t ReadBe64(const uint8_t b[8]) noexcept {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | b[i];
    return v;
}

void WriteBe64(uint8_t b[8], uint64_t v) noexcept {
    for (int i = 7; i >= 0; --i) { b[i] = static_cast<uint8_t>(v & 0xFFu); v >>= 8; }
}

bool FastbootSendPacket(SOCKET s, const std::string& msg) noexcept {
    uint8_t hdr[8]{};
    WriteBe64(hdr, static_cast<uint64_t>(msg.size()));
    return SendExact(s, hdr, 8) && (msg.empty() || SendExact(s, msg.data(), msg.size()));
}

bool FastbootRecvPacketHeader(SOCKET s, uint64_t& outLen) noexcept {
    uint8_t hdr[8]{};
    if (!RecvExact(s, hdr, 8)) return false;
    outLen = ReadBe64(hdr);
    return true;
}

uint32_t AdbChecksum(const uint8_t* data, size_t len) noexcept {
    uint32_t sum = 0;
    for (size_t i = 0; i < len; ++i) sum += data[i];
    return sum;
}

bool AdbSend(SOCKET s, uint32_t cmd, uint32_t arg0, uint32_t arg1, const void* payload, size_t len) noexcept {
    AdbMsg m{};
    m.command = cmd;
    m.arg0 = arg0;
    m.arg1 = arg1;
    m.dataLength = static_cast<uint32_t>(len);
    m.dataCheck = AdbChecksum(static_cast<const uint8_t*>(payload), len);
    m.magic = cmd ^ 0xFFFFFFFFu;
    return SendExact(s, &m, sizeof(m)) && (len == 0 || SendExact(s, payload, len));
}

bool AdbRecv(SOCKET s, AdbMsg& outMsg, std::vector<uint8_t>& outPayload) noexcept {
    if (!RecvExact(s, &outMsg, sizeof(outMsg))) return false;
    if (outMsg.magic != (outMsg.command ^ 0xFFFFFFFFu)) return false;
    if (outMsg.dataLength > 4u * 1024u * 1024u) return false;
    outPayload.resize(outMsg.dataLength);
    if (outMsg.dataLength > 0 && !RecvExact(s, outPayload.data(), outMsg.dataLength)) return false;
    return true;
}

SOCKET BindLoopback(uint16_t port) noexcept {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return INVALID_SOCKET;
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 || listen(s, 4) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

std::wstring MakeTempFilePath(const wchar_t* prefix) {
    wchar_t tmp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp);
    return (std::filesystem::path(tmp) / (std::wstring(prefix) + L"_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()) + L".bin")).wstring();
}

} // namespace

RecoveryNetServer::~RecoveryNetServer() {
    Stop();
}

bool RecoveryNetServer::Start(RecoveryNetCallbacks cb) {
    if (running_.exchange(true)) return true;
    cb_ = std::move(cb);

    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        running_.store(false);
        return false;
    }

    SOCKET fb = BindLoopback(fastbootPort_);
    fastbootListenSock_ = static_cast<uintptr_t>(fb);
    if (fb != INVALID_SOCKET) {
        fastbootThread_ = std::thread(&RecoveryNetServer::FastbootAcceptLoop, this);
    }

    SOCKET ad = BindLoopback(adbPort_);
    adbListenSock_ = static_cast<uintptr_t>(ad);
    if (ad != INVALID_SOCKET) {
        adbThread_ = std::thread(&RecoveryNetServer::AdbAcceptLoop, this);
    }
    return (fb != INVALID_SOCKET || ad != INVALID_SOCKET);
}

void RecoveryNetServer::Stop() {
    if (!running_.exchange(false)) return;
    if (fastbootListenSock_ != static_cast<uintptr_t>(INVALID_SOCKET)) {
        closesocket(static_cast<SOCKET>(fastbootListenSock_));
        fastbootListenSock_ = static_cast<uintptr_t>(INVALID_SOCKET);
    }
    if (adbListenSock_ != static_cast<uintptr_t>(INVALID_SOCKET)) {
        closesocket(static_cast<SOCKET>(adbListenSock_));
        adbListenSock_ = static_cast<uintptr_t>(INVALID_SOCKET);
    }
    if (fastbootThread_.joinable()) fastbootThread_.join();
    if (adbThread_.joinable()) adbThread_.join();
    WSACleanup();
}

void RecoveryNetServer::FastbootAcceptLoop() {
    const SOCKET listenSock = static_cast<SOCKET>(fastbootListenSock_);
    while (running_.load()) {
        SOCKET client = accept(listenSock, nullptr, nullptr);
        if (client == INVALID_SOCKET) break;
        HandleFastbootClient(static_cast<uintptr_t>(client));
        closesocket(client);
    }
}

void RecoveryNetServer::HandleFastbootClient(uintptr_t sockVal) {
    const SOCKET s = static_cast<SOCKET>(sockVal);
    char hello[4]{};
    if (!RecvExact(s, hello, 4) || std::memcmp(hello, "FB01", 4) != 0) {
        return;
    }
    if (!SendExact(s, "FB01", 4)) {
        return;
    }

    std::wstring stagedFile;
    auto cleanupStaged = [&]() {
        if (!stagedFile.empty()) {
            DeleteFileW(stagedFile.c_str());
            stagedFile.clear();
        }
    };

    while (running_.load()) {
        uint64_t pktLen = 0;
        if (!FastbootRecvPacketHeader(s, pktLen) || pktLen == 0 || pktLen > 4096) {
            break;
        }
        std::string cmd(static_cast<size_t>(pktLen), '\0');
        if (!RecvExact(s, cmd.data(), cmd.size())) {
            break;
        }
        while (!cmd.empty() && cmd.back() == '\0') cmd.pop_back();

        const NetServerMode mode = cb_.getMode ? cb_.getMode() : NetServerMode::Bootloader;
        if (mode == NetServerMode::Recovery) {
            FastbootSendPacket(s, "FAILDevice is in Recovery mode; switch to Bootloader or fastbootd");
            continue;
        }

        if (cmd.rfind("getvar:", 0) == 0) {
            const std::string var = cmd.substr(7);
            const bool unlocked = cb_.isLocked ? !cb_.isLocked() : false;
            const bool userspace = (mode == NetServerMode::Fastbootd);
            if (var == "all") {
                FastbootSendPacket(s, "INFOproduct: openwsa");
                FastbootSendPacket(s, "INFOvariant: x86_64");
                FastbootSendPacket(s, "INFOversion-bootloader: openwsa-2.2");
                FastbootSendPacket(s, std::string("INFOunlocked: ") + (unlocked ? "yes" : "no"));
                FastbootSendPacket(s, std::string("INFOis-userspace: ") + (userspace ? "yes" : "no"));
                FastbootSendPacket(s, "INFOmax-download-size: 0x80000000");
                FastbootSendPacket(s, "INFOslot-count: 1");
                FastbootSendPacket(s, "INFOcurrent-slot: a");
                FastbootSendPacket(s, "INFOpartition-type:boot: raw");
                FastbootSendPacket(s, "INFOpartition-type:system: ext4");
                FastbootSendPacket(s, "INFOpartition-type:product: ext4");
                FastbootSendPacket(s, "INFOpartition-type:system_ext: ext4");
                FastbootSendPacket(s, "INFOpartition-type:vendor: ext4");
                FastbootSendPacket(s, "OKAY");
            } else if (var == "product") {
                FastbootSendPacket(s, "OKAYopenwsa");
            } else if (var == "variant") {
                FastbootSendPacket(s, "OKAYx86_64");
            } else if (var == "unlocked") {
                FastbootSendPacket(s, unlocked ? "OKAYyes" : "OKAYno");
            } else if (var == "is-userspace") {
                FastbootSendPacket(s, userspace ? "OKAYyes" : "OKAYno");
            } else if (var == "max-download-size") {
                FastbootSendPacket(s, "OKAY0x80000000");
            } else if (var == "slot-count") {
                FastbootSendPacket(s, "OKAY1");
            } else if (var == "current-slot") {
                FastbootSendPacket(s, "OKAYa");
            } else if (var == "version-bootloader") {
                FastbootSendPacket(s, "OKAYopenwsa-2.2");
            } else if (var.rfind("partition-type:", 0) == 0) {
                FastbootSendPacket(s, var == "partition-type:boot" ? "OKAYraw" : "OKAYext4");
            } else if (var.rfind("has-slot:", 0) == 0) {
                FastbootSendPacket(s, "OKAYno");
            } else if (var.rfind("is-logical:", 0) == 0) {
                FastbootSendPacket(s, "OKAYno");
            } else {
                FastbootSendPacket(s, "OKAY");
            }
            continue;
        }

        if (cmd.rfind("download:", 0) == 0) {
            const uint64_t totalBytes = std::strtoull(cmd.substr(9).c_str(), nullptr, 16);
            if (totalBytes == 0 || totalBytes > (4ull * 1024ull * 1024ull * 1024ull)) {
                FastbootSendPacket(s, "FAILInvalid download size");
                continue;
            }
            cleanupStaged();
            stagedFile = MakeTempFilePath(L"openwsa_fb");
            HANDLE hFile = CreateFileW(stagedFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile == INVALID_HANDLE_VALUE) {
                FastbootSendPacket(s, "FAILCannot create staging file");
                continue;
            }
            char dataAck[16]{};
            snprintf(dataAck, sizeof(dataAck), "DATA%08llx", static_cast<unsigned long long>(totalBytes & 0xFFFFFFFFull));
            if (!FastbootSendPacket(s, dataAck)) {
                CloseHandle(hFile);
                cleanupStaged();
                break;
            }

            if (cb_.setBusy) cb_.setBusy(true, L"fastboot: Receiving image...");
            if (cb_.log) cb_.log(L"fastboot: receiving " + std::to_wstring(totalBytes / (1024ull * 1024ull)) + L" MB...");

            uint64_t received = 0;
            bool rxOk = true;
            std::vector<uint8_t> buf(256 * 1024);
            while (received < totalBytes) {
                uint64_t chunkLen = 0;
                if (!FastbootRecvPacketHeader(s, chunkLen) || chunkLen == 0) {
                    rxOk = false;
                    break;
                }
                uint64_t rem = chunkLen;
                while (rem > 0) {
                    const size_t take = static_cast<size_t>((std::min)(rem, static_cast<uint64_t>(buf.size())));
                    if (!RecvExact(s, buf.data(), take)) { rxOk = false; break; }
                    DWORD wr = 0;
                    if (!WriteFile(hFile, buf.data(), static_cast<DWORD>(take), &wr, nullptr) || wr != take) { rxOk = false; break; }
                    rem -= take;
                    received += take;
                }
                if (!rxOk) break;
                if (cb_.setProgress) cb_.setProgress(static_cast<float>(received) / static_cast<float>(totalBytes));
            }
            CloseHandle(hFile);
            if (cb_.setBusy) cb_.setBusy(false, L"");

            if (!rxOk || received != totalBytes) {
                cleanupStaged();
                FastbootSendPacket(s, "FAILDownload interrupted");
                break;
            }
            FastbootSendPacket(s, "OKAY");
            continue;
        }

        if (cmd.rfind("flash:", 0) == 0) {
            const std::wstring part = Utf8ToW(cmd.substr(6));
            if (cb_.isLocked && cb_.isLocked()) {
                FastbootSendPacket(s, "FAILFlashing is not allowed in Lock State");
                continue;
            }
            if (stagedFile.empty()) {
                FastbootSendPacket(s, "FAILNo downloaded image buffer");
                continue;
            }
            std::wstring err;
            const bool ok = cb_.onFlashPartition && cb_.onFlashPartition(part, stagedFile, err);
            cleanupStaged();
            if (ok) {
                FastbootSendPacket(s, "OKAY");
            } else {
                FastbootSendPacket(s, "FAIL" + WToUtf8(err.empty() ? L"Flash failed" : err));
            }
            continue;
        }

        if (cmd == "erase:userdata" || cmd == "erase:metadata") {
            std::wstring err;
            const bool ok = cb_.onEraseUserdata && cb_.onEraseUserdata(err);
            FastbootSendPacket(s, ok ? "OKAY" : ("FAIL" + WToUtf8(err)));
            continue;
        }

        if (cmd == "flashing unlock" || cmd == "oem unlock") {
            if (cb_.isOemUnlockAllowed && !cb_.isOemUnlockAllowed()) {
                FastbootSendPacket(s, "FAILOEM unlocking is not allowed");
                continue;
            }
            std::wstring err;
            const bool ok = cb_.onSetLockState && cb_.onSetLockState(false, err);
            FastbootSendPacket(s, ok ? "OKAY" : ("FAIL" + WToUtf8(err)));
            continue;
        }

        if (cmd == "flashing lock" || cmd == "oem lock") {
            std::wstring err;
            const bool ok = cb_.onSetLockState && cb_.onSetLockState(true, err);
            FastbootSendPacket(s, ok ? "OKAY" : ("FAIL" + WToUtf8(err)));
            continue;
        }

        if (cmd == "reboot") {
            FastbootSendPacket(s, "OKAY");
            if (cb_.onRebootRequest) cb_.onRebootRequest(L"system");
            break;
        }
        if (cmd == "reboot-bootloader") {
            FastbootSendPacket(s, "OKAY");
            if (cb_.onRebootRequest) cb_.onRebootRequest(L"bootloader");
            continue;
        }
        if (cmd == "reboot-recovery") {
            FastbootSendPacket(s, "OKAY");
            if (cb_.onRebootRequest) cb_.onRebootRequest(L"recovery");
            continue;
        }
        if (cmd == "reboot-fastboot") {
            FastbootSendPacket(s, "OKAY");
            if (cb_.onRebootRequest) cb_.onRebootRequest(L"fastboot");
            continue;
        }

        FastbootSendPacket(s, "FAILUnknown command: " + cmd);
    }

    cleanupStaged();
}

void RecoveryNetServer::AdbAcceptLoop() {
    const SOCKET listenSock = static_cast<SOCKET>(adbListenSock_);
    while (running_.load()) {
        SOCKET client = accept(listenSock, nullptr, nullptr);
        if (client == INVALID_SOCKET) break;
        HandleAdbClient(static_cast<uintptr_t>(client));
        closesocket(client);
    }
}

void RecoveryNetServer::HandleAdbClient(uintptr_t sockVal) {
    const SOCKET s = static_cast<SOCKET>(sockVal);
    uint32_t nextLocalId = 1;

    while (running_.load()) {
        AdbMsg msg{};
        std::vector<uint8_t> payload;
        if (!AdbRecv(s, msg, payload)) {
            break;
        }

        const NetServerMode mode = cb_.getMode ? cb_.getMode() : NetServerMode::Bootloader;
        if (msg.command == kAdbCnxn) {
            // Only advertise 'recovery' when in Recovery mode; in Bootloader/Fastbootd, refuse ADB like a real Pixel!
            if (mode != NetServerMode::Recovery) {
                break;
            }
            const std::string banner =
                "recovery::ro.product.name=openwsa;ro.product.model=OpenWSA;ro.product.device=openwsa;features=cmd,sideload;";
            if (!AdbSend(s, kAdbCnxn, kAdbVersion, kAdbMaxData, banner.data(), banner.size())) {
                break;
            }
            if (cb_.log) cb_.log(L"adb: host connected (recovery/sideload ready).");
            continue;
        }

        if (msg.command == kAdbOpen) {
            const uint32_t remoteId = msg.arg0;
            const uint32_t localId = nextLocalId++;
            std::string service(reinterpret_cast<const char*>(payload.data()), payload.size());
            while (!service.empty() && service.back() == '\0') service.pop_back();

            auto sendTextAndClose = [&](const std::string& text) {
                AdbSend(s, kAdbOkay, localId, remoteId, nullptr, 0);
                if (!text.empty()) {
                    AdbSend(s, kAdbWrte, localId, remoteId, text.data(), text.size());
                    AdbMsg ack{}; std::vector<uint8_t> tmp;
                    AdbRecv(s, ack, tmp);
                }
                AdbSend(s, kAdbClse, localId, remoteId, nullptr, 0);
            };

            if (service.rfind("reboot:", 0) == 0) {
                const std::string target = service.substr(7);
                sendTextAndClose("");
                if (cb_.onRebootRequest) {
                    if (target == "bootloader") cb_.onRebootRequest(L"bootloader");
                    else if (target == "fastboot") cb_.onRebootRequest(L"fastboot");
                    else if (target == "recovery") cb_.onRebootRequest(L"recovery");
                    else cb_.onRebootRequest(L"system");
                }
                if (target.empty() || target == "system") break;
                continue;
            }

            // Official AOSP 'adb sideload <rom.zip>' protocol: sideload-host:<file_size>:<block_size>
            if (service.rfind("sideload-host:", 0) == 0) {
                const std::string rest = service.substr(14);
                const size_t colon = rest.find(':');
                const uint64_t totalSize = (colon != std::string::npos) ? std::strtoull(rest.substr(0, colon).c_str(), nullptr, 10) : 0;
                const uint64_t blockSize = (colon != std::string::npos) ? std::strtoull(rest.substr(colon + 1).c_str(), nullptr, 10) : 65536;
                if (totalSize == 0 || blockSize == 0 || blockSize > (4ull * 1024ull * 1024ull)) {
                    AdbSend(s, kAdbClse, localId, remoteId, nullptr, 0);
                    continue;
                }

                AdbSend(s, kAdbOkay, localId, remoteId, nullptr, 0);
                const std::wstring tempFile = MakeTempFilePath(L"openwsa_sideload");
                HANDLE hFile = CreateFileW(tempFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hFile == INVALID_HANDLE_VALUE) {
                    AdbSend(s, kAdbClse, localId, remoteId, nullptr, 0);
                    continue;
                }

                if (cb_.setBusy) cb_.setBusy(true, L"adb sideload: Receiving package...");
                if (cb_.log) cb_.log(L"adb sideload: receiving " + std::to_wstring(totalSize / (1024ull * 1024ull)) + L" MB...");

                const uint64_t numBlocks = (totalSize + blockSize - 1ull) / blockSize;
                uint64_t writtenTotal = 0;
                bool rxOk = true;

                for (uint64_t blk = 0; blk < numBlocks && running_.load(); ++blk) {
                    char req[16]{};
                    snprintf(req, sizeof(req), "%08llu", static_cast<unsigned long long>(blk));
                    if (!AdbSend(s, kAdbWrte, localId, remoteId, req, 8)) { rxOk = false; break; }

                    const uint64_t expectedBytes = (std::min)(blockSize, totalSize - writtenTotal);
                    uint64_t gotBlock = 0;
                    while (gotBlock < expectedBytes) {
                        AdbMsg m{}; std::vector<uint8_t> chunk;
                        if (!AdbRecv(s, m, chunk)) { rxOk = false; break; }
                        if (m.command == kAdbOkay) continue;
                        if (m.command == kAdbWrte && !chunk.empty()) {
                            DWORD wr = 0;
                            if (!WriteFile(hFile, chunk.data(), static_cast<DWORD>(chunk.size()), &wr, nullptr) || wr != chunk.size()) {
                                rxOk = false; break;
                            }
                            gotBlock += chunk.size();
                            writtenTotal += chunk.size();
                            if (!AdbSend(s, kAdbOkay, localId, remoteId, nullptr, 0)) { rxOk = false; break; }
                        } else if (m.command == kAdbClse) {
                            rxOk = false; break;
                        }
                    }
                    if (!rxOk) break;
                    if (cb_.setProgress) cb_.setProgress(static_cast<float>(writtenTotal) / static_cast<float>(totalSize));
                }

                CloseHandle(hFile);
                if (cb_.setBusy) cb_.setBusy(false, L"");

                if (rxOk && writtenTotal == totalSize) {
                    AdbSend(s, kAdbWrte, localId, remoteId, "DONEDONE", 8);
                    std::wstring err;
                    const bool ok = cb_.onSideloadFile && cb_.onSideloadFile(tempFile, err);
                    DeleteFileW(tempFile.c_str());
                    if (!ok && cb_.log) cb_.log(L"E: Sideload failed: " + err);
                } else {
                    DeleteFileW(tempFile.c_str());
                    if (cb_.log) cb_.log(L"E: adb sideload stream interrupted.");
                }
                AdbSend(s, kAdbClse, localId, remoteId, nullptr, 0);
                continue;
            }

            if (service.rfind("shell:", 0) == 0 || service.rfind("shell,", 0) == 0) {
                sendTextAndClose("OpenWSA Recovery mode — use 'adb sideload <rom.zip>' or 'adb reboot [bootloader|fastboot]'.\n");
                continue;
            }

            AdbSend(s, kAdbClse, localId, remoteId, nullptr, 0);
        }
    }
}

} // namespace openwsa::recovery
