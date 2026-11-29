#include "CameraHost.h"
#include "VmHostSession.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <sddl.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

namespace openwsa::client {

namespace {

std::string WideToUtf8Cam(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWideCam(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::wstring FormatGuidUpperNoBraces(const GUID& g) {
    wchar_t buf[48]{};
    std::swprintf(
        buf,
        sizeof(buf) / sizeof(buf[0]),
        L"%08lX-%04hX-%04hX-%02hhX%02hhX-%02hhX%02hhX%02hhX%02hhX%02hhX%02hhX",
        g.Data1, g.Data2, g.Data3,
        g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
        g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return std::wstring(buf);
}

enum class SrcPixelFormat {
    Unknown = 0,
    NV12,
    I420,
    YUY2,
    RGB32,
    RGB24,
};

SrcPixelFormat MfGuidToSrcFormat(const GUID& g) noexcept {
    if (IsEqualGUID(g, MFVideoFormat_NV12)) return SrcPixelFormat::NV12;
    if (IsEqualGUID(g, MFVideoFormat_I420) || IsEqualGUID(g, MFVideoFormat_IYUV)) return SrcPixelFormat::I420;
    if (IsEqualGUID(g, MFVideoFormat_YUY2)) return SrcPixelFormat::YUY2;
    if (IsEqualGUID(g, MFVideoFormat_RGB32) || IsEqualGUID(g, MFVideoFormat_ARGB32)) return SrcPixelFormat::RGB32;
    if (IsEqualGUID(g, MFVideoFormat_RGB24)) return SrcPixelFormat::RGB24;
    return SrcPixelFormat::Unknown;
}

const wchar_t* SrcFormatName(SrcPixelFormat fmt) noexcept {
    switch (fmt) {
    case SrcPixelFormat::NV12:  return L"NV12";
    case SrcPixelFormat::I420:  return L"I420";
    case SrcPixelFormat::YUY2:  return L"YUY2";
    case SrcPixelFormat::RGB32: return L"RGB32";
    case SrcPixelFormat::RGB24: return L"RGB24";
    default:                    return L"Unknown";
    }
}

bool IsLikelyIrOrDepthCamera(const std::string& friendlyName) noexcept {
    std::string lower;
    lower.reserve(friendlyName.size());
    for (unsigned char ch : friendlyName) {
        lower.push_back(static_cast<char>(std::tolower(ch)));
    }
    if (lower.find("infrared") != std::string::npos ||
        lower.find("ir camera") != std::string::npos ||
        lower.find(" ir ") != std::string::npos ||
        lower.find("depth") != std::string::npos) {
        return true;
    }
    if (lower.size() >= 3 && lower.compare(lower.size() - 3, 3, " ir") == 0) {
        return true;
    }
    return false;
}

bool MfGuidToSupportedNative(const GUID& g) noexcept {
    return MfGuidToSrcFormat(g) != SrcPixelFormat::Unknown || IsEqualGUID(g, MFVideoFormat_MJPG);
}

uint32_t CalcFrameBytes(int32_t w, int32_t h, uint32_t subtype) noexcept {
    const uint32_t uw = static_cast<uint32_t>((std::max)(w, 16));
    const uint32_t uh = static_cast<uint32_t>((std::max)(h, 16));
    switch (subtype) {
    case 3:  return uw * uh * 3u / 2u; // Planar I420 (negotiated as MediaSubtype::NV12)
    case 0:  return uw * uh * 2u;      // YUY2
    case 2:  return uw * uh * 4u;      // RGBA_8888
    case 1:
    case 4:  return uw * uh * 2u;      // MJPEG / JPEG upper bound
    default: return uw * uh * 3u / 2u;
    }
}

int32_t CalcYStride(int32_t w, uint32_t subtype) noexcept {
    switch (subtype) {
    case 3:  return w;     // Planar I420 (negotiated as MediaSubtype::NV12)
    case 0:  return w * 2; // YUY2
    case 2:  return w * 4; // RGBA_8888
    default: return w;
    }
}

uint8_t ClampU8(int32_t v) noexcept {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

// Note on WSA Camera HAL format (verified in /vendor/bin/hw/android.hardware.camera-service.windows):
// GuestCameraDeviceSession::copyBuffer unconditionally reads HAL_PIXEL_FORMAT_YCbCr_420_888 frames
// from shared memory as PLANAR I420:
//   Y plane: [0 .. dw * dh), stride = dw
//   U plane: [dw * dh .. dw * dh + (dw/2)*(dh/2)), stride = dw/2
//   V plane: [dw * dh + (dw/2)*(dh/2) .. dw * dh * 3/2), stride = dw/2
// even though the protobuf MediaType.subtype enum negotiated with Android is NV12 (3).
// All converters below therefore output standard planar I420 regardless of host webcam format.

void ConvertNv12ToI420(
    const uint8_t* srcScan0,
    int32_t pitch,
    int32_t sw,
    int32_t sh,
    uint8_t* dstI420,
    int32_t dw,
    int32_t dh) noexcept {
    const int32_t yPitch = (pitch > 0) ? pitch : sw;
    const uint8_t* srcUV = srcScan0 + static_cast<size_t>(yPitch) * static_cast<size_t>(sh);
    uint8_t* dstY = dstI420;
    const size_t dstYBytes = static_cast<size_t>(dw) * static_cast<size_t>(dh);
    const int32_t dw2 = dw / 2;
    const int32_t dh2 = dh / 2;
    const size_t dstPlaneUV = static_cast<size_t>(dw2) * static_cast<size_t>(dh2);
    uint8_t* dstU = dstI420 + dstYBytes;
    uint8_t* dstV = dstU + dstPlaneUV;

    if (sw == dw && sh == dh) {
        for (int32_t y = 0; y < dh; ++y) {
            std::memcpy(dstY + static_cast<size_t>(y) * dw, srcScan0 + static_cast<size_t>(y) * yPitch, static_cast<size_t>(dw));
        }
        for (int32_t y = 0; y < dh2; ++y) {
            const uint8_t* sRow = srcUV + static_cast<size_t>(y) * yPitch;
            uint8_t* dURow = dstU + static_cast<size_t>(y) * dw2;
            uint8_t* dVRow = dstV + static_cast<size_t>(y) * dw2;
            for (int32_t x = 0; x < dw2; ++x) {
                dURow[x] = sRow[x * 2];
                dVRow[x] = sRow[x * 2 + 1];
            }
        }
        return;
    }

    for (int32_t y = 0; y < dh; ++y) {
        const int32_t sy = (y * sh) / dh;
        const uint8_t* sRow = srcScan0 + static_cast<size_t>(sy) * yPitch;
        uint8_t* dRow = dstY + static_cast<size_t>(y) * dw;
        for (int32_t x = 0; x < dw; ++x) {
            dRow[x] = sRow[(x * sw) / dw];
        }
    }
    const int32_t sh2 = sh / 2;
    const int32_t sw2 = sw / 2;
    for (int32_t y = 0; y < dh2; ++y) {
        const int32_t sy = (y * sh2) / dh2;
        const uint8_t* sRow = srcUV + static_cast<size_t>(sy) * yPitch;
        uint8_t* dURow = dstU + static_cast<size_t>(y) * dw2;
        uint8_t* dVRow = dstV + static_cast<size_t>(y) * dw2;
        for (int32_t x = 0; x < dw2; ++x) {
            const int32_t sx = ((x * sw2) / dw2) * 2;
            dURow[x] = sRow[sx];
            dVRow[x] = sRow[sx + 1];
        }
    }
}

void ConvertI420ToI420(
    const uint8_t* srcScan0,
    int32_t pitch,
    int32_t sw,
    int32_t sh,
    uint8_t* dstI420,
    int32_t dw,
    int32_t dh) noexcept {
    const int32_t yPitch = (pitch > 0) ? pitch : sw;
    const int32_t uvPitch = yPitch / 2;
    const int32_t sw2 = sw / 2;
    const int32_t sh2 = sh / 2;
    const int32_t dw2 = dw / 2;
    const int32_t dh2 = dh / 2;

    const uint8_t* srcU = srcScan0 + static_cast<size_t>(yPitch) * static_cast<size_t>(sh);
    const uint8_t* srcV = srcU + static_cast<size_t>(uvPitch) * static_cast<size_t>(sh2);
    uint8_t* dstY = dstI420;
    uint8_t* dstU = dstY + static_cast<size_t>(dw) * static_cast<size_t>(dh);
    uint8_t* dstV = dstU + static_cast<size_t>(dw2) * static_cast<size_t>(dh2);

    if (sw == dw && sh == dh) {
        for (int32_t y = 0; y < dh; ++y) {
            std::memcpy(dstY + static_cast<size_t>(y) * dw, srcScan0 + static_cast<size_t>(y) * yPitch, static_cast<size_t>(dw));
        }
        for (int32_t y = 0; y < dh2; ++y) {
            std::memcpy(dstU + static_cast<size_t>(y) * dw2, srcU + static_cast<size_t>(y) * uvPitch, static_cast<size_t>(dw2));
            std::memcpy(dstV + static_cast<size_t>(y) * dw2, srcV + static_cast<size_t>(y) * uvPitch, static_cast<size_t>(dw2));
        }
        return;
    }

    for (int32_t y = 0; y < dh; ++y) {
        const int32_t sy = (y * sh) / dh;
        const uint8_t* sRow = srcScan0 + static_cast<size_t>(sy) * yPitch;
        uint8_t* dRow = dstY + static_cast<size_t>(y) * dw;
        for (int32_t x = 0; x < dw; ++x) {
            dRow[x] = sRow[(x * sw) / dw];
        }
    }
    for (int32_t y = 0; y < dh2; ++y) {
        const int32_t sy = (y * sh2) / dh2;
        const uint8_t* sURow = srcU + static_cast<size_t>(sy) * uvPitch;
        const uint8_t* sVRow = srcV + static_cast<size_t>(sy) * uvPitch;
        uint8_t* dURow = dstU + static_cast<size_t>(y) * dw2;
        uint8_t* dVRow = dstV + static_cast<size_t>(y) * dw2;
        for (int32_t x = 0; x < dw2; ++x) {
            const int32_t sx = (x * sw2) / dw2;
            dURow[x] = sURow[sx];
            dVRow[x] = sVRow[sx];
        }
    }
}

void ConvertYuy2ToI420(
    const uint8_t* srcScan0,
    int32_t pitch,
    int32_t sw,
    int32_t sh,
    uint8_t* dstI420,
    int32_t dw,
    int32_t dh) noexcept {
    const ptrdiff_t rowPitch = (pitch != 0) ? static_cast<ptrdiff_t>(pitch) : static_cast<ptrdiff_t>(sw) * 2;
    const int32_t dw2 = dw / 2;
    const int32_t dh2 = dh / 2;
    uint8_t* dstY = dstI420;
    uint8_t* dstU = dstY + static_cast<size_t>(dw) * static_cast<size_t>(dh);
    uint8_t* dstV = dstU + static_cast<size_t>(dw2) * static_cast<size_t>(dh2);

    for (int32_t y = 0; y < dh; ++y) {
        const int32_t sy = (y * sh) / dh;
        const uint8_t* sRow = srcScan0 + static_cast<ptrdiff_t>(sy) * rowPitch;
        uint8_t* dRow = dstY + static_cast<size_t>(y) * dw;
        for (int32_t x = 0; x < dw; ++x) {
            const int32_t sx = (x * sw) / dw;
            dRow[x] = sRow[sx * 2];
        }
    }
    for (int32_t y = 0; y < dh2; ++y) {
        const int32_t sy0 = (y * 2 * sh) / dh;
        const int32_t sy1 = (std::min)(sy0 + 1, sh - 1);
        const uint8_t* r0 = srcScan0 + static_cast<ptrdiff_t>(sy0) * rowPitch;
        const uint8_t* r1 = srcScan0 + static_cast<ptrdiff_t>(sy1) * rowPitch;
        uint8_t* dURow = dstU + static_cast<size_t>(y) * dw2;
        uint8_t* dVRow = dstV + static_cast<size_t>(y) * dw2;
        for (int32_t x = 0; x < dw2; ++x) {
            int32_t mx = ((x * 2 * sw) / dw) & ~1;
            if (mx > sw - 2) mx = (std::max)(0, sw - 2);
            dURow[x] = static_cast<uint8_t>((static_cast<unsigned>(r0[mx * 2 + 1]) + r1[mx * 2 + 1]) >> 1);
            dVRow[x] = static_cast<uint8_t>((static_cast<unsigned>(r0[mx * 2 + 3]) + r1[mx * 2 + 3]) >> 1);
        }
    }
}

void ConvertRgbToI420(
    const uint8_t* srcScan0,
    int32_t pitch,
    int32_t bpp,
    int32_t sw,
    int32_t sh,
    uint8_t* dstI420,
    int32_t dw,
    int32_t dh) noexcept {
    // Windows MF RGB32 / RGB24 is BGRX / BGR in memory and may use negative pitch (bottom-up).
    const ptrdiff_t rowPitch = (pitch != 0) ? static_cast<ptrdiff_t>(pitch) : static_cast<ptrdiff_t>(sw) * bpp;
    const int32_t dw2 = dw / 2;
    const int32_t dh2 = dh / 2;
    uint8_t* dstY = dstI420;
    uint8_t* dstU = dstY + static_cast<size_t>(dw) * static_cast<size_t>(dh);
    uint8_t* dstV = dstU + static_cast<size_t>(dw2) * static_cast<size_t>(dh2);

    for (int32_t y = 0; y < dh; ++y) {
        const int32_t sy = (y * sh) / dh;
        const uint8_t* sRow = srcScan0 + static_cast<ptrdiff_t>(sy) * rowPitch;
        uint8_t* dRow = dstY + static_cast<size_t>(y) * dw;
        for (int32_t x = 0; x < dw; ++x) {
            const int32_t sx = (x * sw) / dw;
            const uint8_t* p = sRow + static_cast<size_t>(sx) * bpp;
            const int32_t b = p[0];
            const int32_t g = p[1];
            const int32_t r = p[2];
            dRow[x] = ClampU8(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16);
        }
    }
    for (int32_t y = 0; y < dh2; ++y) {
        const int32_t sy0 = (y * 2 * sh) / dh;
        const int32_t sy1 = (std::min)(sy0 + 1, sh - 1);
        const uint8_t* r0 = srcScan0 + static_cast<ptrdiff_t>(sy0) * rowPitch;
        const uint8_t* r1 = srcScan0 + static_cast<ptrdiff_t>(sy1) * rowPitch;
        uint8_t* dURow = dstU + static_cast<size_t>(y) * dw2;
        uint8_t* dVRow = dstV + static_cast<size_t>(y) * dw2;
        for (int32_t x = 0; x < dw2; ++x) {
            const int32_t sx0 = (x * 2 * sw) / dw;
            const int32_t sx1 = (std::min)(sx0 + 1, sw - 1);
            const uint8_t* p00 = r0 + static_cast<size_t>(sx0) * bpp;
            const uint8_t* p01 = r0 + static_cast<size_t>(sx1) * bpp;
            const uint8_t* p10 = r1 + static_cast<size_t>(sx0) * bpp;
            const uint8_t* p11 = r1 + static_cast<size_t>(sx1) * bpp;
            const int32_t b = (static_cast<int32_t>(p00[0]) + p01[0] + p10[0] + p11[0] + 2) >> 2;
            const int32_t g = (static_cast<int32_t>(p00[1]) + p01[1] + p10[1] + p11[1] + 2) >> 2;
            const int32_t r = (static_cast<int32_t>(p00[2]) + p01[2] + p10[2] + p11[2] + 2) >> 2;
            dURow[x] = ClampU8(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
            dVRow[x] = ClampU8(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
        }
    }
}

bool TrySetReaderOutputType(IMFSourceReader* reader, const GUID& subGuid, int32_t w, int32_t h) noexcept {
    IMFMediaType* mt = nullptr;
    if (FAILED(MFCreateMediaType(&mt)) || !mt) {
        return false;
    }
    mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    mt->SetGUID(MF_MT_SUBTYPE, subGuid);
    if (w >= 16 && h >= 16) {
        MFSetAttributeSize(mt, MF_MT_FRAME_SIZE, static_cast<UINT32>(w), static_cast<UINT32>(h));
    }
    const HRESULT hr = reader->SetCurrentMediaType(
        static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, mt);
    mt->Release();
    return SUCCEEDED(hr);
}

HRESULT ActivateCameraSourceBySymlink(const std::wstring& targetSymlink, IMFMediaSource** outSource) noexcept {
    if (!outSource) return E_POINTER;
    *outSource = nullptr;

    IMFAttributes* attrs = nullptr;
    HRESULT hr = MFCreateAttributes(&attrs, 1);
    if (FAILED(hr) || !attrs) return hr;
    hr = attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (FAILED(hr)) {
        attrs->Release();
        return hr;
    }

    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    hr = MFEnumDeviceSources(attrs, &devices, &count);
    attrs->Release();
    if (FAILED(hr) || !devices || count == 0) {
        return FAILED(hr) ? hr : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }

    HRESULT actHr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    for (UINT32 i = 0; i < count; ++i) {
        WCHAR* sym = nullptr;
        UINT32 symLen = 0;
        if (SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &sym, &symLen)) && sym) {
            const bool match = targetSymlink.empty() || (_wcsicmp(sym, targetSymlink.c_str()) == 0);
            CoTaskMemFree(sym);
            if (match && !*outSource) {
                actHr = devices[i]->ActivateObject(IID_PPV_ARGS(outSource));
            }
        }
        devices[i]->Release();
    }
    CoTaskMemFree(devices);
    return actHr;
}

} // namespace

CameraHost::~CameraHost() {
    Stop();
}

void CameraHost::Configure(const GUID& vmId, const std::wstring& sharedTempPath, SampleCallbackFn onSample) noexcept {
    std::lock_guard lock(mutex_);
    vmId_ = vmId;
    sharedTempPath_ = sharedTempPath;
    onSample_ = std::move(onSample);
}

bool CameraHost::EnsureMfStartedLocked() noexcept {
    if (mfStarted_) {
        return true;
    }
    const HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    if (FAILED(hr)) {
        LogClientMessage(L"CameraHost: MFStartup failed hr=0x%08lX", static_cast<unsigned long>(hr));
        return false;
    }
    mfStarted_ = true;
    return true;
}

void CameraHost::CloseShmLocked(ShmSection& shm) noexcept {
    if (shm.view) {
        UnmapViewOfFile(shm.view);
        shm.view = nullptr;
    }
    if (shm.mapHandle) {
        CloseHandle(shm.mapHandle);
        shm.mapHandle = nullptr;
    }
    if (shm.fileHandle != INVALID_HANDLE_VALUE) {
        CloseHandle(shm.fileHandle);
        shm.fileHandle = INVALID_HANDLE_VALUE;
    }
    shm.size = 0;
    shm.name.clear();
}

bool CameraHost::EnsureShmLocked(ShmSection& shm, const std::string& name, uint32_t totalSize) noexcept {
    if (totalSize == 0) {
        return false;
    }
    if (shm.view && shm.name == name && shm.size >= totalSize) {
        return true;
    }
    CloseShmLocked(shm);

    const std::wstring wName = Utf8ToWideCam(name);
    const std::wstring mappingName = L"WSL\\" + FormatGuidUpperNoBraces(vmId_) + L"\\latte\\" + wName;

    // Pure pagefile-backed named section with explicit open SDDL (SYSTEM + Admins + Users + Everyone + Hyper-V VMs)
    // so OpenWsaService VirtioFs DAX (HdvCreateSectionBackedMmioRange) maps zero-copy RAM cleanly!
    PSECURITY_DESCRIPTOR sd = nullptr;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;AU)(A;;GA;;;WD)(A;;GA;;;S-1-5-83-0)",
            SDDL_REVISION_1, &sd, nullptr)) {
        sa.lpSecurityDescriptor = sd;
    }

    HANDLE hMap = CreateFileMappingW(
        INVALID_HANDLE_VALUE,
        sd ? &sa : nullptr,
        PAGE_READWRITE,
        0,
        totalSize,
        mappingName.c_str());
    const DWORD mapErr = GetLastError();
    if (sd) {
        LocalFree(sd);
    }
    if (!hMap) {
        LogClientMessage(L"CameraHost: CreateFileMappingW '%ls' failed err=%lu", mappingName.c_str(), mapErr);
        return false;
    }
    void* view = MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, totalSize);
    if (!view) {
        LogClientMessage(L"CameraHost: MapViewOfFile '%ls' failed err=%lu", mappingName.c_str(), GetLastError());
        CloseHandle(hMap);
        return false;
    }
    std::memset(view, 0, totalSize);

