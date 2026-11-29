#pragma once

#include <Windows.h>
#include <cstdint>
#include <string>

namespace openwsa::common {

constexpr uint32_t kVirtioFsPipeMagic = 0x5346564Fu; // "OVFS"
constexpr uint32_t kVirtioFsPipeVersion = 2u;

inline std::wstring BuildVirtioFsPipeName(DWORD clientPid) {
    return L"\\\\.\\pipe\\OpenWsaVirtioFsHost_" + std::to_wstring(clientPid);
}

inline std::wstring BuildVirtioHostPipeNameForSession(DWORD sessionId) {
    return L"\\\\.\\pipe\\OpenWsaVirtioHost_s" + std::to_wstring(sessionId);
}

#pragma pack(push, 1)
struct VirtioFsAttachRequestHeader {
    uint32_t magic = kVirtioFsPipeMagic;
    uint32_t version = kVirtioFsPipeVersion;
    GUID vmId{};
    uint32_t objrefBytes = 0;
    uint32_t shareCount = 0;
    uint32_t attachGpu = 1u;
    uint32_t reserved = 0u;
    uint64_t gpuBar4Bytes = 4ull * 1024ull * 1024ull * 1024ull; // 4 GiB HOST_MEM BAR4 window
};

struct VirtioFsShareWireEntryHeader {
    uint32_t tagBytes = 0;           // UTF-8 byte count
    uint32_t rootPathChars = 0;      // wchar_t count
    uint32_t shmNamespaceChars = 0;  // wchar_t count
    uint32_t defaultUid = 0;
    uint32_t defaultGid = 0;
    uint32_t dirMode = 0770;
    uint32_t fileMode = 0660;
    uint64_t daxWindowBytes = 0;
};

struct VirtioFsAttachResponseHeader {
    uint32_t magic = kVirtioFsPipeMagic;
    HRESULT hr = E_FAIL;
    uint32_t attachedCount = 0;
    uint32_t gpuAttached = 0;
    GUID gpuInstanceId{};
    uint32_t usedPublicHdvHost = 0;
    HRESULT optionC1OpenHr = E_NOTIMPL;
    HRESULT optionC1InitHr = E_NOTIMPL;
};
#pragma pack(pop)

} // namespace openwsa::common
