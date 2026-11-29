#include "AudioInHost.h"
#include "VmHostSession.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace openwsa::client {

AudioInHost::~AudioInHost() {
    Stop();
}

bool AudioInHost::Start() noexcept {
    std::lock_guard lock(lifecycleMutex_);
    if (running_.load(std::memory_order_acquire)) {
        return true;
    }

    stopRequested_.store(false, std::memory_order_release);
    dataEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!dataEvent_ || !stopEvent_) {
        if (dataEvent_) { CloseHandle(dataEvent_); dataEvent_ = nullptr; }
        if (stopEvent_) { CloseHandle(stopEvent_); stopEvent_ = nullptr; }
        return false;
    }

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = 48000;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = static_cast<WORD>((wfx.nChannels * wfx.wBitsPerSample) / 8);
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

    const MMRESULT mr = waveInOpen(
        &hWaveIn_,
        WAVE_MAPPER,
        &wfx,
        reinterpret_cast<DWORD_PTR>(dataEvent_),
        0,
        CALLBACK_EVENT);
    if (mr != MMSYSERR_NOERROR || !hWaveIn_) {
        hWaveIn_ = nullptr;
        CloseHandle(dataEvent_);
        CloseHandle(stopEvent_);
        dataEvent_ = nullptr;
        stopEvent_ = nullptr;
        LogClientMessage(L"AudioInHost: waveInOpen 48kHz/2ch/16bit failed mm=%u", static_cast<unsigned>(mr));
        return false;
    }

    {
        std::lock_guard rlock(ringMutex_);
        ringBuf_.assign(kRingCapacity, 0);
        ringRead_ = 0;
        ringWrite_ = 0;
        ringCount_ = 0;
    }

    for (auto& s : slots_) {
        s.pcm.assign(kSlotBytes, 0);
        s.hdr = {};
        s.hdr.lpData = reinterpret_cast<LPSTR>(s.pcm.data());
        s.hdr.dwBufferLength = static_cast<DWORD>(s.pcm.size());
        if (waveInPrepareHeader(hWaveIn_, &s.hdr, sizeof(s.hdr)) == MMSYSERR_NOERROR) {
            s.prepared = true;
            waveInAddBuffer(hWaveIn_, &s.hdr, sizeof(s.hdr));
        }
    }

    const MMRESULT smr = waveInStart(hWaveIn_);
    if (smr != MMSYSERR_NOERROR) {
        LogClientMessage(L"AudioInHost: waveInStart failed mm=%u", static_cast<unsigned>(smr));
        waveInReset(hWaveIn_);
        for (auto& s : slots_) {
            if (s.prepared) {
                waveInUnprepareHeader(hWaveIn_, &s.hdr, sizeof(s.hdr));
                s.prepared = false;
            }
            s.pcm.clear();
        }
        waveInClose(hWaveIn_);
        hWaveIn_ = nullptr;
        CloseHandle(dataEvent_);
        CloseHandle(stopEvent_);
        dataEvent_ = nullptr;
        stopEvent_ = nullptr;
        return false;
    }

    running_.store(true, std::memory_order_release);
    captureThread_ = std::thread(&AudioInHost::CaptureThreadMain, this);
    LogClientMessage(L"AudioInHost: microphone capture started (48kHz/2ch/16bit)");
    return true;
}

void AudioInHost::Stop() noexcept {
    std::lock_guard lock(lifecycleMutex_);
    if (!running_.exchange(false, std::memory_order_acq_rel) && !hWaveIn_) {
        return;
    }

    stopRequested_.store(true, std::memory_order_release);
    if (stopEvent_) {
        SetEvent(stopEvent_);
    }
    ringCv_.notify_all();

    if (hWaveIn_) {
        waveInStop(hWaveIn_);
        waveInReset(hWaveIn_);
    }
    if (captureThread_.joinable()) {
        captureThread_.join();
    }
    if (hWaveIn_) {
        for (auto& s : slots_) {
            if (s.prepared) {
                waveInUnprepareHeader(hWaveIn_, &s.hdr, sizeof(s.hdr));
                s.prepared = false;
            }
            s.hdr = {};
            s.pcm.clear();
        }
        waveInClose(hWaveIn_);
        hWaveIn_ = nullptr;
    }
    if (dataEvent_) {
        CloseHandle(dataEvent_);
        dataEvent_ = nullptr;
    }
    if (stopEvent_) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
    {
        std::lock_guard rlock(ringMutex_);
        ringRead_ = 0;
        ringWrite_ = 0;
        ringCount_ = 0;
    }
    LogClientMessage(
        L"AudioInHost: microphone capture stopped (captured=%llu served=%llu)",
        static_cast<unsigned long long>(capturedPackets_.load(std::memory_order_acquire)),
        static_cast<unsigned long long>(servedRequests_.load(std::memory_order_acquire)));
}