    shm.name = name;
    shm.fileHandle = INVALID_HANDLE_VALUE;
    shm.mapHandle = hMap;
    shm.view = view;
    shm.size = totalSize;
    return true;
}

void CameraHost::Stop() noexcept {
    std::vector<std::unique_ptr<ActiveCamera>> toDestroy;
    {
        std::lock_guard lock(mutex_);
        for (auto& kv : cameras_) {
            if (kv.second) {
                kv.second->stopThread.store(true, std::memory_order_release);
                kv.second->streaming.store(false, std::memory_order_release);
                toDestroy.push_back(std::move(kv.second));
            }
        }
        cameras_.clear();
        cachedDevices_.clear();
    }

    for (auto& cam : toDestroy) {
        if (cam && cam->captureThread.joinable()) {
            cam->captureThread.join();
        }
    }

    std::lock_guard lock(mutex_);
    for (auto& cam : toDestroy) {
        if (cam) {
            for (int i = 0; i < 3; ++i) {
                CloseShmLocked(cam->streams[i].shm);
            }
        }
    }
    if (mfStarted_) {
        MFShutdown();
        mfStarted_ = false;
    }
}

std::vector<HostCameraDevice> CameraHost::EnumerateDevices() noexcept {
    std::lock_guard lock(mutex_);
    cachedDevices_.clear();
    if (!EnsureMfStartedLocked()) {
        return {};
    }

    IMFAttributes* attrs = nullptr;
    HRESULT hr = MFCreateAttributes(&attrs, 1);
    if (FAILED(hr) || !attrs) {
        return {};
    }
    hr = attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (FAILED(hr)) {
        attrs->Release();
        return {};
    }

    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    hr = MFEnumDeviceSources(attrs, &devices, &count);
    attrs->Release();
    if (FAILED(hr) || !devices || count == 0) {
        LogClientMessage(L"CameraHost: EnumerateDevices found 0 host cameras (hr=0x%08lX)", static_cast<unsigned long>(hr));
        return {};
    }

    std::vector<HostCameraDevice> discovered;
    for (UINT32 i = 0; i < count; ++i) {
        WCHAR* friendly = nullptr;
        UINT32 friendlyLen = 0;
        WCHAR* symlink = nullptr;
        UINT32 symlinkLen = 0;
        devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &friendly, &friendlyLen);
        devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &symlink, &symlinkLen);

