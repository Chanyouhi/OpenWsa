#include "RomFlasher.h"

#include <objbase.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>

#pragma comment(lib, "ole32.lib")

namespace openwsa::boot {
namespace {

constexpr uint32_t kVhdxBlockSize = 2u * 1024u * 1024u; // 2 MB dynamic payload blocks
constexpr uint32_t kVhdxLogicalSector = 512u;
constexpr uint32_t kVhdxPhysicalSector = 4096u;
constexpr uint64_t kVhdxHeaderSectionSize = 0x100000ull; // 1 MB
constexpr uint64_t kVhdxLogOffset = 0x100000ull;         // 1 MB
constexpr uint32_t kVhdxLogLength = 0x100000u;           // 1 MB
constexpr uint64_t kVhdxMetaOffset = 0x200000ull;        // 2 MB
constexpr uint32_t kVhdxMetaLength = 0x100000u;          // 1 MB
constexpr uint64_t kVhdxBatOffset = 0x300000ull;         // 3 MB

constexpr GUID kGuidBat = {
    0x2dc27766, 0xf623, 0x4200, {0x9d, 0x64, 0x11, 0x5e, 0x9b, 0xfd, 0x4a, 0x08}
};
constexpr GUID kGuidMetadata = {
    0x8b7ca206, 0x4790, 0x4b9a, {0xb8, 0xfe, 0x57, 0x5f, 0x05, 0x0f, 0x88, 0x6e}
};
constexpr GUID kGuidMetaFileParams = {
    0xcaa16737, 0xfa36, 0x4d43, {0xb3, 0xb6, 0x33, 0xf0, 0xaa, 0x44, 0xe7, 0x6b}
};
constexpr GUID kGuidMetaVirtualSize = {
    0x2fa54224, 0xcd1b, 0x4876, {0xb2, 0x11, 0x5d, 0xbe, 0xd8, 0x3b, 0xf4, 0xb8}
};
constexpr GUID kGuidMetaPage83 = {
    0xbeca12ab, 0xb2e6, 0x4523, {0x93, 0xef, 0xc3, 0x09, 0xe0, 0x00, 0xc7, 0x46}
};
constexpr GUID kGuidMetaLogicalSector = {
    0x8141bf1d, 0xa96f, 0x4709, {0xba, 0x47, 0xf2, 0x33, 0xa8, 0xfa, 0xab, 0x5f}
};
constexpr GUID kGuidMetaPhysicalSector = {
    0xcda348c7, 0x445d, 0x4471, {0x9c, 0xc9, 0xe9, 0x88, 0x52, 0x51, 0xc5, 0x56}
};

#pragma pack(push, 1)
struct SparseHeader {
    uint32_t magic;         // 0xED26FF3A
    uint16_t majorVersion;  // 1
    uint16_t minorVersion;  // 0
    uint16_t fileHdrSz;     // >= 28
    uint16_t chunkHdrSz;    // >= 12
    uint32_t blkSz;         // multiple of 4 (typically 4096)
    uint32_t totalBlks;
    uint32_t totalChunks;
    uint32_t imageChecksum;
};

struct SparseChunkHeader {
    uint16_t chunkType;     // 0xCAC1 RAW, 0xCAC2 FILL, 0xCAC3 DONT_CARE, 0xCAC4 CRC32
    uint16_t reserved1;
    uint32_t chunkSz;       // in output blocks
    uint32_t totalSz;       // in input bytes including header
};

struct VhdxHeaderBlock {
    char signature[4];      // "head"
    uint32_t checksum;
    uint64_t sequenceNumber;
    GUID fileWriteGuid;
    GUID dataWriteGuid;
    GUID logGuid;
    uint16_t logVersion;
    uint16_t version;
    uint32_t logLength;
    uint64_t logOffset;
};

struct VhdxRegHdr {
    char signature[4];      // "regi"
    uint32_t checksum;
    uint32_t entryCount;
    uint32_t reserved;
};

struct VhdxRegEntry {
    GUID guid;
    uint64_t fileOffset;
    uint32_t length;
    uint32_t required;
};

struct VhdxMetaHdr {
    char signature[8];      // "metadata"
    uint16_t reserved;
    uint16_t entryCount;
    uint32_t reserved2[5];
};

struct VhdxMetaEntry {
    GUID itemId;
    uint32_t offset;
    uint32_t length;
    uint32_t flags;
    uint32_t reserved;
};
#pragma pack(pop)

constexpr uint32_t kSparseMagic = 0xED26FF3Au;
constexpr uint16_t kChunkRaw = 0xCAC1u;
constexpr uint16_t kChunkFill = 0xCAC2u;
constexpr uint16_t kChunkDontCare = 0xCAC3u;
constexpr uint16_t kChunkCrc32 = 0xCAC4u;

uint32_t Crc32c(const uint8_t* data, size_t len) noexcept {
    static std::array<uint32_t, 256> table = []() {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t crc = i;
            for (int b = 0; b < 8; ++b) {
                crc = (crc & 1u) ? ((crc >> 1) ^ 0x82F63B78u) : (crc >> 1);
            }
            t[i] = crc;
        }
        return t;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

uint64_t AlignUp64(uint64_t v, uint64_t align) noexcept {
    return (v + align - 1ull) & ~(align - 1ull);
}

bool IsAllZero(const uint8_t* buf, size_t len) noexcept {
    const uint64_t* p64 = reinterpret_cast<const uint64_t*>(buf);
    const size_t n64 = len / 8;
    for (size_t i = 0; i < n64; ++i) {
        if (p64[i] != 0) return false;
    }
    for (size_t i = n64 * 8; i < len; ++i) {
        if (buf[i] != 0) return false;
    }
    return true;
}

std::wstring ToLowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::wstring ToUpperW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towupper(c));
    return s;
}

std::string WideToUtf8(const std::wstring& ws) {
    if (ws.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string JsonEscape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 16);
    for (char c : in) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '"':  out += "\\\""; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:   out.push_back(c); break;
        }
    }
    return out;
}

void GrantFullAccess(const std::wstring& path) noexcept {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;AU)", SDDL_REVISION_1, &sd, nullptr) && sd) {
        SetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION, sd);
        LocalFree(sd);
    }
}

