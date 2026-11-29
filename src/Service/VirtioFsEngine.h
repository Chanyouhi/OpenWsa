#pragma once

#include "VirtioPciTransport.h"

#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace openwsa::service {

struct VirtioFsShareConfig {
    std::string tag;                       // e.g. "shared_mem", "shared_tmp", "windows_user"
    std::wstring hostRootPath;             // Windows directory root (or backing dir for shared_mem)
    std::wstring vmIdUpperNoBraces;        // Used for WSL\<vmId>\latte\<name> DAX named sections
    std::wstring sharedMemNamespace;       // e.g. L"latte" when DAX named-section mode is enabled
    uint32_t defaultUid = 1000;
    uint32_t defaultGid = 1000;
    uint32_t dirMode = 0770;
    uint32_t fileMode = 0660;
    uint64_t daxWindowBytes = 0;           // 0 = disabled, e.g. 2 GiB (0x80000000) for shared_mem
    bool readOnly = false;
    bool sandboxEnabled = false;
    std::unordered_set<std::wstring> disallowedExtensions; // lowercase extensions without leading dot
};

struct VirtioFsStats {
    uint64_t totalRequests = 0;
    uint64_t readBytes = 0;
    uint64_t writeBytes = 0;
    uint64_t daxMappings = 0;
    uint64_t sandboxRejections = 0;
};

// High-performance open-source VirtioFS (FUSE 7.31+) + DAX backend implementing IVirtioDeviceBackend.
// Optimizations:
//  - Reader-writer locked inode & dentry cache (std::shared_mutex) for concurrent lookups/reads
//  - Positioned OVERLAPPED ReadFile/WriteFile on cached Win32 HANDLEs (zero SetFilePointerEx)
//  - Batched FUSE_READDIRPLUS via FindFirstFileExW(FindExInfoBasic, FIND_FIRST_EX_LARGE_FETCH)
//  - Zero-copy BAR4 DAX section mapping for shared_mem ("latte") and regular files
class VirtioFsEngine final : public IVirtioDeviceBackend {
public:
    explicit VirtioFsEngine(VirtioFsShareConfig config);
    ~VirtioFsEngine() override;

    VirtioFsEngine(const VirtioFsEngine&) = delete;
    VirtioFsEngine& operator=(const VirtioFsEngine&) = delete;

    // Binds the transport for DAX BAR4 section mapping callbacks (optional in unit tests)
    void SetTransport(VirtioPciTransport* transport) noexcept { transport_ = transport; }

    // Parses WSA's semicolon-delimited WslCoreShareDesc::nameOptions string
    static VirtioFsShareConfig ParseWsaShareOptions(
        const wchar_t* nameOptions,
        const wchar_t* hostPath,
        const std::wstring& vmIdUpperNoBraces);

    // IVirtioDeviceBackend
    uint16_t VirtioDeviceId() const noexcept override { return 26u; } // VIRTIO_ID_FS (PCI 0x105A)
    uint64_t DeviceFeatures() const noexcept override { return (1ull << 32); } // VIRTIO_F_VERSION_1
    uint16_t QueueCount() const noexcept override { return 2u; } // queue 0 = hiprio, queue 1 = request
    uint16_t QueueMaxSize(uint16_t /*queueIndex*/) const noexcept override { return 256u; }
    uint64_t SharedMemoryBar4SizeBytes() const noexcept override { return config_.daxWindowBytes; }
    void ReadDeviceConfig(uint32_t offset, uint32_t length, uint8_t* outBuf) const noexcept override;

    uint32_t HandleQueueRequest(
        uint16_t queueIndex,
        const uint8_t* inData,
        uint32_t inSize,
        uint8_t* outData,
        uint32_t outCap) noexcept override;

    void OnReset() noexcept override;

