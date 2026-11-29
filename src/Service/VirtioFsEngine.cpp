#include "VirtioFsEngine.h"

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <filesystem>

namespace openwsa::service {

namespace {

// Linux FUSE 7.31+ ABI constants (include/uapi/linux/fuse.h)
constexpr uint32_t kFuseKernelVersion = 7u;
constexpr uint32_t kFuseKernelMinorVersion = 39u;

constexpr uint32_t kFuseLookup = 1u;
constexpr uint32_t kFuseForget = 2u;
constexpr uint32_t kFuseGetattr = 3u;
constexpr uint32_t kFuseSetattr = 4u;
constexpr uint32_t kFuseMkdir = 9u;
constexpr uint32_t kFuseUnlink = 10u;
constexpr uint32_t kFuseRmdir = 11u;
constexpr uint32_t kFuseRename = 12u;
constexpr uint32_t kFuseLink = 13u;
constexpr uint32_t kFuseOpen = 14u;
constexpr uint32_t kFuseRead = 15u;
constexpr uint32_t kFuseWrite = 16u;
constexpr uint32_t kFuseStatfs = 17u;
constexpr uint32_t kFuseRelease = 18u;
constexpr uint32_t kFuseFsync = 20u;
constexpr uint32_t kFuseFlush = 25u;
constexpr uint32_t kFuseInit = 26u;
constexpr uint32_t kFuseOpendir = 27u;
constexpr uint32_t kFuseReaddir = 28u;
constexpr uint32_t kFuseReleasedir = 29u;
constexpr uint32_t kFuseFsyncdir = 30u;
constexpr uint32_t kFuseAccess = 34u;
constexpr uint32_t kFuseCreate = 35u;
constexpr uint32_t kFuseDestroy = 38u;
constexpr uint32_t kFuseBatchForget = 42u;
constexpr uint32_t kFuseFallocate = 43u;
constexpr uint32_t kFuseReaddirplus = 44u;
constexpr uint32_t kFuseRename2 = 45u;
constexpr uint32_t kFuseLseek = 46u;
constexpr uint32_t kFuseSetupMapping = 48u;
constexpr uint32_t kFuseRemoveMapping = 49u;
constexpr uint32_t kFuseTmpfile = 51u;

constexpr uint32_t kFuseAsyncRead = (1u << 0);
constexpr uint32_t kFuseBigWrites = (1u << 5);
constexpr uint32_t kFuseDoReaddirplus = (1u << 13);
constexpr uint32_t kFuseReaddirplusAuto = (1u << 14);
constexpr uint32_t kFuseParallelDirops = (1u << 18);
constexpr uint32_t kFuseMaxPages = (1u << 22);

constexpr uint32_t kFattrSize = (1u << 3);

// Linux errno values (negated in fuse_out_header::error)
constexpr int32_t kErrNoEnt = 2;
constexpr int32_t kErrIo = 5;
constexpr int32_t kErrBadF = 9;
constexpr int32_t kErrNoMem = 12;
constexpr int32_t kErrAcces = 13;
constexpr int32_t kErrExist = 17;
constexpr int32_t kErrNotDir = 20;
constexpr int32_t kErrIsDir = 21;
constexpr int32_t kErrInval = 22;
constexpr int32_t kErrNoSpc = 28;
constexpr int32_t kErrRoFs = 30;
constexpr int32_t kErrNoSys = 38;
constexpr int32_t kErrNotEmpty = 39;

constexpr uint32_t kSIfDir = 0040000u;
constexpr uint32_t kSIfReg = 0100000u;
constexpr uint32_t kDtDir = 4u;
constexpr uint32_t kDtReg = 8u;

// Linux O_* open flags
constexpr uint32_t kOAccMode = 3u;
constexpr uint32_t kOWrOnly = 1u;
constexpr uint32_t kORdWr = 2u;
constexpr uint32_t kOCreat = 0100u;
constexpr uint32_t kOExcl = 0200u;
constexpr uint32_t kOTrunc = 01000u;

constexpr uint64_t kFuseSetupMappingFlagWrite = (1ull << 0);

#pragma pack(push, 1)
struct FuseInHeader {
    uint32_t len;
    uint32_t opcode;
    uint64_t unique;
    uint64_t nodeid;
    uint32_t uid;
    uint32_t gid;
    uint32_t pid;
    uint16_t total_extlen;
    uint16_t padding;
};

struct FuseOutHeader {
    uint32_t len;
    int32_t error;
    uint64_t unique;
};

struct FuseAttr {
    uint64_t ino;
    uint64_t size;
    uint64_t blocks;
    uint64_t atime;
    uint64_t mtime;
    uint64_t ctime;
    uint32_t atimensec;
    uint32_t mtimensec;
    uint32_t ctimensec;
    uint32_t mode;
    uint32_t nlink;
    uint32_t uid;
    uint32_t gid;
    uint32_t rdev;
    uint32_t blksize;
    uint32_t flags;
};

struct FuseEntryOut {
    uint64_t nodeid;
    uint64_t generation;
    uint64_t entry_valid;
    uint64_t attr_valid;
    uint32_t entry_valid_nsec;
    uint32_t attr_valid_nsec;
    FuseAttr attr;
};

struct FuseAttrOut {
    uint64_t attr_valid;
    uint32_t attr_valid_nsec;
    uint32_t dummy;
    FuseAttr attr;
};

struct FuseSetAttrIn {
    uint32_t valid;
    uint32_t padding;
    uint64_t fh;
    uint64_t size;
    uint64_t lock_owner;
    uint64_t atime;
    uint64_t mtime;
    uint64_t ctime;
    uint32_t atimensec;
    uint32_t mtimensec;
    uint32_t ctimensec;
    uint32_t mode;
    uint32_t unused4;
    uint32_t uid;
    uint32_t gid;
    uint32_t unused5;
};

struct FuseInitIn {
    uint32_t major;
    uint32_t minor;
    uint32_t max_readahead;
    uint32_t flags;
};

struct FuseInitOut {
    uint32_t major;
    uint32_t minor;
    uint32_t max_readahead;
    uint32_t flags;
    uint16_t max_background;
    uint16_t congestion_threshold;
    uint32_t max_write;
    uint32_t time_gran;
    uint16_t max_pages;
    uint16_t map_alignment;
    uint32_t flags2;
    uint32_t unused[7];
};

struct FuseOpenIn {
    uint32_t flags;
    uint32_t open_flags;
};

struct FuseCreateIn {
    uint32_t flags;
    uint32_t mode;
    uint32_t umask;
    uint32_t open_flags;
};

struct FuseOpenOut {
    uint64_t fh;
    uint32_t open_flags;
    uint32_t padding;
};

struct FuseCreateOut {
    FuseEntryOut entry;
    FuseOpenOut open;
};

struct FuseReadIn {
    uint64_t fh;
    uint64_t offset;
    uint32_t size;
    uint32_t read_flags;
    uint64_t lock_owner;
    uint32_t flags;
    uint32_t padding;
};

struct FuseWriteIn {
    uint64_t fh;
    uint64_t offset;
    uint32_t size;
    uint32_t write_flags;
    uint64_t lock_owner;
    uint32_t flags;
    uint32_t padding;
};

struct FuseWriteOut {
    uint32_t size;
    uint32_t padding;
};

struct FuseReleaseIn {
    uint64_t fh;
    uint32_t flags;
    uint32_t release_flags;
    uint64_t lock_owner;
};

struct FuseMkdirIn {
    uint32_t mode;
    uint32_t umask;
};

struct FuseRenameIn {
    uint64_t newdir;
};

struct FuseRename2In {
    uint64_t newdir;
    uint32_t flags;
    uint32_t padding;
};

struct FuseLinkIn {
    uint64_t oldnodeid;
};

struct FuseKStatFs {
    uint64_t blocks;
    uint64_t bfree;
    uint64_t bavail;
    uint64_t files;
    uint64_t ffree;
    uint32_t bsize;
    uint32_t namelen;
    uint32_t frsize;
    uint32_t padding;
    uint32_t spare[6];
};

struct FuseDirentHeader {
    uint64_t ino;
    uint64_t off;
    uint32_t namelen;
    uint32_t type;
};

struct FuseFallocateIn {
    uint64_t fh;
    uint64_t offset;
    uint64_t length;
    uint32_t mode;
    uint32_t padding;
};

struct FuseLseekIn {
    uint64_t fh;
    uint64_t offset;
    uint32_t whence;
    uint32_t padding;
};

struct FuseLseekOut {
    uint64_t offset;
};

struct FuseSetupMappingIn {
    uint64_t fh;
    uint64_t foffset;
    uint64_t len;
    uint64_t flags;
    uint64_t moffset;
};

struct FuseRemoveMappingIn {
    uint32_t count;
};

struct FuseRemoveMappingOne {
    uint64_t moffset;
    uint64_t len;
};

struct VirtioFsConfigSpace {
    char tag[36];
    uint32_t num_request_queues;
};
#pragma pack(pop)

static_assert(sizeof(FuseInHeader) == 40, "FuseInHeader size mismatch");
static_assert(sizeof(FuseOutHeader) == 16, "FuseOutHeader size mismatch");
static_assert(sizeof(FuseAttr) == 88, "FuseAttr size mismatch");
static_assert(sizeof(FuseEntryOut) == 128, "FuseEntryOut size mismatch");
static_assert(sizeof(FuseInitOut) == 64, "FuseInitOut size mismatch");

std::wstring Utf8ToWide(const char* src, size_t len) {
    if (!src || len == 0) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, src, static_cast<int>(len), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, src, static_cast<int>(len), out.data(), n);
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring ToLowerCopy(const std::wstring& s) {
    std::wstring out = s;
    for (auto& ch : out) {
        ch = static_cast<wchar_t>(towlower(ch));
    }
    return out;
}

void FileTimeToUnix(const FILETIME& ft, uint64_t& secOut, uint32_t& nsecOut) noexcept {
    ULARGE_INTEGER uli{};
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    constexpr uint64_t kEpochDiff = 116444736000000000ull;
    if (uli.QuadPart <= kEpochDiff) {
        secOut = 0;
        nsecOut = 0;
        return;
    }
    const uint64_t ticks = uli.QuadPart - kEpochDiff;
    secOut = ticks / 10000000ull;
    nsecOut = static_cast<uint32_t>((ticks % 10000000ull) * 100ull);
}

int32_t Win32ErrorToLinuxErrno(DWORD err) noexcept {
    switch (err) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        return kErrNoEnt;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
        return kErrAcces;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        return kErrExist;
    case ERROR_DIR_NOT_EMPTY:
        return kErrNotEmpty;
    case ERROR_DIRECTORY:
        return kErrNotDir;
    case ERROR_DISK_FULL:
        return kErrNoSpc;
    case ERROR_WRITE_PROTECT:
        return kErrRoFs;
    case ERROR_INVALID_PARAMETER:
    case ERROR_INVALID_NAME:
        return kErrInval;
    default:
        return kErrIo;
    }
}

std::wstring JoinWinPath(const std::wstring& parent, const std::wstring& child) {
    if (parent.empty()) return child;
    if (parent.back() == L'\\' || parent.back() == L'/') {
        return parent + child;
    }
    return parent + L"\\" + child;
}

size_t Align8(size_t v) noexcept {
    return (v + 7u) & ~static_cast<size_t>(7u);
}

} // namespace

