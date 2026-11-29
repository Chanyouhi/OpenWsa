#pragma once

#include "../Common/WsaVmStateShared.h"

#include <Windows.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

namespace openwsa::service {

class VmEventServer final {
public:
    VmEventServer() = default;
    ~VmEventServer();

    VmEventServer(const VmEventServer&) = delete;
    VmEventServer& operator=(const VmEventServer&) = delete;

    bool Start() noexcept;
    void Stop() noexcept;

    void PublishVmStarted(
        const GUID& vmId,
        const wchar_t* guestIp,
        const wchar_t* hostIp,
        uint32_t networkModeFlag) noexcept;
    void PublishVmStopped(const GUID& vmId) noexcept;

private:
    void ServerThreadMain() noexcept;
    HANDLE CreateListeningPipe() const noexcept;
    bool SendPacket(HANDLE pipe, HANDLE writeEvent, const openwsa::shared::VmStatePacket& pkt) noexcept;
    openwsa::shared::VmStatePacket SnapshotState() const noexcept;

    mutable std::mutex mutex_;
    openwsa::shared::VmStatePacket state_{
        openwsa::shared::kVmEventMagic,
        openwsa::shared::kVmEventVersion,
        0,
        0,
        {},
        0,
        0,
        {},
        {},
    };

    HANDLE stopEvent_ = nullptr;
    HANDLE publishEvent_ = nullptr;
    PSECURITY_DESCRIPTOR pipeSd_ = nullptr;
    std::thread thread_;
    std::atomic<bool> started_{false};
};

} // namespace openwsa::service
