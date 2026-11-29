#include "AppsSyncHost.h"
#include "../Common/ClientLog.h"
#include "../Common/OpenWsaPackagePaths.h"

#include <ShlObj.h>
#include <ShObjIdl.h>
#include <ObjIdl.h>
#include <Shlwapi.h>
#include <wincodec.h>
#include <propkey.h>
#include <propvarutil.h>

#pragma comment(lib, "propsys.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "windowscodecs.lib")

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace openwsa::client {

namespace {

std::wstring Utf8ToWideApps(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string WideToUtf8Apps(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring GetKnownFolderString(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &p)) || !p) {
        return {};
    }
    std::wstring out(p);
    CoTaskMemFree(p);
    return out;
}

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8]{};
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

bool IsValidPng(const std::vector<uint8_t>& png, uint32_t& outW, uint32_t& outH) noexcept {
    static constexpr uint8_t kSig[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (png.size() < 24 || std::memcmp(png.data(), kSig, 8) != 0) {
        return false;
    }
    // PNG IHDR chunk starts at byte 8 (4 len + 4 "IHDR" + 4 width BE + 4 height BE)
    if (std::memcmp(png.data() + 12, "IHDR", 4) != 0) {
        return false;
    }
    outW = (static_cast<uint32_t>(png[16]) << 24) |
           (static_cast<uint32_t>(png[17]) << 16) |
           (static_cast<uint32_t>(png[18]) << 8) |
           static_cast<uint32_t>(png[19]);
    outH = (static_cast<uint32_t>(png[20]) << 24) |
           (static_cast<uint32_t>(png[21]) << 16) |
           (static_cast<uint32_t>(png[22]) << 8) |
           static_cast<uint32_t>(png[23]);
    return outW > 0 && outH > 0;
}

bool CreateWindowsShortcut(
    const std::wstring& lnkPath,
    const std::wstring& targetExe,
    const std::wstring& arguments,
    const std::wstring& description,
    const std::wstring& iconPath,
    const std::wstring& appUserModelId = {}) noexcept {
    IShellLinkW* link = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    if (FAILED(hr) || !link) {
        return false;
    }

    link->SetPath(targetExe.c_str());
    link->SetArguments(arguments.c_str());
    link->SetDescription(description.c_str());
    if (!iconPath.empty()) {
        link->SetIconLocation(iconPath.c_str(), 0);
    }

    if (!appUserModelId.empty()) {
        IPropertyStore* ps = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&ps))) && ps) {
            PROPVARIANT pv{};
            if (SUCCEEDED(InitPropVariantFromString(appUserModelId.c_str(), &pv))) {
                ps->SetValue(PKEY_AppUserModel_ID, pv);
                PropVariantClear(&pv);
            }
            ps->Commit();
            ps->Release();
        }
    }

    IPersistFile* pf = nullptr;
    hr = link->QueryInterface(IID_PPV_ARGS(&pf));
    bool ok = false;
    if (SUCCEEDED(hr) && pf) {
        ok = SUCCEEDED(pf->Save(lnkPath.c_str(), TRUE));
        pf->Release();
    }
    link->Release();
    return ok;
}

std::wstring ReadShortcutWsaPackage(const std::filesystem::path& lnkPath) noexcept {
    IShellLinkW* psl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&psl))) || !psl) {
        return {};
    }
    IPersistFile* ppf = nullptr;
    std::wstring pkg;
    if (SUCCEEDED(psl->QueryInterface(IID_PPV_ARGS(&ppf))) && ppf) {
        if (SUCCEEDED(ppf->Load(lnkPath.c_str(), STGM_READ))) {
            wchar_t args[1024]{};
            psl->GetArguments(args, 1024);
            std::wstring argsStr(args);
            std::wstring lower = argsStr;
            for (auto& c : lower) c = static_cast<wchar_t>(towlower(c));
            const size_t pos = lower.find(L"wsa://");
            if (pos != std::wstring::npos) {
                pkg = argsStr.substr(pos + 6);
                while (!pkg.empty() && (pkg.back() == L'"' || pkg.back() == L' ' || pkg.back() == L'/')) {
                    pkg.pop_back();
                }
            }
        }
        ppf->Release();
    }
    psl->Release();
    return pkg;
}

std::vector<uint8_t> DecodeBase64Simple(const std::string& b64) {
    static const int8_t kDec[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::vector<uint8_t> out;
    out.reserve((b64.size() * 3) / 4);
    uint32_t val = 0;
    int valb = -8;
    for (unsigned char c : b64) {
        if (c == '=') break;
        const int8_t d = kDec[c];
        if (d < 0) continue;
        val = (val << 6) | static_cast<uint32_t>(d);
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFFu));
            valb -= 8;
        }
    }
    return out;
}