bool WriteAll(HANDLE hFile, const void* data, size_t len) noexcept {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t done = 0;
    while (done < len) {
        const DWORD chunk = static_cast<DWORD>((std::min)(len - done, static_cast<size_t>(4u * 1024u * 1024u)));
        DWORD wr = 0;
        if (!WriteFile(hFile, p + done, chunk, &wr, nullptr) || wr == 0) {
            return false;
        }
        done += wr;
    }
    return true;
}

bool WriteExactAt(HANDLE hFile, uint64_t pos, const void* data, size_t len) noexcept {
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(pos);
    if (!SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN)) return false;
    return WriteAll(hFile, data, len);
}

bool ReadExact(HANDLE hFile, void* dst, size_t len) noexcept {
    uint8_t* p = static_cast<uint8_t*>(dst);
    size_t got = 0;
    while (got < len) {
        const DWORD chunk = static_cast<DWORD>((std::min)(len - got, static_cast<size_t>(4u * 1024u * 1024u)));
        DWORD rd = 0;
        if (!ReadFile(hFile, p + got, chunk, &rd, nullptr) || rd == 0) {
            return false;
        }
        got += rd;
    }
    return true;
}

bool AtomicReplaceFile(const std::wstring& srcPath, const std::wstring& dstPath, std::wstring* errorOut) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(dstPath).parent_path(), ec);
    const std::wstring tmpPath = dstPath + L".flash_tmp";
    if (!CopyFileW(srcPath.c_str(), tmpPath.c_str(), FALSE)) {
        if (errorOut) *errorOut = L"CopyFileW failed err=" + std::to_wstring(GetLastError());
        return false;
    }
    DWORD lastErr = 0;
    bool moved = false;
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (MoveFileExW(tmpPath.c_str(), dstPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            moved = true;
            break;
        }
        lastErr = GetLastError();
        if (lastErr != ERROR_SHARING_VIOLATION && lastErr != ERROR_ACCESS_DENIED && lastErr != ERROR_LOCK_VIOLATION) {
            break;
        }
        Sleep(300);
    }
    if (!moved) {
        DeleteFileW(tmpPath.c_str());
        if (errorOut) *errorOut = L"MoveFileExW(" + dstPath + L") failed err=" + std::to_wstring(lastErr);
        return false;
    }
    GrantFullAccess(dstPath);
    return true;
}

bool MoveTempToTarget(const std::wstring& tmpPath, const std::wstring& dstPath, std::wstring* errorOut) {
    DWORD lastErr = 0;
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (MoveFileExW(tmpPath.c_str(), dstPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            GrantFullAccess(dstPath);
            return true;
        }
        lastErr = GetLastError();
        if (lastErr != ERROR_SHARING_VIOLATION && lastErr != ERROR_ACCESS_DENIED && lastErr != ERROR_LOCK_VIOLATION) {
            break;
        }
        Sleep(300);
    }
    DeleteFileW(tmpPath.c_str());
    if (errorOut) *errorOut = L"MoveFileExW(" + dstPath + L") failed err=" + std::to_wstring(lastErr);
    return false;
}

// Simple streaming source abstracting either a flat raw image or an Android sparse image (0xED26FF3A)
class ImageBlockReader {
public:
    bool Open(const std::wstring& path, std::wstring* errorOut) {
        hFile_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (hFile_ == INVALID_HANDLE_VALUE) {
            if (errorOut) *errorOut = L"Cannot open image: " + path + L" err=" + std::to_wstring(GetLastError());
            return false;
        }
        LARGE_INTEGER sz{};
        if (!GetFileSizeEx(hFile_, &sz) || sz.QuadPart <= 0) {
            if (errorOut) *errorOut = L"Image file is empty: " + path;
            Close();
            return false;
        }
        rawFileSize_ = static_cast<uint64_t>(sz.QuadPart);

        if (rawFileSize_ >= sizeof(SparseHeader)) {
            SparseHeader sh{};
            if (ReadExact(hFile_, &sh, sizeof(sh)) && sh.magic == kSparseMagic &&
                sh.majorVersion == 1 && sh.fileHdrSz >= sizeof(SparseHeader) &&
                sh.chunkHdrSz >= sizeof(SparseChunkHeader) && sh.blkSz >= 4096 && (sh.blkSz & 3u) == 0 &&
                sh.totalBlks > 0) {
                isSparse_ = true;
                sparseHdr_ = sh;
                logicalSize_ = static_cast<uint64_t>(sh.totalBlks) * static_cast<uint64_t>(sh.blkSz);
                if (sh.fileHdrSz > sizeof(SparseHeader)) {
                    LARGE_INTEGER pos{};
                    pos.QuadPart = sh.fileHdrSz;
                    SetFilePointerEx(hFile_, pos, nullptr, FILE_BEGIN);
                }
                return true;
            }
        }

        // Flat raw image
        LARGE_INTEGER zero{};
        SetFilePointerEx(hFile_, zero, nullptr, FILE_BEGIN);
        isSparse_ = false;
        logicalSize_ = rawFileSize_;
        return true;
    }

    ~ImageBlockReader() { Close(); }

    void Close() {
        if (hFile_ != INVALID_HANDLE_VALUE) {
            CloseHandle(hFile_);
            hFile_ = INVALID_HANDLE_VALUE;
        }
    }

    bool IsSparse() const noexcept { return isSparse_; }
    uint64_t LogicalSize() const noexcept { return logicalSize_; }

