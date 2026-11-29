#include "pch.h"
#include "../Common/OpenWsaI18n.h"
#include "WsaAppsStore.h"
#include "WsaSettingsStore.h"

#include <shlobj.h>
#include <objbase.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shobjidl.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Management.Core.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Storage.h>

#pragma comment(lib, "propsys.lib")
#pragma comment(lib, "shell32.lib")

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <unordered_set>

using namespace winrt;
using namespace winrt::Windows::Data::Json;
using namespace winrt::Windows::Management::Core;
using namespace winrt::Windows::Security::Cryptography;

namespace OpenWsaSettings::Backend
{
    namespace
    {
        constexpr wchar_t const* kCacheFileName = L"openwsa_apps_cache.json";

        std::string ReadAllBytes(std::filesystem::path const& path)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in) return {};
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }

        std::string ReadJsonUtf8(std::filesystem::path const& path)
        {
            std::string raw = ReadAllBytes(path);
            if (raw.empty()) return {};
            // Strip optional UTF-8 BOM
            if (raw.size() >= 3 &&
                static_cast<unsigned char>(raw[0]) == 0xEF &&
                static_cast<unsigned char>(raw[1]) == 0xBB &&
                static_cast<unsigned char>(raw[2]) == 0xBF)
            {
                raw.erase(0, 3);
            }
            // Guard against NTFS power-loss zero-filled files
            if (raw.empty() || raw[0] == '\0')
                return {};
            return raw;
        }

        bool WriteAllBytesAtomic(std::filesystem::path const& path, std::string const& data)
        {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
            auto tmp = path;
            tmp += L".tmp";

            HANDLE hFile = CreateFileW(
                tmp.c_str(),
                GENERIC_WRITE,
                0,
                nullptr,
                CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
            if (hFile == INVALID_HANDLE_VALUE)
                return false;

            bool writeOk = true;
            size_t writtenTotal = 0;
            while (writtenTotal < data.size())
            {
                const DWORD chunk = static_cast<DWORD>(std::min<size_t>(data.size() - writtenTotal, 1024u * 1024u));
                DWORD written = 0;
                if (!WriteFile(hFile, data.data() + writtenTotal, chunk, &written, nullptr) || written == 0)
                {
                    writeOk = false;
                    break;
                }
                writtenTotal += written;
            }

            // Flush data blocks to stable storage BEFORE atomic rename so sudden power loss
            // cannot produce NTFS zero-filled files!
            if (writeOk)
                FlushFileBuffers(hFile);
            CloseHandle(hFile);

            if (!writeOk)
            {
                DeleteFileW(tmp.c_str());
                return false;
            }
            return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        }

        std::wstring EncodePngFileToBase64(std::filesystem::path const& pngPath)
        {
            std::string raw = ReadAllBytes(pngPath);
            if (raw.empty()) return L"";
            try
            {
                auto arr = array_view<uint8_t const>(
                    reinterpret_cast<uint8_t const*>(raw.data()),
                    reinterpret_cast<uint8_t const*>(raw.data() + raw.size()));
                auto buf = CryptographicBuffer::CreateFromByteArray(arr);
                return std::wstring{ CryptographicBuffer::EncodeToBase64String(buf).c_str() };
            }
            catch (...)
            {
                return L"";
            }
        }

        // AppsSyncHost stores Vista+ ICO files wrapping raw PNG bytes at offset 22.
        std::wstring EncodeOpenWsaIcoPngToBase64(std::filesystem::path const& icoPath)
        {
            std::string raw = ReadAllBytes(icoPath);
            if (raw.size() <= 30) return L"";
            static constexpr unsigned char kPngSig[8] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
            if (std::memcmp(raw.data() + 22, kPngSig, sizeof(kPngSig)) != 0)
                return L"";
            try
            {
                auto arr = array_view<uint8_t const>(
                    reinterpret_cast<uint8_t const*>(raw.data() + 22),
                    reinterpret_cast<uint8_t const*>(raw.data() + raw.size()));
                auto buf = CryptographicBuffer::CreateFromByteArray(arr);
                return std::wstring{ CryptographicBuffer::EncodeToBase64String(buf).c_str() };
            }
            catch (...)
            {
                return L"";
            }
        }

        std::filesystem::path GetOpenWsaIconsDir()
        {
            wchar_t localAppData[MAX_PATH]{};
            DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
            if (n == 0 || n >= MAX_PATH) return {};
            return std::filesystem::path(localAppData) / L"OpenWsa" / L"AppIcons";
        }

        bool SaveBase64PngAsIco(std::filesystem::path const& icoPath, std::wstring const& base64Png)
        {
            if (icoPath.empty() || base64Png.empty()) return false;
            try
            {
                auto buf = CryptographicBuffer::DecodeFromBase64String(hstring{ base64Png });
                com_array<uint8_t> bytes;
                CryptographicBuffer::CopyToByteArray(buf, bytes);
                static constexpr unsigned char kPngSig[8] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
                if (bytes.size() < 24 || bytes.size() > 8u * 1024u * 1024u ||
                    std::memcmp(bytes.data(), kPngSig, sizeof(kPngSig)) != 0 ||
                    std::memcmp(bytes.data() + 12, "IHDR", 4) != 0)
                {
                    return false;
                }
                const uint32_t w = (static_cast<uint32_t>(bytes[16]) << 24) |
                                   (static_cast<uint32_t>(bytes[17]) << 16) |
                                   (static_cast<uint32_t>(bytes[18]) << 8) |
                                   static_cast<uint32_t>(bytes[19]);
                const uint32_t h = (static_cast<uint32_t>(bytes[20]) << 24) |
                                   (static_cast<uint32_t>(bytes[21]) << 16) |
                                   (static_cast<uint32_t>(bytes[22]) << 8) |
                                   static_cast<uint32_t>(bytes[23]);
                if (w == 0 || h == 0) return false;

                unsigned char hdr[22]{};
                hdr[2] = 1; // ICON
                hdr[4] = 1; // 1 image
                hdr[6] = (w >= 256u) ? 0u : static_cast<unsigned char>(w);
                hdr[7] = (h >= 256u) ? 0u : static_cast<unsigned char>(h);
                hdr[10] = 1; // planes
                hdr[12] = 32; // bpp
                const uint32_t sz = static_cast<uint32_t>(bytes.size());
                hdr[14] = static_cast<unsigned char>(sz & 0xFFu);
                hdr[15] = static_cast<unsigned char>((sz >> 8) & 0xFFu);
                hdr[16] = static_cast<unsigned char>((sz >> 16) & 0xFFu);
                hdr[17] = static_cast<unsigned char>((sz >> 24) & 0xFFu);
                hdr[18] = 22; // image offset

                std::string icoData;
                icoData.reserve(22 + bytes.size());
                icoData.append(reinterpret_cast<char const*>(hdr), 22);
                icoData.append(reinterpret_cast<char const*>(bytes.data()), bytes.size());

                // Never downgrade an existing multi-res (>=9 frame) .ico created by OpenWsaDeviceHost's
                // AppsSyncHost back to a 1-frame ICO — doing so causes a continuous ping-pong rewrite loop
                // where AppsSyncHost re-encodes all 9-frame icons and forces DisplayHost window icon refreshes.
                std::string prev = ReadAllBytes(icoPath);
                if (prev.size() >= 22)
                {
                    const uint16_t prevType = static_cast<uint16_t>(static_cast<unsigned char>(prev[2])) |
                                              (static_cast<uint16_t>(static_cast<unsigned char>(prev[3])) << 8);
                    const uint16_t prevCount = static_cast<uint16_t>(static_cast<unsigned char>(prev[4])) |
                                               (static_cast<uint16_t>(static_cast<unsigned char>(prev[5])) << 8);
                    if (prevType == 1 && prevCount >= 9)
                        return false;
                }
                if (prev == icoData) return false;
                return WriteAllBytesAtomic(icoPath, icoData);
            }
            catch (...) { return false; }
        }

        std::wstring SanitizeShortcutName(std::wstring const& raw)
        {
            std::wstring out;
            out.reserve(raw.size());
            for (wchar_t ch : raw)
            {
                if (ch < 0x20 || ch == L'<' || ch == L'>' || ch == L':' || ch == L'"' ||
                    ch == L'/' || ch == L'\\' || ch == L'|' || ch == L'?' || ch == L'*')
                    out.push_back(L'_');
                else
                    out.push_back(ch);
            }
            while (!out.empty() && (out.back() == L' ' || out.back() == L'.')) out.pop_back();
            while (!out.empty() && out.front() == L' ') out.erase(out.begin());
            if (out.empty()) out = L"AndroidApp";
            if (out.size() > 80) out.resize(80);
            return out;
        }

        std::wstring ResolveWsaClientLaunchExe()
        {
            wchar_t localAppData[MAX_PATH]{};
            DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
            if (n > 0 && n < MAX_PATH)
            {
                auto alias = std::filesystem::path(localAppData) / L"Microsoft" / L"WindowsApps" / L"WsaClient.exe";
                if (GetFileAttributesW(alias.c_str()) != INVALID_FILE_ATTRIBUTES)
                    return alias.wstring();
            }
            // Portable install fallback: resolve relative to current executable directory
            // (supports both <InstallRoot>\OpenWsaSettings.exe and <InstallRoot>\OpenWsaSettings\OpenWsaSettings.exe).
            wchar_t modPath[MAX_PATH]{};
            DWORD mn = GetModuleFileNameW(nullptr, modPath, MAX_PATH);
            if (mn > 0 && mn < MAX_PATH)
            {
                std::error_code ec;
                auto dir = std::filesystem::path(modPath).parent_path();
                auto cand1 = dir / L"WsaClient" / L"WsaClient.exe";
                if (std::filesystem::exists(cand1, ec))
                    return cand1.wstring();
                if (dir.has_parent_path())
                {
                    auto cand2 = dir.parent_path() / L"WsaClient" / L"WsaClient.exe";
                    if (std::filesystem::exists(cand2, ec))
                        return cand2.wstring();
                }
            }
            return L"WsaClient\\WsaClient.exe";
        }

        bool WriteAppShortcutWithAumid(
            std::filesystem::path const& lnkPath,
            std::wstring const& targetExe,
            std::wstring const& pkg,
            std::wstring const& label,
            std::filesystem::path const& icoPath)
        {
            IShellLinkW* link = nullptr;
            if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || !link)
                return false;

            link->SetPath(targetExe.c_str());
            std::wstring args = L"/launch wsa://" + pkg;
            link->SetArguments(args.c_str());
            link->SetDescription(label.c_str());
            if (!icoPath.empty())
                link->SetIconLocation(icoPath.c_str(), 0);

            IPropertyStore* ps = nullptr;
            if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&ps))) && ps)
            {
                std::wstring aumid = L"OpenWsa.App." + pkg;
                PROPVARIANT pv{};
                if (SUCCEEDED(InitPropVariantFromString(aumid.c_str(), &pv)))
                {
                    ps->SetValue(PKEY_AppUserModel_ID, pv);
                    PropVariantClear(&pv);
                }
                ps->Commit();
                ps->Release();
            }

            IPersistFile* pf = nullptr;
            bool ok = false;
            if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf))) && pf)
            {
                ok = SUCCEEDED(pf->Save(lnkPath.c_str(), TRUE));
                pf->Release();
            }
            link->Release();
            return ok;
        }

        // Keeps Start Menu\Programs\OpenWsaApps strictly synchronized with live Android 15 apps:
        // - All Android app shortcuts live ONLY in OpenWsaApps (stray top-level wsa:// .lnk removed).
        // - Uninstalled apps have their .lnk & .ico immediately deleted.
        // - Renamed or icon-updated apps have their .lnk & .ico updated and Shell notified.
        void SyncStartMenuOpenWsaApps(
            std::vector<InstalledAppInfo> const& apps,
            std::filesystem::path const& iconsDir,
            bool anyIconChanged)
        {
            wchar_t appData[MAX_PATH]{};
            DWORD n = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
            if (n == 0 || n >= MAX_PATH) return;

            std::error_code ec;
            auto programsDir = std::filesystem::path(appData) / L"Microsoft" / L"Windows" / L"Start Menu" / L"Programs";
            auto openWsaAppsDir = programsDir / L"OpenWsaApps";
            std::filesystem::create_directories(openWsaAppsDir, ec);

            HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            bool needUninit = SUCCEEDED(hrCo);

            auto readLnkPkg = [](std::filesystem::path const& lnkPath) -> std::wstring
            {
                IShellLinkW* psl = nullptr;
                if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&psl))) || !psl)
                    return {};
                IPersistFile* ppf = nullptr;
                std::wstring pkg;
                if (SUCCEEDED(psl->QueryInterface(IID_PPV_ARGS(&ppf))) && ppf)
                {
                    if (SUCCEEDED(ppf->Load(lnkPath.c_str(), STGM_READ)))
                    {
                        wchar_t args[1024]{};
                        psl->GetArguments(args, 1024);
                        std::wstring argsStr(args);
                        if (argsStr.find(L"wsa://") != std::wstring::npos || argsStr.find(L"WSA://") != std::wstring::npos)
                        {
                            // Extract package
                            std::wstring lower = argsStr;
                            for (auto& c : lower) c = static_cast<wchar_t>(towlower(c));
                            auto pos = lower.find(L"wsa://");
                            if (pos != std::wstring::npos)
                            {
                                pkg = argsStr.substr(pos + 6);
                                while (!pkg.empty() && (pkg.back() == L'"' || pkg.back() == L' ' || pkg.back() == L'/'))
                                    pkg.pop_back();
                            }
                        }
                    }
                    ppf->Release();
                }
                psl->Release();
                return pkg;
            };

            bool anyShortcutChanged = false;
            std::unordered_set<std::wstring> activePkgs;
            std::unordered_map<std::wstring, std::filesystem::path> desiredLnkByPkg;

            const std::wstring targetExe = ResolveWsaClientLaunchExe();
            std::unordered_set<std::wstring> usedNamesLower;

            for (auto const& a : apps)
            {
                if (a.packageName.empty()) continue;
                activePkgs.insert(a.packageName);

                std::wstring baseName = SanitizeShortcutName(!a.label.empty() ? a.label : a.packageName);
                std::wstring keyLower = baseName;
                for (auto& c : keyLower) c = static_cast<wchar_t>(towlower(c));
                if (!usedNamesLower.insert(keyLower).second)
                {
                    baseName += L" (" + SanitizeShortcutName(a.packageName) + L")";
                }
                desiredLnkByPkg[a.packageName] = openWsaAppsDir / (baseName + L".lnk");
            }

            // 1. Clean stray top-level wsa:// shortcuts outside OpenWsaApps (keep non-WSA shortcuts untouched)
            if (std::filesystem::exists(programsDir, ec))
            {
                for (auto const& entry : std::filesystem::directory_iterator(programsDir, ec))
                {
                    if (!entry.is_regular_file(ec)) continue;
                    if (_wcsicmp(entry.path().extension().c_str(), L".lnk") != 0) continue;
                    std::wstring pkg = readLnkPkg(entry.path());
                    if (!pkg.empty())
                    {
                        std::filesystem::remove(entry.path(), ec);
                        anyShortcutChanged = true;
                    }
                }
            }

            // 2. Scan OpenWsaApps: delete shortcuts for uninstalled apps OR renamed apps
            if (std::filesystem::exists(openWsaAppsDir, ec))
            {
                for (auto const& entry : std::filesystem::directory_iterator(openWsaAppsDir, ec))
                {
                    if (!entry.is_regular_file(ec)) continue;
                    if (_wcsicmp(entry.path().extension().c_str(), L".lnk") != 0) continue;
                    std::wstring pkg = readLnkPkg(entry.path());
                    if (pkg.empty()) continue; // preserve non-wsa:// tools like OpenWsa Bootloader & Recovery.lnk
                    auto it = desiredLnkByPkg.find(pkg);
                    if (it == desiredLnkByPkg.end() ||
                        _wcsicmp(entry.path().c_str(), it->second.c_str()) != 0)
                    {
                        std::filesystem::remove(entry.path(), ec);
                        anyShortcutChanged = true;
                    }
                }
            }

            // 3. Delete orphaned .ico files for uninstalled apps
            if (!iconsDir.empty() && std::filesystem::exists(iconsDir, ec))
            {
                for (auto const& entry : std::filesystem::directory_iterator(iconsDir, ec))
                {
                    if (!entry.is_regular_file(ec)) continue;
                    if (_wcsicmp(entry.path().extension().c_str(), L".ico") != 0) continue;
                    std::wstring stem = entry.path().stem().wstring();
                    if (activePkgs.find(stem) == activePkgs.end())
                    {
                        std::filesystem::remove(entry.path(), ec);
                        anyIconChanged = true;
                    }
                }
            }

            // 4. Create or refresh every active app shortcut inside OpenWsaApps
            for (auto const& a : apps)
            {
                if (a.packageName.empty()) continue;
                auto it = desiredLnkByPkg.find(a.packageName);
                if (it == desiredLnkByPkg.end()) continue;
                auto icoPath = iconsDir.empty() ? std::filesystem::path{} : (iconsDir / (a.packageName + L".ico"));
                if (!std::filesystem::exists(icoPath, ec)) icoPath.clear();
                bool exists = std::filesystem::exists(it->second, ec);
                if (!exists || anyIconChanged)
                {
                    if (!icoPath.empty())
                    {
                        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, icoPath.c_str(), nullptr);
                    }
                    if (WriteAppShortcutWithAumid(it->second, targetExe, a.packageName, !a.label.empty() ? a.label : a.packageName, icoPath))
                    {
                        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, it->second.c_str(), nullptr);
                        anyShortcutChanged = true;
                    }
                }
            }

            if (anyShortcutChanged)
            {
                SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, openWsaAppsDir.c_str(), nullptr);
                SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, programsDir.c_str(), nullptr);
            }
            // NOTE: Never call SHChangeNotify(SHCNE_ASSOCCHANGED) here — flushing Windows Explorer's
            // global icon cache repeatedly causes blank desktop icons and iconcache_48.db bloat/corruption.
            // Targeted SHCNE_UPDATEITEM + SHCNE_UPDATEDIR above already refreshes updated shortcuts cleanly.

            if (needUninit) CoUninitialize();
        }

        std::wstring ExtractPkgFromWsaArgs(std::wstring const& args)
        {
            std::wstring lower = args;
            for (auto& c : lower) c = static_cast<wchar_t>(towlower(c));
            auto pos = lower.find(L"wsa://");
            if (pos == std::wstring::npos) return L"";
            std::wstring pkg = args.substr(pos + 6);
            while (!pkg.empty() && (pkg.back() == L'"' || pkg.back() == L' ' || pkg.back() == L'/'))
                pkg.pop_back();
            return pkg;
        }

        // Scans %APPDATA%\Microsoft\Windows\Start Menu\Programs\ and its OpenWSA Apps subfolder
        // for WsaClient /launch wsa://<pkg> shortcuts.
        std::unordered_map<std::wstring, std::wstring> ScanStartMenuWsaShortcuts()
        {
            std::unordered_map<std::wstring, std::wstring> result;
            wchar_t progDir[MAX_PATH]{};
            if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, SHGFP_TYPE_CURRENT, progDir)))
                return result;

            bool needUninit = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));

            winrt::com_ptr<IShellLinkW> shellLink;
            if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(shellLink.put()))) && shellLink)
            {
                auto persist = shellLink.try_as<IPersistFile>();
                std::filesystem::path baseDir(progDir);
                std::filesystem::path dirsToScan[] = {
                    baseDir / L"OpenWsaApps",
                };
                for (auto const& scanDir : dirsToScan)
                {
                    std::error_code ec;
                    if (!std::filesystem::exists(scanDir, ec)) continue;
                    for (auto const& entry : std::filesystem::directory_iterator(scanDir, ec))
                    {
                        if (!entry.is_regular_file()) continue;
                        auto ext = entry.path().extension().wstring();
                        if (_wcsicmp(ext.c_str(), L".lnk") != 0) continue;

                        if (!persist || FAILED(persist->Load(entry.path().c_str(), STGM_READ)))
                            continue;

                        wchar_t target[MAX_PATH]{};
                        wchar_t args[1024]{};
                        shellLink->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH);
                        shellLink->GetArguments(args, 1024);

                        std::wstring targetStr(target);
                        std::wstring argsStr(args);
                        if (targetStr.find(L"WsaClient") == std::wstring::npos &&
                            argsStr.find(L"wsa://") == std::wstring::npos)
                        {
                            continue;
                        }

                        std::wstring pkg = ExtractPkgFromWsaArgs(argsStr);
                        if (!pkg.empty())
                        {
                            // Prefer OpenWSA Apps subfolder labels when present
                            result[pkg] = entry.path().stem().wstring();
                        }
                    }
                }
            }

            if (needUninit) CoUninitialize();
            return result;
        }
    }

    std::wstring WsaAppsStore::GetLocalStatePath()
    {
        try
        {
            auto appData = ApplicationDataManager::CreateForPackageFamily(WsaSettingsStore::ActivePackageFamilyName());
            if (appData && appData.LocalFolder())
                return std::wstring{ appData.LocalFolder().Path().c_str() };
        }
        catch (...) {}

        wchar_t localAppData[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
        if (n > 0 && n < MAX_PATH)
        {
            auto fallback = std::filesystem::path(localAppData) / L"Packages" /
                            WsaSettingsStore::ActivePackageFamilyName() / L"LocalState";
            if (std::filesystem::exists(fallback))
                return fallback.wstring();
        }

        try
        {
            return std::wstring{ winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path().c_str() };
        }
        catch (...) {}
        return L"";
    }

    bool WsaAppsStore::SaveCache(std::vector<InstalledAppInfo> const& apps)
    {
        std::wstring dir = GetLocalStatePath();
        if (dir.empty()) return false;

        std::unordered_map<std::wstring, std::wstring> existingIcons;
        {
            bool needExistingIcons = false;
            for (auto const& a : apps)
            {
                if (a.iconBase64.empty())
                {
                    needExistingIcons = true;
                    break;
                }
            }
            if (needExistingIcons)
            {
                std::string raw = ReadJsonUtf8(std::filesystem::path(dir) / kCacheFileName);
                if (raw.empty())
                    raw = ReadJsonUtf8(std::filesystem::path(dir) / (std::wstring(kCacheFileName) + L".bak"));
                if (!raw.empty())
                {
                    try
                    {
                        JsonArray prevArr = JsonArray::Parse(winrt::to_hstring(raw));
                        for (uint32_t i = 0; i < prevArr.Size(); ++i)
                        {
                            auto obj = prevArr.GetObjectAt(i);
                            std::wstring pkg = obj.GetNamedString(L"pkg", L"").c_str();
                            std::wstring icon = obj.GetNamedString(L"icon", L"").c_str();
                            if (!pkg.empty() && !icon.empty())
                                existingIcons[pkg] = std::move(icon);
                        }
                    }
                    catch (...) {}
                }
            }
        }

        if (apps.empty())
            return false;

        try
        {
            auto iconsDir = GetOpenWsaIconsDir();
            bool anyIconChanged = false;
            JsonArray arr;
            for (auto const& a : apps)
            {
                JsonObject obj;
                obj.Insert(L"pkg", JsonValue::CreateStringValue(hstring{ a.packageName }));
                obj.Insert(L"label", JsonValue::CreateStringValue(hstring{ a.label }));
                obj.Insert(L"ver", JsonValue::CreateStringValue(hstring{ a.version }));
                obj.Insert(L"bytes", JsonValue::CreateNumberValue(static_cast<double>(a.sizeBytes)));
                obj.Insert(L"system", JsonValue::CreateBooleanValue(a.isSystem));
                std::wstring iconToSave = a.iconBase64;
                if (iconToSave.empty())
                {
                    if (auto it = existingIcons.find(a.packageName); it != existingIcons.end())
                        iconToSave = it->second;
                }
                if (!iconsDir.empty() && !iconToSave.empty() && !a.packageName.empty())
                {
                    if (SaveBase64PngAsIco(iconsDir / (a.packageName + L".ico"), iconToSave))
                        anyIconChanged = true;
                }
                obj.Insert(L"icon", JsonValue::CreateStringValue(hstring{ iconToSave }));
                arr.Append(obj);
            }
            std::string jsonUtf8 = winrt::to_string(arr.Stringify());
            auto primaryPath = std::filesystem::path(dir) / kCacheFileName;
            auto backupPath = std::filesystem::path(dir) / (std::wstring(kCacheFileName) + L".bak");
            bool saved = WriteAllBytesAtomic(primaryPath, jsonUtf8);
            if (saved)
            {
                // Maintain a crash-safe backup copy so sudden power loss never leaves offline cache empty.
                WriteAllBytesAtomic(backupPath, jsonUtf8);
            }
            SyncStartMenuOpenWsaApps(apps, iconsDir, anyIconChanged);
            return saved;
        }
        catch (...)
        {
            return false;
        }
    }

    std::vector<InstalledAppInfo> WsaAppsStore::LoadOfflineMerged()
    {
        std::unordered_map<std::wstring, InstalledAppInfo> byPkg;
        std::wstring localStateDir = GetLocalStatePath();

        // 1. Load persisted cache written during online sessions (with automatic .bak fallback if power-loss corrupted).
        if (!localStateDir.empty())
        {
            auto tryLoadCacheFile = [&](std::filesystem::path const& cachePath) -> bool
            {
                std::string raw = ReadJsonUtf8(cachePath);
                if (raw.empty()) return false;
                try
                {
                    JsonArray arr = JsonArray::Parse(winrt::to_hstring(raw));
                    for (uint32_t i = 0; i < arr.Size(); ++i)
                    {
                        auto obj = arr.GetObjectAt(i);
                        InstalledAppInfo info{};
                        info.packageName = obj.GetNamedString(L"pkg", L"").c_str();
                        info.label = obj.GetNamedString(L"label", L"").c_str();
                        info.version = obj.GetNamedString(L"ver", L"").c_str();
                        info.sizeBytes = static_cast<uint64_t>(obj.GetNamedNumber(L"bytes", 0.0));
                        info.isSystem = obj.GetNamedBoolean(L"system", false);
                        info.iconBase64 = obj.GetNamedString(L"icon", L"").c_str();
                        if (!info.packageName.empty())
                            byPkg[info.packageName] = std::move(info);
                    }
                    return !byPkg.empty();
                }
                catch (...)
                {
                    return false;
                }
            };

            if (!tryLoadCacheFile(std::filesystem::path(localStateDir) / kCacheFileName))
            {
                tryLoadCacheFile(std::filesystem::path(localStateDir) / (std::wstring(kCacheFileName) + L".bak"));
            }
        }

        // 2. When openwsa_apps_cache.json already holds an authoritative online Android 15 snapshot,
        //    NEVER prune it against legacy Start Menu .lnk shortcuts (otherwise shutting down OpenWsa
        //    reverts the app list back to old shortcuts). Only backfill missing icons from disk, or
        //    fall back to Start Menu shortcuts if no cache exists yet.
        auto openWsaIconsDir = GetOpenWsaIconsDir();
        auto backfillIcon = [&](std::wstring const& pkg, InstalledAppInfo& entry)
        {
            if (entry.iconBase64.empty() && !openWsaIconsDir.empty())
                entry.iconBase64 = EncodeOpenWsaIcoPngToBase64(openWsaIconsDir / (pkg + L".ico"));
            if (entry.iconBase64.empty() && !localStateDir.empty())
                entry.iconBase64 = EncodePngFileToBase64(std::filesystem::path(localStateDir) / (pkg + L".png"));
            if (entry.iconBase64.empty() && !localStateDir.empty())
                entry.iconBase64 = EncodeOpenWsaIcoPngToBase64(std::filesystem::path(localStateDir) / (pkg + L".ico"));
        };

        if (!byPkg.empty())
        {
            for (auto& [pkg, entry] : byPkg)
                backfillIcon(pkg, entry);
        }
        else
        {
            auto startShortcuts = ScanStartMenuWsaShortcuts();
            for (auto const& [pkg, label] : startShortcuts)
            {
                auto& entry = byPkg[pkg];
                if (entry.packageName.empty())
                    entry.packageName = pkg;
                if (entry.label.empty())
                    entry.label = label;
                backfillIcon(pkg, entry);
            }
        }

        std::vector<InstalledAppInfo> out;
        out.reserve(byPkg.size());
        for (auto& [pkg, info] : byPkg)
            out.push_back(std::move(info));

        std::sort(out.begin(), out.end(), [](InstalledAppInfo const& a, InstalledAppInfo const& b)
        {
            return _wcsicmp(a.label.c_str(), b.label.c_str()) < 0;
        });
        return out;
    }

    std::wstring WsaAppsStore::StageDragShortcutForApp(InstalledAppInfo const& app)
    {
        if (app.packageName.empty())
            return L"";

        wchar_t localAppData[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
        if (n == 0 || n >= MAX_PATH)
            return L"";

        std::error_code ec;
        auto iconsDir = GetOpenWsaIconsDir();
        auto dragDir = std::filesystem::path(localAppData) / L"OpenWsa" / L"DragShortcuts";
        std::filesystem::create_directories(iconsDir, ec);
        std::filesystem::create_directories(dragDir, ec);

        auto icoPath = iconsDir / (app.packageName + L".ico");
        if (!app.iconBase64.empty() && !std::filesystem::exists(icoPath, ec))
        {
            SaveBase64PngAsIco(icoPath, app.iconBase64);
        }
        if (!std::filesystem::exists(icoPath, ec))
            icoPath.clear();

        const std::wstring displayLabel = app.label.empty() ? app.packageName : app.label;
        auto lnkPath = dragDir / (SanitizeShortcutName(displayLabel) + L".lnk");

        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool ok = WriteAppShortcutWithAumid(
            lnkPath,
            ResolveWsaClientLaunchExe(),
            app.packageName,
            displayLabel,
            icoPath);
        if (SUCCEEDED(hrCo))
            CoUninitialize();

        return ok ? lnkPath.wstring() : L"";
    }

    bool WsaAppsStore::CreateDesktopShortcutForApp(InstalledAppInfo const& app)
    {
        if (app.packageName.empty())
            return false;

        PWSTR desktopRaw = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktopRaw)) || !desktopRaw)
            return false;
        std::filesystem::path desktopDir(desktopRaw);
        CoTaskMemFree(desktopRaw);

        std::error_code ec;
        auto iconsDir = GetOpenWsaIconsDir();
        std::filesystem::create_directories(iconsDir, ec);
        auto icoPath = iconsDir / (app.packageName + L".ico");
        if (!app.iconBase64.empty() && !std::filesystem::exists(icoPath, ec))
        {
            SaveBase64PngAsIco(icoPath, app.iconBase64);
        }
        if (!std::filesystem::exists(icoPath, ec))
            icoPath.clear();

        const std::wstring displayLabel = app.label.empty() ? app.packageName : app.label;
        auto lnkPath = desktopDir / (SanitizeShortcutName(displayLabel) + L".lnk");

        HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool ok = WriteAppShortcutWithAumid(
            lnkPath,
            ResolveWsaClientLaunchExe(),
            app.packageName,
            displayLabel,
            icoPath);
        if (SUCCEEDED(hrCo))
            CoUninitialize();

        if (ok)
        {
            SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, lnkPath.c_str(), nullptr);
        }
        return ok;
    }

    std::vector<std::wstring> WsaAppsStore::LoadWidgetOrder()
    {
        std::vector<std::wstring> order;
        wchar_t localAppData[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return order;

        auto path = std::filesystem::path(localAppData) / L"OpenWsa" / L"widget_order.json";
        std::string raw = ReadJsonUtf8(path);
        if (raw.empty()) return order;

        try
        {
            JsonArray arr = JsonArray::Parse(winrt::to_hstring(raw));
            order.reserve(arr.Size());
            for (uint32_t i = 0; i < arr.Size(); ++i)
            {
                std::wstring pkg = arr.GetStringAt(i).c_str();
                if (!pkg.empty())
                    order.push_back(std::move(pkg));
            }
        }
        catch (...) {}
        return order;
    }

    bool WsaAppsStore::SaveWidgetOrder(std::vector<std::wstring> const& orderedPackages)
    {
        wchar_t localAppData[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return false;

        try
        {
            JsonArray arr;
            for (auto const& pkg : orderedPackages)
            {
                if (!pkg.empty())
                    arr.Append(JsonValue::CreateStringValue(winrt::hstring{ pkg }));
            }
            auto path = std::filesystem::path(localAppData) / L"OpenWsa" / L"widget_order.json";
            return WriteAllBytesAtomic(path, winrt::to_string(arr.Stringify()));
        }
        catch (...) { return false; }
    }

    std::vector<PendingApkEntry> WsaAppsStore::LoadPendingApks()
    {
        std::vector<PendingApkEntry> out;
        wchar_t localAppData[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return out;

        auto path = std::filesystem::path(localAppData) / L"OpenWsa" / L"pending_apks.json";
        std::string raw = ReadJsonUtf8(path);
        if (raw.empty()) return out;

        try
        {
            JsonArray arr = JsonArray::Parse(winrt::to_hstring(raw));
            for (uint32_t i = 0; i < arr.Size(); ++i)
            {
                auto obj = arr.GetObjectAt(i);
                PendingApkEntry e{};
                e.filePath = obj.GetNamedString(L"path", L"").c_str();
                e.displayName = obj.GetNamedString(L"name", L"").c_str();
                if (!e.filePath.empty() && GetFileAttributesW(e.filePath.c_str()) != INVALID_FILE_ATTRIBUTES)
                {
                    if (e.displayName.empty())
                        e.displayName = std::filesystem::path(e.filePath).stem().wstring();
                    out.push_back(std::move(e));
                }
            }
        }
        catch (...) {}
        return out;
    }

    bool WsaAppsStore::SavePendingApks(std::vector<PendingApkEntry> const& items)
    {
        wchar_t localAppData[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return false;

        try
        {
            JsonArray arr;
            for (auto const& item : items)
            {
                if (item.filePath.empty()) continue;
                JsonObject obj;
                obj.SetNamedValue(L"path", JsonValue::CreateStringValue(winrt::hstring{ item.filePath }));
                obj.SetNamedValue(L"name", JsonValue::CreateStringValue(winrt::hstring{ item.displayName }));
                arr.Append(obj);
            }
            auto path = std::filesystem::path(localAppData) / L"OpenWsa" / L"pending_apks.json";
            return WriteAllBytesAtomic(path, winrt::to_string(arr.Stringify()));
        }
        catch (...) { return false; }
    }

    bool WsaAppsStore::InstallApkViaAdb(std::wstring const& apkPath, std::wstring& outMessage)
    {
        outMessage.clear();
        if (apkPath.empty() || GetFileAttributesW(apkPath.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            outMessage = openwsa::i18n::Tr(L"APK 文件不存在");
            return false;
        }

        // Fast-fail preflight: verify file is non-empty and starts with ZIP/APK magic "PK\x03\x04"
        {
            HANDLE hCheck = CreateFileW(apkPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hCheck == INVALID_HANDLE_VALUE)
            {
                outMessage = openwsa::i18n::Tr(L"无法读取 APK 文件");
                return false;
            }
            unsigned char magic[4]{};
            DWORD rd = 0;
            BOOL okMagic = ReadFile(hCheck, magic, 4, &rd, nullptr) && rd == 4 &&
                           magic[0] == 'P' && magic[1] == 'K' && magic[2] == 0x03 && magic[3] == 0x04;
            CloseHandle(hCheck);
            if (!okMagic)
            {
                outMessage = openwsa::i18n::Tr(L"无效 APK 安装包");
                return false;
            }
        }

        // Resolve adb.exe: D:\adb\platform-tools\adb.exe -> nearby -> PATH
        std::wstring adbExe;
        auto tryCandidate = [&](std::filesystem::path const& p) -> bool
        {
            std::error_code ec;
            if (std::filesystem::exists(p, ec))
            {
                adbExe = p.wstring();
                return true;
            }
            return false;
        };

        if (!tryCandidate(L"D:\\adb\\platform-tools\\adb.exe"))
        {
            wchar_t selfBuf[MAX_PATH]{};
            if (GetModuleFileNameW(nullptr, selfBuf, MAX_PATH) > 0)
            {
                auto selfDir = std::filesystem::path(selfBuf).parent_path();
                if (!tryCandidate(selfDir / L"adb.exe"))
                    tryCandidate(selfDir.parent_path() / L"adb.exe");
            }
        }
        if (adbExe.empty())
        {
            wchar_t found[MAX_PATH]{};
            if (SearchPathW(nullptr, L"adb.exe", nullptr, MAX_PATH, found, nullptr) > 0)
                adbExe = found;
        }
        if (adbExe.empty())
        {
            outMessage = openwsa::i18n::Tr(L"未找到 adb.exe");
            return false;
        }

        auto runHidden = [&](std::wstring const& cmdArgs, std::string& output, DWORD timeoutMs) -> DWORD
        {
            output.clear();
            SECURITY_ATTRIBUTES sa{};
            sa.nLength = sizeof(sa);
            sa.bInheritHandle = TRUE;
            HANDLE hRead = nullptr, hWrite = nullptr;
            if (!CreatePipe(&hRead, &hWrite, &sa, 0))
                return ERROR_GEN_FAILURE;
            SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
            si.hStdOutput = hWrite;
            si.hStdError = hWrite;
            si.wShowWindow = SW_HIDE;

            PROCESS_INFORMATION pi{};
            std::wstring cmdLine = L"\"" + adbExe + L"\" " + cmdArgs;
            std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
            mutableCmd.push_back(L'\0');

            BOOL ok = CreateProcessW(
                adbExe.c_str(),
                mutableCmd.data(),
                nullptr,
                nullptr,
                TRUE,
                CREATE_NO_WINDOW,
                nullptr,
                nullptr,
                &si,
                &pi);
            CloseHandle(hWrite);

            if (!ok)
            {
                CloseHandle(hRead);
                return GetLastError();
            }

            std::string buf;
            char chunk[1024];
            DWORD readBytes = 0;
            // Read output until pipe closes (wait capped via wait thread or WaitForSingleObject after EOF)
            auto startTick = GetTickCount64();
            while (true)
            {
                DWORD avail = 0;
                if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0)
                {
                    if (ReadFile(hRead, chunk, sizeof(chunk), &readBytes, nullptr) && readBytes > 0)
                        buf.append(chunk, readBytes);
                }
                else
                {
                    DWORD waitRes = WaitForSingleObject(pi.hProcess, 40);
                    if (waitRes == WAIT_OBJECT_0)
                    {
                        while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0)
                        {
                            if (ReadFile(hRead, chunk, sizeof(chunk), &readBytes, nullptr) && readBytes > 0)
                                buf.append(chunk, readBytes);
                            else
                                break;
                        }
                        break;
                    }
                    if (GetTickCount64() - startTick > timeoutMs)
                    {
                        TerminateProcess(pi.hProcess, 1);
                        CloseHandle(hRead);
                        CloseHandle(pi.hThread);
                        CloseHandle(pi.hProcess);
                        return WAIT_TIMEOUT;
                    }
                }
            }

            DWORD exitCode = 1;
            GetExitCodeProcess(pi.hProcess, &exitCode);
            CloseHandle(hRead);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            output = std::move(buf);
            return exitCode;
        };

        std::string connectOut;
        runHidden(L"connect 127.0.0.1:58526", connectOut, 4000);

        // Fast-fail if ADB endpoint is offline / unauthorized instead of hanging 45s+ on `adb install`!
        std::string stateOut;
        DWORD stateRc = runHidden(L"-s 127.0.0.1:58526 get-state", stateOut, 3500);
        if (stateRc != 0 || stateOut.find("device") == std::string::npos)
        {
            if (stateOut.find("unauthorized") != std::string::npos)
                outMessage = openwsa::i18n::Tr(L"ADB 未授权，请在安卓弹窗中允许调试");
            else
                outMessage = openwsa::i18n::Tr(L"未连接到 ADB（请在高级设置开启 ADB 调试）");
            return false;
        }

        // adb.exe on Windows can fail to stat non-ASCII (e.g. Chinese) file paths; stage to a clean ASCII temp path.
        std::wstring installTargetPath = apkPath;
        std::wstring stagedTempApk;
        bool hasNonAscii = false;
        for (wchar_t ch : apkPath)
        {
            if (ch > 0x7F) { hasNonAscii = true; break; }
        }
        if (hasNonAscii)
        {
            wchar_t tmpDir[MAX_PATH]{};
            if (GetTempPathW(MAX_PATH, tmpDir) > 0)
            {
                stagedTempApk = std::wstring(tmpDir) + L"openwsa_stage_" + std::to_wstring(GetTickCount64()) + L".apk";
                if (CopyFileW(apkPath.c_str(), stagedTempApk.c_str(), FALSE))
                    installTargetPath = stagedTempApk;
                else
                    stagedTempApk.clear();
            }
        }

        std::string installOut;
        DWORD rc = runHidden(L"-s 127.0.0.1:58526 install -r \"" + installTargetPath + L"\"", installOut, 45000);
        if (!stagedTempApk.empty())
            DeleteFileW(stagedTempApk.c_str());

        if (rc == 0 && installOut.find("Success") != std::string::npos)
        {
            outMessage = openwsa::i18n::Tr(L"安装成功");
            return true;
        }
        if (rc == WAIT_TIMEOUT)
        {
            outMessage = openwsa::i18n::Tr(L"安装超时");
            return false;
        }
        if (installOut.find("AndroidManifest.xml") != std::string::npos ||
            installOut.find("INSTALL_PARSE_FAILED") != std::string::npos ||
            installOut.find("not a valid zip") != std::string::npos ||
            installOut.find("failed to extract") != std::string::npos)
        {
            outMessage = openwsa::i18n::Tr(L"无效 APK 安装包");
            return false;
        }
        if (installOut.find("offline") != std::string::npos ||
            installOut.find("device not found") != std::string::npos ||
            installOut.find("no devices") != std::string::npos)
        {
            outMessage = openwsa::i18n::Tr(L"未连接到子系统 ADB");
            return false;
        }

        outMessage = openwsa::i18n::Tr(L"安装失败，请检查 APK");
        return false;
    }
}
