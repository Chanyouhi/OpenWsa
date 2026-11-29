#pragma once

#include "BootloaderState.h"

#include <Windows.h>
#include <functional>
#include <string>
#include <vector>

namespace openwsa::boot {

inline constexpr const wchar_t* kRollbackRootDir = L"C:\\ProgramData\\OpenWsaService\\rollback";
inline constexpr const wchar_t* kRollbackLatestDir = L"C:\\ProgramData\\OpenWsaService\\rollback\\latest";

using FlashLogCallback = std::function<void(const std::wstring&)>;
using FlashProgressCallback = std::function<void(float)>;

// Returns canonical partition name ("boot", "system", "product", "system_ext", "vendor") or empty if unsupported.
std::wstring NormalizePartitionName(const std::wstring& name);

// Returns target VHDX path inside wsaDir for a canonical partition name.
std::wstring PartitionTargetPath(const std::wstring& wsaDir, const std::wstring& canonicalPartition);

// Checks whether a file starts with the MS-VHDX "vhdxfile" signature and has valid geometry.
bool IsValidVhdxFile(const std::wstring& path, std::wstring* errorOut = nullptr);

// Checks whether a file starts with Android sparse image magic (0xED26FF3A).
bool IsAndroidSparseImage(const std::wstring& path);

// Pure native C++ MS-VHDX Dynamic Expanding creator (zero WSL / zero Admin required).
// Supports BOTH raw ext4/erofs/raw .img files AND Android sparse .img files (0xED26FF3A),
// automatically skipping all-zero 2MB blocks so output VHDX stays compact & dynamic.
bool ConvertImageToDynamicVhdx(
    const std::wstring& srcImgPath,
    const std::wstring& dstVhdxPath,
    const FlashLogCallback& logCb = nullptr,
    const FlashProgressCallback& progressCb = nullptr,
    std::wstring* errorOut = nullptr);

// Checks whether a valid pre-flash rollback snapshot exists under kRollbackLatestDir.
bool HasAvailableRollback(std::wstring* outSummary = nullptr);

// Backs up the listed canonical partitions from wsaDir into kRollbackLatestDir atomically.
bool CreateRollbackSnapshot(
    const std::wstring& wsaDir,
    const std::vector<std::wstring>& canonicalPartitions,
    const std::wstring& sourceDesc,
    const FlashLogCallback& logCb = nullptr,
    std::wstring* errorOut = nullptr);

// Atomically restores all backed-up partitions from kRollbackLatestDir and verifies SHA-256.
bool RestoreLastRollback(
    const std::wstring& wsaDir,
    BootloaderState& ioState,
    const FlashLogCallback& logCb = nullptr,
    const FlashProgressCallback& progressCb = nullptr,
    std::wstring* errorOut = nullptr);

// Flashes a single partition ("boot", "system", "product", "system_ext", "vendor") from
// a .vhdx, raw .img, Android sparse .img, or ANDROID! boot.img, creating a rollback backup first.
bool FlashSinglePartition(
    const std::wstring& wsaDir,
    const std::wstring& partitionName,
    const std::wstring& srcFilePath,
    BootloaderState& ioState,
    bool createBackup = true,
    const FlashLogCallback& logCb = nullptr,
    const FlashProgressCallback& progressCb = nullptr,
    std::wstring* errorOut = nullptr);

struct RomZipFlashResult {
    bool ok = false;
    bool requestedWipeData = false;
    std::wstring version;
    std::vector<std::wstring> flashedPartitions;
};

// Extracts and validates an OpenWSA ROM .zip package (with or without manifest.json),
// backs up all affected partitions for 1-click rollback, and atomically flashes every partition.
RomZipFlashResult FlashRomZipPackage(
    const std::wstring& wsaDir,
    const std::wstring& zipPath,
    BootloaderState& ioState,
    const FlashLogCallback& logCb = nullptr,
    const FlashProgressCallback& progressCb = nullptr,
    std::wstring* errorOut = nullptr);

} // namespace openwsa::boot
