#pragma once

#include <Windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace openwsa::boot {

inline constexpr const wchar_t* kBootloaderDataDir = L"C:\\ProgramData\\OpenWsaService";
inline constexpr const wchar_t* kBootloaderStatePath = L"C:\\ProgramData\\OpenWsaService\\bootloader_state.json";
inline constexpr const wchar_t* kBootCacheDir = L"C:\\ProgramData\\OpenWsaService\\boot_cache";
inline constexpr const wchar_t* kTemplatesDir = L"C:\\ProgramData\\OpenWsaService\\templates";

struct BootloaderState {
    bool locked = true;
    bool oemUnlockAllowed = true;
    std::wstring stockBootSha256;
    std::wstring activeBootSha256;
    std::wstring activeKernelSha256;
    std::wstring activeKernelPath;
    std::wstring stockBootBackupPath;
    std::wstring lastGoodBootBackupPath;
    std::wstring nextBootMode;   // "", "normal", "recovery", "bootloader", "bl-error"
    std::wstring lastBootError;
    uint32_t consecutiveFailures = 0;
    bool hasMagiskRamdisk = false;
    uint32_t bootHeaderVersion = 0;
    uint32_t bootKernelSize = 0;
    uint32_t bootRamdiskSize = 0;
};

struct BootImageInfo {
    bool valid = false;
    uint32_t headerVersion = 0;
    uint32_t kernelSize = 0;
    uint32_t ramdiskSize = 0;
    uint32_t osVersion = 0;
    std::string cmdline;
    std::wstring payloadSha256;   // SHA-256 of header(4096) + aligned kernel + aligned ramdisk
    std::wstring kernelSha256;    // SHA-256 of raw kernel bytes
    bool isStockRamdisk = false;
    bool hasMagiskMarkers = false;
    std::wstring errorDetail;
};

struct MiscBcb {
    std::string command;   // e.g. "boot-recovery", "bootonce-bootloader", "boot-fastboot"
    std::string status;
    std::string recovery;  // e.g. "recovery\n--wipe_data\n"
    bool HasCommand() const noexcept { return !command.empty(); }
    bool IsWipeData() const noexcept {
        return command == "boot-recovery" && recovery.find("--wipe_data") != std::string::npos;
    }
    bool IsRecovery() const noexcept {
        return command == "boot-recovery" || command == "boot-recovery-ui";
    }
    bool IsBootloader() const noexcept {
        return command == "bootonce-bootloader" || command == "boot-fastboot" || command == "bootloader";
    }
};

// State JSON persistence (atomic temp+replace, UTF-8, zero external JSON deps)
bool LoadBootloaderState(BootloaderState& outState, const std::wstring& path = kBootloaderStatePath);
bool SaveBootloaderState(const BootloaderState& state, const std::wstring& path = kBootloaderStatePath);

// SHA-256 via Windows BCrypt (uppercase hex)
std::wstring ComputeSha256Hex(const uint8_t* data, size_t size);
std::wstring ComputeFileSha256Hex(const std::wstring& filePath);

// Raw VHDX block I/O using Windows native VirtDisk.dll (works on Dynamic & Fixed VHDX)
bool ReadVhdxBytes(const std::wstring& vhdxPath, uint64_t offset, size_t length, std::vector<uint8_t>& outBytes, std::wstring* errorOut = nullptr);
bool WriteVhdxBytes(const std::wstring& vhdxPath, uint64_t offset, const uint8_t* data, size_t length, std::wstring* errorOut = nullptr);

// Parse ANDROID! v3/v4 boot.img either from a raw .img file or directly from boot.vhdx
bool InspectBootImageFile(const std::wstring& rawImgPath, BootImageInfo& outInfo, std::vector<uint8_t>* outKernel = nullptr);
bool InspectBootVhdx(const std::wstring& bootVhdxPath, BootImageInfo& outInfo, std::vector<uint8_t>* outKernel = nullptr);

// Flash a raw ANDROID! boot.img file into boot.vhdx (validates header first)
bool FlashBootImageToVhdx(const std::wstring& rawImgPath, const std::wstring& bootVhdxPath, BootImageInfo* outInfo = nullptr, std::wstring* errorOut = nullptr);

// AOSP BCB (bootloader_message, 2048 bytes at offset 0 of misc.vhdx)
bool ReadMiscBcbFromVhdx(const std::wstring& miscVhdxPath, MiscBcb& outBcb, std::wstring* errorOut = nullptr);
bool WriteMiscBcbToVhdx(const std::wstring& miscVhdxPath, const MiscBcb& bcb, std::wstring* errorOut = nullptr);
bool ClearMiscBcbInVhdx(const std::wstring& miscVhdxPath, std::wstring* errorOut = nullptr);

// Launch OpenWsaRecovery.exe visibly (works both from interactive user & LocalSystem Session 0 service)
bool LaunchRecoveryUi(const std::wstring& installPath, const std::wstring& mode, std::wstring* errorOut = nullptr);

// Real Factory Reset: replaces userdata.vhdx & metadata.vhdx with clean Dynamic Expanding ext4 templates
bool PerformFactoryReset(const std::wstring& userdataVhdxPath, const std::wstring& metadataVhdxPath, std::wstring* errorOut = nullptr);

} // namespace openwsa::boot
