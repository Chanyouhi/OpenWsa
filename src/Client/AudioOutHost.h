#pragma once

#include <Windows.h>
#include <mmsystem.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace openwsa::client {

class AudioOutHost final {
public:
    AudioOutHost() = default;
    ~AudioOutHost();

    AudioOutHost(const AudioOutHost&) = delete;
    AudioOutHost& operator=(const AudioOutHost&) = delete;

    void SubmitPacket(const uint8_t* data, size_t len) noexcept;
    void Stop() noexcept;

    uint64_t PacketsPlayed() const noexcept { return packetsPlayed_.load(std::memory_order_acquire); }

private:
    static constexpr size_t kNumSlots = 8;

    bool EnsureOpenLocked() noexcept;
    void UnprepareSlotLocked(size_t idx) noexcept;

    struct Slot {
        WAVEHDR hdr{};
        std::vector<uint8_t> pcm;
        bool prepared = false;
    };

    std::mutex mutex_;
    HWAVEOUT hWaveOut_ = nullptr;
    Slot slots_[kNumSlots]{};
    size_t nextSlot_ = 0;
    std::atomic<uint64_t> packetsPlayed_{0};
};

} // namespace openwsa::client