    // Reads up to dstLen bytes (typically 2MB) into dst, zero-padding past EOF.
    // Sets outAllZero = true when the entire block is guaranteed zero (skipping zero checks for DONT_CARE!).
    bool ReadNextBlock(uint8_t* dst, size_t dstLen, bool& outAllZero, std::wstring* errorOut) {
        std::memset(dst, 0, dstLen);
        if (!isSparse_) {
            if (cursor_ >= logicalSize_) {
                outAllZero = true;
                return true;
            }
            const size_t want = static_cast<size_t>((std::min)(static_cast<uint64_t>(dstLen), logicalSize_ - cursor_));
            if (!ReadExact(hFile_, dst, want)) {
                if (errorOut) *errorOut = L"Unexpected EOF reading raw image";
                return false;
            }
            cursor_ += want;
            outAllZero = IsAllZero(dst, dstLen);
            return true;
        }

        // Stream from Android sparse chunks into dst[0..dstLen)
        size_t filled = 0;
        bool anyNonZero = false;
        while (filled < dstLen) {
            if (curChunkRemBytes_ == 0) {
                if (chunksRead_ >= sparseHdr_.totalChunks) {
                    break;
                }
                SparseChunkHeader ch{};
                if (!ReadExact(hFile_, &ch, sizeof(ch))) {
                    if (errorOut) *errorOut = L"Truncated Android sparse chunk header";
                    return false;
                }
                if (sparseHdr_.chunkHdrSz > sizeof(SparseChunkHeader)) {
                    LARGE_INTEGER skip{};
                    skip.QuadPart = sparseHdr_.chunkHdrSz - sizeof(SparseChunkHeader);
                    SetFilePointerEx(hFile_, skip, nullptr, FILE_CURRENT);
                }
                ++chunksRead_;
                curChunkType_ = ch.chunkType;
                const uint64_t outBytes = static_cast<uint64_t>(ch.chunkSz) * static_cast<uint64_t>(sparseHdr_.blkSz);

                if (ch.chunkType == kChunkRaw) {
                    const uint64_t expectedIn = static_cast<uint64_t>(sparseHdr_.chunkHdrSz) + outBytes;
                    if (ch.totalSz != expectedIn) {
                        if (errorOut) *errorOut = L"Invalid sparse RAW chunk size";
                        return false;
                    }
                    curChunkRemBytes_ = outBytes;
                } else if (ch.chunkType == kChunkFill) {
                    if (!ReadExact(hFile_, &curFillVal_, 4)) {
                        if (errorOut) *errorOut = L"Truncated sparse FILL value";
                        return false;
                    }
                    curChunkRemBytes_ = outBytes;
                } else if (ch.chunkType == kChunkDontCare) {
                    curChunkRemBytes_ = outBytes;
                } else if (ch.chunkType == kChunkCrc32) {
                    uint32_t crc = 0;
                    if (!ReadExact(hFile_, &crc, 4)) {
                        if (errorOut) *errorOut = L"Truncated sparse CRC32 chunk";
                        return false;
                    }
                    curChunkRemBytes_ = 0;
                    continue;
                } else {
                    if (errorOut) *errorOut = L"Unknown Android sparse chunk type: " + std::to_wstring(ch.chunkType);
                    return false;
                }
            }

            const size_t take = static_cast<size_t>((std::min)(static_cast<uint64_t>(dstLen - filled), curChunkRemBytes_));
            if (curChunkType_ == kChunkRaw) {
                if (!ReadExact(hFile_, dst + filled, take)) {
                    if (errorOut) *errorOut = L"Truncated sparse RAW payload";
                    return false;
                }
                if (!anyNonZero && !IsAllZero(dst + filled, take)) {
                    anyNonZero = true;
                }
            } else if (curChunkType_ == kChunkFill) {
                if (curFillVal_ != 0) {
                    anyNonZero = true;
                    uint32_t* p32 = reinterpret_cast<uint32_t*>(dst + filled);
                    const size_t n32 = take / 4;
                    for (size_t i = 0; i < n32; ++i) p32[i] = curFillVal_;
                }
            }
            // kChunkDontCare leaves dst zeroed
            filled += take;
            curChunkRemBytes_ -= take;
        }
        outAllZero = !anyNonZero;
        return true;
    }

private:
    HANDLE hFile_ = INVALID_HANDLE_VALUE;
    bool isSparse_ = false;
    uint64_t rawFileSize_ = 0;
    uint64_t logicalSize_ = 0;
    uint64_t cursor_ = 0;
    SparseHeader sparseHdr_{};
    uint32_t chunksRead_ = 0;
    uint16_t curChunkType_ = 0;
    uint64_t curChunkRemBytes_ = 0;
    uint32_t curFillVal_ = 0;
};

bool RunProcessHidden(const std::wstring& exePath, const std::wstring& args, std::wstring* errorOut) {
    std::wstring cmdLine = L"\"" + exePath + L"\" " + args;
    std::vector<wchar_t> buf(cmdLine.begin(), cmdLine.end());
    buf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exePath.c_str(), buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        if (errorOut) *errorOut = L"CreateProcess(" + exePath + L") failed err=" + std::to_wstring(GetLastError());
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (exitCode != 0) {
        if (errorOut) *errorOut = L"Archive extraction failed (exit=" + std::to_wstring(exitCode) + L")";
        return false;
    }
    return true;
}

// Lightweight JSON string/bool extraction for manifest.json & rollback_meta.json
bool FindJsonString(const std::string& json, const std::string& key, std::string& outVal, size_t startPos = 0, size_t endPos = std::string::npos) {
    const std::string pat = "\"" + key + "\"";
    const size_t limit = (endPos == std::string::npos || endPos > json.size()) ? json.size() : endPos;
    size_t pos = json.find(pat, startPos);
    if (pos == std::string::npos || pos >= limit) return false;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos || pos >= limit) return false;
    ++pos;
    while (pos < limit && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) ++pos;
    if (pos >= limit || json[pos] != '"') return false;
    ++pos;
    std::string val;
    while (pos < limit && json[pos] != '"') {
        if (json[pos] == '\\' && pos + 1 < limit) {
            ++pos;
            switch (json[pos]) {
            case 'n': val.push_back('\n'); break;
            case 'r': val.push_back('\r'); break;
            case 't': val.push_back('\t'); break;
            default:  val.push_back(json[pos]); break;
            }
        } else {
            val.push_back(json[pos]);
        }
        ++pos;
    }
    outVal = std::move(val);
    return true;
}

bool FindJsonBool(const std::string& json, const std::string& key, bool& outVal) {
    const std::string pat = "\"" + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) ++pos;
    if (json.compare(pos, 4, "true") == 0) { outVal = true; return true; }
    if (json.compare(pos, 5, "false") == 0) { outVal = false; return true; }
    return false;
}

bool FindJsonObjectSpan(const std::string& json, const std::string& key, size_t startPos, size_t endPos, size_t& outObjStart, size_t& outObjEnd) {
    const std::string pat = "\"" + key + "\"";
    const size_t limit = (endPos == std::string::npos || endPos > json.size()) ? json.size() : endPos;
    size_t pos = json.find(pat, startPos);
    if (pos == std::string::npos || pos >= limit) return false;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos || pos >= limit) return false;
    pos = json.find('{', pos + 1);
    if (pos == std::string::npos || pos >= limit) return false;
    int depth = 0;
    bool inStr = false;
    for (size_t i = pos; i < limit; ++i) {
        const char c = json[i];
        if (inStr) {
            if (c == '\\' && i + 1 < limit) { ++i; continue; }
            if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; continue; }
        if (c == '{') ++depth;
        else if (c == '}') {
            --depth;
            if (depth == 0) {
                outObjStart = pos;
                outObjEnd = i + 1;
                return true;
            }
        }
    }
    return false;
}

} // namespace

