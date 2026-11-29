#include "VmEventServer.h"

#include <sddl.h>
#include <cstring>

namespace openwsa::service {

namespace {

constexpr const wchar_t* kPipeSddl =
    L"D:(A;;GA;;;SY)(A;;GR;;;AU)(A;;GR;;;AC)";

void WideToUtf8Buf(const wchar_t* src, char* dst, size_t dstBytes) noexcept {
    if (!dst || dstBytes == 0) {
        return;
    }
    dst[0] = '\0';
    if (!src || !*src) {
        return;
    }
    const int n = WideCharToMultiByte(
        CP_UTF8,
        0,
        src,
        -1,
        dst,
        static_cast<int>(dstBytes),
        nullptr,
        nullptr);
    if (n <= 0) {
        dst[0] = '\0';
    }
}

void ClosePipeVector(std::vector<HANDLE>& pipes) noexcept {
    for (HANDLE h : pipes) {
        if (h != INVALID_HANDLE_VALUE && h != nullptr) {
            DisconnectNamedPipe(h);
            CloseHandle(h);
        }
    }
    pipes.clear();
}

} // namespace

VmEventServer::~VmEventServer() {
    Stop();
}

bool VmEventServer::Start() noexcept {
    if (started_.load(std::memory_order_acquire)) {
        return true;
    }

    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    publishEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!stopEvent_ || !publishEvent_) {
        Stop();
        return false;
    }

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            kPipeSddl,
            SDDL_REVISION_1,
            &pipeSd_,
            nullptr)) {
        pipeSd_ = nullptr;
    }

    started_.store(true, std::memory_order_release);
    thread_ = std::thread([this]() { ServerThreadMain(); });
    return true;
}

