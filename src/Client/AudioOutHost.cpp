#include "AudioOutHost.h"
#include "VmHostSession.h"

#include <cstring>

namespace openwsa::client {

AudioOutHost::~AudioOutHost() {
    Stop();
}

bool AudioOutHost::EnsureOpenLocked() noexcept {
    if (hWaveOut_) {
        return true;
    }

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = 48000;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = static_cast<WORD>((wfx.nChannels * wfx.wBitsPerSample) / 8);
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

    const MMRESULT mr = waveOutOpen(&hWaveOut_, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL);
    if (mr != MMSYSERR_NOERROR || !hWaveOut_) {
        hWaveOut_ = nullptr;
        LogClientMessage(L"AudioOutHost: waveOutOpen failed mm=%u", static_cast<unsigned>(mr));
        return false;
    }
    LogClientMessage(L"AudioOutHost: waveOutOpen 48kHz/2ch/16bit OK");
    return true;
}

void AudioOutHost::UnprepareSlotLocked(size_t idx) noexcept {
    Slot& s = slots_[idx];
    if (s.prepared && hWaveOut_) {
        waveOutUnprepareHeader(hWaveOut_, &s.hdr, sizeof(s.hdr));
        s.prepared = false;
    }
    s.hdr = {};
}

void AudioOutHost::SubmitPacket(const uint8_t* data, size_t len) noexcept {
    if (!data || len < 12) {
        return;
    }

    uint32_t msgType = 0;
    uint32_t pcmBytes = 0;
    std::memcpy(&msgType, data, sizeof(msgType));
    std::memcpy(&pcmBytes, data + 8, sizeof(pcmBytes));
    if (msgType != 1 || pcmBytes == 0 || static_cast<size_t>(pcmBytes) > len - 12) {
        return;
    }

    std::lock_guard lock(mutex_);
    if (!EnsureOpenLocked()) {
        return;
    }

    // Reclaim completed slots; overwrite oldest if ring is momentarily full.
    size_t chosen = kNumSlots;
    for (size_t i = 0; i < kNumSlots; ++i) {
        const size_t idx = (nextSlot_ + i) % kNumSlots;
        if (!slots_[idx].prepared || (slots_[idx].hdr.dwFlags & WHDR_DONE)) {
            chosen = idx;
            break;
        }
    }
    if (chosen == kNumSlots) {
        return;
    }

    UnprepareSlotLocked(chosen);
    Slot& slot = slots_[chosen];
    slot.pcm.assign(data + 12, data + 12 + pcmBytes);
    slot.hdr.lpData = reinterpret_cast<LPSTR>(slot.pcm.data());
    slot.hdr.dwBufferLength = pcmBytes;

    if (waveOutPrepareHeader(hWaveOut_, &slot.hdr, sizeof(slot.hdr)) == MMSYSERR_NOERROR) {
        slot.prepared = true;
        if (waveOutWrite(hWaveOut_, &slot.hdr, sizeof(slot.hdr)) == MMSYSERR_NOERROR) {
            packetsPlayed_.fetch_add(1, std::memory_order_acq_rel);
            nextSlot_ = (chosen + 1) % kNumSlots;
        } else {
            UnprepareSlotLocked(chosen);
        }
    }
}

void AudioOutHost::Stop() noexcept {
    std::lock_guard lock(mutex_);
    if (hWaveOut_) {
        waveOutReset(hWaveOut_);
        for (size_t i = 0; i < kNumSlots; ++i) {
            UnprepareSlotLocked(i);
            slots_[i].pcm.clear();
        }
        waveOutClose(hWaveOut_);
        hWaveOut_ = nullptr;
    }
}

} // namespace openwsa::client