std::wstring NormalizePartitionName(const std::wstring& name) {
    const std::wstring low = ToLowerW(name);
    if (low == L"boot" || low == L"boot_a" || low == L"boot_b") return L"boot";
    if (low == L"system" || low == L"system_a" || low == L"system_b") return L"system";
    if (low == L"product" || low == L"product_a" || low == L"product_b") return L"product";
    if (low == L"system_ext" || low == L"system_ext_a" || low == L"system_ext_b") return L"system_ext";
    if (low == L"vendor" || low == L"vendor_a" || low == L"vendor_b") return L"vendor";
    return {};
}

std::wstring PartitionTargetPath(const std::wstring& wsaDir, const std::wstring& canonicalPartition) {
    const std::wstring p = NormalizePartitionName(canonicalPartition);
    if (p.empty()) return {};
    return (std::filesystem::path(wsaDir) / (p + L".vhdx")).wstring();
}

bool IsValidVhdxFile(const std::wstring& path, std::wstring* errorOut) {
    std::vector<uint8_t> probe;
    return ReadVhdxBytes(path, 0, 512, probe, errorOut);
}

bool IsAndroidSparseImage(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    uint32_t magic = 0;
    DWORD rd = 0;
    const bool ok = ReadFile(h, &magic, 4, &rd, nullptr) && rd == 4 && magic == kSparseMagic;
    CloseHandle(h);
    return ok;
}