        if (symlink && *symlink) {
            HostCameraDevice dev{};
            dev.symlink = WideToUtf8Cam(symlink);
            dev.friendlyName = (friendly && *friendly) ? WideToUtf8Cam(friendly) : ("Camera " + std::to_string(discovered.size() + 1));
            dev.state = 0; // Present
            discovered.push_back(std::move(dev));
        }

        if (friendly) CoTaskMemFree(friendly);
        if (symlink) CoTaskMemFree(symlink);
        devices[i]->Release();
    }
    CoTaskMemFree(devices);

    // Prioritize color RGB cameras ahead of Windows Hello IR / depth sensors.
    std::stable_sort(discovered.begin(), discovered.end(), [](const HostCameraDevice& a, const HostCameraDevice& b) {
        return !IsLikelyIrOrDepthCamera(a.friendlyName) && IsLikelyIrOrDepthCamera(b.friendlyName);
    });

    for (size_t i = 0; i < discovered.size(); ++i) {
        discovered[i].cameraId = static_cast<int32_t>(i) + 1;
        discovered[i].location = (i == 0) ? 4u : 5u; // Front for first, Back for second
        LogClientMessage(L"CameraHost: enumerated camera id=%d name='%hs' ir=%u",
            discovered[i].cameraId, discovered[i].friendlyName.c_str(),
            IsLikelyIrOrDepthCamera(discovered[i].friendlyName) ? 1u : 0u);
    }
    cachedDevices_ = std::move(discovered);
    return cachedDevices_;
}