VirtioFsEngine::VirtioFsEngine(VirtioFsShareConfig config)
    : config_(std::move(config)) {
    std::error_code ec;
    if (!config_.hostRootPath.empty()) {
        std::filesystem::create_directories(config_.hostRootPath, ec);
    }
    // For shared_mem ("latte"), pre-create session NT Object Manager directories
    // \Sessions\<sid>\BaseNamedObjects\WSL\<vmId>\<ns> so CreateFileMappingW("WSL\<vmId>\latte\<file>")
    // succeeds for both OpenWsaVirtioFs DAX and WsaClient RcmServer (Gralloc / Clipboard).
    if (!config_.sharedMemNamespace.empty() && !config_.vmIdUpperNoBraces.empty()) {
        DWORD sessionId = 0;
        if (ProcessIdToSessionId(GetCurrentProcessId(), &sessionId)) {
            if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
                struct NtUnicodeString {
                    USHORT Length;
                    USHORT MaximumLength;
                    PWSTR Buffer;
                };
                struct NtObjectAttributes {
                    ULONG Length;
                    HANDLE RootDirectory;
                    NtUnicodeString* ObjectName;
                    ULONG Attributes;
                    PVOID SecurityDescriptor;
                    PVOID SecurityQualityOfService;
                };
                using NtCreateDirObjFn = LONG(NTAPI*)(PHANDLE, ACCESS_MASK, NtObjectAttributes*);
                auto ntCreateDir = reinterpret_cast<NtCreateDirObjFn>(
                    GetProcAddress(ntdll, "NtCreateDirectoryObject"));
                if (ntCreateDir) {
                    auto makeDir = [&](const std::wstring& fullPath) {
                        NtUnicodeString us{};
                        us.Buffer = const_cast<PWSTR>(fullPath.c_str());
                        us.Length = static_cast<USHORT>(fullPath.size() * sizeof(wchar_t));
                        us.MaximumLength = static_cast<USHORT>((fullPath.size() + 1) * sizeof(wchar_t));
                        NtObjectAttributes oa{};
                        oa.Length = sizeof(oa);
                        oa.ObjectName = &us;
                        oa.Attributes = 0x40u | 0x80u; // OBJ_CASE_INSENSITIVE | OBJ_OPENIF
                        HANDLE hDir = nullptr;
                        if (ntCreateDir(&hDir, 0x000F000Fu /* DIRECTORY_ALL_ACCESS */, &oa) >= 0 && hDir) {
                            ntObjDirHandles_.push_back(hDir);
                        }
                    };
                    const std::wstring base = L"\\Sessions\\" + std::to_wstring(sessionId) + L"\\BaseNamedObjects";
                    makeDir(base + L"\\WSL");
                    makeDir(base + L"\\WSL\\" + config_.vmIdUpperNoBraces);
                    makeDir(base + L"\\WSL\\" + config_.vmIdUpperNoBraces + L"\\" + config_.sharedMemNamespace);
                }
            }
        }
    }
    InodeEntry root{};
    root.nodeId = 1;
    root.parentId = 1;
    root.refCount = 1;
    root.name = L"";
    root.hostPath = config_.hostRootPath;
    root.isDirectory = true;
    inodes_[1] = root;
    pathToInode_[ToLowerCopy(config_.hostRootPath)] = 1;
}

VirtioFsEngine::~VirtioFsEngine() {
    CleanupAllHandlesAndDax();
    for (HANDLE h : ntObjDirHandles_) {
        if (h) CloseHandle(h);
    }
    ntObjDirHandles_.clear();
}

VirtioFsShareConfig VirtioFsEngine::ParseWsaShareOptions(
    const wchar_t* nameOptions,
    const wchar_t* hostPath,
    const std::wstring& vmIdUpperNoBraces) {
    VirtioFsShareConfig cfg{};
    cfg.hostRootPath = hostPath ? hostPath : L"";
    cfg.vmIdUpperNoBraces = vmIdUpperNoBraces;

    if (!nameOptions || !*nameOptions) {
        return cfg;
    }

    const std::wstring opts(nameOptions);
    size_t pos = 0;
    bool first = true;
    while (pos <= opts.size()) {
        const size_t semi = opts.find(L';', pos);
        const std::wstring tok = (semi == std::wstring::npos)
            ? opts.substr(pos)
            : opts.substr(pos, semi - pos);

        if (first) {
            cfg.tag = WideToUtf8(tok);
            first = false;
        } else if (tok.rfind(L"default_uid=", 0) == 0) {
            cfg.defaultUid = static_cast<uint32_t>(wcstoul(tok.c_str() + 12, nullptr, 10));
        } else if (tok.rfind(L"gid=", 0) == 0) {
            cfg.defaultGid = static_cast<uint32_t>(wcstoul(tok.c_str() + 4, nullptr, 10));
        } else if (tok.rfind(L"mode=", 0) == 0) {
            const uint32_t m = static_cast<uint32_t>(wcstoul(tok.c_str() + 5, nullptr, 10));
            if (m > 0 && m <= 0777u) {
                cfg.dirMode = m;
                cfg.fileMode = m & ~0111u;
            }
        } else if (tok == L"sandbox") {
            cfg.sandboxEnabled = true;
        } else if (tok.rfind(L"sandbox_disallowed_extensions=", 0) == 0) {
            cfg.sandboxEnabled = true;
            const std::wstring list = tok.substr(30);
            size_t epos = 0;
            while (epos <= list.size()) {
                const size_t comma = list.find(L',', epos);
                const std::wstring ext = (comma == std::wstring::npos)
                    ? list.substr(epos)
                    : list.substr(epos, comma - epos);
                if (!ext.empty()) {
                    cfg.disallowedExtensions.insert(ToLowerCopy(ext));
                }
                if (comma == std::wstring::npos) break;
                epos = comma + 1;
            }
        }

        if (semi == std::wstring::npos) break;
        pos = semi + 1;
    }
    return cfg;
}

void VirtioFsEngine::ReadDeviceConfig(uint32_t offset, uint32_t length, uint8_t* outBuf) const noexcept {
    VirtioFsConfigSpace cfg{};
    const size_t tagLen = std::min<size_t>(config_.tag.size(), sizeof(cfg.tag));
    if (tagLen > 0) {
        std::memcpy(cfg.tag, config_.tag.data(), tagLen);
    }
    cfg.num_request_queues = 1u;

    std::memset(outBuf, 0, length);
    if (offset < sizeof(cfg)) {
        const size_t avail = std::min<size_t>(length, sizeof(cfg) - offset);
        std::memcpy(outBuf, reinterpret_cast<const uint8_t*>(&cfg) + offset, avail);
    }
}

bool VirtioFsEngine::IsNameAllowed(const std::wstring& name) const noexcept {
    if (name.empty() || name == L"." || name == L"..") {
        return false;
    }
    if (name.find(L'\\') != std::wstring::npos ||
        name.find(L'/') != std::wstring::npos ||
        name.find(L':') != std::wstring::npos) {
        return false;
    }
    if (config_.sandboxEnabled && !config_.disallowedExtensions.empty()) {
        const size_t dot = name.rfind(L'.');
        if (dot != std::wstring::npos && dot + 1 < name.size()) {
            const std::wstring ext = ToLowerCopy(name.substr(dot + 1));
            if (config_.disallowedExtensions.find(ext) != config_.disallowedExtensions.end()) {
                return false;
            }
        }
    }
    return true;
}

std::wstring VirtioFsEngine::BuildNamedSectionName(const std::wstring& relName) const {
    if (config_.sharedMemNamespace.empty() || config_.vmIdUpperNoBraces.empty() || relName.empty()) {
        return {};
    }
    return L"WSL\\" + config_.vmIdUpperNoBraces + L"\\" + config_.sharedMemNamespace + L"\\" + relName;
}