bool ParseJsonStringAt(const std::string& s, size_t& pos, std::string& out) {
    out.clear();
    if (pos >= s.size() || s[pos] != '"') return false;
    ++pos;
    while (pos < s.size()) {
        char c = s[pos++];
        if (c == '"') return true;
        if (c == '\\') {
            if (pos >= s.size()) return false;
            char e = s[pos++];
            switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                if (pos + 4 > s.size()) return false;
                uint32_t cp = 0;
                for (int i = 0; i < 4; ++i) {
                    char h = s[pos++];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= static_cast<uint32_t>(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= static_cast<uint32_t>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= static_cast<uint32_t>(h - 'A' + 10);
                }
                if (cp < 0x80) {
                    out.push_back(static_cast<char>(cp));
                } else if (cp < 0x800) {
                    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                } else {
                    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                break;
            }
            default: out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

} // namespace

std::wstring AppsSyncHost::SanitizeFileName(const std::wstring& raw) noexcept {
    std::wstring out;
    out.reserve(raw.size());
    for (wchar_t ch : raw) {
        if (ch < 0x20 || ch == L'<' || ch == L'>' || ch == L':' || ch == L'"' ||
            ch == L'/' || ch == L'\\' || ch == L'|' || ch == L'?' || ch == L'*') {
            out.push_back(L'_');
        } else {
            out.push_back(ch);
        }
    }
    while (!out.empty() && (out.back() == L' ' || out.back() == L'.')) {
        out.pop_back();
    }
    while (!out.empty() && out.front() == L' ') {
        out.erase(out.begin());
    }
    if (out.empty()) {
        out = L"AndroidApp";
    }
    if (out.size() > 80) {
        out.resize(80);
    }
    return out;
}

namespace {

// Build 9 crisp, Premultiplied-Alpha WIC Fant mipmap PNG frames (16..256px) so Windows 11
// Desktop, Start Menu, Taskbar, and Win32 Titlebar (LoadImageW 16/20/24/32/48px) pick exact
// pre-filtered bitmaps instead of running GDI nearest-neighbor downscaling on a single 256px frame!
struct IcoPngFrame {
    uint32_t size = 0;
    std::vector<uint8_t> png;
};

bool BuildMultiResPngFrames(
    const std::vector<uint8_t>& srcPng,
    uint32_t srcW,
    uint32_t srcH,
    std::vector<IcoPngFrame>& outFrames) noexcept {
    outFrames.clear();
    if (srcPng.empty() || srcW == 0 || srcH == 0) {
        return false;
    }

    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInit = SUCCEEDED(coHr);

    IWICImagingFactory* factory = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) {
        if (didInit) CoUninitialize();
        return false;
    }

    IStream* inStream = SHCreateMemStream(srcPng.data(), static_cast<UINT>(srcPng.size()));
    if (!inStream) {
        factory->Release();
        if (didInit) CoUninitialize();
        return false;
    }

    IWICBitmapDecoder* decoder = nullptr;
    hr = factory->CreateDecoderFromStream(inStream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    inStream->Release();
    if (FAILED(hr) || !decoder) {
        factory->Release();
        if (didInit) CoUninitialize();
        return false;
    }

    IWICBitmapFrameDecode* frame = nullptr;
    hr = decoder->GetFrame(0, &frame);
    decoder->Release();
    if (FAILED(hr) || !frame) {
        factory->Release();
        if (didInit) CoUninitialize();
        return false;
    }

    // Convert once to 32bpp Premultiplied BGRA so Fant downscaling NEVER bleeds dark transparent halos.
    IWICFormatConverter* pbgraSrc = nullptr;
    hr = factory->CreateFormatConverter(&pbgraSrc);
    if (SUCCEEDED(hr) && pbgraSrc) {
        hr = pbgraSrc->Initialize(
            frame,
            GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeCustom);
    }
    frame->Release();
    if (FAILED(hr) || !pbgraSrc) {
        if (pbgraSrc) pbgraSrc->Release();
        factory->Release();
        if (didInit) CoUninitialize();
        return false;
    }

    static constexpr uint32_t kSizes[] = {16, 20, 24, 32, 40, 48, 64, 128, 256};
    outFrames.reserve(std::size(kSizes));

    bool allOk = true;
    for (uint32_t target : kSizes) {
        if (target == srcW && target == srcH) {
            outFrames.push_back(IcoPngFrame{target, srcPng});
            continue;
        }

        IWICBitmapScaler* scaler = nullptr;
        hr = factory->CreateBitmapScaler(&scaler);
        if (FAILED(hr) || !scaler) {
            allOk = false;
            break;
        }
        // Fant is Microsoft's area-integrating filter for crisp downscaled icon mipmaps;
        // HighQualityCubic is used if upscaling ever occurs.
        const WICBitmapInterpolationMode mode = (target < srcW || target < srcH)
            ? WICBitmapInterpolationModeFant
            : WICBitmapInterpolationModeHighQualityCubic;
        hr = scaler->Initialize(pbgraSrc, target, target, mode);
        if (FAILED(hr)) {
            scaler->Release();
            allOk = false;
            break;
        }

        // Convert back to straight 32bpp BGRA for lossless PNG storage.
        IWICFormatConverter* bgraOut = nullptr;
        hr = factory->CreateFormatConverter(&bgraOut);
        if (SUCCEEDED(hr) && bgraOut) {
            hr = bgraOut->Initialize(
                scaler,
                GUID_WICPixelFormat32bppBGRA,
                WICBitmapDitherTypeNone,
                nullptr,
                0.0,
                WICBitmapPaletteTypeCustom);
        }
        scaler->Release();
        if (FAILED(hr) || !bgraOut) {
            if (bgraOut) bgraOut->Release();
            allOk = false;
            break;
        }

        IStream* outStream = nullptr;
        hr = CreateStreamOnHGlobal(nullptr, TRUE, &outStream);
        if (FAILED(hr) || !outStream) {
            bgraOut->Release();
            allOk = false;
            break;
        }

        IWICBitmapEncoder* encoder = nullptr;
        hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
        if (SUCCEEDED(hr) && encoder) {
            hr = encoder->Initialize(outStream, WICBitmapEncoderNoCache);
        }
        IWICBitmapFrameEncode* outFrame = nullptr;
        if (SUCCEEDED(hr)) {
            hr = encoder->CreateNewFrame(&outFrame, nullptr);
        }
        if (SUCCEEDED(hr) && outFrame) {
            hr = outFrame->Initialize(nullptr);
            if (SUCCEEDED(hr)) hr = outFrame->SetSize(target, target);
            WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
            if (SUCCEEDED(hr)) hr = outFrame->SetPixelFormat(&fmt);
            if (SUCCEEDED(hr)) hr = outFrame->WriteSource(bgraOut, nullptr);
            if (SUCCEEDED(hr)) hr = outFrame->Commit();
            if (SUCCEEDED(hr)) hr = encoder->Commit();
        }
        if (outFrame) outFrame->Release();
        if (encoder) encoder->Release();
        bgraOut->Release();

        if (SUCCEEDED(hr)) {
            HGLOBAL hMem = nullptr;
            if (SUCCEEDED(GetHGlobalFromStream(outStream, &hMem)) && hMem) {
                STATSTG st{};
                outStream->Stat(&st, STATFLAG_NONAME);
                const size_t pngLen = static_cast<size_t>(st.cbSize.QuadPart);
                if (pngLen > 0 && pngLen < 4u * 1024u * 1024u) {
                    if (void* ptr = GlobalLock(hMem)) {
                        std::vector<uint8_t> bytes(pngLen);
                        std::memcpy(bytes.data(), ptr, pngLen);
                        GlobalUnlock(hMem);
                        outFrames.push_back(IcoPngFrame{target, std::move(bytes)});
                    } else {
                        allOk = false;
                    }
                } else {
                    allOk = false;
                }
            } else {
                allOk = false;
            }
        } else {
            allOk = false;
        }
        outStream->Release();
        if (!allOk) break;
    }

    pbgraSrc->Release();
    factory->Release();
    if (didInit) CoUninitialize();
    return allOk && outFrames.size() == std::size(kSizes);
}

std::string HashBytes64Hex(const std::vector<uint8_t>& data) noexcept {
    uint64_t h = 14695981039346656037ULL;
    for (uint8_t b : data) {
        h ^= static_cast<uint64_t>(b);
        h *= 1099511628211ULL;
    }
    char buf[17]{};
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return std::string(buf);
}

bool ExtractLastPngFromIco(const std::vector<uint8_t>& icoBytes, uint16_t& outCount, std::vector<uint8_t>& outPng) noexcept {
    outCount = 0;
    outPng.clear();
    if (icoBytes.size() < 22u) return false;
    uint16_t type = 0, count = 0;
    std::memcpy(&type, icoBytes.data() + 2, 2);
    std::memcpy(&count, icoBytes.data() + 4, 2);
    if (type != 1 || count == 0 || icoBytes.size() < 6u + static_cast<size_t>(count) * 16u) {
        return false;
    }
    outCount = count;
    const size_t lastEntry = 6u + static_cast<size_t>(count - 1u) * 16u;
    uint32_t sz = 0, off = 0;
    std::memcpy(&sz, icoBytes.data() + lastEntry + 8, 4);
    std::memcpy(&off, icoBytes.data() + lastEntry + 12, 4);
    if (sz < 24u || static_cast<uint64_t>(off) + sz > icoBytes.size()) {
        return false;
    }
    outPng.assign(icoBytes.begin() + off, icoBytes.begin() + off + sz);
    return true;
}

} // namespace

bool AppsSyncHost::WritePngAsIco(const std::wstring& icoPath, const std::vector<uint8_t>& pngBytes) noexcept {
    uint32_t w = 0, h = 0;
    if (!IsValidPng(pngBytes, w, h) || pngBytes.size() > 8u * 1024u * 1024u) {
        return false;
    }

    std::vector<IcoPngFrame> frames;
    if (!BuildMultiResPngFrames(pngBytes, w, h, frames)) {
        // Fallback (e.g. minimal header-only stub in offline self-test): single-frame ICO wrapper
        frames.clear();
        frames.push_back(IcoPngFrame{(std::max)(w, h), pngBytes});
    }

    const uint16_t count = static_cast<uint16_t>(frames.size());
    const size_t dirBytes = 6u + static_cast<size_t>(count) * 16u;
    std::vector<uint8_t> out;
    size_t totalSz = dirBytes;
    for (const auto& f : frames) totalSz += f.png.size();
    out.resize(totalSz, 0);

    out[2] = 1; // idType = 1 (ICON)
    std::memcpy(out.data() + 4, &count, 2);

    uint32_t curOff = static_cast<uint32_t>(dirBytes);
    for (uint16_t i = 0; i < count; ++i) {
        const auto& f = frames[i];
        const size_t eo = 6u + static_cast<size_t>(i) * 16u;
        const uint32_t fw = (frames.size() == 1) ? w : f.size;
        const uint32_t fh = (frames.size() == 1) ? h : f.size;
        out[eo + 0] = (fw >= 256u) ? 0u : static_cast<uint8_t>(fw);
        out[eo + 1] = (fh >= 256u) ? 0u : static_cast<uint8_t>(fh);
        out[eo + 2] = 0;  // bColorCount
        out[eo + 3] = 0;  // bReserved
        out[eo + 4] = 1;  // wPlanes = 1
        out[eo + 6] = 32; // wBitCount = 32
        const uint32_t bytesLen = static_cast<uint32_t>(f.png.size());
        std::memcpy(out.data() + eo + 8, &bytesLen, 4);
        std::memcpy(out.data() + eo + 12, &curOff, 4);
        std::memcpy(out.data() + curOff, f.png.data(), bytesLen);
        curOff += bytesLen;
    }

    HANDLE hf = CreateFileW(icoPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(hf, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
    CloseHandle(hf);
    return ok && written == static_cast<DWORD>(out.size());
}

bool AppsSyncHost::UpgradeLegacySingleFrameIco(const std::wstring& icoPath) noexcept {
    std::vector<uint8_t> prevBytes;
    if (std::ifstream in(icoPath, std::ios::binary); in) {
        prevBytes.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    uint16_t count = 0;
    std::vector<uint8_t> srcPng;
    if (!ExtractLastPngFromIco(prevBytes, count, srcPng) || count >= 9) {
        return false;
    }
    return WritePngAsIco(icoPath, srcPng);
}

std::wstring AppsSyncHost::ResolveLaunchTargetExe() const noexcept {
    const std::wstring localAppData = GetKnownFolderString(FOLDERID_LocalAppData);
    if (!localAppData.empty()) {
        const std::filesystem::path alias = std::filesystem::path(localAppData) / L"Microsoft" / L"WindowsApps" / L"WsaClient.exe";
        if (GetFileAttributesW(alias.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return alias.wstring();
        }
    }
    wchar_t selfPath[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, selfPath, MAX_PATH) > 0) {
        return std::wstring(selfPath);
    }
    return L"WsaClient.exe";
}

std::wstring AppsSyncHost::GetIconsDir() const noexcept {
    const std::wstring localAppData = GetKnownFolderString(FOLDERID_LocalAppData);
    if (localAppData.empty()) return {};
    return (std::filesystem::path(localAppData) / L"OpenWsa" / L"AppIcons").wstring();
}

std::wstring AppsSyncHost::GetShortcutsDir() const noexcept {
    const std::wstring programs = GetKnownFolderString(FOLDERID_Programs);
    if (programs.empty()) return {};
    return (std::filesystem::path(programs) / L"OpenWsaApps").wstring();
}

std::wstring AppsSyncHost::GetCacheJsonPath() const noexcept {
    const std::wstring localAppData = GetKnownFolderString(FOLDERID_LocalAppData);
    if (localAppData.empty()) return {};
    return (std::filesystem::path(localAppData) / L"OpenWsa" / L"apps_cache.json").wstring();
}

bool AppsSyncHost::CreateOrUpdateShortcutLocked(const HostAndroidApp& app) noexcept {
    if (app.packageName.empty() || !app.isLaunchable) {
        return false;
    }
    const std::wstring iconsDir = GetIconsDir();
    const std::wstring lnkDir = GetShortcutsDir();
    if (iconsDir.empty() || lnkDir.empty()) {
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(iconsDir, ec);
    std::filesystem::create_directories(lnkDir, ec);

    const std::wstring wPkg = Utf8ToWideApps(app.packageName);
    const std::wstring wName = !app.displayName.empty() ? Utf8ToWideApps(app.displayName) : wPkg;
    const std::wstring safePkg = SanitizeFileName(wPkg);
    const std::wstring safeName = SanitizeFileName(wName);

    std::wstring iconPath;
    if (!app.iconPng.empty()) {
        const std::wstring candidate = (std::filesystem::path(iconsDir) / (safePkg + L".ico")).wstring();
        if (WritePngAsIco(candidate, app.iconPng)) {
            iconPath = candidate;
        }
    }

    const std::wstring targetExe = ResolveLaunchTargetExe();
    const std::wstring args = L"/launch wsa://" + wPkg;
    const std::wstring lnkPath = (std::filesystem::path(lnkDir) / (safeName + L".lnk")).wstring();

    // Remove previous shortcut if display name changed
    auto it = tracked_.find(app.packageName);
    if (it != tracked_.end() && !it->second.shortcutPath.empty() && it->second.shortcutPath != lnkPath) {
        std::filesystem::remove(it->second.shortcutPath, ec);
    }

    if (!CreateWindowsShortcut(lnkPath, targetExe, args, wName, iconPath, L"OpenWsa.App." + wPkg)) {
        return false;
    }

    TrackedShortcut ts{};
    ts.displayName = wName;
    ts.shortcutPath = lnkPath;
    ts.iconPath = iconPath;
    ts.versionName = app.versionName;
    tracked_[app.packageName] = std::move(ts);
    return true;
}

void AppsSyncHost::RemoveShortcutLocked(const std::string& packageName) noexcept {
    std::error_code ec;
    auto it = tracked_.find(packageName);
    if (it != tracked_.end()) {
        if (!it->second.shortcutPath.empty()) {
            std::filesystem::remove(it->second.shortcutPath, ec);
        }
        if (!it->second.iconPath.empty()) {
            std::filesystem::remove(it->second.iconPath, ec);
        }
        tracked_.erase(it);
    } else {
        const std::wstring iconsDir = GetIconsDir();
        if (!iconsDir.empty()) {
            const std::wstring safePkg = SanitizeFileName(Utf8ToWideApps(packageName));
            std::filesystem::remove(std::filesystem::path(iconsDir) / (safePkg + L".ico"), ec);
        }
    }
}

void AppsSyncHost::LoadIconHashesFromCacheLocked() noexcept {
    if (cacheHashesLoaded_) return;
    cacheHashesLoaded_ = true;
    const std::wstring cachePath = GetCacheJsonPath();
    if (cachePath.empty()) return;
    std::ifstream ifs(cachePath, std::ios::binary);
    if (!ifs.is_open()) return;
    const std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    size_t pos = 0;
    while ((pos = content.find("{\"package\":", pos)) != std::string::npos) {
        const size_t objEnd = content.find('}', pos);
        if (objEnd == std::string::npos) break;
        const std::string obj = content.substr(pos, objEnd - pos + 1);
        pos = objEnd + 1;
        auto extractField = [&obj](const char* key) -> std::string {
            const std::string needle = std::string("\"") + key + "\":\"";
            const size_t k = obj.find(needle);
            if (k == std::string::npos) return {};
            size_t p = k + needle.size() - 1;
            std::string val;
            if (ParseJsonStringAt(obj, p, val)) return val;
            return {};
        };
        const std::string pkg = extractField("package");
        const std::string ih = extractField("iconHash");
        if (!pkg.empty() && !ih.empty()) {
            cachedIconHashes_[pkg] = ih;
        }
    }
}

void AppsSyncHost::SaveCacheJsonLocked() const noexcept {
    const std::wstring cachePath = GetCacheJsonPath();
    if (cachePath.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(cachePath).parent_path(), ec);
    std::ofstream ofs(cachePath, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return;
    ofs << "{\n  \"apps\": [\n";
    size_t idx = 0;
    for (const auto& kv : tracked_) {
        ofs << "    {\"package\":\"" << JsonEscape(kv.first)
            << "\",\"name\":\"" << JsonEscape(WideToUtf8Apps(kv.second.displayName))
            << "\",\"version\":\"" << JsonEscape(kv.second.versionName)
            << "\",\"shortcut\":\"" << JsonEscape(WideToUtf8Apps(kv.second.shortcutPath))
            << "\",\"icon\":\"" << JsonEscape(WideToUtf8Apps(kv.second.iconPath))
            << "\",\"iconHash\":\"" << JsonEscape(kv.second.iconHash) << "\"}";
        if (++idx < tracked_.size()) ofs << ",";
        ofs << "\n";
    }
    ofs << "  ]\n}\n";
}

size_t AppsSyncHost::SyncFullList(const std::vector<HostAndroidApp>& apps, bool* outAnyIconChanged) noexcept {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::lock_guard lock(mutex_);
    LoadIconHashesFromCacheLocked();

    std::error_code ec;
    const std::wstring iconsDirW = GetIconsDir();
    const std::wstring lnkDirW = GetShortcutsDir();
    const std::wstring programsDirW = GetKnownFolderString(FOLDERID_Programs);
    if (!iconsDirW.empty()) std::filesystem::create_directories(iconsDirW, ec);
    if (!lnkDirW.empty()) std::filesystem::create_directories(lnkDirW, ec);

    std::unordered_set<std::wstring> activePkgsW;
    std::unordered_map<std::wstring, std::filesystem::path> desiredLnkByPkg;
    std::unordered_set<std::wstring> usedNamesLower;

    // 1. Create / update shortcuts and icons inside OpenWsaApps ONLY
    bool anyIconChanged = false;
    size_t iconsChangedCount = 0;
    bool anyShortcutChanged = false;
    size_t syncedCount = 0;
    const std::wstring targetExe = ResolveLaunchTargetExe();

    for (const auto& app : apps) {
        if (app.packageName.empty() || !app.isLaunchable) {
            continue;
        }
        const std::wstring wPkg = Utf8ToWideApps(app.packageName);
        const std::wstring wName = !app.displayName.empty() ? Utf8ToWideApps(app.displayName) : wPkg;
        const std::wstring safePkg = SanitizeFileName(wPkg);
        std::wstring safeName = SanitizeFileName(wName);
        std::wstring keyLower = safeName;
        for (auto& c : keyLower) c = static_cast<wchar_t>(towlower(c));
        if (!usedNamesLower.insert(keyLower).second) {
            safeName += L" (" + safePkg + L")";
        }
        activePkgsW.insert(safePkg);

        const std::filesystem::path icoPath = std::filesystem::path(iconsDirW) / (safePkg + L".ico");
        const std::filesystem::path lnkPath = std::filesystem::path(lnkDirW) / (safeName + L".lnk");
        desiredLnkByPkg[wPkg] = lnkPath;

        bool thisIconChanged = false;
        std::string curIconHash;
        if (!app.iconPng.empty()) {
            curIconHash = HashBytes64Hex(app.iconPng);
            // Compare raw Android PNG hash against cached raw hash (WIC re-encoding inside .ico
            // produces different compressed bytes than Android Bitmap.compress, so raw byte memcmp
            // against the .ico's 9th frame previously caused false-positive rewrites on EVERY sync!).
            bool hasMultiRes = false;
            if (std::ifstream prevIn(icoPath, std::ios::binary); prevIn) {
                std::vector<uint8_t> prevBytes((std::istreambuf_iterator<char>(prevIn)), std::istreambuf_iterator<char>());
                uint16_t prevCount = 0;
                std::vector<uint8_t> prevMaxPng;
                hasMultiRes = ExtractLastPngFromIco(prevBytes, prevCount, prevMaxPng) && prevCount >= 9;
            }
            const auto hashIt = cachedIconHashes_.find(app.packageName);
            const bool sameHash = hasMultiRes && hashIt != cachedIconHashes_.end() && hashIt->second == curIconHash;
            if (!sameHash) {
                if (WritePngAsIco(icoPath.wstring(), app.iconPng)) {
                    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, icoPath.c_str(), nullptr);
                    thisIconChanged = true;
                    anyIconChanged = true;
                    ++iconsChangedCount;
                }
            }
            cachedIconHashes_[app.packageName] = curIconHash;
        }

        const bool lnkExists = std::filesystem::exists(lnkPath, ec);
        const std::wstring icoStr = std::filesystem::exists(icoPath, ec) ? icoPath.wstring() : std::wstring{};
        if (!lnkExists || thisIconChanged) {
            if (CreateWindowsShortcut(lnkPath.wstring(), targetExe, L"/launch wsa://" + wPkg, wName, icoStr, L"OpenWsa.App." + wPkg)) {
                SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, lnkPath.c_str(), nullptr);
                anyShortcutChanged = true;
            }
        }

        TrackedShortcut ts{};
        ts.displayName = wName;
        ts.shortcutPath = lnkPath.wstring();
        ts.iconPath = icoStr;
        ts.versionName = app.versionName;
        ts.iconHash = curIconHash;
        tracked_[app.packageName] = std::move(ts);
        ++syncedCount;
    }

    // 2. Remove stale/uninstalled/renamed shortcuts on disk inside OpenWsaApps
    size_t removedCount = 0;
    if (!lnkDirW.empty() && std::filesystem::exists(lnkDirW, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(lnkDirW, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            if (_wcsicmp(entry.path().extension().c_str(), L".lnk") != 0) continue;
            const std::wstring pkg = ReadShortcutWsaPackage(entry.path());
            if (pkg.empty()) continue; // preserve non-wsa:// tools (e.g. OpenWsa Bootloader & Recovery.lnk)
            auto it = desiredLnkByPkg.find(pkg);
            if (it == desiredLnkByPkg.end() || _wcsicmp(entry.path().c_str(), it->second.c_str()) != 0) {
                std::filesystem::remove(entry.path(), ec);
                anyShortcutChanged = true;
                ++removedCount;
            }
        }
    }

    // 3. Remove stray wsa:// shortcuts outside OpenWsaApps (top-level Start Menu\Programs)
    if (!programsDirW.empty() && std::filesystem::exists(programsDirW, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(programsDirW, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            if (_wcsicmp(entry.path().extension().c_str(), L".lnk") != 0) continue;
            const std::wstring pkg = ReadShortcutWsaPackage(entry.path());
            if (!pkg.empty()) {
                std::filesystem::remove(entry.path(), ec);
                anyShortcutChanged = true;
                ++removedCount;
            }
        }
    }

    // 4. Remove orphaned .ico files for uninstalled apps
    if (!iconsDirW.empty() && std::filesystem::exists(iconsDirW, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(iconsDirW, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            if (_wcsicmp(entry.path().extension().c_str(), L".ico") != 0) continue;
            if (activePkgsW.find(entry.path().stem().wstring()) == activePkgsW.end()) {
                std::filesystem::remove(entry.path(), ec);
                anyIconChanged = true;
            }
        }
    }

    // Clean in-memory tracked_ map
    for (auto it = tracked_.begin(); it != tracked_.end();) {
        const std::wstring wPkg = Utf8ToWideApps(it->first);
        if (desiredLnkByPkg.find(wPkg) == desiredLnkByPkg.end()) {
            it = tracked_.erase(it);
        } else {
            ++it;
        }
    }

    SaveCacheJsonLocked();
    if (anyShortcutChanged) {
        if (!lnkDirW.empty()) SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, lnkDirW.c_str(), nullptr);
        if (!programsDirW.empty()) SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, programsDirW.c_str(), nullptr);
    }
    // NOTE: Intentionally do NOT call SHChangeNotify(SHCNE_ASSOCCHANGED) — that flushes Windows Explorer's
    // entire global icon cache and causes every desktop icon (including non-WSA apps) to blink/refresh!
    // Per-item SHCNE_UPDATEITEM above already refreshes the exact updated .ico/.lnk cleanly.
    if (outAnyIconChanged) {
        *outAnyIconChanged = anyIconChanged;
    }

    if (SUCCEEDED(coHr)) {
        CoUninitialize();
    }
    LogClientMessage(L"AppsSyncHost: synced %zu shortcuts in OpenWsaApps (removed=%zu, iconsChanged=%zu)",
        syncedCount, removedCount, iconsChangedCount);
    return syncedCount;
}

size_t AppsSyncHost::SyncFromWsaBridgeJson(const std::string& jsonArrayUtf8, bool* outAnyIconChanged) noexcept {
    if (jsonArrayUtf8.empty() || jsonArrayUtf8.front() != '[') {
        return 0;
    }

    // Persist authoritative LocalState\openwsa_apps_cache.json atomically so OpenWsaSettings offline list
    // stays 100% synchronized even when apps are installed/updated/uninstalled while OpenWsaSettings is closed.
    const std::filesystem::path pkgRootDir = openwsa::common::ResolvePackageRootDataDir();
    if (!pkgRootDir.empty()) {
        std::error_code ec;
        const std::filesystem::path lsCache = pkgRootDir / L"LocalState" / L"openwsa_apps_cache.json";
        std::filesystem::create_directories(lsCache.parent_path(), ec);
        std::filesystem::path tmp = lsCache;
        tmp += L".tmp";
        if (std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc); ofs) {
            ofs.write(jsonArrayUtf8.data(), static_cast<std::streamsize>(jsonArrayUtf8.size()));
            ofs.close();
            MoveFileExW(tmp.c_str(), lsCache.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        }
    }

    // Parse JSON array of {"pkg":"...","label":"...","ver":"...","bytes":...,"system":...,"icon":"..."}
    std::vector<HostAndroidApp> apps;
    size_t i = 0;
    const size_t n = jsonArrayUtf8.size();
    while (i < n) {
        while (i < n && jsonArrayUtf8[i] != '{') ++i;
        if (i >= n) break;
        ++i; // skip '{'

        HostAndroidApp app{};
        app.isLaunchable = true;
        while (i < n) {
            while (i < n && (jsonArrayUtf8[i] == ' ' || jsonArrayUtf8[i] == '\t' || jsonArrayUtf8[i] == '\r' || jsonArrayUtf8[i] == '\n' || jsonArrayUtf8[i] == ',')) ++i;
            if (i >= n || jsonArrayUtf8[i] == '}') {
                if (i < n) ++i;
                break;
            }
            std::string key;
            if (!ParseJsonStringAt(jsonArrayUtf8, i, key)) break;
            while (i < n && (jsonArrayUtf8[i] == ' ' || jsonArrayUtf8[i] == ':')) ++i;
            if (i >= n) break;
            if (jsonArrayUtf8[i] == '"') {
                std::string val;
                if (!ParseJsonStringAt(jsonArrayUtf8, i, val)) break;
                if (key == "pkg") app.packageName = std::move(val);
                else if (key == "label") app.displayName = std::move(val);
                else if (key == "ver") app.versionName = std::move(val);
                else if (key == "icon" && !val.empty()) app.iconPng = DecodeBase64Simple(val);
            } else {
                // number or boolean
                while (i < n && jsonArrayUtf8[i] != ',' && jsonArrayUtf8[i] != '}') ++i;
            }
        }
        if (!app.packageName.empty()) {
            apps.push_back(std::move(app));
        }
    }

    if (apps.empty()) {
        return 0;
    }
    return SyncFullList(apps, outAnyIconChanged);
}

bool AppsSyncHost::ApplyStatusChange(const HostAndroidApp& app, uint32_t action) noexcept {
    if (app.packageName.empty()) {
        return false;
    }
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::lock_guard lock(mutex_);
    bool ok = false;
    if (action == 1) { // REMOVED
        RemoveShortcutLocked(app.packageName);
        ok = true;
        LogClientMessage(L"AppsSyncHost: removed shortcut for '%hs'", app.packageName.c_str());
    } else if (app.isLaunchable) { // ADDED(0) or REPLACED(2)
        ok = CreateOrUpdateShortcutLocked(app);
        LogClientMessage(L"AppsSyncHost: updated shortcut for '%hs' ('%hs') ok=%d",
            app.packageName.c_str(), app.displayName.c_str(), ok ? 1 : 0);
    }
    SaveCacheJsonLocked();
    if (SUCCEEDED(coHr)) {
        CoUninitialize();
    }
    return ok;
}

bool AppsSyncHost::SelfTest() noexcept {
    if (SanitizeFileName(L"  My:App/Test*1?. ") != L"My_App_Test_1_") {
        return false;
    }
    // Minimal valid PNG header (24 bytes with 48x48 IHDR) -> ICO wrapper verification
    std::vector<uint8_t> fakePng = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
        0x00, 0x00, 0x00, 0x0D, 'I',  'H',  'D',  'R',
        0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x30,
        0x08, 0x06, 0x00, 0x00, 0x00
    };
    wchar_t tmpDir[MAX_PATH]{};
    if (GetTempPathW(MAX_PATH, tmpDir) == 0) {
        return false;
    }
    const std::wstring testIco = std::wstring(tmpDir) + L"openwsa_selftest_icon.ico";
    const bool wrote = WritePngAsIco(testIco, fakePng);
    std::error_code ec;
    const auto sz = std::filesystem::file_size(testIco, ec);
    std::filesystem::remove(testIco, ec);
    return wrote && !ec && sz == 22u + fakePng.size();
}

} // namespace openwsa::client