bool CameraHost::CreateHostCamera(
    const std::string& symlink,
    int32_t& outCameraId,
    std::vector<HostCameraMediaType>& outPreviewTypes,
    std::vector<HostCameraMediaType>& outRecordTypes,
    std::vector<HostCameraMediaType>& outImageTypes) noexcept {
    std::lock_guard lock(mutex_);
    if (!EnsureMfStartedLocked()) {
        return false;
    }

    // Match enumerated device by symlink (or fall back to first camera)
    const HostCameraDevice* matched = nullptr;
    for (const auto& d : cachedDevices_) {
        if (!symlink.empty() && d.symlink == symlink) {
            matched = &d;
            break;
        }
    }
    if (!matched && !cachedDevices_.empty()) {
        matched = &cachedDevices_.front();
    }
    if (!matched) {
        return false;
    }

    const int32_t camId = matched->cameraId;
    outCameraId = camId;

    auto& slot = cameras_[camId];
    if (!slot) {
        slot = std::make_unique<ActiveCamera>();
        slot->cameraId = camId;
        slot->symlinkUtf8 = matched->symlink;
        slot->symlinkW = Utf8ToWideCam(matched->symlink);
        slot->friendlyName = matched->friendlyName;
    }

    // Probe native formats via IMFSourceReader (and release immediately so camera LED stays off).
    std::vector<HostCameraMediaType> probed;
    {
        const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IMFMediaSource* source = nullptr;
        if (SUCCEEDED(ActivateCameraSourceBySymlink(slot->symlinkW, &source)) && source) {
            IMFSourceReader* reader = nullptr;
            if (SUCCEEDED(MFCreateSourceReaderFromMediaSource(source, nullptr, &reader)) && reader) {
                for (DWORD idx = 0; idx < 128; ++idx) {
                    IMFMediaType* mt = nullptr;
                    if (FAILED(reader->GetNativeMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), idx, &mt)) || !mt) {
                        break;
                    }
                    GUID subGuid{};
                    UINT32 w = 0, h = 0, fpsNum = 30, fpsDen = 1;
                    if (SUCCEEDED(mt->GetGUID(MF_MT_SUBTYPE, &subGuid)) &&
                        SUCCEEDED(MFGetAttributeSize(mt, MF_MT_FRAME_SIZE, &w, &h))) {
                        MFGetAttributeRatio(mt, MF_MT_FRAME_RATE, &fpsNum, &fpsDen);
                        const int32_t fps = (fpsDen > 0) ? static_cast<int32_t>(fpsNum / fpsDen) : 30;
                        if (MfGuidToSupportedNative(subGuid) &&
                            w >= 320 && w <= 1920 && h >= 240 && h <= 1080 && (w & 1u) == 0 && (h & 1u) == 0 && fps >= 15) {
                            bool exists = false;
                            for (const auto& e : probed) {
                                if (e.width == static_cast<int32_t>(w) && e.height == static_cast<int32_t>(h) && e.subtype == 3u) {
                                    exists = true;
                                    break;
                                }
                            }
                            if (!exists) {
                                HostCameraMediaType t{};
                                t.width = static_cast<int32_t>(w);
                                t.height = static_cast<int32_t>(h);
                                t.subtype = 3; // Negotiate MediaSubtype::NV12; shared memory carries planar I420
                                t.frameRate = (std::min)(fps, 30);
                                t.minFrameRate = 15;
                                t.maxFrameRate = (std::min)(fps, 30);
                                probed.push_back(t);
                            }
                        }
                    }
                    mt->Release();
                }
                reader->Release();
            }
            source->Shutdown();
            source->Release();
        }
        if (SUCCEEDED(coHr)) {
            CoUninitialize();
        }
    }

    if (probed.empty()) {
        probed.push_back({640, 480, 3, 30, 15, 30});
        probed.push_back({1280, 720, 3, 30, 15, 30});
    }

    outPreviewTypes = probed;
    outRecordTypes = probed;
    outImageTypes = probed;
    LogClientMessage(L"CameraHost: CreateHostCamera id=%d name='%hs' mediaTypes=%zu",
        camId, slot->friendlyName.c_str(), probed.size());
    return true;
}