void VmEventServer::Stop() noexcept {
    if (stopEvent_) {
        SetEvent(stopEvent_);
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    started_.store(false, std::memory_order_release);

    if (publishEvent_) {
        CloseHandle(publishEvent_);
        publishEvent_ = nullptr;
    }
    if (stopEvent_) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
    if (pipeSd_) {
        LocalFree(pipeSd_);
        pipeSd_ = nullptr;
    }
}

void VmEventServer::PublishVmStarted(
    const GUID& vmId,
    const wchar_t* guestIp,
    const wchar_t* hostIp,
    uint32_t networkModeFlag) noexcept {
    {
        std::lock_guard lock(mutex_);
        ++state_.seq;
        state_.running = 1;
        state_.vmId = vmId;
        state_.networkModeFlag = networkModeFlag;
        WideToUtf8Buf(guestIp, state_.guestIp, sizeof(state_.guestIp));
        WideToUtf8Buf(hostIp, state_.hostIp, sizeof(state_.hostIp));
    }
    if (publishEvent_) {
        SetEvent(publishEvent_);
    }
}

void VmEventServer::PublishVmStopped(const GUID& vmId) noexcept {
    bool changed = false;
    const GUID zero{};
    {
        std::lock_guard lock(mutex_);
        if (state_.running != 0 && (IsEqualGUID(vmId, zero) || IsEqualGUID(state_.vmId, vmId))) {
            ++state_.seq;
            state_.running = 0;
            state_.vmId = {};
            state_.networkModeFlag = 0;
            std::memset(state_.guestIp, 0, sizeof(state_.guestIp));
            std::memset(state_.hostIp, 0, sizeof(state_.hostIp));
            changed = true;
        }
    }
    if (changed && publishEvent_) {
        SetEvent(publishEvent_);
    }
}

openwsa::shared::VmStatePacket VmEventServer::SnapshotState() const noexcept {
    std::lock_guard lock(mutex_);
    return state_;
}

HANDLE VmEventServer::CreateListeningPipe() const noexcept {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = pipeSd_;
    sa.bInheritHandle = FALSE;

    return CreateNamedPipeW(
        openwsa::shared::kVmEventsPipeName,
        PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
        PIPE_UNLIMITED_INSTANCES,
        sizeof(openwsa::shared::VmStatePacket) * 4,
        0,
        0,
        pipeSd_ ? &sa : nullptr);
}

bool VmEventServer::SendPacket(
    HANDLE pipe,
    HANDLE writeEvent,
    const openwsa::shared::VmStatePacket& pkt) noexcept {
    if (pipe == INVALID_HANDLE_VALUE || !pipe || !writeEvent) {
        return false;
    }

    ResetEvent(writeEvent);
    OVERLAPPED ov{};
    ov.hEvent = writeEvent;
    DWORD written = 0;
    const BOOL ok = WriteFile(pipe, &pkt, sizeof(pkt), &written, &ov);
    if (ok) {
        return written == sizeof(pkt);
    }

    const DWORD err = GetLastError();
    if (err != ERROR_IO_PENDING) {
        return false;
    }

    HANDLE waits[2] = {writeEvent, stopEvent_};
    const DWORD waitRc = WaitForMultipleObjects(2, waits, FALSE, 150);
    if (waitRc == WAIT_OBJECT_0) {
        if (!GetOverlappedResult(pipe, &ov, &written, FALSE)) {
            return false;
        }
        return written == sizeof(pkt);
    }

    CancelIoEx(pipe, &ov);
    return false;
}

void VmEventServer::ServerThreadMain() noexcept {
    HANDLE connectEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE writeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!connectEvent || !writeEvent) {
        if (connectEvent) CloseHandle(connectEvent);
        if (writeEvent) CloseHandle(writeEvent);
        return;
    }

    std::vector<HANDLE> clients;
    HANDLE listeningPipe = INVALID_HANDLE_VALUE;
    OVERLAPPED connectOv{};
    bool connectPending = false;
    uint32_t lastBroadcastSeq = 0;

    auto startAccept = [&]() {
        if (listeningPipe == INVALID_HANDLE_VALUE) {
            listeningPipe = CreateListeningPipe();
            if (listeningPipe == INVALID_HANDLE_VALUE) {
                return;
            }
        }
        ResetEvent(connectEvent);
        connectOv = {};
        connectOv.hEvent = connectEvent;
        const BOOL connectedNow = ConnectNamedPipe(listeningPipe, &connectOv);
        if (connectedNow || GetLastError() == ERROR_PIPE_CONNECTED) {
            SetEvent(connectEvent);
            connectPending = true;
        } else if (GetLastError() == ERROR_IO_PENDING) {
            connectPending = true;
        } else {
            CloseHandle(listeningPipe);
            listeningPipe = INVALID_HANDLE_VALUE;
            connectPending = false;
        }
    };

    startAccept();

    while (WaitForSingleObject(stopEvent_, 0) != WAIT_OBJECT_0) {
        HANDLE waits[3] = {stopEvent_, publishEvent_, connectEvent};
        const DWORD count = connectPending ? 3u : 2u;
        const DWORD timeoutMs = connectPending ? INFINITE : 250u;
        const DWORD rc = WaitForMultipleObjects(count, waits, FALSE, timeoutMs);
        if (rc == WAIT_OBJECT_0) {
            break;
        }

        if (!connectPending) {
            startAccept();
        }

        const auto snapshot = SnapshotState();
        if (snapshot.seq != lastBroadcastSeq) {
            lastBroadcastSeq = snapshot.seq;
            std::vector<HANDLE> aliveClients;
            aliveClients.reserve(clients.size());
            for (HANDLE client : clients) {
                if (SendPacket(client, writeEvent, snapshot)) {
                    aliveClients.push_back(client);
                } else {
                    DisconnectNamedPipe(client);
                    CloseHandle(client);
                }
            }
            clients.swap(aliveClients);
        }

        if (connectPending && WaitForSingleObject(connectEvent, 0) == WAIT_OBJECT_0) {
            DWORD dummy = 0;
            const bool accepted = GetOverlappedResult(listeningPipe, &connectOv, &dummy, FALSE) != FALSE;
            HANDLE newClient = listeningPipe;
            listeningPipe = INVALID_HANDLE_VALUE;
            connectPending = false;

            if (accepted && newClient != INVALID_HANDLE_VALUE) {
                const auto latest = SnapshotState();
                if (SendPacket(newClient, writeEvent, latest)) {
                    clients.push_back(newClient);
                } else {
                    DisconnectNamedPipe(newClient);
                    CloseHandle(newClient);
                }
            } else if (newClient != INVALID_HANDLE_VALUE) {
                CloseHandle(newClient);
            }
            startAccept();
        }
    }

    if (listeningPipe != INVALID_HANDLE_VALUE) {
        if (connectPending) {
            CancelIoEx(listeningPipe, &connectOv);
        }
        CloseHandle(listeningPipe);
        listeningPipe = INVALID_HANDLE_VALUE;
    }
    ClosePipeVector(clients);
    CloseHandle(writeEvent);
    CloseHandle(connectEvent);
}

} // namespace openwsa::service
