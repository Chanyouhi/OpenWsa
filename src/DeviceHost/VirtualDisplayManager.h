#pragma once

#include <Windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace openwsa::devicehost {

struct VirtualDisplayHostOps {
    std::function<bool(uint64_t hwcId, uint32_t width, uint32_t height, uint32_t dpi, bool connected)> sendHotplugDisplay;
    std::function<bool(uint64_t wsaDisplayId, uint32_t dpi, int32_t left, int32_t top, int32_t right, int32_t bottom)> sendUpdateDisplayInfo;
    std::function<bool(int32_t taskId, uint64_t wsaDisplayId, int32_t left, int32_t top, int32_t right, int32_t bottom)> sendUpdateWindow;
    std::function<void(int32_t taskId, uint64_t wsaDisplayId, int32_t left, int32_t top, int32_t right, int32_t bottom,
        const std::wstring& title, const std::string& packageName)> notifyTaskDisplayBound;
    std::function<void(uint64_t hwcDisplayId)> purgeDisplayCaches;
    std::function<bool(const std::string& cmd, std::string& outOutput)> runGuestShell;
    std::function<bool(const std::string& cmd, std::string& outLine)> queryBridge;
    std::function<uint64_t()> getPrimaryWsaDisplayId;
};

struct ParsedViewportInfo {
    int32_t androidDisplayId = -1;
    uint64_t wsaDisplayId = 0;
    uint32_t deviceWidth = 0;
    uint32_t deviceHeight = 0;
};

// Path-A Per-Window VirtualDisplay Manager (ZERO Android OS / ROM / APK modifications).
// Allocates a dedicated HWC virtual display (EMU_display_1..15) per top-level Android app task
// so every window gets its own exact screen == outerWidth x outerHeight coordinate space.
// Purely event-driven: single background worker sleeps at 0% CPU until Shell/UI events arrive.
class VirtualDisplayManager final {
public:
    static constexpr uint64_t kMinVirtualDisplayId = 1u;
    static constexpr uint64_t kMaxVirtualDisplayId = 15u;

    VirtualDisplayManager() = default;
    ~VirtualDisplayManager();

    VirtualDisplayManager(const VirtualDisplayManager&) = delete;
    VirtualDisplayManager& operator=(const VirtualDisplayManager&) = delete;

    void Start(VirtualDisplayHostOps ops, uint32_t maxWidth, uint32_t maxHeight, uint32_t defaultDpi) noexcept;
    void Stop() noexcept;
    void ResetForGuestRestart() noexcept;

    // Called from RcmServer::HandleShellMessage whenever Android reports a task window.
    // Returns true if DisplayHost should suppress forwarding a stale Display-0 update while
    // this task is already bound to a dedicated virtual display.
    bool OnShellTaskEvent(
        int32_t taskId,
        uint64_t wsaDisplayId,
        int32_t left,
        int32_t top,
        int32_t right,
        int32_t bottom,
        const std::wstring& title,
        const std::string& packageName,
        bool visible) noexcept;

    // Called when UI requests resizing a task window.
    // Returns true if handled via per-window VirtualDisplay hotplug+resize; false to fall back to Display 0.
    bool OnTaskResizeRequested(
        int32_t taskId,
        int32_t left,
        int32_t top,
        int32_t right,
        int32_t bottom) noexcept;

    // Called on Shell::RemoveWindow or UI WM_CLOSE.
    void OnTaskClosed(int32_t taskId) noexcept;

    // Called when UI activates/focuses a task window (e.g. right after cold-boot morph reveal).
    // Triggers a one-time DisplayManager screen-metrics refresh so Blink's window.screen updates
    // from Display 0 (1920x1080) to EMU_display_N immediately upon first appearance.
    void OnTaskFocused(int32_t taskId) noexcept;

    // Called when host monitor DPI/bounds change.
    void OnDisplayMetricsChanged(uint32_t maxWidth, uint32_t maxHeight, uint32_t newDpi) noexcept;

    // Query helper: returns bound hwcDisplayId (1..15) or 0 if task is on primary Display 0.
    uint64_t GetTaskVirtualDisplayId(int32_t taskId) const noexcept;