bool CameraHost::SetMediaType(
    int32_t cameraId,
    uint32_t streamCategory,
    int32_t width,
    int32_t height,
    uint32_t subtype,
    int32_t& outImageSize,
    std::string& outSectionName) noexcept {
    std::lock_guard lock(mutex_);
    auto it = cameras_.find(cameraId);
    if (it == cameras_.end() || !it->second || streamCategory > 2) {
        return false;
    }

    StreamConfig& sc = it->second->streams[streamCategory];
    sc.width = (width >= 16) ? width : 640;
    sc.height = (height >= 16) ? height : 480;
    sc.subtype = subtype;
    sc.frameBytes = CalcFrameBytes(sc.width, sc.height, sc.subtype);
    sc.slotStride = (sc.frameBytes + 4095u) & ~4095u;
    sc.slotIndex = 0;

    constexpr uint32_t kNumSlots = 4;
    const uint32_t totalBytes = sc.slotStride * kNumSlots;
    const std::string secName = "camera_" + std::to_string(cameraId) + "_" + std::to_string(streamCategory);
    if (!EnsureShmLocked(sc.shm, secName, totalBytes)) {
        return false;
    }

    outImageSize = static_cast<int32_t>(totalBytes);
    outSectionName = secName;
    LogClientMessage(L"CameraHost: SetMediaType id=%d cat=%u %dx%d sub=%u frame=%u shm='%hs' total=%u",
        cameraId, streamCategory, sc.width, sc.height, sc.subtype, sc.frameBytes, secName.c_str(), totalBytes);
    return true;
}

bool CameraHost::StartStreaming(int32_t cameraId, int32_t streamMask, const std::string& sectionName) noexcept {
    ActiveCamera* cam = nullptr;
    {
        std::lock_guard lock(mutex_);
        auto it = cameras_.find(cameraId);
        if (it == cameras_.end() || !it->second) {
            return false;
        }
        cam = it->second.get();
        cam->activeStreamMask |= (streamMask != 0 ? streamMask : 1);
        if (!sectionName.empty()) {
            cam->activeSectionName = sectionName;
        }
        if (cam->streaming.load(std::memory_order_acquire)) {
            return true;
        }
        if (cam->captureThread.joinable()) {
            cam->stopThread.store(true, std::memory_order_release);
        }
    }

    if (cam->captureThread.joinable()) {
        cam->captureThread.join();
    }

    {
        std::lock_guard lock(mutex_);
        cam->stopThread.store(false, std::memory_order_release);
        cam->streaming.store(true, std::memory_order_release);
        cam->captureThread = std::thread(&CameraHost::CaptureThreadMain, this, cam);
    }
    LogClientMessage(L"CameraHost: StartStreaming id=%d mask=0x%X section='%hs'",
        cameraId, static_cast<unsigned>(streamMask), sectionName.c_str());
    return true;
}