bool ConvertImageToDynamicVhdx(
    const std::wstring& srcImgPath,
    const std::wstring& dstVhdxPath,
    const FlashLogCallback& logCb,
    const FlashProgressCallback& progressCb,
    std::wstring* errorOut) {

    ImageBlockReader reader;
    if (!reader.Open(srcImgPath, errorOut)) {
        return false;
    }

    const uint64_t virtualSize = (std::max)(static_cast<uint64_t>(kVhdxBlockSize), AlignUp64(reader.LogicalSize(), kVhdxBlockSize));
    const uint64_t totalPayloadBlocks = virtualSize / kVhdxBlockSize;
    const uint64_t chunkRatio = ((1ull << 23) * static_cast<uint64_t>(kVhdxLogicalSector)) / static_cast<uint64_t>(kVhdxBlockSize); // 2048
    const uint64_t totalBatEntries = totalPayloadBlocks + ((totalPayloadBlocks > 0) ? ((totalPayloadBlocks - 1ull) / chunkRatio) : 0ull);
    const uint64_t batLength = AlignUp64((std::max)(totalBatEntries * 8ull, 8ull), 0x100000ull);
    if (batLength > 0x10000000ull) {
        if (errorOut) *errorOut = L"Virtual image size exceeds supported limit";
        return false;
    }
    const uint64_t firstDataOffset = kVhdxBatOffset + batLength;

    if (logCb) {
        logCb(L"Converting " + std::wstring(reader.IsSparse() ? L"Android sparse" : L"raw") +
              L" image (" + std::to_wstring(virtualSize / (1024ull * 1024ull)) + L" MB virtual) -> Dynamic VHDX...");
    }

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(dstVhdxPath).parent_path(), ec);
    const std::wstring tmpPath = dstVhdxPath + L".mkvhdx_tmp";
    HANDLE hOut = CreateFileW(tmpPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hOut == INVALID_HANDLE_VALUE) {
        if (errorOut) *errorOut = L"Cannot create output VHDX: " + tmpPath + L" err=" + std::to_wstring(GetLastError());
        return false;
    }

    // Reserve header + log + metadata + BAT (all 1MB aligned)
    {
        std::vector<uint8_t> zeros(0x100000u, 0);
        const uint64_t mbCount = firstDataOffset / 0x100000ull;
        for (uint64_t i = 0; i < mbCount; ++i) {
            if (!WriteAll(hOut, zeros.data(), zeros.size())) {
                CloseHandle(hOut);
                DeleteFileW(tmpPath.c_str());
                if (errorOut) *errorOut = L"Failed initializing VHDX header space";
                return false;
            }
        }
    }

    // Stream 2MB payload blocks, skipping all-zero blocks for true dynamic expansion
    std::vector<uint64_t> bat(static_cast<size_t>(batLength / 8ull), 0ull);
    std::vector<uint8_t> blockBuf(kVhdxBlockSize, 0);
    uint64_t curFileOffset = firstDataOffset;
    uint64_t writtenBlocks = 0;

    for (uint64_t blkIdx = 0; blkIdx < totalPayloadBlocks; ++blkIdx) {
        bool allZero = true;
        if (!reader.ReadNextBlock(blockBuf.data(), blockBuf.size(), allZero, errorOut)) {
            CloseHandle(hOut);
            DeleteFileW(tmpPath.c_str());
            return false;
        }
        if (!allZero) {
            if (!WriteAll(hOut, blockBuf.data(), blockBuf.size())) {
                CloseHandle(hOut);
                DeleteFileW(tmpPath.c_str());
                if (errorOut) *errorOut = L"WriteFile failed while writing VHDX payload block";
                return false;
            }
            const uint64_t batIndex = blkIdx + (blkIdx / chunkRatio);
            bat[static_cast<size_t>(batIndex)] = (curFileOffset & ~0xFFFFFull) | 6ull; // PAYLOAD_BLOCK_FULLY_PRESENT
            curFileOffset += kVhdxBlockSize;
            ++writtenBlocks;
        }
        if (progressCb && (blkIdx % 8 == 0 || blkIdx + 1 == totalPayloadBlocks)) {
            progressCb(static_cast<float>(blkIdx + 1) / static_cast<float>(totalPayloadBlocks));
        }
    }
    reader.Close();

    // Build MS-VHDX File Type Identifier at 0x00000
    {
        std::vector<uint8_t> idPage(0x1000, 0);
        std::memcpy(idPage.data(), "vhdxfile", 8);
        const wchar_t* creator = L"OpenWSA Native Recovery";
        std::memcpy(idPage.data() + 8, creator, wcslen(creator) * sizeof(wchar_t));
        if (!WriteExactAt(hOut, 0, idPage.data(), idPage.size())) {
            CloseHandle(hOut); DeleteFileW(tmpPath.c_str()); return false;
        }
    }

    // Build Header 1 (0x10000) & Header 2 (0x20000) with CRC32C
    GUID fileWriteGuid{}, dataWriteGuid{}, page83Guid{};
    CoCreateGuid(&fileWriteGuid);
    CoCreateGuid(&dataWriteGuid);
    CoCreateGuid(&page83Guid);

    for (int hIdx = 0; hIdx < 2; ++hIdx) {
        std::vector<uint8_t> hdrPage(0x1000, 0);
        VhdxHeaderBlock hb{};
        std::memcpy(hb.signature, "head", 4);
        hb.sequenceNumber = static_cast<uint64_t>(hIdx + 1);
        hb.fileWriteGuid = fileWriteGuid;
        hb.dataWriteGuid = dataWriteGuid;
        hb.logVersion = 0;
        hb.version = 1;
        hb.logLength = kVhdxLogLength;
        hb.logOffset = kVhdxLogOffset;
        std::memcpy(hdrPage.data(), &hb, sizeof(hb));
        const uint32_t crc = Crc32c(hdrPage.data(), hdrPage.size());
        std::memcpy(hdrPage.data() + 4, &crc, 4);
        if (!WriteExactAt(hOut, (hIdx == 0) ? 0x10000ull : 0x20000ull, hdrPage.data(), hdrPage.size())) {
            CloseHandle(hOut); DeleteFileW(tmpPath.c_str()); return false;
        }
    }

    // Build Region Table 1 (0x30000) & Region Table 2 (0x40000) with CRC32C (64KB table)
    {
        std::vector<uint8_t> regPage(0x10000, 0);
        VhdxRegHdr rh{};
        std::memcpy(rh.signature, "regi", 4);
        rh.entryCount = 2;
        VhdxRegEntry entries[2]{};
        entries[0].guid = kGuidBat;
        entries[0].fileOffset = kVhdxBatOffset;
        entries[0].length = static_cast<uint32_t>(batLength);
        entries[0].required = 1;
        entries[1].guid = kGuidMetadata;
        entries[1].fileOffset = kVhdxMetaOffset;
        entries[1].length = kVhdxMetaLength;
        entries[1].required = 1;
        std::memcpy(regPage.data(), &rh, sizeof(rh));
        std::memcpy(regPage.data() + sizeof(rh), entries, sizeof(entries));
        const uint32_t crc = Crc32c(regPage.data(), regPage.size());
        std::memcpy(regPage.data() + 4, &crc, 4);
        if (!WriteExactAt(hOut, 0x30000ull, regPage.data(), regPage.size()) ||
            !WriteExactAt(hOut, 0x40000ull, regPage.data(), regPage.size())) {
            CloseHandle(hOut); DeleteFileW(tmpPath.c_str()); return false;
        }
    }

    // Build Metadata Region at 0x200000
    {
        std::vector<uint8_t> meta(0x20000, 0); // first 128KB (table + items at 0x10000+)
        VhdxMetaHdr mh{};
        std::memcpy(mh.signature, "metadata", 8);
        mh.entryCount = 5;
        std::memcpy(meta.data(), &mh, sizeof(mh));

        uint32_t dataCur = 0x10000u;
        auto addMeta = [&](int idx, const GUID& id, const void* val, uint32_t len, uint32_t flags) {
            VhdxMetaEntry me{};
            me.itemId = id;
            me.offset = dataCur;
            me.length = len;
            me.flags = flags;
            std::memcpy(meta.data() + sizeof(mh) + static_cast<size_t>(idx) * sizeof(me), &me, sizeof(me));
            std::memcpy(meta.data() + dataCur, val, len);
            dataCur += static_cast<uint32_t>(AlignUp64(len, 16u));
        };

        const uint32_t fileParams[2] = { kVhdxBlockSize, 0u }; // Dynamic (LeaveBlocksAllocated=0, HasParent=0)
        // Flags: bit0=IsUser(0), bit1=IsVirtualDisk(1 for disk props), bit2=IsRequired(4)
        addMeta(0, kGuidMetaFileParams, fileParams, sizeof(fileParams), 4u);
        addMeta(1, kGuidMetaVirtualSize, &virtualSize, sizeof(virtualSize), 6u);
        addMeta(2, kGuidMetaPage83, &page83Guid, sizeof(page83Guid), 6u);
        addMeta(3, kGuidMetaLogicalSector, &kVhdxLogicalSector, sizeof(kVhdxLogicalSector), 6u);
        addMeta(4, kGuidMetaPhysicalSector, &kVhdxPhysicalSector, sizeof(kVhdxPhysicalSector), 6u);

        if (!WriteExactAt(hOut, kVhdxMetaOffset, meta.data(), meta.size())) {
            CloseHandle(hOut); DeleteFileW(tmpPath.c_str()); return false;
        }
    }

    // Write BAT Region at 0x300000
    if (!WriteExactAt(hOut, kVhdxBatOffset, bat.data(), bat.size() * sizeof(uint64_t))) {
        CloseHandle(hOut); DeleteFileW(tmpPath.c_str()); return false;
    }

    FlushFileBuffers(hOut);
    CloseHandle(hOut);

    // Self-verify generated VHDX before moving into place
    if (!IsValidVhdxFile(tmpPath, errorOut)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }

    if (!MoveTempToTarget(tmpPath, dstVhdxPath, errorOut)) {
        return false;
    }

    if (logCb) {
        logCb(L"Dynamic VHDX ready (" + std::to_wstring((writtenBlocks * kVhdxBlockSize) / (1024ull * 1024ull)) +
              L" MB allocated / " + std::to_wstring(virtualSize / (1024ull * 1024ull)) + L" MB virtual).");
    }
    return true;
}

bool HasAvailableRollback(std::wstring* outSummary) {
    std::error_code ec;
    const auto metaPath = std::filesystem::path(kRollbackLatestDir) / L"rollback_meta.json";
    if (!std::filesystem::exists(metaPath, ec)) return false;
    std::ifstream in(metaPath, std::ios::binary);
    if (!in.is_open()) return false;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.empty()) return false;
    if (outSummary) {
        std::string srcDesc, parts;
        FindJsonString(raw, "source", srcDesc);
        FindJsonString(raw, "partitions_list", parts);
        if (!parts.empty()) {
            *outSummary = Utf8ToWide(parts) + (srcDesc.empty() ? L"" : (L" (" + Utf8ToWide(srcDesc) + L")"));
        } else {
            *outSummary = L"Saved pre-flash backup";
        }
    }
    return true;
}