    VirtioFsStats GetStats() const noexcept;

private:
    struct InodeEntry {
        uint64_t nodeId = 0;
        uint64_t parentId = 0;
        uint64_t refCount = 1;
        std::wstring name;
        std::wstring hostPath;
        bool isDirectory = false;
        bool isVirtualSection = false;
        bool isUnlinkedTmp = false;
        uint64_t virtualSize = 0;
    };

    struct OpenFileEntry {
        uint64_t fh = 0;
        uint64_t nodeId = 0;
        HANDLE handle = INVALID_HANDLE_VALUE;
        HANDLE sectionHandle = nullptr;
        void* mappedView = nullptr;
        uint64_t mappedSize = 0;
        std::wstring hostPath;
        std::wstring relativeName;
        bool writable = false;
        bool isVirtualSection = false;
    };

    struct DirEntrySnapshot {
        uint64_t nodeId = 0;
        std::string utf8Name;
        uint32_t dtype = 0;
        bool isDir = false;
        uint64_t fileSize = 0;
        FILETIME atime{};
        FILETIME mtime{};
        FILETIME ctime{};
    };

    struct OpenDirEntry {
        uint64_t fh = 0;
        uint64_t nodeId = 0;
        std::vector<DirEntrySnapshot> entries;
    };

    struct DaxMappingEntry {
        uint64_t moffsetPages = 0;
        uint64_t lengthPages = 0;
        HANDLE sectionHandle = nullptr;
    };

    bool IsNameAllowed(const std::wstring& name) const noexcept;
    bool ResolveNodePath(uint64_t nodeId, std::wstring& outPath, bool* outIsDir = nullptr, std::wstring* outName = nullptr, bool* outIsVirtual = nullptr, uint64_t* outVirtualSize = nullptr) const;
    uint64_t LookupOrInsertChild(uint64_t parentId, const std::wstring& name, const std::wstring& fullPath, bool isDir, bool isVirtualSection = false, uint64_t virtualSize = 0);
    std::wstring BuildNamedSectionName(const std::wstring& relName) const;
    bool QueryNamedSectionSize(const std::wstring& relName, uint64_t& outSize) const noexcept;
    void FillVirtualSectionAttr(uint64_t nodeId, uint64_t size, void* outFuseAttr) const noexcept;
    bool FillAttrFromPath(uint64_t nodeId, const std::wstring& hostPath, void* outFuseAttr) const noexcept;
    void FillAttrFromFindData(uint64_t nodeId, const DirEntrySnapshot& snap, void* outFuseAttr) const noexcept;
    void CleanupAllHandlesAndDax() noexcept;

    uint32_t WriteErrorResponse(uint64_t unique, int32_t negErrno, uint8_t* outData, uint32_t outCap) noexcept;
    uint32_t WriteOkResponse(uint64_t unique, const void* payload, uint32_t payloadSize, uint8_t* outData, uint32_t outCap) noexcept;

    VirtioFsShareConfig config_;
    VirtioPciTransport* transport_ = nullptr;

    mutable std::shared_mutex inodeMutex_;
    std::unordered_map<uint64_t, InodeEntry> inodes_;
    std::unordered_map<std::wstring, uint64_t> pathToInode_;
    uint64_t nextInode_ = 2;

    mutable std::mutex handleMutex_;
    std::unordered_map<uint64_t, OpenFileEntry> openFiles_;
    std::unordered_map<uint64_t, OpenDirEntry> openDirs_;
    std::unordered_map<uint64_t, DaxMappingEntry> daxMappings_; // keyed by moffsetPages
    std::vector<HANDLE> ntObjDirHandles_;
    uint64_t nextFh_ = 1;

    std::atomic<uint64_t> statRequests_{0};
    std::atomic<uint64_t> statReadBytes_{0};
    std::atomic<uint64_t> statWriteBytes_{0};
    std::atomic<uint64_t> statDaxMappings_{0};
    std::atomic<uint64_t> statSandboxRejects_{0};
};

} // namespace openwsa::service