    // Reverse query helper: returns bound taskId (>2) for a dedicated secondary hwcDisplayId (1..15),
    // or 0 if unbound/migrating/Display 0. Used by RcmServer to attribute Android 15 AIDL IComposer3
    // layers (which no longer carry legacy HIDL 2.4 com.microsoft.wsa.taskid generic metadata).
    int32_t GetBoundTaskForHwcDisplay(uint64_t hwcDisplayId) const noexcept;

    // Query helper: returns active taskId for packageName if already bound/attaching to a VirtualDisplay, or 0.
    int32_t FindActiveTaskByPackage(const std::string& packageName) const noexcept;

    // Query helper: peeks a pre-warmed standby virtual display (if parked & idle) so LaunchUri can
    // start the app natively on --display <androidDisplayId> with ZERO Display-0 migration!
    bool PeekStandbyDisplay(
        int32_t& outAndroidDisplayId,
        uint64_t& outWsaDisplayId,
        uint64_t& outHwcDisplayId) const noexcept;

    // Pre-sizes the parked standby virtual display to the target package's remembered bounds
    // BEFORE VD_LAUNCH so Android renders Frame #0 at the exact remembered size (zero squish-pop!).
    void PrepareStandbyForPackage(const std::string& packageName) noexcept;

    static bool ParseViewportForPort(
        const std::string& dumpsysOutput,
        uint64_t physicalPort,
        ParsedViewportInfo& outInfo) noexcept;

    static bool SelfTest() noexcept;

private:
    struct SlotState {
        uint64_t hwcDisplayId = 0;
        int32_t androidDisplayId = -1;
        uint64_t wsaDisplayId = 0;
        int32_t taskId = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t dpi = 160;
        bool bound = false;
        bool migrating = false;
        bool screenRefreshed = false;
        bool pendingFocusRefresh = false;
        uint32_t pendingResizeW = 0;
        uint32_t pendingResizeH = 0;
        std::wstring title;
        std::string packageName;
    };

    struct StandbySlot {
        uint64_t hwcDisplayId = 0;
        int32_t androidDisplayId = -1;
        uint64_t wsaDisplayId = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t dpi = 160;
        bool valid = false;
    };

    enum class JobType {
        AttachTask,
        ResizeTask,
        RefreshScreen,
        UpdateDpi,
        CloseTask,
        ResetStandby,
    };

    struct Job {
        JobType type = JobType::AttachTask;
        int32_t taskId = 0;
        uint64_t hwcDisplayId = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t dpi = 160;
        bool reusedStandby = false;
        int32_t standbyAndroidDisplayId = -1;
        uint64_t standbyWsaDisplayId = 0;
        uint32_t standbyWidth = 0;
        uint32_t standbyHeight = 0;
        uint32_t standbyDpi = 160;
        std::wstring title;
        std::string packageName;
    };

    void WorkerLoop() noexcept;
    void HandleAttachJob(const Job& job) noexcept;
    void HandleResizeJob(const Job& job) noexcept;
    void HandleRefreshScreenJob(int32_t taskId) noexcept;
    void HandleUpdateDpiJob(uint32_t newDpi) noexcept;
    void HandleCloseJob(int32_t taskId, uint64_t hwcIdHint) noexcept;
    void HandleResetStandbyJob(const Job& job) noexcept;
    uint64_t AllocateFreeHwcIdLocked() const noexcept;
    bool HasPendingResizeOrCloseLocked(int32_t taskId) const noexcept;
    bool InterruptibleSleepMs(uint32_t ms) noexcept;
    bool WaitForResizeSettleMs(uint32_t ms, int32_t taskId) noexcept;
    static bool ShouldManagePackage(const std::string& pkg) noexcept;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Job> queue_;
    std::unordered_map<int32_t, SlotState> taskSlots_;
    std::unordered_map<int32_t, uint64_t> recentlyClosedTasks_;
    std::unordered_set<int32_t> ignoredTasks_;
    std::unordered_map<uint64_t, int32_t> hwcToTask_;
    std::unordered_map<uint64_t, int32_t> wsaToTask_;
    StandbySlot standby_;
    bool keepStandbyDisplay_ = true;

    VirtualDisplayHostOps ops_;
    uint32_t maxWidth_ = 1920;
    uint32_t maxHeight_ = 1080;
    uint32_t defaultDpi_ = 160;
    uint64_t generation_ = 0;
    bool running_ = false;
    bool stop_ = false;
    std::thread worker_;
};

} // namespace openwsa::devicehost
