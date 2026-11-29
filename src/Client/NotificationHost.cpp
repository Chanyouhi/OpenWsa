#include "NotificationHost.h"
#include "AppsSyncHost.h"
#include "VmHostSession.h"

#include <ShlObj.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.data.xml.dom.h>
#include <windows.ui.notifications.h>

#include <cstdio>
#include <cstring>
#include <filesystem>

#pragma comment(lib, "runtimeobject.lib")

namespace openwsa::client {

namespace {

using ABI::Windows::Data::Xml::Dom::IXmlDocument;
using ABI::Windows::Data::Xml::Dom::IXmlDocumentIO;
using ABI::Windows::UI::Notifications::IToastNotification;
using ABI::Windows::UI::Notifications::IToastNotification2;
using ABI::Windows::UI::Notifications::IToastNotificationFactory;
using ABI::Windows::UI::Notifications::IToastNotificationHistory;
using ABI::Windows::UI::Notifications::IToastNotificationManagerStatics;
using ABI::Windows::UI::Notifications::IToastNotificationManagerStatics2;
using ABI::Windows::UI::Notifications::IToastNotifier;

class ScopedHString final {
public:
    explicit ScopedHString(const wchar_t* s) noexcept {
        if (s) {
            WindowsCreateString(s, static_cast<UINT32>(wcslen(s)), &hs_);
        }
    }
    explicit ScopedHString(const std::wstring& s) noexcept {
        WindowsCreateString(s.c_str(), static_cast<UINT32>(s.size()), &hs_);
    }
    ~ScopedHString() {
        if (hs_) WindowsDeleteString(hs_);
    }
    ScopedHString(const ScopedHString&) = delete;
    ScopedHString& operator=(const ScopedHString&) = delete;
    HSTRING Get() const noexcept { return hs_; }
private:
    HSTRING hs_ = nullptr;
};

std::wstring Utf8ToWideNotif(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

uint64_t Fnv1a64(const std::string& s) noexcept {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

std::wstring GetNotifIconsDir() {
    PWSTR p = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)) || !p) {
        return {};
    }
    std::wstring dir = (std::filesystem::path(p) / L"OpenWsa" / L"NotifIcons").wstring();
    CoTaskMemFree(p);
    return dir;
}

} // namespace

std::wstring NotificationHost::EscapeXml(const std::wstring& s) noexcept {
    std::wstring out;
    out.reserve(s.size() + 16);
    for (wchar_t c : s) {
        switch (c) {
        case L'&':  out += L"&amp;"; break;
        case L'<':  out += L"&lt;"; break;
        case L'>':  out += L"&gt;"; break;
        case L'"':  out += L"&quot;"; break;
        case L'\'': out += L"&apos;"; break;
        default:
            if (c >= 0x20 || c == L'\t' || c == L'\n' || c == L'\r') {
                out.push_back(c);
            }
            break;
        }
    }
    return out;
}

std::wstring NotificationHost::BuildToastXml(
    const std::wstring& appName,
    const std::wstring& title,
    const std::wstring& text,
    const std::wstring& iconPath,
    const std::wstring& launchArg) noexcept {
    std::wstring xml = L"<toast launch=\"" + EscapeXml(launchArg) + L"\"><visual><binding template=\"ToastGeneric\">";
    if (!iconPath.empty()) {
        std::wstring uriPath = iconPath;
        for (wchar_t& c : uriPath) {
            if (c == L'\\') c = L'/';
        }
        xml += L"<image placement=\"appLogoOverride\" hint-crop=\"circle\" src=\"file:///" + EscapeXml(uriPath) + L"\"/>";
    }
    const std::wstring line1 = !title.empty() ? title : appName;
    if (!line1.empty()) {
        xml += L"<text>" + EscapeXml(line1) + L"</text>";
    }
    if (!text.empty()) {
        xml += L"<text>" + EscapeXml(text) + L"</text>";
    }
    if (!appName.empty() && !title.empty() && appName != title) {
        xml += L"<text placement=\"attribution\">" + EscapeXml(appName) + L"</text>";
    }
    xml += L"</binding></visual></toast>";
    return xml;
}

std::wstring NotificationHost::MakeWinRtTag(int32_t id, const std::string& tag) noexcept {
    wchar_t buf[64]{};
    if (tag.empty()) {
        std::swprintf(buf, 64, L"n%d", id);
    } else {
        std::swprintf(buf, 64, L"n%d_%08llx", id, static_cast<unsigned long long>(Fnv1a64(tag) & 0xFFFFFFFFULL));
    }
    return std::wstring(buf);
}

std::wstring NotificationHost::MakeWinRtGroup(const std::string& packageName) noexcept {
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"g_%016llx", static_cast<unsigned long long>(Fnv1a64(packageName)));
    return std::wstring(buf);
}