bool VirtioFsEngine::QueryNamedSectionSize(const std::wstring& relName, uint64_t& outSize) const noexcept {
    outSize = 0;
    const std::wstring secName = BuildNamedSectionName(relName);
    if (secName.empty()) {
        return false;
    }
    HANDLE hSec = OpenFileMappingW(FILE_MAP_READ | SECTION_QUERY, FALSE, secName.c_str());
    if (!hSec) {
        return false;
    }
    struct NtSectionBasicInfo {
        PVOID BaseAddress;
        ULONG AllocationAttributes;
        LARGE_INTEGER MaximumSize;
    };
    using NtQuerySectionFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, SIZE_T, PSIZE_T);
    static auto s_ntQuerySection = []() -> NtQuerySectionFn {
        if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
            return reinterpret_cast<NtQuerySectionFn>(GetProcAddress(ntdll, "NtQuerySection"));
        }
        return nullptr;
    }();
    bool ok = false;
    if (s_ntQuerySection) {
        NtSectionBasicInfo info{};
        SIZE_T retLen = 0;
        if (s_ntQuerySection(hSec, 0 /*SectionBasicInformation*/, &info, sizeof(info), &retLen) >= 0 &&
            info.MaximumSize.QuadPart > 0) {
            outSize = static_cast<uint64_t>(info.MaximumSize.QuadPart);
            ok = true;
        }
    }
    CloseHandle(hSec);
    return ok;
}

void VirtioFsEngine::FillVirtualSectionAttr(uint64_t nodeId, uint64_t size, void* outFuseAttr) const noexcept {
    auto* attr = static_cast<FuseAttr*>(outFuseAttr);
    std::memset(attr, 0, sizeof(*attr));
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    uint64_t sec = 0;
    uint32_t nsec = 0;
    FileTimeToUnix(ft, sec, nsec);
    attr->ino = nodeId;
    attr->size = size;
    attr->blocks = (size + 511ull) / 512ull;
    attr->atime = sec;
    attr->mtime = sec;
    attr->ctime = sec;
    attr->atimensec = nsec;
    attr->mtimensec = nsec;
    attr->ctimensec = nsec;
    attr->mode = kSIfReg | config_.fileMode;
    attr->nlink = 1u;
    attr->uid = config_.defaultUid;
    attr->gid = config_.defaultGid;
    attr->blksize = 4096u;
}

bool VirtioFsEngine::ResolveNodePath(
    uint64_t nodeId,
    std::wstring& outPath,
    bool* outIsDir,
    std::wstring* outName,
    bool* outIsVirtual,
    uint64_t* outVirtualSize) const {
    std::shared_lock<std::shared_mutex> lock(inodeMutex_);
    auto it = inodes_.find(nodeId);
    if (it == inodes_.end()) {
        return false;
    }
    outPath = it->second.hostPath;
    if (outIsDir) *outIsDir = it->second.isDirectory;
    if (outName) *outName = it->second.name;
    if (outIsVirtual) *outIsVirtual = it->second.isVirtualSection;
    if (outVirtualSize) *outVirtualSize = it->second.virtualSize;
    return true;
}

uint64_t VirtioFsEngine::LookupOrInsertChild(
    uint64_t parentId,
    const std::wstring& name,
    const std::wstring& fullPath,
    bool isDir,
    bool isVirtualSection,
    uint64_t virtualSize) {
    const std::wstring key = ToLowerCopy(fullPath);
    {
        std::shared_lock<std::shared_mutex> rlock(inodeMutex_);
        auto pit = pathToInode_.find(key);
        if (pit != pathToInode_.end()) {
            if (!isVirtualSection) {
                return pit->second;
            }
        }
    }

    std::unique_lock<std::shared_mutex> wlock(inodeMutex_);
    auto pit = pathToInode_.find(key);
    if (pit != pathToInode_.end()) {
        auto iit = inodes_.find(pit->second);
        if (iit != inodes_.end()) {
            ++iit->second.refCount;
            iit->second.isDirectory = isDir;
            iit->second.isVirtualSection = isVirtualSection;
            if (isVirtualSection && virtualSize > 0) {
                iit->second.virtualSize = virtualSize;
            }
        }
        return pit->second;
    }

    const uint64_t id = nextInode_++;
    InodeEntry entry{};
    entry.nodeId = id;
    entry.parentId = parentId;
    entry.refCount = 1;
    entry.name = name;
    entry.hostPath = fullPath;
    entry.isDirectory = isDir;
    entry.isVirtualSection = isVirtualSection;
    entry.virtualSize = virtualSize;
    inodes_[id] = std::move(entry);
    pathToInode_[key] = id;
    return id;
}

bool VirtioFsEngine::FillAttrFromPath(uint64_t nodeId, const std::wstring& hostPath, void* outFuseAttr) const noexcept {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(hostPath.c_str(), GetFileExInfoStandard, &data)) {
        return false;
    }
    auto* attr = static_cast<FuseAttr*>(outFuseAttr);
    std::memset(attr, 0, sizeof(*attr));

    const bool isDir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    ULARGE_INTEGER sz{};
    sz.LowPart = data.nFileSizeLow;
    sz.HighPart = data.nFileSizeHigh;

    attr->ino = nodeId;
    attr->size = isDir ? 4096ull : sz.QuadPart;
    attr->blocks = (attr->size + 511ull) / 512ull;
    FileTimeToUnix(data.ftLastAccessTime, attr->atime, attr->atimensec);
    FileTimeToUnix(data.ftLastWriteTime, attr->mtime, attr->mtimensec);
    FileTimeToUnix(data.ftCreationTime, attr->ctime, attr->ctimensec);
    attr->mode = isDir ? (kSIfDir | config_.dirMode) : (kSIfReg | config_.fileMode);
    attr->nlink = isDir ? 2u : 1u;
    attr->uid = config_.defaultUid;
    attr->gid = config_.defaultGid;
    attr->blksize = 4096u;
    return true;
}

void VirtioFsEngine::FillAttrFromFindData(uint64_t nodeId, const DirEntrySnapshot& snap, void* outFuseAttr) const noexcept {
    auto* attr = static_cast<FuseAttr*>(outFuseAttr);
    std::memset(attr, 0, sizeof(*attr));
    attr->ino = nodeId;
    attr->size = snap.isDir ? 4096ull : snap.fileSize;
    attr->blocks = (attr->size + 511ull) / 512ull;
    FileTimeToUnix(snap.atime, attr->atime, attr->atimensec);
    FileTimeToUnix(snap.mtime, attr->mtime, attr->mtimensec);
    FileTimeToUnix(snap.ctime, attr->ctime, attr->ctimensec);
    attr->mode = snap.isDir ? (kSIfDir | config_.dirMode) : (kSIfReg | config_.fileMode);
    attr->nlink = snap.isDir ? 2u : 1u;
    attr->uid = config_.defaultUid;
    attr->gid = config_.defaultGid;
    attr->blksize = 4096u;
}

void VirtioFsEngine::CleanupAllHandlesAndDax() noexcept {
    std::lock_guard<std::mutex> lock(handleMutex_);
    for (auto& kv : daxMappings_) {
        if (transport_) {
            (void)transport_->UnmapBar4Section(kv.second.moffsetPages);
        }
        if (kv.second.sectionHandle) {
            CloseHandle(kv.second.sectionHandle);
        }
    }
    daxMappings_.clear();

    for (auto& kv : openFiles_) {
        if (kv.second.mappedView) {
            UnmapViewOfFile(kv.second.mappedView);
        }
        if (kv.second.sectionHandle) {
            CloseHandle(kv.second.sectionHandle);
        }
        if (kv.second.handle != INVALID_HANDLE_VALUE) {
            CloseHandle(kv.second.handle);
        }
    }
    openFiles_.clear();
    openDirs_.clear();
}

void VirtioFsEngine::OnReset() noexcept {
    CleanupAllHandlesAndDax();
}

VirtioFsStats VirtioFsEngine::GetStats() const noexcept {
    VirtioFsStats s{};
    s.totalRequests = statRequests_.load(std::memory_order_relaxed);
    s.readBytes = statReadBytes_.load(std::memory_order_relaxed);
    s.writeBytes = statWriteBytes_.load(std::memory_order_relaxed);
    s.daxMappings = statDaxMappings_.load(std::memory_order_relaxed);
    s.sandboxRejections = statSandboxRejects_.load(std::memory_order_relaxed);
    return s;
}

uint32_t VirtioFsEngine::WriteErrorResponse(
    uint64_t unique,
    int32_t negErrno,
    uint8_t* outData,
    uint32_t outCap) noexcept {
    if (outCap < sizeof(FuseOutHeader)) {
        return 0;
    }
    FuseOutHeader hdr{};
    hdr.len = sizeof(FuseOutHeader);
    hdr.error = (negErrno > 0) ? -negErrno : negErrno;
    hdr.unique = unique;
    std::memcpy(outData, &hdr, sizeof(hdr));
    return sizeof(hdr);
}

uint32_t VirtioFsEngine::WriteOkResponse(
    uint64_t unique,
    const void* payload,
    uint32_t payloadSize,
    uint8_t* outData,
    uint32_t outCap) noexcept {
    const uint32_t total = sizeof(FuseOutHeader) + payloadSize;
    if (outCap < total) {
        return WriteErrorResponse(unique, kErrNoMem, outData, outCap);
    }
    FuseOutHeader hdr{};
    hdr.len = total;
    hdr.error = 0;
    hdr.unique = unique;
    std::memcpy(outData, &hdr, sizeof(hdr));
    if (payload && payloadSize > 0) {
        std::memcpy(outData + sizeof(hdr), payload, payloadSize);
    }
    return total;
}