void CameraHost::StopStreaming(int32_t cameraId, int32_t streamMask) noexcept {
    ActiveCamera* cam = nullptr;
    {
        std::lock_guard lock(mutex_);
        auto it = cameras_.find(cameraId);
        if (it == cameras_.end() || !it->second) {
            return;
        }
        cam = it->second.get();
        if (streamMask != 0) {
            cam->activeStreamMask &= ~streamMask;
        } else {
            cam->activeStreamMask = 0;
        }
        if (cam->activeStreamMask != 0) {
            return;
        }
        cam->stopThread.store(true, std::memory_order_release);
        cam->streaming.store(false, std::memory_order_release);
    }

    if (cam && cam->captureThread.joinable()) {
        cam->captureThread.join();
    }
    LogClientMessage(L"CameraHost: StopStreaming id=%d delivered=%llu",
        cameraId, static_cast<unsigned long long>(framesDelivered_.load(std::memory_order_acquire)));
}

bool CameraHost::TakePhoto(int32_t cameraId) noexcept {
    std::lock_guard lock(mutex_);
    auto it = cameras_.find(cameraId);
    if (it == cameras_.end() || !it->second) {
        return false;
    }
    it->second->photoRequested.store(true, std::memory_order_release);
    return true;
}

void CameraHost::CaptureThreadMain(ActiveCamera* cam) noexcept {
    if (!cam) {
        return;
    }
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    int32_t targetW = 640;
    int32_t targetH = 480;
    uint32_t targetSub = 3; // NV12
    {
        std::lock_guard lock(mutex_);
        for (int c = 0; c < 3; ++c) {
            const StreamConfig& sc = cam->streams[c];
            if (!cam->activeSectionName.empty() && sc.shm.name == cam->activeSectionName && sc.shm.view) {
                targetW = sc.width;
                targetH = sc.height;
                targetSub = sc.subtype;
                break;
            }
            if (sc.shm.view && sc.width >= 16 && sc.height >= 16) {
                targetW = sc.width;
                targetH = sc.height;
                targetSub = sc.subtype;
            }
        }
    }

    IMFMediaSource* source = nullptr;
    IMFSourceReader* reader = nullptr;
    IMFAttributes* rdrAttrs = nullptr;
    int32_t srcW = targetW;
    int32_t srcH = targetH;
    int32_t defaultStride = 0;
    SrcPixelFormat actualFmt = SrcPixelFormat::Unknown;

    const HRESULT hrSrc = ActivateCameraSourceBySymlink(cam->symlinkW, &source);
    HRESULT hrRdr = E_FAIL;
    if (SUCCEEDED(hrSrc) && source) {
        if (SUCCEEDED(MFCreateAttributes(&rdrAttrs, 1)) && rdrAttrs) {
            // Video processing enables automatic MJPG/compressed UVC decoding & color conversion in MF.
            rdrAttrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        }
        hrRdr = MFCreateSourceReaderFromMediaSource(source, rdrAttrs, &reader);
        if (FAILED(hrRdr) || !reader) {
            hrRdr = MFCreateSourceReaderFromMediaSource(source, nullptr, &reader);
        }
        if (SUCCEEDED(hrRdr) && reader) {
            // Prefer YUV formats (exact resolution first, then camera native resolution) before RGB32
            // so Media Foundation avoids expensive native-resolution RGB32 DSP expansion (e.g. 2560x1440x4).
            bool configured =
                TrySetReaderOutputType(reader, MFVideoFormat_I420, targetW, targetH) ||
                TrySetReaderOutputType(reader, MFVideoFormat_IYUV, targetW, targetH) ||
                TrySetReaderOutputType(reader, MFVideoFormat_NV12, targetW, targetH) ||
                TrySetReaderOutputType(reader, MFVideoFormat_YUY2, targetW, targetH) ||
                TrySetReaderOutputType(reader, MFVideoFormat_I420, 0, 0) ||
                TrySetReaderOutputType(reader, MFVideoFormat_IYUV, 0, 0) ||
                TrySetReaderOutputType(reader, MFVideoFormat_NV12, 0, 0) ||
                TrySetReaderOutputType(reader, MFVideoFormat_YUY2, 0, 0) ||
                TrySetReaderOutputType(reader, MFVideoFormat_RGB32, targetW, targetH) ||
                TrySetReaderOutputType(reader, MFVideoFormat_RGB32, 0, 0) ||
                TrySetReaderOutputType(reader, MFVideoFormat_RGB24, 0, 0);
            (void)configured;

            IMFMediaType* curMt = nullptr;
            if (SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &curMt)) && curMt) {
                UINT32 cw = 0, ch = 0;
                if (SUCCEEDED(MFGetAttributeSize(curMt, MF_MT_FRAME_SIZE, &cw, &ch)) && cw >= 16 && ch >= 16) {
                    srcW = static_cast<int32_t>(cw);
                    srcH = static_cast<int32_t>(ch);
                }
                GUID curGuid{};
                if (SUCCEEDED(curMt->GetGUID(MF_MT_SUBTYPE, &curGuid))) {
                    actualFmt = MfGuidToSrcFormat(curGuid);
                }
                UINT32 rawStride = 0;
                if (SUCCEEDED(curMt->GetUINT32(MF_MT_DEFAULT_STRIDE, &rawStride))) {
                    defaultStride = static_cast<int32_t>(rawStride);
                }
                curMt->Release();
            }
        }
    }
    if (rdrAttrs) rdrAttrs->Release();

    if (!reader || actualFmt == SrcPixelFormat::Unknown) {
        LogClientMessage(L"CameraHost: CaptureThreadMain failed to open id=%d hrSrc=0x%08lX hrRdr=0x%08lX fmt=%ls",
            cam->cameraId, static_cast<unsigned long>(hrSrc), static_cast<unsigned long>(hrRdr), SrcFormatName(actualFmt));
        if (reader) reader->Release();
        if (source) { source->Shutdown(); source->Release(); }
        if (SUCCEEDED(coHr)) CoUninitialize();
        cam->streaming.store(false, std::memory_order_release);
        return;
    }

    LogClientMessage(L"CameraHost: live capture loop started id=%d src=%dx%d fmt=%ls stride=%d reqSub=%u -> planar I420",
        cam->cameraId, srcW, srcH, SrcFormatName(actualFmt), defaultStride, targetSub);

    uint64_t localFrames = 0;
    while (!cam->stopThread.load(std::memory_order_acquire)) {
        DWORD streamIdx = 0;
        DWORD flags = 0;
        LONGLONG llTimestamp = 0;
        IMFSample* sample = nullptr;
        const HRESULT hr = reader->ReadSample(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
            0, &streamIdx, &flags, &llTimestamp, &sample);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
            if (sample) sample->Release();
            break;
        }
        if (!sample) {
            continue;
        }

        IMFMediaBuffer* buf = nullptr;
        if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf) {
            IMF2DBuffer* buf2d = nullptr;
            BYTE* scan0 = nullptr;
            LONG pitch = 0;
            bool locked2d = false;
            bool locked1d = false;
            DWORD curLen = 0;

            if (SUCCEEDED(buf->QueryInterface(IID_PPV_ARGS(&buf2d))) && buf2d) {
                if (SUCCEEDED(buf2d->Lock2D(&scan0, &pitch)) && scan0) {
                    locked2d = true;
                } else {
                    buf2d->Release();
                    buf2d = nullptr;
                }
            }
            if (!locked2d) {
                BYTE* ptr = nullptr;
                DWORD maxLen = 0;
                if (SUCCEEDED(buf->Lock(&ptr, &maxLen, &curLen)) && ptr && curLen > 0) {
                    locked1d = true;
                    pitch = defaultStride;
                    if (pitch == 0) {
                        switch (actualFmt) {
                        case SrcPixelFormat::NV12:
                        case SrcPixelFormat::I420:  pitch = srcW; break;
                        case SrcPixelFormat::YUY2:  pitch = srcW * 2; break;
                        case SrcPixelFormat::RGB32: pitch = srcW * 4; break;
                        case SrcPixelFormat::RGB24: pitch = srcW * 3; break;
                        default:                    pitch = srcW; break;
                        }
                    }
                    const size_t absPitch = static_cast<size_t>(pitch < 0 ? -pitch : pitch);
                    size_t minNeeded = absPitch * static_cast<size_t>(srcH);
                    if (actualFmt == SrcPixelFormat::NV12 || actualFmt == SrcPixelFormat::I420) {
                        minNeeded = absPitch * static_cast<size_t>(srcH) * 3u / 2u;
                    }
                    if (curLen >= minNeeded) {
                        scan0 = (pitch < 0)
                            ? (ptr + static_cast<size_t>(srcH - 1) * absPitch)
                            : ptr;
                    }
                }
            }

            if (scan0) {
                const int64_t tsNs = llTimestamp * 100LL;
                (void)cam->photoRequested.exchange(false, std::memory_order_acq_rel);

                std::vector<HostCameraSample> pendingCallbacks;
                SampleCallbackFn cbCopy;
                {
                    std::lock_guard lock(mutex_);
                    cbCopy = onSample_;
                    for (uint32_t cat = 0; cat < 3; ++cat) {
                        StreamConfig& sc = cam->streams[cat];
                        if (!sc.shm.view || sc.slotStride == 0) continue;
                        // GuestCameraDeviceSession may configure both streamCategory=1 and streamCategory=2
                        // (e.g. Preview + Image/Record) before calling StartStreaming(mask=0x1). Deliver live
                        // frames to every configured shm stream so preview buffers never starve!
                        const bool activeCat = true;
                        if (!activeCat) continue;

                        const int32_t outW = sc.width;
                        const int32_t outH = sc.height;
                        const uint32_t outLen = static_cast<uint32_t>(outW * outH * 3 / 2);
                        const uint32_t slotOffset = (sc.slotIndex % 4u) * sc.slotStride;
                        if (outLen <= sc.slotStride && slotOffset + sc.slotStride <= sc.shm.size) {
                            auto* dstSlot = static_cast<uint8_t*>(sc.shm.view) + slotOffset;
                            switch (actualFmt) {
                            case SrcPixelFormat::NV12:
                                ConvertNv12ToI420(scan0, static_cast<int32_t>(pitch), srcW, srcH, dstSlot, outW, outH);
                                break;
                            case SrcPixelFormat::I420:
                                ConvertI420ToI420(scan0, static_cast<int32_t>(pitch), srcW, srcH, dstSlot, outW, outH);
                                break;
                            case SrcPixelFormat::YUY2:
                                ConvertYuy2ToI420(scan0, static_cast<int32_t>(pitch), srcW, srcH, dstSlot, outW, outH);
                                break;
                            case SrcPixelFormat::RGB32:
                                ConvertRgbToI420(scan0, static_cast<int32_t>(pitch), 4, srcW, srcH, dstSlot, outW, outH);
                                break;
                            case SrcPixelFormat::RGB24:
                                ConvertRgbToI420(scan0, static_cast<int32_t>(pitch), 3, srcW, srcH, dstSlot, outW, outH);
                                break;
                            default:
                                break;
                            }
                            sc.slotIndex = (sc.slotIndex + 1u) % 4u;

                            HostCameraSample hs{};
                            hs.cameraId = cam->cameraId;
                            hs.subtype = 3; // MediaSubtype::NV12 (HAL reads planar I420)
                            hs.streamCategory = cat;
                            hs.timestampNs = tsNs;
                            hs.yStride = CalcYStride(outW, 3);
                            hs.width = outW;
                            hs.height = outH;
                            hs.bufferSize = static_cast<int64_t>(outLen);
                            hs.sectionOffset = static_cast<int64_t>(slotOffset);
                            hs.succeeded = true;
                            pendingCallbacks.push_back(hs);
                        }
                    }
                }

                if (locked2d) {
                    buf2d->Unlock2D();
                    buf2d->Release();
                    buf2d = nullptr;
                } else if (locked1d) {
                    buf->Unlock();
                }

                if (cbCopy) {
                    for (const auto& hs : pendingCallbacks) {
                        cbCopy(hs);
                        ++localFrames;
                        framesDelivered_.fetch_add(1, std::memory_order_relaxed);
                        if (localFrames == 1 || localFrames == 30) {
                            LogClientMessage(L"CameraHost: delivered frame #%llu id=%d cat=%u %dx%d sub=%u bytes=%lld off=%lld",
                                static_cast<unsigned long long>(localFrames), hs.cameraId, hs.streamCategory,
                                hs.width, hs.height, hs.subtype,
                                static_cast<long long>(hs.bufferSize), static_cast<long long>(hs.sectionOffset));
                        }
                    }
                }
            } else {
                if (locked2d && buf2d) {
                    buf2d->Unlock2D();
                    buf2d->Release();
                } else if (locked1d) {
                    buf->Unlock();
                }
            }
            buf->Release();
        }
        sample->Release();
    }

    reader->Release();
    if (source) {
        source->Shutdown();
        source->Release();
    }
    if (SUCCEEDED(coHr)) {
        CoUninitialize();
    }
    cam->streaming.store(false, std::memory_order_release);
}

