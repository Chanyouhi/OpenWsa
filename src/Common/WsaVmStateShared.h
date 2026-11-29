#pragma once

#include <Windows.h>
#include <cstdint>

namespace openwsa::shared
{
    constexpr const wchar_t* kVmEventsPipeName = L"\\\\.\\pipe\\OpenWsaVmEvents_v1";
    constexpr uint32_t kVmEventMagic = 0x57534131u; // 'WSA1'
    constexpr uint32_t kVmEventVersion = 1u;

    struct VmStatePacket
    {
        uint32_t magic;
        uint32_t version;
        uint32_t seq;
        uint32_t running;
        GUID vmId;
        uint32_t networkModeFlag;
        uint32_t reserved;
        char guestIp[64];
        char hostIp[64];
    };
    static_assert(sizeof(VmStatePacket) == 168, "Unexpected VmStatePacket layout");
}
