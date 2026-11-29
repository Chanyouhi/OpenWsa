#pragma once

#include <Windows.h>
#include <atomic>
#include <functional>
#include <string>
#include <thread>

namespace openwsa::recovery {

enum class NetServerMode {
    Bootloader = 0, // fastboot TCP active (is-userspace=no)
    Fastbootd = 1,  // fastboot TCP active (is-userspace=yes)
    Recovery = 2,   // adb recovery/sideload TCP active
    Offline = 3,
};

struct RecoveryNetCallbacks {
    std::function<NetServerMode()> getMode;
    std::function<bool()> isLocked;
    std::function<bool()> isOemUnlockAllowed;
    std::function<std::wstring()> getWsaDir;
    std::function<void(const std::wstring&)> log;
    std::function<void(float)> setProgress;
    std::function<void(bool, const std::wstring&)> setBusy;
    // Operations executed on behalf of fastboot / adb clients:
    std::function<bool(const std::wstring& part, const std::wstring& tempFilePath, std::wstring& errOut)> onFlashPartition;
    std::function<bool(const std::wstring& tempZipPath, std::wstring& errOut)> onSideloadFile;
    std::function<bool(std::wstring& errOut)> onEraseUserdata;
    std::function<bool(bool targetLocked, std::wstring& errOut)> onSetLockState;
    std::function<void(const std::wstring& target)> onRebootRequest; // "system"|"bootloader"|"recovery"|"fastboot"
};

// Background Winsock2 server hosting:
//  - Official AOSP Fastboot-over-TCP v1 on 127.0.0.1:5554 (when in Bootloader / Fastbootd)
//  - Official AOSP ADB Recovery / Sideload TCP transport on 127.0.0.1:58526 (when in Recovery)
class RecoveryNetServer {
public:
    RecoveryNetServer() = default;
    ~RecoveryNetServer();

    bool Start(RecoveryNetCallbacks cb);
    void Stop();

    uint16_t FastbootPort() const noexcept { return fastbootPort_; }
    uint16_t AdbPort() const noexcept { return adbPort_; }

private:
    void FastbootAcceptLoop();
    void AdbAcceptLoop();
    void HandleFastbootClient(uintptr_t sock);
    void HandleAdbClient(uintptr_t sock);

    RecoveryNetCallbacks cb_{};
    std::atomic<bool> running_{ false };
    uintptr_t fastbootListenSock_ = static_cast<uintptr_t>(~0ull);
    uintptr_t adbListenSock_ = static_cast<uintptr_t>(~0ull);
    uint16_t fastbootPort_ = 5554;
    uint16_t adbPort_ = 58526;
    std::thread fastbootThread_;
    std::thread adbThread_;
};

} // namespace openwsa::recovery
