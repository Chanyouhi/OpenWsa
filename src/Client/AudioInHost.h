#pragma once

#include <Windows.h>
#include <mmsystem.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace openwsa::client {

class AudioInHost {
public:
    AudioInHost() = default;
    ~AudioInHost();

    AudioInHost(const AudioInHost&) = delete;
    AudioInHost& operator=(const AudioInHost&) = delete;

    bool Start() noexcept;
    void Stop() noexcept;

    // Reads up to `bytes` of 48kHz / 2ch / 16-bit PCM into `dst`, waiting at most
    // `timeoutMs` for microphone buffers to arrive. Any shortfall is zero-filled so
    // the guest Audio HAL never stalls if no microphone is present.
    size_t ReadPcm(uint8_t* dst, size_t bytes, uint32_t timeoutMs = 100) noexcept;

    bool IsRunning() const noexcept { return running_.load(std::memory_order_acquire); }
    uint64_t CapturedPackets() const noexcept { return capturedPackets_.load(std::memory_order_acquire); }
    uint64_t ServedRequests() const noexcept { return servedRequests_.load(std::memory_order_acquire); }

private:
    static constexpr size_t kNumSlots = 8;
    static constexpr size_t kSlotBytes = 1920;         // 10 ms @ 48kHz / 2ch / 16-bit
    static constexpr size_t kRingCapacity = 48000 * 4; // 1.0 s circular buffer
    static constexpr size_t kMaxBuffered = 1920 * 12;  // cap latency to ~120 ms

    struct Slot {
        WAVEHDR hdr{};
        std::vector<uint8_t> pcm;
        bool prepared = false;
    };

    void CaptureThreadMain() noexcept;
    void PushRingBytes(const uint8_t* src, size_t len) noexcept;

    std::mutex lifecycleMutex_;
    HWAVEIN hWaveIn_ = nullptr;
    HANDLE dataEvent_ = nullptr;
    HANDLE stopEvent_ = nullptr;
    std::array<Slot, kNumSlots> slots_{};
    std::thread captureThread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopRequested_{false};

    std::mutex ringMutex_;
    std::condition_variable ringCv_;
    std::vector<uint8_t> ringBuf_;
    size_t ringRead_ = 0;
    size_t ringWrite_ = 0;
    size_t ringCount_ = 0;

    std::atomic<uint64_t> capturedPackets_{0};
    std::atomic<uint64_t> servedRequests_{0};
};

} // namespace openwsa::client