bool CreateRollbackSnapshot(
    const std::wstring& wsaDir,
    const std::vector<std::wstring>& canonicalPartitions,
    const std::wstring& sourceDesc,
    const FlashLogCallback& logCb,
    std::wstring* errorOut) {
    if (canonicalPartitions.empty()) return true;

    std::error_code ec;
    const std::filesystem::path rbDir(kRollbackLatestDir);
    const std::filesystem::path stageDir = std::filesystem::path(kRollbackRootDir) / L"staging_backup";
    std::filesystem::remove_all(stageDir, ec);
    ec.clear();
    std::filesystem::create_directories(stageDir, ec);
    if (ec) {
        if (errorOut) *errorOut = L"Cannot create rollback directory: " + stageDir.wstring();
        return false;
    }

    struct Entry {
        std::wstring part;
        std::wstring target;
        std::wstring bakFile;
        std::wstring sha256;
    };
    std::vector<Entry> entries;
    std::string partsCsv;

    for (const auto& rawPart : canonicalPartitions) {
        const std::wstring part = NormalizePartitionName(rawPart);
        if (part.empty()) continue;
        const std::wstring target = PartitionTargetPath(wsaDir, part);
        if (!std::filesystem::exists(target, ec)) continue;

        if (logCb) logCb(L"Backing up " + part + L".vhdx for rollback...");
        const std::wstring bakName = part + L".vhdx.bak";
        const std::wstring bakFull = (stageDir / bakName).wstring();
        if (!CopyFileW(target.c_str(), bakFull.c_str(), FALSE)) {
            std::filesystem::remove_all(stageDir, ec);
            if (errorOut) *errorOut = L"Backup CopyFileW failed for " + part + L" err=" + std::to_wstring(GetLastError());
            return false;
        }
        const std::wstring sha = ComputeFileSha256Hex(bakFull);
        entries.push_back({ part, target, bakName, sha });
        if (!partsCsv.empty()) partsCsv += ", ";
        partsCsv += WideToUtf8(part);
    }

    if (entries.empty()) {
        std::filesystem::remove_all(stageDir, ec);
        return true;
    }

    // Write rollback_meta.json
    std::string json = "{\n";
    json += "  \"schema\": \"openwsa-rollback-v1\",\n";
    json += "  \"source\": \"" + JsonEscape(WideToUtf8(sourceDesc)) + "\",\n";
    json += "  \"partitions_list\": \"" + JsonEscape(partsCsv) + "\",\n";
    json += "  \"partitions\": {\n";
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        json += "    \"" + WideToUtf8(e.part) + "\": {\n";
        json += "      \"target\": \"" + JsonEscape(WideToUtf8(e.target)) + "\",\n";
        json += "      \"backup_file\": \"" + JsonEscape(WideToUtf8(e.bakFile)) + "\",\n";
        json += "      \"sha256\": \"" + WideToUtf8(e.sha256) + "\"\n";
        json += (i + 1 < entries.size()) ? "    },\n" : "    }\n";
    }
    json += "  }\n}\n";

    {
        std::ofstream out(stageDir / L"rollback_meta.json", std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            std::filesystem::remove_all(stageDir, ec);
            if (errorOut) *errorOut = L"Cannot write rollback_meta.json";
            return false;
        }
        out.write(json.data(), static_cast<std::streamsize>(json.size()));
    }

    // Swap staging_backup -> latest
    std::filesystem::remove_all(rbDir, ec);
    ec.clear();
    std::filesystem::rename(stageDir, rbDir, ec);
    if (ec) {
        if (errorOut) *errorOut = L"Cannot commit rollback snapshot dir";
        return false;
    }
    GrantFullAccess(rbDir.wstring());
    if (logCb) logCb(L"Rollback snapshot saved (" + Utf8ToWide(partsCsv) + L").");
    return true;
}

bool RestoreLastRollback(
    const std::wstring& wsaDir,
    BootloaderState& ioState,
    const FlashLogCallback& logCb,
    const FlashProgressCallback& progressCb,
    std::wstring* errorOut) {
    const std::filesystem::path rbDir(kRollbackLatestDir);
    const std::filesystem::path metaPath = rbDir / L"rollback_meta.json";
    std::ifstream in(metaPath, std::ios::binary);
    if (!in.is_open()) {
        if (errorOut) *errorOut = L"No rollback snapshot found.";
        return false;
    }
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();

    size_t partsStart = 0, partsEnd = 0;
    if (!FindJsonObjectSpan(raw, "partitions", 0, raw.size(), partsStart, partsEnd)) {
        if (errorOut) *errorOut = L"Invalid rollback_meta.json (missing partitions).";
        return false;
    }

    static const wchar_t* kKnownParts[] = { L"boot", L"system", L"product", L"system_ext", L"vendor" };
    struct RestoreItem {
        std::wstring part;
        std::wstring bakPath;
        std::wstring dstPath;
        std::wstring expectedSha;
    };
    std::vector<RestoreItem> items;

    for (const wchar_t* pName : kKnownParts) {
        size_t oStart = 0, oEnd = 0;
        if (!FindJsonObjectSpan(raw, WideToUtf8(pName), partsStart, partsEnd, oStart, oEnd)) continue;
        std::string target, bakFile, sha;
        FindJsonString(raw, "target", target, oStart, oEnd);
        FindJsonString(raw, "backup_file", bakFile, oStart, oEnd);
        FindJsonString(raw, "sha256", sha, oStart, oEnd);
        if (bakFile.empty()) continue;
        const std::wstring dst = target.empty() ? PartitionTargetPath(wsaDir, pName) : Utf8ToWide(target);
        items.push_back({ pName, (rbDir / Utf8ToWide(bakFile)).wstring(), dst, ToUpperW(Utf8ToWide(sha)) });
    }

    if (items.empty()) {
        if (errorOut) *errorOut = L"Rollback snapshot contains no restorable partitions.";
        return false;
    }

    // Verify all backup SHA-256 hashes BEFORE overwriting live partitions
    for (const auto& it : items) {
        std::error_code ec;
        if (!std::filesystem::exists(it.bakPath, ec)) {
            if (errorOut) *errorOut = L"Missing backup file: " + it.bakPath;
            return false;
        }
        if (!it.expectedSha.empty()) {
            const std::wstring actual = ComputeFileSha256Hex(it.bakPath);
            if (actual != it.expectedSha) {
                if (errorOut) *errorOut = L"Rollback backup corrupted (SHA-256 mismatch): " + it.part;
                return false;
            }
        }
    }

    for (size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        if (logCb) logCb(L"Restoring " + it.part + L".vhdx...");
        if (!AtomicReplaceFile(it.bakPath, it.dstPath, errorOut)) {
            return false;
        }
        if (it.part == L"boot") {
            BootImageInfo bi{};
            if (InspectBootVhdx(it.dstPath, bi, nullptr) && bi.valid) {
                ioState.activeBootSha256 = bi.payloadSha256;
                ioState.activeKernelSha256 = bi.kernelSha256;
                ioState.bootHeaderVersion = bi.headerVersion;
                ioState.bootKernelSize = bi.kernelSize;
                ioState.bootRamdiskSize = bi.ramdiskSize;
                ioState.hasMagiskRamdisk = (bi.payloadSha256 != ioState.stockBootSha256);
            }
        }
        if (progressCb) {
            progressCb(static_cast<float>(i + 1) / static_cast<float>(items.size()));
        }
    }

    ioState.consecutiveFailures = 0;
    ioState.lastBootError.clear();
    SaveBootloaderState(ioState);
    if (logCb) logCb(L"Rollback completed cleanly (" + std::to_wstring(items.size()) + L" partition(s) restored).");
    return true;
}