uint32_t VirtioFsEngine::HandleQueueRequest(
    uint16_t /*queueIndex*/,
    const uint8_t* inData,
    uint32_t inSize,
    uint8_t* outData,
    uint32_t outCap) noexcept {
    statRequests_.fetch_add(1, std::memory_order_relaxed);

    if (!inData || inSize < sizeof(FuseInHeader)) {
        return 0;
    }

    FuseInHeader hdr{};
    std::memcpy(&hdr, inData, sizeof(hdr));
    const uint8_t* body = inData + sizeof(FuseInHeader);
    const uint32_t bodySize = inSize - sizeof(FuseInHeader);

    try {
        switch (hdr.opcode) {
        case kFuseInit: {
            if (bodySize < sizeof(FuseInitIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            FuseInitIn req{};
            std::memcpy(&req, body, sizeof(req));
            FuseInitOut resp{};
            resp.major = kFuseKernelVersion;
            resp.minor = std::min<uint32_t>(req.minor, kFuseKernelMinorVersion);
            resp.max_readahead = std::min<uint32_t>(req.max_readahead, 131072u);
            resp.flags = req.flags & (kFuseAsyncRead | kFuseBigWrites | kFuseDoReaddirplus |
                                      kFuseReaddirplusAuto | kFuseParallelDirops | kFuseMaxPages);
            resp.max_background = 64u;
            resp.congestion_threshold = 48u;
            resp.max_write = 131072u;
            resp.time_gran = 100u;
            resp.max_pages = 32u;
            return WriteOkResponse(hdr.unique, &resp, sizeof(resp), outData, outCap);
        }

        case kFuseDestroy: {
            CleanupAllHandlesAndDax();
            return WriteOkResponse(hdr.unique, nullptr, 0, outData, outCap);
        }

        case kFuseForget:
        case kFuseBatchForget: {
            // FUSE_FORGET / FUSE_BATCH_FORGET expect no reply on the wire.
            return 0;
        }

        case kFuseLookup: {
            std::wstring parentPath;
            if (!ResolveNodePath(hdr.nodeid, parentPath)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            const char* namePtr = reinterpret_cast<const char*>(body);
            const size_t nameLen = strnlen(namePtr, bodySize);
            const std::wstring wname = Utf8ToWide(namePtr, nameLen);
            if (!IsNameAllowed(wname)) {
                statSandboxRejects_.fetch_add(1, std::memory_order_relaxed);
                return WriteErrorResponse(hdr.unique, kErrAcces, outData, outCap);
            }

            const std::wstring childPath = JoinWinPath(parentPath, wname);
            WIN32_FILE_ATTRIBUTE_DATA attrData{};
            if (!GetFileAttributesExW(childPath.c_str(), GetFileExInfoStandard, &attrData)) {
                const DWORD err = GetLastError();
                // For shared_mem ("latte"), WsaClient creates NT named sections WSL\<vmId>\latte\<name>
                // (e.g. gralloc_1, clipboard_*) in memory without a backing file on disk.
                uint64_t secSize = 0;
                if (hdr.nodeid == 1 && !config_.sharedMemNamespace.empty() && QueryNamedSectionSize(wname, secSize)) {
                    const uint64_t childId = LookupOrInsertChild(hdr.nodeid, wname, childPath, false, true, secSize);
                    FuseEntryOut entry{};
                    entry.nodeid = childId;
                    entry.generation = 1;
                    entry.entry_valid = 1;
                    entry.attr_valid = 1;
                    FillVirtualSectionAttr(childId, secSize, &entry.attr);
                    return WriteOkResponse(hdr.unique, &entry, sizeof(entry), outData, outCap);
                }
                return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(err), outData, outCap);
            }
            const bool isDir = (attrData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            const uint64_t childId = LookupOrInsertChild(hdr.nodeid, wname, childPath, isDir);

            ULARGE_INTEGER sz{};
            sz.LowPart = attrData.nFileSizeLow;
            sz.HighPart = attrData.nFileSizeHigh;

            DirEntrySnapshot snap{};
            snap.nodeId = childId;
            snap.isDir = isDir;
            snap.fileSize = sz.QuadPart;
            snap.atime = attrData.ftLastAccessTime;
            snap.mtime = attrData.ftLastWriteTime;
            snap.ctime = attrData.ftCreationTime;

            FuseEntryOut entry{};
            entry.nodeid = childId;
            entry.generation = 1;
            entry.entry_valid = 1;
            entry.attr_valid = 1;
            FillAttrFromFindData(childId, snap, &entry.attr);
            return WriteOkResponse(hdr.unique, &entry, sizeof(entry), outData, outCap);
        }

        case kFuseGetattr: {
            std::wstring path;
            std::wstring relName;
            bool isVirtual = false;
            uint64_t virtualSize = 0;
            if (!ResolveNodePath(hdr.nodeid, path, nullptr, &relName, &isVirtual, &virtualSize)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            FuseAttrOut out{};
            out.attr_valid = 1;
            if (isVirtual) {
                uint64_t curSize = 0;
                if (QueryNamedSectionSize(relName, curSize)) {
                    virtualSize = curSize;
                }
                FillVirtualSectionAttr(hdr.nodeid, virtualSize, &out.attr);
                return WriteOkResponse(hdr.unique, &out, sizeof(out), outData, outCap);
            }
            if (!FillAttrFromPath(hdr.nodeid, path, &out.attr)) {
                return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(GetLastError()), outData, outCap);
            }
            return WriteOkResponse(hdr.unique, &out, sizeof(out), outData, outCap);
        }

        case kFuseSetattr: {
            if (bodySize < sizeof(FuseSetAttrIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            std::wstring path;
            std::wstring relName;
            bool isVirtual = false;
            uint64_t virtualSize = 0;
            if (!ResolveNodePath(hdr.nodeid, path, nullptr, &relName, &isVirtual, &virtualSize)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            if (isVirtual) {
                FuseAttrOut out{};
                out.attr_valid = 1;
                FillVirtualSectionAttr(hdr.nodeid, virtualSize, &out.attr);
                return WriteOkResponse(hdr.unique, &out, sizeof(out), outData, outCap);
            }
            FuseSetAttrIn req{};
            std::memcpy(&req, body, sizeof(req));

            if ((req.valid & kFattrSize) != 0) {
                if (config_.readOnly) {
                    return WriteErrorResponse(hdr.unique, kErrRoFs, outData, outCap);
                }
                HANDLE h = CreateFileW(
                    path.c_str(), GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (h == INVALID_HANDLE_VALUE) {
                    return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(GetLastError()), outData, outCap);
                }
                LARGE_INTEGER li{};
                li.QuadPart = static_cast<LONGLONG>(req.size);
                const BOOL ok = SetFilePointerEx(h, li, nullptr, FILE_BEGIN) && SetEndOfFile(h);
                const DWORD err = GetLastError();
                CloseHandle(h);
                if (!ok) {
                    return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(err), outData, outCap);
                }
            }

            FuseAttrOut out{};
            out.attr_valid = 1;
            if (!FillAttrFromPath(hdr.nodeid, path, &out.attr)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            return WriteOkResponse(hdr.unique, &out, sizeof(out), outData, outCap);
        }

        case kFuseOpendir: {
            std::wstring dirPath;
            bool isDir = false;
            if (!ResolveNodePath(hdr.nodeid, dirPath, &isDir)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            if (!isDir) {
                return WriteErrorResponse(hdr.unique, kErrNotDir, outData, outCap);
            }

            OpenDirEntry dirEntry{};
            dirEntry.nodeId = hdr.nodeid;

            // Fast batched enumeration using FindExInfoBasic + FIND_FIRST_EX_LARGE_FETCH
            const std::wstring pattern = JoinWinPath(dirPath, L"*");
            WIN32_FIND_DATAW fd{};
            HANDLE hFind = FindFirstFileExW(
                pattern.c_str(),
                FindExInfoBasic,
                &fd,
                FindExSearchNameMatch,
                nullptr,
                FIND_FIRST_EX_LARGE_FETCH);
            if (hFind != INVALID_HANDLE_VALUE) {
                do {
                    const std::wstring fname(fd.cFileName);
                    if (fname == L"." || fname == L"..") {
                        continue;
                    }
                    if (!IsNameAllowed(fname)) {
                        continue;
                    }
                    const bool childIsDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                    const std::wstring childPath = JoinWinPath(dirPath, fname);
                    const uint64_t childId = LookupOrInsertChild(hdr.nodeid, fname, childPath, childIsDir);

                    ULARGE_INTEGER sz{};
                    sz.LowPart = fd.nFileSizeLow;
                    sz.HighPart = fd.nFileSizeHigh;

                    DirEntrySnapshot snap{};
                    snap.nodeId = childId;
                    snap.utf8Name = WideToUtf8(fname);
                    snap.isDir = childIsDir;
                    snap.dtype = childIsDir ? kDtDir : kDtReg;
                    snap.fileSize = sz.QuadPart;
                    snap.atime = fd.ftLastAccessTime;
                    snap.mtime = fd.ftLastWriteTime;
                    snap.ctime = fd.ftCreationTime;
                    dirEntry.entries.push_back(std::move(snap));
                } while (FindNextFileW(hFind, &fd));
                FindClose(hFind);
            }

            uint64_t fh = 0;
            {
                std::lock_guard<std::mutex> lock(handleMutex_);
                fh = nextFh_++;
                dirEntry.fh = fh;
                openDirs_[fh] = std::move(dirEntry);
            }

            FuseOpenOut resp{};
            resp.fh = fh;
            return WriteOkResponse(hdr.unique, &resp, sizeof(resp), outData, outCap);
        }

        case kFuseReaddir:
        case kFuseReaddirplus: {
            if (bodySize < sizeof(FuseReadIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            FuseReadIn req{};
            std::memcpy(&req, body, sizeof(req));
            const bool plus = (hdr.opcode == kFuseReaddirplus);

            std::vector<DirEntrySnapshot> entries;
            {
                std::lock_guard<std::mutex> lock(handleMutex_);
                auto it = openDirs_.find(req.fh);
                if (it == openDirs_.end()) {
                    return WriteErrorResponse(hdr.unique, kErrBadF, outData, outCap);
                }
                entries = it->second.entries;
            }

            const uint32_t maxPayload = std::min<uint32_t>(
                req.size,
                (outCap > sizeof(FuseOutHeader)) ? (outCap - sizeof(FuseOutHeader)) : 0u);
            std::vector<uint8_t> packed;
            packed.reserve(std::min<uint32_t>(maxPayload, 65536u));

            const size_t startIdx = static_cast<size_t>(req.offset);
            for (size_t i = startIdx; i < entries.size(); ++i) {
                const auto& e = entries[i];
                const size_t nameLen = e.utf8Name.size();
                const size_t recSize = Align8((plus ? sizeof(FuseEntryOut) : 0u) + sizeof(FuseDirentHeader) + nameLen);
                if (packed.size() + recSize > maxPayload) {
                    break;
                }
                const size_t base = packed.size();
                packed.resize(base + recSize, 0);
                uint8_t* dst = packed.data() + base;

                if (plus) {
                    FuseEntryOut fe{};
                    fe.nodeid = e.nodeId;
                    fe.generation = 1;
                    fe.entry_valid = 1;
                    fe.attr_valid = 1;
                    FillAttrFromFindData(e.nodeId, e, &fe.attr);
                    std::memcpy(dst, &fe, sizeof(fe));
                    dst += sizeof(fe);
                }

                FuseDirentHeader dh{};
                dh.ino = e.nodeId;
                dh.off = static_cast<uint64_t>(i + 1);
                dh.namelen = static_cast<uint32_t>(nameLen);
                dh.type = e.dtype;
                std::memcpy(dst, &dh, sizeof(dh));
                std::memcpy(dst + sizeof(dh), e.utf8Name.data(), nameLen);
            }

            return WriteOkResponse(
                hdr.unique,
                packed.data(),
                static_cast<uint32_t>(packed.size()),
                outData,
                outCap);
        }

        case kFuseReleasedir: {
            if (bodySize >= sizeof(FuseReleaseIn)) {
                FuseReleaseIn req{};
                std::memcpy(&req, body, sizeof(req));
                std::lock_guard<std::mutex> lock(handleMutex_);
                openDirs_.erase(req.fh);
            }
            return WriteOkResponse(hdr.unique, nullptr, 0, outData, outCap);
        }

        case kFuseOpen: {
            if (bodySize < sizeof(FuseOpenIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            std::wstring path;
            std::wstring relName;
            bool isDir = false;
            bool isVirtual = false;
            uint64_t virtualSize = 0;
            if (!ResolveNodePath(hdr.nodeid, path, &isDir, &relName, &isVirtual, &virtualSize)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            if (isDir) {
                return WriteErrorResponse(hdr.unique, kErrIsDir, outData, outCap);
            }

            FuseOpenIn req{};
            std::memcpy(&req, body, sizeof(req));
            const uint32_t acc = req.flags & kOAccMode;
            const bool wantWrite = (acc == kOWrOnly || acc == kORdWr);
            if (wantWrite && config_.readOnly) {
                return WriteErrorResponse(hdr.unique, kErrRoFs, outData, outCap);
            }

            if (isVirtual) {
                const std::wstring secName = BuildNamedSectionName(relName);
                // Try opening RW first so any subsequent writable DAX mapping succeeds cleanly;
                // fall back to read-only if the host creator only granted read access.
                HANDLE hSec = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE | SECTION_QUERY, FALSE, secName.c_str());
                bool secWritable = (hSec != nullptr);
                if (!hSec && !wantWrite) {
                    hSec = OpenFileMappingW(FILE_MAP_READ | SECTION_QUERY, FALSE, secName.c_str());
                }
                if (!hSec) {
                    return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(GetLastError()), outData, outCap);
                }
                uint64_t curSize = virtualSize;
                (void)QueryNamedSectionSize(relName, curSize);
                uint64_t fh = 0;
                {
                    std::lock_guard<std::mutex> lock(handleMutex_);
                    fh = nextFh_++;
                    OpenFileEntry ofe{};
                    ofe.fh = fh;
                    ofe.nodeId = hdr.nodeid;
                    ofe.handle = INVALID_HANDLE_VALUE;
                    ofe.sectionHandle = hSec;
                    ofe.mappedView = nullptr;
                    ofe.mappedSize = curSize;
                    ofe.hostPath = path;
                    ofe.relativeName = relName;
                    ofe.writable = secWritable;
                    ofe.isVirtualSection = true;
                    openFiles_[fh] = std::move(ofe);
                }
                FuseOpenOut resp{};
                resp.fh = fh;
                return WriteOkResponse(hdr.unique, &resp, sizeof(resp), outData, outCap);
            }

            const DWORD access = wantWrite ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ;
            const DWORD disp = ((req.flags & kOTrunc) != 0 && wantWrite) ? TRUNCATE_EXISTING : OPEN_EXISTING;
            HANDLE h = CreateFileW(
                path.c_str(),
                access,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,
                disp,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(GetLastError()), outData, outCap);
            }

            uint64_t fh = 0;
            {
                std::lock_guard<std::mutex> lock(handleMutex_);
                fh = nextFh_++;
                OpenFileEntry ofe{};
                ofe.fh = fh;
                ofe.nodeId = hdr.nodeid;
                ofe.handle = h;
                ofe.hostPath = path;
                ofe.relativeName = relName;
                ofe.writable = wantWrite;
                openFiles_[fh] = std::move(ofe);
            }
            FuseOpenOut resp{};
            resp.fh = fh;
            return WriteOkResponse(hdr.unique, &resp, sizeof(resp), outData, outCap);
        }

        case kFuseCreate: {
            if (config_.readOnly) {
                return WriteErrorResponse(hdr.unique, kErrRoFs, outData, outCap);
            }
            if (bodySize <= sizeof(FuseCreateIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            std::wstring parentPath;
            if (!ResolveNodePath(hdr.nodeid, parentPath)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            FuseCreateIn req{};
            std::memcpy(&req, body, sizeof(req));
            const char* namePtr = reinterpret_cast<const char*>(body + sizeof(FuseCreateIn));
            const size_t nameLen = strnlen(namePtr, bodySize - sizeof(FuseCreateIn));
            const std::wstring wname = Utf8ToWide(namePtr, nameLen);
            if (!IsNameAllowed(wname)) {
                statSandboxRejects_.fetch_add(1, std::memory_order_relaxed);
                return WriteErrorResponse(hdr.unique, kErrAcces, outData, outCap);
            }

            const std::wstring fullPath = JoinWinPath(parentPath, wname);
            DWORD disp = OPEN_ALWAYS;
            if ((req.flags & (kOCreat | kOExcl)) == (kOCreat | kOExcl)) {
                disp = CREATE_NEW;
            } else if ((req.flags & kOTrunc) != 0) {
                disp = CREATE_ALWAYS;
            }
            HANDLE h = CreateFileW(
                fullPath.c_str(),
                GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,
                disp,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(GetLastError()), outData, outCap);
            }

            const uint64_t childId = LookupOrInsertChild(hdr.nodeid, wname, fullPath, false);
            uint64_t fh = 0;
            {
                std::lock_guard<std::mutex> lock(handleMutex_);
                fh = nextFh_++;
                OpenFileEntry ofe{};
                ofe.fh = fh;
                ofe.nodeId = childId;
                ofe.handle = h;
                ofe.hostPath = fullPath;
                ofe.relativeName = wname;
                ofe.writable = true;
                openFiles_[fh] = std::move(ofe);
            }

            FuseCreateOut resp{};
            resp.entry.nodeid = childId;
            resp.entry.generation = 1;
            resp.entry.entry_valid = 1;
            resp.entry.attr_valid = 1;
            (void)FillAttrFromPath(childId, fullPath, &resp.entry.attr);
            resp.open.fh = fh;
            return WriteOkResponse(hdr.unique, &resp, sizeof(resp), outData, outCap);
        }

        case kFuseTmpfile: {
            if (config_.readOnly) {
                return WriteErrorResponse(hdr.unique, kErrRoFs, outData, outCap);
            }
            if (bodySize < sizeof(FuseCreateIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            std::wstring parentPath;
            if (!ResolveNodePath(hdr.nodeid, parentPath)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            uint64_t childId = 0;
            uint64_t fh = 0;
            {
                std::unique_lock<std::shared_mutex> wlock(inodeMutex_);
                childId = nextInode_++;
            }
            const std::wstring wname = L".openwsa_tmp_" + std::to_wstring(childId);
            const std::wstring fullPath = JoinWinPath(parentPath, wname);
            HANDLE h = CreateFileW(
                fullPath.c_str(),
                GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,
                CREATE_ALWAYS,
                FILE_ATTRIBUTE_TEMPORARY,
                nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(GetLastError()), outData, outCap);
            }
            {
                std::unique_lock<std::shared_mutex> wlock(inodeMutex_);
                InodeEntry entry{};
                entry.nodeId = childId;
                entry.parentId = hdr.nodeid;
                entry.refCount = 1;
                entry.name = wname;
                entry.hostPath = fullPath;
                entry.isDirectory = false;
                entry.isUnlinkedTmp = true;
                inodes_[childId] = std::move(entry);
            }
            {
                std::lock_guard<std::mutex> lock(handleMutex_);
                fh = nextFh_++;
                OpenFileEntry ofe{};
                ofe.fh = fh;
                ofe.nodeId = childId;
                ofe.handle = h;
                ofe.hostPath = fullPath;
                ofe.relativeName = wname;
                ofe.writable = true;
                openFiles_[fh] = std::move(ofe);
            }
            FuseCreateOut resp{};
            resp.entry.nodeid = childId;
            resp.entry.generation = 1;
            resp.entry.entry_valid = 0;
            resp.entry.attr_valid = 1;
            (void)FillAttrFromPath(childId, fullPath, &resp.entry.attr);
            resp.entry.attr.nlink = 0;
            resp.open.fh = fh;
            return WriteOkResponse(hdr.unique, &resp, sizeof(resp), outData, outCap);
        }

        case kFuseLink: {
            if (config_.readOnly) {
                return WriteErrorResponse(hdr.unique, kErrRoFs, outData, outCap);
            }
            if (bodySize <= sizeof(FuseLinkIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            FuseLinkIn req{};
            std::memcpy(&req, body, sizeof(req));
            std::wstring newParent;
            if (!ResolveNodePath(hdr.nodeid, newParent)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            const char* namePtr = reinterpret_cast<const char*>(body + sizeof(FuseLinkIn));
            const size_t nameLen = strnlen(namePtr, bodySize - sizeof(FuseLinkIn));
            const std::wstring wname = Utf8ToWide(namePtr, nameLen);
            if (!IsNameAllowed(wname)) {
                statSandboxRejects_.fetch_add(1, std::memory_order_relaxed);
                return WriteErrorResponse(hdr.unique, kErrAcces, outData, outCap);
            }

            std::wstring oldPath;
            bool wasUnlinkedTmp = false;
            {
                std::shared_lock<std::shared_mutex> rlock(inodeMutex_);
                auto it = inodes_.find(req.oldnodeid);
                if (it == inodes_.end()) {
                    return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
                }
                oldPath = it->second.hostPath;
                wasUnlinkedTmp = it->second.isUnlinkedTmp;
            }
            const std::wstring dstPath = JoinWinPath(newParent, wname);
            BOOL ok = FALSE;
            if (wasUnlinkedTmp) {
                ok = MoveFileExW(oldPath.c_str(), dstPath.c_str(), MOVEFILE_REPLACE_EXISTING);
            } else {
                ok = CreateHardLinkW(dstPath.c_str(), oldPath.c_str(), nullptr);
                if (!ok) {
                    ok = CopyFileW(oldPath.c_str(), dstPath.c_str(), FALSE);
                }
            }
            if (!ok) {
                return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(GetLastError()), outData, outCap);
            }

            {
                std::unique_lock<std::shared_mutex> wlock(inodeMutex_);
                auto it = inodes_.find(req.oldnodeid);
                if (it != inodes_.end()) {
                    if (wasUnlinkedTmp) {
                        it->second.parentId = hdr.nodeid;
                        it->second.name = wname;
                        it->second.hostPath = dstPath;
                        it->second.isUnlinkedTmp = false;
                    }
                    ++it->second.refCount;
                }
                pathToInode_[ToLowerCopy(dstPath)] = req.oldnodeid;
            }

            FuseEntryOut entry{};
            entry.nodeid = req.oldnodeid;
            entry.generation = 1;
            entry.entry_valid = 1;
            entry.attr_valid = 1;
            (void)FillAttrFromPath(req.oldnodeid, dstPath, &entry.attr);
            return WriteOkResponse(hdr.unique, &entry, sizeof(entry), outData, outCap);
        }

        case kFuseRead: {
            if (bodySize < sizeof(FuseReadIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            FuseReadIn req{};
            std::memcpy(&req, body, sizeof(req));

            HANDLE h = INVALID_HANDLE_VALUE;
            bool isVirtual = false;
            void* mappedView = nullptr;
            uint64_t mappedSize = 0;
            {
                std::lock_guard<std::mutex> lock(handleMutex_);
                auto it = openFiles_.find(req.fh);
                if (it != openFiles_.end()) {
                    h = it->second.handle;
                    isVirtual = it->second.isVirtualSection;
                    if (isVirtual && it->second.sectionHandle) {
                        if (!it->second.mappedView && it->second.mappedSize > 0) {
                            const DWORD access = it->second.writable ? (FILE_MAP_READ | FILE_MAP_WRITE) : FILE_MAP_READ;
                            it->second.mappedView = MapViewOfFile(it->second.sectionHandle, access, 0, 0, static_cast<SIZE_T>(it->second.mappedSize));
                        }
                        mappedView = it->second.mappedView;
                        mappedSize = it->second.mappedSize;
                    }
                }
            }
            const uint32_t maxRead = std::min<uint32_t>(
                req.size,
                (outCap > sizeof(FuseOutHeader)) ? (outCap - sizeof(FuseOutHeader)) : 0u);
            if (maxRead == 0) {
                return WriteOkResponse(hdr.unique, nullptr, 0, outData, outCap);
            }

            if (isVirtual) {
                if (!mappedView) {
                    return WriteErrorResponse(hdr.unique, kErrIo, outData, outCap);
                }
                uint32_t bytesRead = 0;
                if (req.offset < mappedSize) {
                    bytesRead = static_cast<uint32_t>(std::min<uint64_t>(maxRead, mappedSize - req.offset));
                    std::memcpy(outData + sizeof(FuseOutHeader), static_cast<const uint8_t*>(mappedView) + req.offset, bytesRead);
                }
                statReadBytes_.fetch_add(bytesRead, std::memory_order_relaxed);
                FuseOutHeader outHdr{sizeof(FuseOutHeader) + bytesRead, 0, hdr.unique};
                std::memcpy(outData, &outHdr, sizeof(outHdr));
                return outHdr.len;
            }

            if (h == INVALID_HANDLE_VALUE) {
                return WriteErrorResponse(hdr.unique, kErrBadF, outData, outCap);
            }

            // Positioned synchronous OVERLAPPED read (zero SetFilePointerEx!)
            OVERLAPPED ov{};
            ov.Offset = static_cast<DWORD>(req.offset & 0xFFFFFFFFull);
            ov.OffsetHigh = static_cast<DWORD>(req.offset >> 32);

            DWORD bytesRead = 0;
            const BOOL ok = ReadFile(h, outData + sizeof(FuseOutHeader), maxRead, &bytesRead, &ov);
            if (!ok) {
                const DWORD err = GetLastError();
                if (err == ERROR_HANDLE_EOF) {
                    bytesRead = 0;
                } else {
                    return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(err), outData, outCap);
                }
            }

            statReadBytes_.fetch_add(bytesRead, std::memory_order_relaxed);
            FuseOutHeader outHdr{sizeof(FuseOutHeader) + bytesRead, 0, hdr.unique};
            std::memcpy(outData, &outHdr, sizeof(outHdr));
            return outHdr.len;
        }

        case kFuseWrite: {
            if (config_.readOnly) {
                return WriteErrorResponse(hdr.unique, kErrRoFs, outData, outCap);
            }
            if (bodySize < sizeof(FuseWriteIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            FuseWriteIn req{};
            std::memcpy(&req, body, sizeof(req));
            const uint32_t availData = bodySize - sizeof(FuseWriteIn);
            const uint32_t toWrite = std::min<uint32_t>(req.size, availData);

            HANDLE h = INVALID_HANDLE_VALUE;
            bool isVirtual = false;
            void* mappedView = nullptr;
            uint64_t mappedSize = 0;
            {
                std::lock_guard<std::mutex> lock(handleMutex_);
                auto it = openFiles_.find(req.fh);
                if (it != openFiles_.end()) {
                    h = it->second.handle;
                    isVirtual = it->second.isVirtualSection;
                    if (isVirtual && it->second.sectionHandle) {
                        if (!it->second.mappedView && it->second.mappedSize > 0) {
                            it->second.mappedView = MapViewOfFile(it->second.sectionHandle, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, static_cast<SIZE_T>(it->second.mappedSize));
                        }
                        mappedView = it->second.mappedView;
                        mappedSize = it->second.mappedSize;
                    }
                }
            }
            if (isVirtual) {
                if (!mappedView || req.offset >= mappedSize) {
                    return WriteErrorResponse(hdr.unique, kErrNoSpc, outData, outCap);
                }
                const uint32_t bytesWritten = static_cast<uint32_t>(std::min<uint64_t>(toWrite, mappedSize - req.offset));
                std::memcpy(static_cast<uint8_t*>(mappedView) + req.offset, body + sizeof(FuseWriteIn), bytesWritten);
                statWriteBytes_.fetch_add(bytesWritten, std::memory_order_relaxed);
                FuseWriteOut resp{bytesWritten, 0};
                return WriteOkResponse(hdr.unique, &resp, sizeof(resp), outData, outCap);
            }
            if (h == INVALID_HANDLE_VALUE) {
                return WriteErrorResponse(hdr.unique, kErrBadF, outData, outCap);
            }

            OVERLAPPED ov{};
            ov.Offset = static_cast<DWORD>(req.offset & 0xFFFFFFFFull);
            ov.OffsetHigh = static_cast<DWORD>(req.offset >> 32);

            DWORD bytesWritten = 0;
            if (!WriteFile(h, body + sizeof(FuseWriteIn), toWrite, &bytesWritten, &ov)) {
                return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(GetLastError()), outData, outCap);
            }

            statWriteBytes_.fetch_add(bytesWritten, std::memory_order_relaxed);
            FuseWriteOut resp{bytesWritten, 0};
            return WriteOkResponse(hdr.unique, &resp, sizeof(resp), outData, outCap);
        }

        case kFuseRelease: {
            if (bodySize >= sizeof(FuseReleaseIn)) {
                FuseReleaseIn req{};
                std::memcpy(&req, body, sizeof(req));
                uint64_t releasedNodeId = 0;
                {
                    std::lock_guard<std::mutex> lock(handleMutex_);
                    auto it = openFiles_.find(req.fh);
                    if (it != openFiles_.end()) {
                        releasedNodeId = it->second.nodeId;
                        if (it->second.mappedView) UnmapViewOfFile(it->second.mappedView);
                        if (it->second.sectionHandle) CloseHandle(it->second.sectionHandle);
                        if (it->second.handle != INVALID_HANDLE_VALUE) CloseHandle(it->second.handle);
                        openFiles_.erase(it);
                    }
                }
                if (releasedNodeId != 0) {
                    std::wstring tmpToDelete;
                    {
                        std::unique_lock<std::shared_mutex> wlock(inodeMutex_);
                        auto iit = inodes_.find(releasedNodeId);
                        if (iit != inodes_.end() && iit->second.isUnlinkedTmp) {
                            tmpToDelete = iit->second.hostPath;
                            inodes_.erase(iit);
                        }
                    }
                    if (!tmpToDelete.empty()) {
                        DeleteFileW(tmpToDelete.c_str());
                    }
                }
            }
            return WriteOkResponse(hdr.unique, nullptr, 0, outData, outCap);
        }

        case kFuseFlush:
        case kFuseFsync:
        case kFuseFsyncdir: {
            if (hdr.opcode == kFuseFsync && bodySize >= sizeof(uint64_t)) {
                uint64_t fh = 0;
                std::memcpy(&fh, body, sizeof(fh));
                std::lock_guard<std::mutex> lock(handleMutex_);
                auto it = openFiles_.find(fh);
                if (it != openFiles_.end() && it->second.handle != INVALID_HANDLE_VALUE) {
                    FlushFileBuffers(it->second.handle);
                }
            }
            return WriteOkResponse(hdr.unique, nullptr, 0, outData, outCap);
        }

        case kFuseMkdir: {
            if (config_.readOnly) {
                return WriteErrorResponse(hdr.unique, kErrRoFs, outData, outCap);
            }
            if (bodySize <= sizeof(FuseMkdirIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            std::wstring parentPath;
            if (!ResolveNodePath(hdr.nodeid, parentPath)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            const char* namePtr = reinterpret_cast<const char*>(body + sizeof(FuseMkdirIn));
            const size_t nameLen = strnlen(namePtr, bodySize - sizeof(FuseMkdirIn));
            const std::wstring wname = Utf8ToWide(namePtr, nameLen);
            if (!IsNameAllowed(wname)) {
                statSandboxRejects_.fetch_add(1, std::memory_order_relaxed);
                return WriteErrorResponse(hdr.unique, kErrAcces, outData, outCap);
            }

            const std::wstring fullPath = JoinWinPath(parentPath, wname);
            if (!CreateDirectoryW(fullPath.c_str(), nullptr)) {
                return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(GetLastError()), outData, outCap);
            }

            const uint64_t childId = LookupOrInsertChild(hdr.nodeid, wname, fullPath, true);
            FuseEntryOut entry{};
            entry.nodeid = childId;
            entry.generation = 1;
            entry.entry_valid = 1;
            entry.attr_valid = 1;
            (void)FillAttrFromPath(childId, fullPath, &entry.attr);
            return WriteOkResponse(hdr.unique, &entry, sizeof(entry), outData, outCap);
        }

        case kFuseUnlink:
        case kFuseRmdir: {
            if (config_.readOnly) {
                return WriteErrorResponse(hdr.unique, kErrRoFs, outData, outCap);
            }
            std::wstring parentPath;
            if (!ResolveNodePath(hdr.nodeid, parentPath)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            const char* namePtr = reinterpret_cast<const char*>(body);
            const size_t nameLen = strnlen(namePtr, bodySize);
            const std::wstring wname = Utf8ToWide(namePtr, nameLen);
            if (!IsNameAllowed(wname)) {
                return WriteErrorResponse(hdr.unique, kErrAcces, outData, outCap);
            }

            const std::wstring fullPath = JoinWinPath(parentPath, wname);
            const BOOL ok = (hdr.opcode == kFuseUnlink)
                ? DeleteFileW(fullPath.c_str())
                : RemoveDirectoryW(fullPath.c_str());
            if (!ok) {
                return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(GetLastError()), outData, outCap);
            }
            {
                std::unique_lock<std::shared_mutex> lock(inodeMutex_);
                pathToInode_.erase(ToLowerCopy(fullPath));
            }
            return WriteOkResponse(hdr.unique, nullptr, 0, outData, outCap);
        }

        case kFuseRename:
        case kFuseRename2: {
            if (config_.readOnly) {
                return WriteErrorResponse(hdr.unique, kErrRoFs, outData, outCap);
            }
            const size_t hdrLen = (hdr.opcode == kFuseRename2) ? sizeof(FuseRename2In) : sizeof(FuseRenameIn);
            if (bodySize <= hdrLen) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            uint64_t newDirId = 0;
            std::memcpy(&newDirId, body, sizeof(newDirId));

            std::wstring oldParent;
            std::wstring newParent;
            if (!ResolveNodePath(hdr.nodeid, oldParent) || !ResolveNodePath(newDirId, newParent)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }

            const char* names = reinterpret_cast<const char*>(body + hdrLen);
            const size_t namesLen = bodySize - hdrLen;
            const size_t oldLen = strnlen(names, namesLen);
            if (oldLen + 1 >= namesLen) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            const char* newPtr = names + oldLen + 1;
            const size_t newLen = strnlen(newPtr, namesLen - oldLen - 1);

            const std::wstring wOld = Utf8ToWide(names, oldLen);
            const std::wstring wNew = Utf8ToWide(newPtr, newLen);
            if (!IsNameAllowed(wOld) || !IsNameAllowed(wNew)) {
                statSandboxRejects_.fetch_add(1, std::memory_order_relaxed);
                return WriteErrorResponse(hdr.unique, kErrAcces, outData, outCap);
            }

            const std::wstring srcPath = JoinWinPath(oldParent, wOld);
            const std::wstring dstPath = JoinWinPath(newParent, wNew);
            if (!MoveFileExW(srcPath.c_str(), dstPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(GetLastError()), outData, outCap);
            }

            {
                std::unique_lock<std::shared_mutex> lock(inodeMutex_);
                const std::wstring oldKey = ToLowerCopy(srcPath);
                const std::wstring newKey = ToLowerCopy(dstPath);
                auto it = pathToInode_.find(oldKey);
                if (it != pathToInode_.end()) {
                    const uint64_t nid = it->second;
                    pathToInode_.erase(it);
                    pathToInode_[newKey] = nid;
                    auto iit = inodes_.find(nid);
                    if (iit != inodes_.end()) {
                        iit->second.parentId = newDirId;
                        iit->second.name = wNew;
                        iit->second.hostPath = dstPath;
                    }
                }
            }
            return WriteOkResponse(hdr.unique, nullptr, 0, outData, outCap);
        }

        case kFuseStatfs: {
            ULARGE_INTEGER avail{}, total{}, freeBytes{};
            if (!GetDiskFreeSpaceExW(config_.hostRootPath.c_str(), &avail, &total, &freeBytes)) {
                total.QuadPart = 64ull << 30;
                avail.QuadPart = 32ull << 30;
                freeBytes.QuadPart = 32ull << 30;
            }
            FuseKStatFs st{};
            st.bsize = 4096u;
            st.frsize = 4096u;
            st.blocks = total.QuadPart / 4096ull;
            st.bfree = freeBytes.QuadPart / 4096ull;
            st.bavail = avail.QuadPart / 4096ull;
            st.files = 1048576ull;
            st.ffree = 1000000ull;
            st.namelen = 255u;
            return WriteOkResponse(hdr.unique, &st, sizeof(st), outData, outCap);
        }

        case kFuseAccess: {
            std::wstring path;
            bool isVirtual = false;
            if (!ResolveNodePath(hdr.nodeid, path, nullptr, nullptr, &isVirtual)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            if (isVirtual) {
                return WriteOkResponse(hdr.unique, nullptr, 0, outData, outCap);
            }
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }
            return WriteOkResponse(hdr.unique, nullptr, 0, outData, outCap);
        }

        case kFuseFallocate: {
            if (config_.readOnly) {
                return WriteErrorResponse(hdr.unique, kErrRoFs, outData, outCap);
            }
            if (bodySize < sizeof(FuseFallocateIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            FuseFallocateIn req{};
            std::memcpy(&req, body, sizeof(req));
            HANDLE h = INVALID_HANDLE_VALUE;
            {
                std::lock_guard<std::mutex> lock(handleMutex_);
                auto it = openFiles_.find(req.fh);
                if (it != openFiles_.end()) h = it->second.handle;
            }
            if (h == INVALID_HANDLE_VALUE) {
                return WriteErrorResponse(hdr.unique, kErrBadF, outData, outCap);
            }
            LARGE_INTEGER curSize{};
            if (GetFileSizeEx(h, &curSize) && static_cast<uint64_t>(curSize.QuadPart) < req.offset + req.length) {
                LARGE_INTEGER target{};
                target.QuadPart = static_cast<LONGLONG>(req.offset + req.length);
                SetFilePointerEx(h, target, nullptr, FILE_BEGIN);
                SetEndOfFile(h);
            }
            return WriteOkResponse(hdr.unique, nullptr, 0, outData, outCap);
        }

        case kFuseLseek: {
            if (bodySize < sizeof(FuseLseekIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            FuseLseekIn req{};
            std::memcpy(&req, body, sizeof(req));
            FuseLseekOut resp{req.offset};
            return WriteOkResponse(hdr.unique, &resp, sizeof(resp), outData, outCap);
        }

        case kFuseSetupMapping: {
            if (config_.daxWindowBytes == 0 || !transport_) {
                return WriteErrorResponse(hdr.unique, kErrNoSys, outData, outCap);
            }
            if (bodySize < sizeof(FuseSetupMappingIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            FuseSetupMappingIn req{};
            std::memcpy(&req, body, sizeof(req));
            if (req.len == 0 || (req.moffset % 4096ull) != 0 || (req.foffset % 4096ull) != 0 ||
                req.moffset + req.len > config_.daxWindowBytes) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }

            // Linux fs/fuse/dax.c passes req.fh = (uint64_t)-1 and identifies the target file via hdr.nodeid!
            const bool reqWrite = (req.flags & kFuseSetupMappingFlagWrite) != 0;
            std::wstring nodePath;
            std::wstring relName;
            bool isVirtual = false;
            uint64_t backingSize = 0;
            if (!ResolveNodePath(hdr.nodeid, nodePath, nullptr, &relName, &isVirtual, &backingSize)) {
                return WriteErrorResponse(hdr.unique, kErrNoEnt, outData, outCap);
            }

            HANDLE fileHandle = INVALID_HANDLE_VALUE;
            HANDLE openSection = nullptr;
            bool openWritable = false;
            bool closeTempFileHandle = false;
            {
                std::lock_guard<std::mutex> lock(handleMutex_);
                if (req.fh != UINT64_MAX) {
                    auto it = openFiles_.find(req.fh);
                    if (it != openFiles_.end()) {
                        fileHandle = it->second.handle;
                        openSection = it->second.sectionHandle;
                        openWritable = it->second.writable;
                        if (it->second.mappedSize > 0) backingSize = it->second.mappedSize;
                    }
                }
                if (!openSection && fileHandle == INVALID_HANDLE_VALUE) {
                    for (const auto& kv : openFiles_) {
                        if (kv.second.nodeId == hdr.nodeid) {
                            fileHandle = kv.second.handle;
                            openSection = kv.second.sectionHandle;
                            openWritable = kv.second.writable;
                            if (kv.second.mappedSize > 0) backingSize = kv.second.mappedSize;
                            break;
                        }
                    }
                }
            }
            const bool writable = !config_.readOnly && (reqWrite || openWritable);

            // For shared_mem ("latte"), bind directly to the host named section WSL\<vmId>\latte\<name>
            // so WsaClient RcmServer / Gralloc / MediaCodec shares zero-copy memory with Android!
            HANDLE section = nullptr;
            if (isVirtual && openSection) {
                (void)DuplicateHandle(
                    GetCurrentProcess(), openSection,
                    GetCurrentProcess(), &section,
                    0, FALSE, DUPLICATE_SAME_ACCESS);
                if (backingSize == 0) {
                    (void)QueryNamedSectionSize(relName, backingSize);
                }
            }
            if (!section && !config_.sharedMemNamespace.empty() && !config_.vmIdUpperNoBraces.empty() && !relName.empty()) {
                const std::wstring secName = BuildNamedSectionName(relName);
                const DWORD mapAccess = writable
                    ? (FILE_MAP_READ | FILE_MAP_WRITE | SECTION_QUERY)
                    : (FILE_MAP_READ | SECTION_QUERY);
                section = OpenFileMappingW(mapAccess, FALSE, secName.c_str());
                if (section) {
                    (void)QueryNamedSectionSize(relName, backingSize);
                } else {
                    const DWORD prot = writable ? PAGE_READWRITE : PAGE_READONLY;
                    uint64_t mapTotal = req.foffset + req.len;
                    if (fileHandle != INVALID_HANDLE_VALUE) {
                        LARGE_INTEGER fsz{};
                        if (GetFileSizeEx(fileHandle, &fsz) && static_cast<uint64_t>(fsz.QuadPart) > mapTotal) {
                            mapTotal = static_cast<uint64_t>(fsz.QuadPart);
                        }
                    }
                    backingSize = mapTotal;
                    section = CreateFileMappingW(
                        INVALID_HANDLE_VALUE,
                        nullptr,
                        prot,
                        static_cast<DWORD>(mapTotal >> 32),
                        static_cast<DWORD>(mapTotal & 0xFFFFFFFFull),
                        secName.c_str());
                }
            }
            if (!section && !isVirtual) {
                if (fileHandle == INVALID_HANDLE_VALUE && !nodePath.empty()) {
                    fileHandle = CreateFileW(
                        nodePath.c_str(),
                        writable ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr,
                        OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL,
                        nullptr);
                    if (fileHandle != INVALID_HANDLE_VALUE) {
                        closeTempFileHandle = true;
                    }
                }
                if (fileHandle != INVALID_HANDLE_VALUE) {
                    const DWORD prot = writable ? PAGE_READWRITE : PAGE_READONLY;
                    uint64_t mapTotal = req.foffset + req.len;
                    LARGE_INTEGER fsz{};
                    if (GetFileSizeEx(fileHandle, &fsz) && static_cast<uint64_t>(fsz.QuadPart) > mapTotal) {
                        mapTotal = static_cast<uint64_t>(fsz.QuadPart);
                    }
                    backingSize = mapTotal;
                    section = CreateFileMappingW(
                        fileHandle,
                        nullptr,
                        prot,
                        static_cast<DWORD>(mapTotal >> 32),
                        static_cast<DWORD>(mapTotal & 0xFFFFFFFFull),
                        nullptr);
                }
            }
            if (closeTempFileHandle && fileHandle != INVALID_HANDLE_VALUE) {
                CloseHandle(fileHandle);
            }
            if (!section) {
                return WriteErrorResponse(hdr.unique, Win32ErrorToLinuxErrno(GetLastError()), outData, outCap);
            }

            uint64_t effLen = req.len;
            if (backingSize > 0) {
                if (req.foffset >= backingSize) {
                    CloseHandle(section);
                    return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
                }
                if (req.foffset + effLen > backingSize) {
                    effLen = backingSize - req.foffset;
                }
            }
            const uint64_t moffsetPages = req.moffset / 4096ull;
            const uint64_t lenPages = (effLen + 4095ull) / 4096ull;
            const uint64_t foffsetPages = req.foffset / 4096ull;

            // Unmap any pre-existing BAR4 mapping at this DAX slot before remapping
            {
                std::lock_guard<std::mutex> lock(handleMutex_);
                auto old = daxMappings_.find(moffsetPages);
                if (old != daxMappings_.end()) {
                    (void)transport_->UnmapBar4Section(moffsetPages);
                    if (old->second.sectionHandle) CloseHandle(old->second.sectionHandle);
                    daxMappings_.erase(old);
                }
            }

            const HRESULT hrMap = transport_->MapBar4Section(
                moffsetPages, lenPages, section, foffsetPages, writable);
            if (FAILED(hrMap)) {
                CloseHandle(section);
                return WriteErrorResponse(hdr.unique, kErrIo, outData, outCap);
            }

            {
                std::lock_guard<std::mutex> lock(handleMutex_);
                daxMappings_[moffsetPages] = {moffsetPages, lenPages, section};
            }
            statDaxMappings_.fetch_add(1, std::memory_order_relaxed);
            return WriteOkResponse(hdr.unique, nullptr, 0, outData, outCap);
        }

        case kFuseRemoveMapping: {
            if (config_.daxWindowBytes == 0 || !transport_) {
                return WriteErrorResponse(hdr.unique, kErrNoSys, outData, outCap);
            }
            if (bodySize < sizeof(FuseRemoveMappingIn)) {
                return WriteErrorResponse(hdr.unique, kErrInval, outData, outCap);
            }
            FuseRemoveMappingIn req{};
            std::memcpy(&req, body, sizeof(req));
            const size_t maxCount = (bodySize - sizeof(FuseRemoveMappingIn)) / sizeof(FuseRemoveMappingOne);
            const size_t count = std::min<size_t>(req.count, maxCount);

            std::lock_guard<std::mutex> lock(handleMutex_);
            for (size_t i = 0; i < count; ++i) {
                FuseRemoveMappingOne one{};
                std::memcpy(&one, body + sizeof(FuseRemoveMappingIn) + i * sizeof(FuseRemoveMappingOne), sizeof(one));
                const uint64_t moffsetPages = one.moffset / 4096ull;
                (void)transport_->UnmapBar4Section(moffsetPages);
                auto it = daxMappings_.find(moffsetPages);
                if (it != daxMappings_.end()) {
                    if (it->second.sectionHandle) CloseHandle(it->second.sectionHandle);
                    daxMappings_.erase(it);
                }
            }
            return WriteOkResponse(hdr.unique, nullptr, 0, outData, outCap);
        }

        default:
            return WriteErrorResponse(hdr.unique, kErrNoSys, outData, outCap);
        }
    } catch (...) {
        return WriteErrorResponse(hdr.unique, kErrIo, outData, outCap);
    }
}

} // namespace openwsa::service