void AudioInHost::PushRingBytes(const uint8_t* src, size_t len) noexcept {
    if (!src || len == 0) {
        return;
    }
    {
        std::lock_guard rlock(ringMutex_);
        if (ringBuf_.empty()) {
            return;
        }
        // Keep microphone latency bounded if guest temporarily pauses reading.
        if (ringCount_ + len > kMaxBuffered) {
            const size_t drop = (std::min)(ringCount_, (ringCount_ + len) - kMaxBuffered);
            ringRead_ = (ringRead_ + drop) % kRingCapacity;
            ringCount_ -= drop;
        }
        const size_t toWrite = (std::min)(len, kRingCapacity - ringCount_);
        const size_t firstPart = (std::min)(toWrite, kRingCapacity - ringWrite_);
        std::memcpy(ringBuf_.data() + ringWrite_, src, firstPart);
        if (toWrite > firstPart) {
            std::memcpy(ringBuf_.data(), src + firstPart, toWrite - firstPart);
        }
        ringWrite_ = (ringWrite_ + toWrite) % kRingCapacity;
        ringCount_ += toWrite;
    }
    ringCv_.notify_all();
}

void AudioInHost::CaptureThreadMain() noexcept {
    HANDLE waitHandles[2] = { stopEvent_, dataEvent_ };
    while (!stopRequested_.load(std::memory_order_acquire)) {
        const DWORD w = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0 || stopRequested_.load(std::memory_order_acquire)) {
            break;
        }
        if (w != WAIT_OBJECT_0 + 1) {
            continue;
        }

        for (auto& s : slots_) {
            if (stopRequested_.load(std::memory_order_acquire)) {
                break;
            }
            if (s.prepared && (s.hdr.dwFlags & WHDR_DONE)) {
                if (s.hdr.dwBytesRecorded > 0) {
                    const size_t n = (std::min)(static_cast<size_t>(s.hdr.dwBytesRecorded), s.pcm.size());
                    PushRingBytes(s.pcm.data(), n);
                    capturedPackets_.fetch_add(1, std::memory_order_relaxed);
                }
                s.hdr.dwBytesRecorded = 0;
                s.hdr.dwFlags &= ~WHDR_DONE;
                if (hWaveIn_ && !stopRequested_.load(std::memory_order_acquire)) {
                    waveInAddBuffer(hWaveIn_, &s.hdr, sizeof(s.hdr));
                }
            }
        }
    }
}

size_t AudioInHost::ReadPcm(uint8_t* dst, size_t bytes, uint32_t timeoutMs) noexcept {
    if (!dst || bytes == 0) {
        return 0;
    }
    if (!running_.load(std::memory_order_acquire)) {
        Start();
    }

    size_t copied = 0;
    {
        std::unique_lock rlock(ringMutex_);
        if (running_.load(std::memory_order_acquire) && ringCount_ < bytes) {
            ringCv_.wait_for(rlock, std::chrono::milliseconds(timeoutMs), [&]() {
                return ringCount_ >= bytes || stopRequested_.load(std::memory_order_acquire) ||
                       !running_.load(std::memory_order_acquire);
            });
        }
        const size_t avail = (std::min)(bytes, ringCount_);
        if (avail > 0 && !ringBuf_.empty()) {
            const size_t firstPart = (std::min)(avail, kRingCapacity - ringRead_);
            std::memcpy(dst, ringBuf_.data() + ringRead_, firstPart);
            if (avail > firstPart) {
                std::memcpy(dst + firstPart, ringBuf_.data(), avail - firstPart);
            }
            ringRead_ = (ringRead_ + avail) % kRingCapacity;
            ringCount_ -= avail;
            copied = avail;
        }
    }

    if (copied < bytes) {
        std::memset(dst + copied, 0, bytes - copied);
    }
    servedRequests_.fetch_add(1, std::memory_order_relaxed);
    return bytes;
}

} // namespace openwsa::client