bool FlashSinglePartition(
    const std::wstring& wsaDir,
    const std::wstring& partitionName,
    const std::wstring& srcFilePath,
    BootloaderState& ioState,
    bool createBackup,
    const FlashLogCallback& logCb,
    const FlashProgressCallback& progressCb,
    std::wstring* errorOut) {

    const std::wstring part = NormalizePartitionName(partitionName);
    if (part.empty()) {
        if (errorOut) *errorOut = L"Unsupported partition: " + partitionName;
        return false;
    }
    const std::wstring dstVhdx = PartitionTargetPath(wsaDir, part);

    if (createBackup) {
        if (!CreateRollbackSnapshot(wsaDir, { part }, std::filesystem::path(srcFilePath).filename().wstring(), logCb, errorOut)) {
            return false;
        }
    }

    // Check if source is already a VHDX
    std::wstring vhdxProbeErr;
    const bool isVhdx = IsValidVhdxFile(srcFilePath, &vhdxProbeErr);

    if (part == L"boot") {
        if (isVhdx) {
            BootImageInfo bi{};
            if (!InspectBootVhdx(srcFilePath, bi, nullptr) || !bi.valid) {
                if (errorOut) *errorOut = L"Source boot.vhdx does not contain a valid ANDROID! boot image: " + bi.errorDetail;
                return false;
            }
            if (logCb) logCb(L"Flashing boot.vhdx (v" + std::to_wstring(bi.headerVersion) + L")...");
            if (!AtomicReplaceFile(srcFilePath, dstVhdx, errorOut)) return false;
            ioState.activeBootSha256 = bi.payloadSha256;
            ioState.activeKernelSha256 = bi.kernelSha256;
            ioState.bootHeaderVersion = bi.headerVersion;
            ioState.bootKernelSize = bi.kernelSize;
            ioState.bootRamdiskSize = bi.ramdiskSize;
            ioState.hasMagiskRamdisk = (bi.payloadSha256 != ioState.stockBootSha256);
            ioState.consecutiveFailures = 0;
            ioState.lastBootError.clear();
            SaveBootloaderState(ioState);
            if (progressCb) progressCb(1.0f);
            return true;
        }
        // Raw ANDROID! boot.img -> write into boot.vhdx
        BootImageInfo bi{};
        if (logCb) logCb(L"Flashing ANDROID! boot.img into boot.vhdx...");
        if (!FlashBootImageToVhdx(srcFilePath, dstVhdx, &bi, errorOut)) return false;
        ioState.activeBootSha256 = bi.payloadSha256;
        ioState.activeKernelSha256 = bi.kernelSha256;
        ioState.bootHeaderVersion = bi.headerVersion;
        ioState.bootKernelSize = bi.kernelSize;
        ioState.bootRamdiskSize = bi.ramdiskSize;
        ioState.hasMagiskRamdisk = (bi.payloadSha256 != ioState.stockBootSha256);
        ioState.consecutiveFailures = 0;
        ioState.lastBootError.clear();
        SaveBootloaderState(ioState);
        if (progressCb) progressCb(1.0f);
        return true;
    }

    // system / product / system_ext / vendor
    if (isVhdx) {
        if (logCb) logCb(L"Flashing " + part + L".vhdx directly...");
        if (!AtomicReplaceFile(srcFilePath, dstVhdx, errorOut)) return false;
        if (progressCb) progressCb(1.0f);
    } else {
        if (!ConvertImageToDynamicVhdx(srcFilePath, dstVhdx, logCb, progressCb, errorOut)) {
            return false;
        }
    }
    ioState.consecutiveFailures = 0;
    ioState.lastBootError.clear();
    SaveBootloaderState(ioState);
    return true;
}