std::wstring NotificationHost::SaveIconPngLocked(const std::string& packageName, const std::vector<uint8_t>& pngBytes) noexcept {
    static constexpr uint8_t kSig[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (pngBytes.size() < 24 || std::memcmp(pngBytes.data(), kSig, 8) != 0) {
        return {};
    }
    const std::wstring dir = GetNotifIconsDir();
    if (dir.empty()) return {};
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::wstring safePkg = AppsSyncHost::SanitizeFileName(Utf8ToWideNotif(packageName));
    const std::wstring path = (std::filesystem::path(dir) / (safePkg + L".png")).wstring();

    HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        return {};
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(hf, pngBytes.data(), static_cast<DWORD>(pngBytes.size()), &written, nullptr);
    CloseHandle(hf);
    return (ok && written == pngBytes.size()) ? path : std::wstring{};
}

bool NotificationHost::ShowNotification(const HostNotificationInfo& info) noexcept {
    const std::wstring wApp = Utf8ToWideNotif(info.appName);
    const std::wstring wTitle = Utf8ToWideNotif(info.title);
    const std::wstring wText = Utf8ToWideNotif(info.text);
    if (wTitle.empty() && wText.empty()) {
        return false;
    }

    std::wstring iconPath;
    {
        std::lock_guard lock(mutex_);
        iconPath = SaveIconPngLocked(info.packageName, info.iconPng);
    }

    const std::wstring launchArg = L"wsa://" + Utf8ToWideNotif(info.packageName);
    const std::wstring xmlStr = BuildToastXml(wApp, wTitle, wText, iconPath, launchArg);

    const HRESULT roHr = RoInitialize(RO_INIT_MULTITHREADED);
    bool ok = false;

    IXmlDocument* doc = nullptr;
    ScopedHString hsXmlDoc(RuntimeClass_Windows_Data_Xml_Dom_XmlDocument);
    if (SUCCEEDED(RoActivateInstance(hsXmlDoc.Get(), reinterpret_cast<IInspectable**>(&doc))) && doc) {
        IXmlDocumentIO* docIo = nullptr;
        if (SUCCEEDED(doc->QueryInterface(IID_PPV_ARGS(&docIo))) && docIo) {
            ScopedHString hsXml(xmlStr);
            if (SUCCEEDED(docIo->LoadXml(hsXml.Get()))) {
                IToastNotificationFactory* toastFactory = nullptr;
                ScopedHString hsToast(RuntimeClass_Windows_UI_Notifications_ToastNotification);
                if (SUCCEEDED(RoGetActivationFactory(hsToast.Get(), IID_PPV_ARGS(&toastFactory))) && toastFactory) {
                    IToastNotification* toast = nullptr;
                    if (SUCCEEDED(toastFactory->CreateToastNotification(doc, &toast)) && toast) {
                        IToastNotification2* toast2 = nullptr;
                        if (SUCCEEDED(toast->QueryInterface(IID_PPV_ARGS(&toast2))) && toast2) {
                            ScopedHString hsTag(MakeWinRtTag(info.id, info.tag));
                            ScopedHString hsGrp(MakeWinRtGroup(info.packageName));
                            toast2->put_Tag(hsTag.Get());
                            toast2->put_Group(hsGrp.Get());
                            toast2->Release();
                        }

                        IToastNotificationManagerStatics* mgr = nullptr;
                        ScopedHString hsMgr(RuntimeClass_Windows_UI_Notifications_ToastNotificationManager);
                        if (SUCCEEDED(RoGetActivationFactory(hsMgr.Get(), IID_PPV_ARGS(&mgr))) && mgr) {
                            IToastNotifier* notifier = nullptr;
                            if (SUCCEEDED(mgr->CreateToastNotifier(&notifier)) && notifier) {
                                ok = SUCCEEDED(notifier->Show(toast));
                                notifier->Release();
                            }
                            mgr->Release();
                        }
                        toast->Release();
                    }
                    toastFactory->Release();
                }
            }
            docIo->Release();
        }
        doc->Release();
    }

    if (SUCCEEDED(roHr)) {
        RoUninitialize();
    }
    if (ok) {
        postedCount_.fetch_add(1, std::memory_order_relaxed);
    }
    LogClientMessage(L"NotificationHost: Show pkg='%hs' id=%d title='%ls' text='%.80ls' ok=%d",
        info.packageName.c_str(), info.id, wTitle.c_str(), wText.c_str(), ok ? 1 : 0);
    return ok;
}

bool NotificationHost::CancelNotification(const std::string& packageName, int32_t id, const std::string& tag) noexcept {
    const HRESULT roHr = RoInitialize(RO_INIT_MULTITHREADED);
    bool ok = false;

    IToastNotificationManagerStatics2* mgr2 = nullptr;
    ScopedHString hsMgr(RuntimeClass_Windows_UI_Notifications_ToastNotificationManager);
    if (SUCCEEDED(RoGetActivationFactory(hsMgr.Get(), IID_PPV_ARGS(&mgr2))) && mgr2) {
        IToastNotificationHistory* hist = nullptr;
        if (SUCCEEDED(mgr2->get_History(&hist)) && hist) {
            ScopedHString hsTag(MakeWinRtTag(id, tag));
            ScopedHString hsGrp(MakeWinRtGroup(packageName));
            ok = SUCCEEDED(hist->RemoveGroupedTag(hsTag.Get(), hsGrp.Get()));
            hist->Release();
        }
        mgr2->Release();
    }

    if (SUCCEEDED(roHr)) {
        RoUninitialize();
    }
    LogClientMessage(L"NotificationHost: Cancel pkg='%hs' id=%d ok=%d", packageName.c_str(), id, ok ? 1 : 0);
    return ok;
}

bool NotificationHost::SelfTest() noexcept {
    if (EscapeXml(L"<a&b\"c'd>") != L"&lt;a&amp;b&quot;c&apos;d&gt;") {
        return false;
    }
    const std::wstring xml = BuildToastXml(L"Chrome", L"Download & Done", L"File <ok>", L"C:\\a\\b.png", L"wsa://com.android.chrome");
    return xml.find(L"Download &amp; Done") != std::wstring::npos &&
           xml.find(L"File &lt;ok&gt;") != std::wstring::npos &&
           xml.find(L"file:///C:/a/b.png") != std::wstring::npos;
}

} // namespace openwsa::client
