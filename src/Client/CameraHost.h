#pragma once

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace openwsa::client {

struct HostCameraDevice {
    int32_t cameraId = 0;
    std::string symlink;
    std::string friendlyName;
    uint32_t location = 4; // CameraLocation::Front
    uint32_t state = 0;    // CameraState::Present
};

struct HostCameraMediaType {
    int32_t width = 640;
    int32_t height = 480;
    uint32_t subtype = 3; // MediaSubtype::NV12
    int32_t frameRate = 30;
    int32_t minFrameRate = 15;
    int32_t maxFrameRate = 30;
};

struct HostCameraSample {
    int32_t cameraId = 0;
    uint32_t subtype = 3;
    uint32_t streamCategory = 0; // Preview=0, Record=1, Image=2
    int64_t timestampNs = 0;
    int32_t yStride = 0;
    int32_t width = 0;
    int32_t height = 0;
    int64_t bufferSize = 0;
    int64_t sectionOffset = 0;
    bool succeeded = true;
};

class CameraHost {
public:
    using SampleCallbackFn = std::function<void(const HostCameraSample&)>;

    CameraHost() = default;
    ~CameraHost();

    CameraHost(const CameraHost&) = delete;
    CameraHost& operator=(const CameraHost&) = delete;

    void Configure(const GUID& vmId, const std::wstring& sharedTempPath, SampleCallbackFn onSample) noexcept;
    void Stop() noexcept;

    std::vector<HostCameraDevice> EnumerateDevices() noexcept;
    bool CreateHostCamera(
        const std::string& symlink,
        int32_t& outCameraId,
        std::vector<HostCameraMediaType>& outPreviewTypes,
        std::vector<HostCameraMediaType>& outRecordTypes,
        std::vector<HostCameraMediaType>& outImageTypes) noexcept;
    bool SetMediaType(
        int32_t cameraId,
        uint32_t streamCategory,
        int32_t width,
        int32_t height,
        uint32_t subtype,
        int32_t& outImageSize,
        std::string& outSectionName) noexcept;
    bool StartStreaming(int32_t cameraId, int32_t streamMask, const std::string& sectionName) noexcept;
    void StopStreaming(int32_t cameraId, int32_t streamMask) noexcept;
    bool TakePhoto(int32_t cameraId) noexcept;

    uint64_t FramesDelivered() const noexcept { return framesDelivered_.load(std::memory_order_acquire); }

    // Deterministic offline unit test for all pixel format -> planar I420 converters.
    static bool SelfTestColorConverters() noexcept;

private:
    struct ShmSection {
        std::string name;
        HANDLE fileHandle = INVALID_HANDLE_VALUE;
        HANDLE mapHandle = nullptr;
        void* view = nullptr;
        uint32_t size = 0;
    };

    struct StreamConfig {
        int32_t width = 640;
        int32_t height = 480;
        uint32_t subtype = 3; // NV12
        uint32_t frameBytes = 0;
        uint32_t slotStride = 0;
        uint32_t slotIndex = 0;
        ShmSection shm;
    };

    struct ActiveCamera {
        int32_t cameraId = 0;
        std::wstring symlinkW;
        std::string symlinkUtf8;
        std::string friendlyName;
        StreamConfig streams[3]; // 0=Preview, 1=Record, 2=Image
        std::atomic<bool> streaming{false};
        std::atomic<bool> stopThread{false};
        std::atomic<bool> photoRequested{false};
        int32_t activeStreamMask = 0;
        std::string activeSectionName;
        std::thread captureThread;
    };

    bool EnsureMfStartedLocked() noexcept;
    bool EnsureShmLocked(ShmSection& shm, const std::string& name, uint32_t totalSize) noexcept;
    void CloseShmLocked(ShmSection& shm) noexcept;
    void CaptureThreadMain(ActiveCamera* cam) noexcept;

    std::mutex mutex_;
    bool mfStarted_ = false;
    GUID vmId_{};
    std::wstring sharedTempPath_;
    SampleCallbackFn onSample_;
    std::vector<HostCameraDevice> cachedDevices_;
    std::unordered_map<int32_t, std::unique_ptr<ActiveCamera>> cameras_;
    std::atomic<uint64_t> framesDelivered_{0};
};

} // namespace openwsa::client