RomZipFlashResult FlashRomZipPackage(
    const std::wstring& wsaDir,
    const std::wstring& zipPath,
    BootloaderState& ioState,
    const FlashLogCallback& logCb,
    const FlashProgressCallback& progressCb,
    std::wstring* errorOut) {

    RomZipFlashResult res{};

    wchar_t tmpRoot[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmpRoot);
    const std::filesystem::path stageDir =
        std::filesystem::path(tmpRoot) / (L"OpenWsaRomStage_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()));

    struct StageCleanup {
        std::filesystem::path dir;
        ~StageCleanup() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    } cleanup{ stageDir };

    std::error_code ec;
    std::filesystem::create_directories(stageDir, ec);
    if (ec) {
        if (errorOut) *errorOut = L"Cannot create temp staging folder.";
        return res;
    }

    if (logCb) logCb(L"Extracting ROM archive: " + std::filesystem::path(zipPath).filename().wstring() + L"...");
    if (progressCb) progressCb(0.08f);

    const std::wstring tarExe = L"C:\\Windows\\System32\\tar.exe";
    const std::wstring tarArgs = L"-xf \"" + zipPath + L"\" -C \"" + stageDir.wstring() + L"\"";
    if (!RunProcessHidden(tarExe, tarArgs, errorOut)) {
        return res;
    }
    if (progressCb) progressCb(0.25f);

    // If zip wrapped everything inside a single top-level directory, step into it automatically.
    std::filesystem::path pkgRoot = stageDir;
    {
        std::vector<std::filesystem::directory_entry> entries;
        for (const auto& e : std::filesystem::directory_iterator(stageDir, ec)) {
            entries.push_back(e);
        }
        if (entries.size() == 1 && entries[0].is_directory(ec)) {
            pkgRoot = entries[0].path();
        }
    }

    struct FlashItem {
        std::wstring part;
        std::wstring filePath;
        std::wstring expectedSha;
    };
    std::vector<FlashItem> plan;

    const std::filesystem::path manifestPath = pkgRoot / L"manifest.json";
    if (std::filesystem::exists(manifestPath, ec)) {
        if (logCb) logCb(L"Found manifest.json — verifying package metadata & SHA-256...");
        std::ifstream in(manifestPath, std::ios::binary);
        std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::string verStr;
        if (FindJsonString(raw, "version", verStr)) {
            res.version = Utf8ToWide(verStr);
        }
        bool wipeFlag = false;
        if (FindJsonBool(raw, "wipe_data", wipeFlag)) {
            res.requestedWipeData = wipeFlag;
        }

        size_t pStart = 0, pEnd = 0;
        if (!FindJsonObjectSpan(raw, "partitions", 0, raw.size(), pStart, pEnd)) {
            if (errorOut) *errorOut = L"manifest.json is missing a valid 'partitions' object.";
            return res;
        }
        static const wchar_t* kKnownParts[] = { L"boot", L"system", L"product", L"system_ext", L"vendor" };
        for (const wchar_t* pName : kKnownParts) {
            size_t oStart = 0, oEnd = 0;
            if (!FindJsonObjectSpan(raw, WideToUtf8(pName), pStart, pEnd, oStart, oEnd)) continue;
            std::string fileRel, sha;
            if (!FindJsonString(raw, "file", fileRel, oStart, oEnd)) {
                FindJsonString(raw, "payload", fileRel, oStart, oEnd);
            }
            if (!FindJsonString(raw, "sha256", sha, oStart, oEnd)) {
                FindJsonString(raw, "raw_sha256", sha, oStart, oEnd);
            }
            if (fileRel.empty()) continue;
            // Prevent path traversal outside pkgRoot
            if (fileRel.find("..") != std::string::npos || fileRel.find(':') != std::string::npos) {
                if (errorOut) *errorOut = L"Unsafe file path in manifest.json: " + Utf8ToWide(fileRel);
                return res;
            }
            const std::filesystem::path fullFile = pkgRoot / Utf8ToWide(fileRel);
            if (!std::filesystem::exists(fullFile, ec)) {
                if (errorOut) *errorOut = L"Missing partition image listed in manifest: " + Utf8ToWide(fileRel);
                return res;
            }
            plan.push_back({ pName, fullFile.wstring(), ToUpperW(Utf8ToWide(sha)) });
        }
    } else {
        if (logCb) logCb(L"No manifest.json — auto-detecting standard partition images in archive...");
        static const std::pair<const wchar_t*, const wchar_t*> kAutoNames[] = {
            { L"boot", L"boot.img" }, { L"boot", L"boot.vhdx" },
            { L"system", L"system.vhdx" }, { L"system", L"system.img" },
            { L"product", L"product.vhdx" }, { L"product", L"product.img" },
            { L"system_ext", L"system_ext.vhdx" }, { L"system_ext", L"system_ext.img" },
            { L"vendor", L"vendor.vhdx" }, { L"vendor", L"vendor.img" },
        };
        std::map<std::wstring, bool> seen;
        for (const auto& kv : kAutoNames) {
            if (seen[kv.first]) continue;
            const auto p = pkgRoot / kv.second;
            if (std::filesystem::exists(p, ec)) {
                seen[kv.first] = true;
                plan.push_back({ kv.first, p.wstring(), L"" });
            }
        }
    }

    if (plan.empty()) {
        if (errorOut) *errorOut = L"ROM archive contains no recognized partition images (boot/system/product/system_ext/vendor).";
        return res;
    }

    // 1. Pre-flight verify every SHA-256 & boot header BEFORE touching live partitions
    for (const auto& item : plan) {
        if (!item.expectedSha.empty()) {
            if (logCb) logCb(L"Verifying SHA-256 for " + item.part + L"...");
            const std::wstring actual = ComputeFileSha256Hex(item.filePath);
            if (actual != item.expectedSha) {
                if (errorOut) *errorOut = L"SHA-256 mismatch for " + item.part + L" (expected " + item.expectedSha.substr(0, 12) + L"..., got " + actual.substr(0, 12) + L"...)";
                return res;
            }
        }
        if (item.part == L"boot" && !IsValidVhdxFile(item.filePath)) {
            BootImageInfo bi{};
            if (!InspectBootImageFile(item.filePath, bi, nullptr) || !bi.valid) {
                if (errorOut) *errorOut = L"Invalid boot.img in archive: " + bi.errorDetail;
                return res;
            }
        }
    }
    if (progressCb) progressCb(0.40f);

    // 2. Snapshot ALL affected partitions into rollback/latest BEFORE modifying anything
    std::vector<std::wstring> partsToBackup;
    for (const auto& item : plan) partsToBackup.push_back(item.part);
    if (!CreateRollbackSnapshot(wsaDir, partsToBackup, std::filesystem::path(zipPath).filename().wstring(), logCb, errorOut)) {
        return res;
    }
    if (progressCb) progressCb(0.55f);

    // 3. Flash every partition atomically
    for (size_t i = 0; i < plan.size(); ++i) {
        const auto& item = plan[i];
        auto subProg = [&](float f) {
            if (progressCb) {
                const float base = 0.55f + 0.45f * (static_cast<float>(i) / static_cast<float>(plan.size()));
                const float span = 0.45f / static_cast<float>(plan.size());
                progressCb(base + span * f);
            }
        };
        if (!FlashSinglePartition(wsaDir, item.part, item.filePath, ioState, false, logCb, subProg, errorOut)) {
            if (logCb) logCb(L"W: Flash interrupted on " + item.part + L" — use 'Rollback last update' to restore!");
            return res;
        }
        res.flashedPartitions.push_back(item.part);
    }

    res.ok = true;
    if (progressCb) progressCb(1.0f);
    if (logCb) {
        logCb(L"ROM package installed successfully (" + std::to_wstring(res.flashedPartitions.size()) + L" partition(s)).");
    }
    return res;
}

} // namespace openwsa::boot