bool CameraHost::SelfTestColorConverters() noexcept {
    // Verify planar I420 layout (Y, then separate U plane, then separate V plane) across all formats.
    constexpr int32_t kW = 8;
    constexpr int32_t kH = 4;
    constexpr size_t kYBytes = static_cast<size_t>(kW * kH);
    constexpr size_t kUvBytes = static_cast<size_t>((kW / 2) * (kH / 2));
    constexpr size_t kI420Bytes = kYBytes + kUvBytes * 2u;

    auto verifyPlane = [&](const std::vector<uint8_t>& i420, uint8_t expY, uint8_t expU, uint8_t expV, int tol) -> bool {
        if (i420.size() != kI420Bytes) return false;
        auto isNear = [tol](uint8_t a, uint8_t b) {
            const int d = static_cast<int>(a) - static_cast<int>(b);
            return d >= -tol && d <= tol;
        };
        for (size_t i = 0; i < kYBytes; ++i) {
            if (!isNear(i420[i], expY)) return false;
        }
        for (size_t i = 0; i < kUvBytes; ++i) {
            if (!isNear(i420[kYBytes + i], expU)) return false;
            if (!isNear(i420[kYBytes + kUvBytes + i], expV)) return false;
        }
        return true;
    };

    std::vector<uint8_t> out(kI420Bytes, 0);

    // 1. NV12 -> planar I420 (with padded stride > width and 2x downscale)
    {
        constexpr int32_t sw = 16, sh = 8, pitch = 20;
        std::vector<uint8_t> nv12(static_cast<size_t>(pitch * sh * 3 / 2), 0);
        for (int32_t y = 0; y < sh; ++y) {
            std::memset(nv12.data() + static_cast<size_t>(y) * pitch, 82, sw);
        }
        uint8_t* uv = nv12.data() + static_cast<size_t>(pitch) * sh;
        for (int32_t y = 0; y < sh / 2; ++y) {
            for (int32_t x = 0; x < sw / 2; ++x) {
                uv[static_cast<size_t>(y) * pitch + x * 2] = 90;      // U (Red)
                uv[static_cast<size_t>(y) * pitch + x * 2 + 1] = 240; // V (Red)
            }
        }
        ConvertNv12ToI420(nv12.data(), pitch, sw, sh, out.data(), kW, kH);
        if (!verifyPlane(out, 82, 90, 240, 0)) return false;
        // Same-resolution NV12 fast path must also de-interleave U and V into separate planes
        std::vector<uint8_t> outSame(static_cast<size_t>(sw * sh * 3 / 2), 0);
        ConvertNv12ToI420(nv12.data(), pitch, sw, sh, outSame.data(), sw, sh);
        if (outSame[static_cast<size_t>(sw * sh)] != 90 ||
            outSame[static_cast<size_t>(sw * sh) + static_cast<size_t>((sw / 2) * (sh / 2))] != 240) {
            return false;
        }
    }

    // 2. I420 -> planar I420
    {
        constexpr int32_t sw = 16, sh = 8;
        std::vector<uint8_t> src(static_cast<size_t>(sw * sh * 3 / 2), 0);
        std::memset(src.data(), 145, static_cast<size_t>(sw * sh));
        std::memset(src.data() + static_cast<size_t>(sw * sh), 54, static_cast<size_t>((sw / 2) * (sh / 2)));
        std::memset(src.data() + static_cast<size_t>(sw * sh) + static_cast<size_t>((sw / 2) * (sh / 2)), 34, static_cast<size_t>((sw / 2) * (sh / 2)));
        ConvertI420ToI420(src.data(), sw, sw, sh, out.data(), kW, kH);
        if (!verifyPlane(out, 145, 54, 34, 0)) return false;
    }

    // 3. YUY2 -> planar I420 (scaled)
    {
        constexpr int32_t sw = 16, sh = 8;
        std::vector<uint8_t> yuy2(static_cast<size_t>(sw * sh * 2), 0);
        for (int32_t y = 0; y < sh; ++y) {
            uint8_t* row = yuy2.data() + static_cast<size_t>(y) * sw * 2;
            for (int32_t x = 0; x < sw; x += 2) {
                row[x * 2 + 0] = 41;  // Y0 (Blue)
                row[x * 2 + 1] = 240; // U
                row[x * 2 + 2] = 41;  // Y1
                row[x * 2 + 3] = 110; // V
            }
        }
        ConvertYuy2ToI420(yuy2.data(), sw * 2, sw, sh, out.data(), kW, kH);
        if (!verifyPlane(out, 41, 240, 110, 0)) return false;
    }

    // 4. RGB32 (BGRX) -> planar I420 (both top-down positive stride and bottom-up negative stride)
    {
        constexpr int32_t sw = 8, sh = 4, pitch = sw * 4;
        std::vector<uint8_t> bgrx(static_cast<size_t>(pitch * sh), 0);
        for (int32_t i = 0; i < sw * sh; ++i) {
            bgrx[static_cast<size_t>(i) * 4 + 0] = 0;   // B
            bgrx[static_cast<size_t>(i) * 4 + 1] = 0;   // G
            bgrx[static_cast<size_t>(i) * 4 + 2] = 255; // R (pure Red -> Y=82, U=90, V=240)
            bgrx[static_cast<size_t>(i) * 4 + 3] = 255;
        }
        ConvertRgbToI420(bgrx.data(), pitch, 4, sw, sh, out.data(), kW, kH);
        if (!verifyPlane(out, 82, 90, 240, 1)) return false;

        // Bottom-up negative stride check: row 0 at bottom of buffer
        const uint8_t* bottomScan0 = bgrx.data() + static_cast<size_t>(sh - 1) * pitch;
        ConvertRgbToI420(bottomScan0, -pitch, 4, sw, sh, out.data(), kW, kH);
        if (!verifyPlane(out, 82, 90, 240, 1)) return false;
    }

    // 5. IR camera name filter check
    if (IsLikelyIrOrDepthCamera("UGREEN Camera 2K") ||
        !IsLikelyIrOrDepthCamera("Integrated IR Camera") ||
        !IsLikelyIrOrDepthCamera("USB Infrared Camera")) {
        return false;
    }
    return true;
}

} // namespace openwsa::client
