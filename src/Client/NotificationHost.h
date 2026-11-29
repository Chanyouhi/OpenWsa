#pragma once

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace openwsa::client {

struct HostNotificationInfo {
    std::string packageName;
    int32_t id = 0;
    std::string tag;
    std::string appName;
    std::string title;
    std::string text;
    std::vector<uint8_t> iconPng;
};

// Bridges Android Notification channel messages to Windows 11 native Action Center Toasts.
class NotificationHost final {
public:
    NotificationHost() = default;
    ~NotificationHost() = default;

    NotificationHost(const NotificationHost&) = delete;
    NotificationHost& operator=(const NotificationHost&) = delete;

    bool ShowNotification(const HostNotificationInfo& info) noexcept;
    bool CancelNotification(const std::string& packageName, int32_t id, const std::string& tag) noexcept;

    uint64_t NotificationsPosted() const noexcept { return postedCount_.load(std::memory_order_acquire); }

    static std::wstring EscapeXml(const std::wstring& s) noexcept;
    static std::wstring BuildToastXml(
        const std::wstring& appName,
        const std::wstring& title,
        const std::wstring& text,
        const std::wstring& iconPath,
        const std::wstring& launchArg) noexcept;
    static bool SelfTest() noexcept;

private:
    std::wstring SaveIconPngLocked(const std::string& packageName, const std::vector<uint8_t>& pngBytes) noexcept;
    static std::wstring MakeWinRtTag(int32_t id, const std::string& tag) noexcept;
    static std::wstring MakeWinRtGroup(const std::string& packageName) noexcept;

    std::mutex mutex_;
    std::atomic<uint64_t> postedCount_{0};
};

} // namespace openwsa::client
