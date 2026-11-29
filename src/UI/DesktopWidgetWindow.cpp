#include "pch.h"
#include "../Common/OpenWsaI18n.h"
#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif

#include "DesktopWidgetWindow.h"

#include <commctrl.h>
#include <d2d1effects.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <microsoft.ui.xaml.window.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windows.graphics.effects.interop.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "windowscodecs.lib")

#include <winrt/Microsoft.Graphics.DirectX.h>
#include <winrt/Microsoft.UI.Composition.Interop.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Hosting.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.Graphics.Effects.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Storage.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <thread>
#include <unordered_map>

using namespace winrt;
using namespace winrt::Windows::Security::Cryptography;
using namespace winrt::Windows::UI::ViewManagement;
using namespace OpenWsaSettings::Backend;
template <typename T>
using ComPtr = winrt::com_ptr<T>;

namespace OpenWsaSettings::UI
{
    namespace
    {
        constexpr wchar_t const* kWidgetWindowClass = L"OpenWsaDesktopTileWndClass";
        constexpr UINT_PTR kTimerSlideAnim = 101;
        constexpr UINT_PTR kTimerToastHide = 102;
        constexpr UINT_PTR kTimerDesktopSync = 103;
        constexpr UINT_PTR kTimerTileAnim = 104;
        constexpr UINT_PTR kTimerOrbOutsideWatch = 105;

        // Clean Windows 11 native-rounded header & layout metrics:
        //  Matches DWMWA_WINDOW_CORNER_PREFERENCE = DWMWCP_ROUND (8px exact native corner radius!)
        constexpr float kHeaderH = 28.0f;
        constexpr float kBarY = 26.0f;
        constexpr float kDotRadius = 9.0f;
        constexpr float kDotGap = 3.0f;
        constexpr float kPocketW = 28.0f;
        constexpr float kOuterRadius = 8.0f;
        constexpr float kScrollRailW = 12.0f;
        constexpr float kGridPad = 6.0f;
        constexpr float kTileGap = 4.0f;
        constexpr float kBorderPad = 2.0f;
        constexpr int kEdgeHitPx = 6;
        constexpr int kDesktopTileInsetPx = 3;
        constexpr int kOrbPx = 54;

        constexpr UINT kMenuCmdOpen = 2001;
        constexpr UINT kMenuCmdShortcut = 2002;
        constexpr UINT kMenuCmdPinFirst = 2003;
        constexpr UINT kMenuCmdAppSettings = 2004;
        constexpr UINT kMenuCmdInstallApk = 2010;
        constexpr UINT kMenuCmdRemoveApk = 2011;

        // Direct2D CLSID_D2D1GaussianBlur = {1feb6d69-2fe6-4ac9-8c58-1d7f93e7a6a5}
        constexpr GUID kClsidD2D1GaussianBlur =
            { 0x1feb6d69, 0x2fe6, 0x4ac9, { 0x8c, 0x58, 0x1d, 0x7f, 0x93, 0xe7, 0xa6, 0xa5 } };
        // Direct2D CLSID_D2D1ArithmeticComposite = {fc151437-049a-4784-a24a-f1c4daf20987}
        constexpr GUID kClsidD2D1ArithmeticComposite =
            { 0xfc151437, 0x049a, 0x4784, { 0xa2, 0x4a, 0xf1, 0xc4, 0xda, 0xf2, 0x09, 0x87 } };

        void LogBlurDiag(std::string const& msg)
        {
            wchar_t localAppData[MAX_PATH]{};
            DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
            if (n == 0 || n >= MAX_PATH) return;
            std::filesystem::path p = std::filesystem::path(localAppData) / L"OpenWsa" / L"blur_diag.log";
            std::error_code ec;
            std::filesystem::create_directories(p.parent_path(), ec);
            HANDLE h = CreateFileW(p.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE)
            {
                std::string line = msg + "\r\n";
                DWORD wr = 0;
                WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &wr, nullptr);
                CloseHandle(h);
            }
        }

        // Lightweight GPU ArithmeticComposite effect bridging Windows.UI.Composition -> CLSID_D2D1ArithmeticComposite
        // Allows smooth 0.0 -> 1.0 premultiplied alpha fade-in of the GaussianBlur output directly on GPU!
        //  Output = 0*S1*S2 + 0*S1 + Source2Amount*S2 + 0
        //  At Source2Amount=0.0 -> RGBA(0,0,0,0) = 100% PURE CRYSTAL TRANSPARENT (zero blur, zero tint, zero fallback!)
        struct CustomArithmeticCompositeEffect : winrt::implements<
            CustomArithmeticCompositeEffect,
            winrt::Windows::Graphics::Effects::IGraphicsEffect,
            winrt::Windows::Graphics::Effects::IGraphicsEffectSource,
            ABI::Windows::Graphics::Effects::IGraphicsEffectD2D1Interop>
        {
            winrt::hstring m_name{ L"Fade" };
            float m_c1{ 0.0f };
            float m_c2{ 0.0f };
            float m_c3{ 1.0f };
            float m_c4{ 0.0f };
            bool m_clampOutput{ true };
            winrt::Windows::Graphics::Effects::IGraphicsEffectSource m_source1{ nullptr };
            winrt::Windows::Graphics::Effects::IGraphicsEffectSource m_source2{ nullptr };

            winrt::hstring Name() const { return m_name; }
            void Name(winrt::hstring const& name) { m_name = name; }

            HRESULT STDMETHODCALLTYPE GetEffectId(GUID* id) noexcept override
            {
                if (!id) return E_POINTER;
                *id = kClsidD2D1ArithmeticComposite;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE GetNamedPropertyMapping(
                LPCWSTR name, UINT* index,
                ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING* mapping) noexcept override
            {
                if (!name || !index || !mapping) return E_POINTER;
                if (_wcsicmp(name, L"MultiplyAmount") == 0)
                {
                    *index = D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS;
                    *mapping = ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING_VECTORX;
                    return S_OK;
                }
                if (_wcsicmp(name, L"Source1Amount") == 0)
                {
                    *index = D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS;
                    *mapping = ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING_VECTORY;
                    return S_OK;
                }
                if (_wcsicmp(name, L"Source2Amount") == 0)
                {
                    *index = D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS;
                    *mapping = ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING_VECTORZ;
                    return S_OK;
                }
                if (_wcsicmp(name, L"Offset") == 0)
                {
                    *index = D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS;
                    *mapping = ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING_VECTORW;
                    return S_OK;
                }
                if (_wcsicmp(name, L"ClampOutput") == 0)
                {
                    *index = D2D1_ARITHMETICCOMPOSITE_PROP_CLAMP_OUTPUT;
                    *mapping = ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING_DIRECT;
                    return S_OK;
                }
                return E_INVALIDARG;
            }

            HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* count) noexcept override
            {
                if (!count) return E_POINTER;
                *count = 2;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE GetProperty(
                UINT index, ABI::Windows::Foundation::IPropertyValue** value) noexcept override
            {
                if (!value) return E_POINTER;
                *value = nullptr;
                try
                {
                    winrt::Windows::Foundation::IInspectable pv{ nullptr };
                    switch (index)
                    {
                    case D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS:
                    {
                        float coeffs[4] = { m_c1, m_c2, m_c3, m_c4 };
                        pv = winrt::Windows::Foundation::PropertyValue::CreateSingleArray(coeffs);
                        break;
                    }
                    case D2D1_ARITHMETICCOMPOSITE_PROP_CLAMP_OUTPUT:
                        pv = winrt::Windows::Foundation::PropertyValue::CreateBoolean(m_clampOutput);
                        break;
                    default:
                        return E_INVALIDARG;
                    }
                    return winrt::get_unknown(pv)->QueryInterface(
                        __uuidof(ABI::Windows::Foundation::IPropertyValue),
                        reinterpret_cast<void**>(value));
                }
                catch (...)
                {
                    return E_FAIL;
                }
            }

            HRESULT STDMETHODCALLTYPE GetSource(
                UINT index, ABI::Windows::Graphics::Effects::IGraphicsEffectSource** source) noexcept override
            {
                if (!source) return E_POINTER;
                *source = nullptr;
                winrt::Windows::Graphics::Effects::IGraphicsEffectSource src{ nullptr };
                if (index == 0) src = m_source1;
                else if (index == 1) src = m_source2;
                else return E_INVALIDARG;
                if (!src) return E_INVALIDARG;
                return winrt::get_unknown(src)->QueryInterface(
                    __uuidof(ABI::Windows::Graphics::Effects::IGraphicsEffectSource),
                    reinterpret_cast<void**>(source));
            }

            HRESULT STDMETHODCALLTYPE GetSourceCount(UINT* count) noexcept override
            {
                if (!count) return E_POINTER;
                *count = 2;
                return S_OK;
            }
        };

        // Lightweight GPU Gaussian Blur effect bridging Windows.UI.Composition -> Direct2D CLSID_D2D1GaussianBlur
        // Enables true continuous 0.0px..36.0px live GPU blur on HostBackdropBrush with ZERO DWM state toggles!
        struct CustomGaussianBlurEffect : winrt::implements<
            CustomGaussianBlurEffect,
            winrt::Windows::Graphics::Effects::IGraphicsEffect,
            winrt::Windows::Graphics::Effects::IGraphicsEffectSource,
            ABI::Windows::Graphics::Effects::IGraphicsEffectD2D1Interop>
        {
            winrt::hstring m_name{ L"Blur" };
            float m_blurAmount{ 0.0f };
            D2D1_GAUSSIANBLUR_OPTIMIZATION m_optimization{ D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED };
            D2D1_BORDER_MODE m_borderMode{ D2D1_BORDER_MODE_HARD };
            winrt::Windows::Graphics::Effects::IGraphicsEffectSource m_source{ nullptr };

            winrt::hstring Name() const { return m_name; }
            void Name(winrt::hstring const& name) { m_name = name; }

            HRESULT STDMETHODCALLTYPE GetEffectId(GUID* id) noexcept override
            {
                if (!id) return E_POINTER;
                *id = kClsidD2D1GaussianBlur;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE GetNamedPropertyMapping(
                LPCWSTR name, UINT* index,
                ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING* mapping) noexcept override
            {
                if (!name || !index || !mapping) return E_POINTER;
                if (_wcsicmp(name, L"BlurAmount") == 0)
                {
                    *index = D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION;
                    *mapping = ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING_DIRECT;
                    return S_OK;
                }
                if (_wcsicmp(name, L"Optimization") == 0)
                {
                    *index = D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION;
                    *mapping = ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING_DIRECT;
                    return S_OK;
                }
                if (_wcsicmp(name, L"BorderMode") == 0)
                {
                    *index = D2D1_GAUSSIANBLUR_PROP_BORDER_MODE;
                    *mapping = ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING_DIRECT;
                    return S_OK;
                }
                return E_INVALIDARG;
            }

            HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* count) noexcept override
            {
                if (!count) return E_POINTER;
                *count = 3;
                return S_OK;
            }

            HRESULT STDMETHODCALLTYPE GetProperty(
                UINT index, ABI::Windows::Foundation::IPropertyValue** value) noexcept override
            {
                if (!value) return E_POINTER;
                *value = nullptr;
                try
                {
                    winrt::Windows::Foundation::IInspectable pv{ nullptr };
                    switch (index)
                    {
                    case D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION:
                        pv = winrt::Windows::Foundation::PropertyValue::CreateSingle(m_blurAmount);
                        break;
                    case D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION:
                        pv = winrt::Windows::Foundation::PropertyValue::CreateUInt32(static_cast<uint32_t>(m_optimization));
                        break;
                    case D2D1_GAUSSIANBLUR_PROP_BORDER_MODE:
                        pv = winrt::Windows::Foundation::PropertyValue::CreateUInt32(static_cast<uint32_t>(m_borderMode));
                        break;
                    default:
                        return E_INVALIDARG;
                    }
                    return winrt::get_unknown(pv)->QueryInterface(
                        __uuidof(ABI::Windows::Foundation::IPropertyValue),
                        reinterpret_cast<void**>(value));
                }
                catch (...)
                {
                    return E_FAIL;
                }
            }

            HRESULT STDMETHODCALLTYPE GetSource(
                UINT index, ABI::Windows::Graphics::Effects::IGraphicsEffectSource** source) noexcept override
            {
                if (!source) return E_POINTER;
                *source = nullptr;
                if (index != 0 || !m_source) return E_INVALIDARG;
                return winrt::get_unknown(m_source)->QueryInterface(
                    __uuidof(ABI::Windows::Graphics::Effects::IGraphicsEffectSource),
                    reinterpret_cast<void**>(source));
            }

            HRESULT STDMETHODCALLTYPE GetSourceCount(UINT* count) noexcept override
            {
                if (!count) return E_POINTER;
                *count = 1;
                return S_OK;
            }
        };

        struct DesktopEnumResult
        {
            HWND hostHwnd{ nullptr };
            HWND defViewHwnd{ nullptr };
        };

        BOOL CALLBACK FindWorkerWWithDefViewProc(HWND hwnd, LPARAM lParam)
        {
            auto* out = reinterpret_cast<DesktopEnumResult*>(lParam);
            HWND defView = FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr);
            if (defView)
            {
                out->hostHwnd = hwnd;
                out->defViewHwnd = defView;
                return FALSE;
            }
            return TRUE;
        }

        bool EndsWithApkIgnoreCase(std::wstring const& path)
        {
            if (path.size() < 4) return false;
            auto ext = std::filesystem::path(path).extension().wstring();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            return ext == L".apk";
        }

        double ColorLuminance(winrt::Windows::UI::Color c)
        {
            return (0.299 * c.R + 0.587 * c.G + 0.114 * c.B) / 255.0;
        }

        // Fast separable box blur (3 passes -> clean Gaussian approximation in <12ms on CPU)
        void BoxBlurPassH(uint32_t const* src, uint32_t* dst, int w, int h, int r)
        {
            const int diam = r * 2 + 1;
            for (int y = 0; y < h; ++y)
            {
                const uint32_t* row = src + static_cast<size_t>(y) * w;
                uint32_t* out = dst + static_cast<size_t>(y) * w;
                int sb = 0, sg = 0, sr = 0;
                for (int k = -r; k <= r; ++k)
                {
                    uint32_t px = row[std::clamp(k, 0, w - 1)];
                    sb += (px & 0xFF);
                    sg += ((px >> 8) & 0xFF);
                    sr += ((px >> 16) & 0xFF);
                }
                for (int x = 0; x < w; ++x)
                {
                    out[x] = 0xFF000000u |
                             (static_cast<uint32_t>(sr / diam) << 16) |
                             (static_cast<uint32_t>(sg / diam) << 8) |
                             static_cast<uint32_t>(sb / diam);
                    uint32_t oldPx = row[std::clamp(x - r, 0, w - 1)];
                    uint32_t newPx = row[std::clamp(x + r + 1, 0, w - 1)];
                    sb += static_cast<int>(newPx & 0xFF) - static_cast<int>(oldPx & 0xFF);
                    sg += static_cast<int>((newPx >> 8) & 0xFF) - static_cast<int>((oldPx >> 8) & 0xFF);
                    sr += static_cast<int>((newPx >> 16) & 0xFF) - static_cast<int>((oldPx >> 16) & 0xFF);
                }
            }
        }

        void BoxBlurPassV(uint32_t const* src, uint32_t* dst, int w, int h, int r)
        {
            const int diam = r * 2 + 1;
            for (int x = 0; x < w; ++x)
            {
                int sb = 0, sg = 0, sr = 0;
                for (int k = -r; k <= r; ++k)
                {
                    uint32_t px = src[static_cast<size_t>(std::clamp(k, 0, h - 1)) * w + x];
                    sb += (px & 0xFF);
                    sg += ((px >> 8) & 0xFF);
                    sr += ((px >> 16) & 0xFF);
                }
                for (int y = 0; y < h; ++y)
                {
                    dst[static_cast<size_t>(y) * w + x] = 0xFF000000u |
                             (static_cast<uint32_t>(sr / diam) << 16) |
                             (static_cast<uint32_t>(sg / diam) << 8) |
                             static_cast<uint32_t>(sb / diam);
                    uint32_t oldPx = src[static_cast<size_t>(std::clamp(y - r, 0, h - 1)) * w + x];
                    uint32_t newPx = src[static_cast<size_t>(std::clamp(y + r + 1, 0, h - 1)) * w + x];
                    sb += static_cast<int>(newPx & 0xFF) - static_cast<int>(oldPx & 0xFF);
                    sg += static_cast<int>((newPx >> 8) & 0xFF) - static_cast<int>((oldPx >> 8) & 0xFF);
                    sr += static_cast<int>((newPx >> 16) & 0xFF) - static_cast<int>((oldPx >> 16) & 0xFF);
                }
            }
        }

        std::vector<uint32_t> MakeBlurredCopy(std::vector<uint32_t> const& src, int w, int h, int radius)
        {
            std::vector<uint32_t> a = src;
            std::vector<uint32_t> b(src.size());
            for (int pass = 0; pass < 3; ++pass)
            {
                BoxBlurPassH(a.data(), b.data(), w, h, radius);
                BoxBlurPassV(b.data(), a.data(), w, h, radius);
            }
            return a;
        }

        // Minimal COM IDropSource for native Shell DoDragDrop (.lnk drag-out to Windows Desktop)
        class SimpleDropSource final : public IDropSource
        {
        public:
            ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
            ULONG STDMETHODCALLTYPE Release() override
            {
                ULONG c = --m_ref;
                if (c == 0) delete this;
                return c;
            }
            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
            {
                if (!ppv) return E_POINTER;
                if (riid == IID_IUnknown || riid == IID_IDropSource)
                {
                    *ppv = static_cast<IDropSource*>(this);
                    AddRef();
                    return S_OK;
                }
                *ppv = nullptr;
                return E_NOINTERFACE;
            }
            HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL fEscapePressed, DWORD grfKeyState) override
            {
                if (fEscapePressed) return DRAGDROP_S_CANCEL;
                if ((grfKeyState & MK_LBUTTON) == 0) return DRAGDROP_S_DROP;
                return S_OK;
            }
            HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

        private:
            ULONG m_ref{ 1 };
        };

        constexpr UINT_PTR kWidgetMainSubclassId = 0x4F575351u;
        constexpr UINT_PTR kWidgetBridgeSubclassId = 0x4F575352u;

        LRESULT CALLBACK BridgePassThroughSubclassProc(
            HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
            UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
        {
            if (uIdSubclass == kWidgetBridgeSubclassId && dwRefData != 0)
            {
                if (msg == WM_ERASEBKGND)
                {
                    HDC hdc = reinterpret_cast<HDC>(wParam);
                    if (hdc)
                    {
                        RECT rc{};
                        GetClientRect(hwnd, &rc);
                        PatBlt(hdc, 0, 0, rc.right - rc.left, rc.bottom - rc.top, BLACKNESS);
                    }
                    return 1;
                }
                if (msg == WM_PAINT)
                {
                    PAINTSTRUCT ps{};
                    HDC hdc = BeginPaint(hwnd, &ps);
                    if (hdc)
                    {
                        RECT rc{};
                        GetClientRect(hwnd, &rc);
                        PatBlt(hdc, 0, 0, rc.right - rc.left, rc.bottom - rc.top, BLACKNESS);
                    }
                    EndPaint(hwnd, &ps);
                    return 0;
                }
                if (msg == WM_SIZE)
                {
                    InvalidateRect(hwnd, nullptr, TRUE);
                }
                if (msg == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT)
                {
                    auto* self = reinterpret_cast<DesktopWidgetWindow*>(dwRefData);
                    return self->HandleWindowMessage(self->GetHwnd(), WM_SETCURSOR, wParam, lParam);
                }
            }
            return DefSubclassProc(hwnd, msg, wParam, lParam);
        }

        LRESULT CALLBACK DesktopTileSubclassProc(
            HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
            UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
        {
            if (uIdSubclass == kWidgetMainSubclassId && dwRefData != 0)
            {
                auto* self = reinterpret_cast<DesktopWidgetWindow*>(dwRefData);
                if (msg == WM_GETMINMAXINFO)
                {
                    auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
                    if (mmi)
                    {
                        // Allow compact 2-row widget heights (e.g. ~140-200px) without Windows/WinUI OverlappedPresenter clamping them up into 3 rows!
                        mmi->ptMinTrackSize.x = 32;
                        mmi->ptMinTrackSize.y = 32;
                    }
                    return 0;
                }
                if (msg == WM_NCHITTEST)
                {
                    return HTCLIENT;
                }
                if (msg == WM_NCCALCSIZE && wParam == TRUE)
                {
                    // Zero non-client frame -> removes the white square border & makes client rect = full window rect!
                    return 0;
                }
                if (msg == WM_ERASEBKGND)
                {
                    // Clear GDI redirection surface to 0x00000000 (alpha=0) so white WNDCLASS background NEVER shows!
                    HDC hdc = reinterpret_cast<HDC>(wParam);
                    if (hdc)
                    {
                        RECT rc{};
                        GetClientRect(hwnd, &rc);
                        PatBlt(hdc, 0, 0, rc.right - rc.left, rc.bottom - rc.top, BLACKNESS);
                    }
                    return 1;
                }
                if (msg == WM_PAINT)
                {
                    PAINTSTRUCT ps{};
                    HDC hdc = BeginPaint(hwnd, &ps);
                    if (hdc)
                    {
                        RECT rc{};
                        GetClientRect(hwnd, &rc);
                        PatBlt(hdc, 0, 0, rc.right - rc.left, rc.bottom - rc.top, BLACKNESS);
                    }
                    EndPaint(hwnd, &ps);
                    return 0;
                }
                if (msg == WM_SIZE)
                {
                    InvalidateRect(hwnd, nullptr, TRUE);
                }
                if (msg == WM_PARENTNOTIFY && LOWORD(wParam) == WM_CREATE)
                {
                    HWND child = reinterpret_cast<HWND>(lParam);
                    if (child)
                        SetWindowSubclass(child, BridgePassThroughSubclassProc, kWidgetBridgeSubclassId, dwRefData);
                }
                if (msg == WM_WINDOWPOSCHANGING)
                {
                    self->HandleWindowMessage(hwnd, msg, wParam, lParam);
                    return DefSubclassProc(hwnd, msg, wParam, lParam);
                }
                if (msg == WM_TIMER)
                {
                    if (wParam == kTimerSlideAnim || wParam == kTimerToastHide ||
                        wParam == kTimerDesktopSync || wParam == kTimerTileAnim ||
                        wParam == kTimerOrbOutsideWatch)
                    {
                        return self->HandleWindowMessage(hwnd, msg, wParam, lParam);
                    }
                    return DefSubclassProc(hwnd, msg, wParam, lParam);
                }
                if (msg == WM_ACTIVATE)
                {
                    self->HandleWindowMessage(hwnd, msg, wParam, lParam);
                    return DefSubclassProc(hwnd, msg, wParam, lParam);
                }
                switch (msg)
                {
                case WM_MOUSEACTIVATE:
                case WM_SETCURSOR:
                case WM_MOUSEWHEEL:
                case WM_LBUTTONDOWN:
                case WM_MOUSEMOVE:
                case WM_LBUTTONUP:
                case WM_RBUTTONUP:
                case WM_CAPTURECHANGED:
                case WM_CANCELMODE:
                case WM_MOUSELEAVE:
                    return self->HandleWindowMessage(hwnd, msg, wParam, lParam);
                default:
                    break;
                }
            }
            return DefSubclassProc(hwnd, msg, wParam, lParam);
        }

        LRESULT CALLBACK DesktopTileWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            DesktopWidgetWindow* self = nullptr;
            if (msg == WM_NCCREATE)
            {
                auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
                self = reinterpret_cast<DesktopWidgetWindow*>(cs->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            }
            else
            {
                self = reinterpret_cast<DesktopWidgetWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            }
            if (self)
                return self->HandleWindowMessage(hwnd, msg, wParam, lParam);
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }

    // COM IDropTarget for smooth APK drag-in directly onto our desktop-embedded tile
    struct DesktopWidgetWindow::DropTargetImpl final : public IDropTarget
    {
        DesktopWidgetWindow* owner{ nullptr };
        ULONG refCount{ 1 };

        explicit DropTargetImpl(DesktopWidgetWindow* o) : owner(o) {}

        ULONG STDMETHODCALLTYPE AddRef() override { return ++refCount; }
        ULONG STDMETHODCALLTYPE Release() override
        {
            ULONG c = --refCount;
            if (c == 0) delete this;
            return c;
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
        {
            if (!ppv) return E_POINTER;
            if (riid == IID_IUnknown || riid == IID_IDropTarget)
            {
                *ppv = static_cast<IDropTarget*>(this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }

        static bool ExtractApkPaths(IDataObject* pDataObj, std::vector<std::wstring>& out)
        {
            out.clear();
            if (!pDataObj) return false;
            FORMATETC fmt{ CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
            STGMEDIUM stg{};
            if (FAILED(pDataObj->GetData(&fmt, &stg)))
                return false;
            HDROP hDrop = static_cast<HDROP>(GlobalLock(stg.hGlobal));
            if (hDrop)
            {
                UINT count = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
                for (UINT i = 0; i < count; ++i)
                {
                    UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                    if (len > 0)
                    {
                        std::wstring path(len, L'\0');
                        DragQueryFileW(hDrop, i, path.data(), len + 1);
                        if (EndsWithApkIgnoreCase(path))
                            out.push_back(std::move(path));
                    }
                }
                GlobalUnlock(stg.hGlobal);
            }
            ReleaseStgMedium(&stg);
            return !out.empty();
        }

        HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* pDataObj, DWORD, POINTL, DWORD* pdwEffect) override
        {
            std::vector<std::wstring> apks;
            if (owner && ExtractApkPaths(pDataObj, apks))
            {
                *pdwEffect = DROPEFFECT_COPY;
                owner->OnExternalDragOver(true);
            }
            else
            {
                *pdwEffect = DROPEFFECT_NONE;
            }
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD* pdwEffect) override
        {
            *pdwEffect = (owner && owner->m_dropHoverActive) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE DragLeave() override
        {
            if (owner) owner->OnExternalDragOver(false);
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE Drop(IDataObject* pDataObj, DWORD, POINTL, DWORD* pdwEffect) override
        {
            if (owner) owner->OnExternalDragOver(false);
            std::vector<std::wstring> apks;
            if (owner && ExtractApkPaths(pDataObj, apks))
            {
                *pdwEffect = DROPEFFECT_COPY;
                owner->OnExternalApkDrop(apks);
            }
            else
            {
                *pdwEffect = DROPEFFECT_NONE;
            }
            return S_OK;
        }
    };

    DesktopWidgetWindow::DesktopWidgetWindow(
        std::shared_ptr<IWsaBackend> backend,
        ConfigChangedCallback onConfigChanged,
        RefreshAppsCallback onRefreshApps)
        : m_backend(std::move(backend))
        , m_onConfigChanged(std::move(onConfigChanged))
        , m_onRefreshApps(std::move(onRefreshApps))
        , m_dq(winrt::Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread())
    {
        m_pendingApks = WsaAppsStore::LoadPendingApks();
        UpdateAccentColorFromSystem();
    }

    DesktopWidgetWindow::~DesktopWidgetWindow()
    {
        Destroy();
    }

    double DesktopWidgetWindow::GetDpiScale() const
    {
        if (m_hwnd)
        {
            UINT dpi = GetDpiForWindow(m_hwnd);
            if (dpi > 0) return static_cast<double>(dpi) / 96.0;
        }
        return 1.0;
    }

    void DesktopWidgetWindow::UpdateAccentColorFromSystem()
    {
        try
        {
            auto bg = m_uiSettings.GetColorValue(UIColorType::Background);
            m_isDarkTheme = ColorLuminance(bg) < 0.5;

            auto accent = m_uiSettings.GetColorValue(UIColorType::Accent);
            auto light1 = m_uiSettings.GetColorValue(UIColorType::AccentLight1);
            auto light2 = m_uiSettings.GetColorValue(UIColorType::AccentLight2);
            winrt::Windows::UI::Color chosen =
                (ColorLuminance(accent) >= 0.45) ? accent :
                (ColorLuminance(light1) >= 0.48) ? light1 : light2;

            m_accentColor = D2D1::ColorF(chosen.R / 255.0f, chosen.G / 255.0f, chosen.B / 255.0f, 1.0f);
        }
        catch (...)
        {
            m_accentColor = D2D1::ColorF(0.96f, 0.51f, 0.40f, 1.0f);
        }
    }

    DesktopWidgetWindow::DesktopGridMetrics DesktopWidgetWindow::QueryDesktopGridMetrics() const
    {
        DesktopGridMetrics g{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &g.workArea, 0);
        if (g.workArea.right <= g.workArea.left || g.workArea.bottom <= g.workArea.top)
        {
            g.workArea = RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        }
        g.desktopRect = RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        if (g.desktopRect.right <= 0) g.desktopRect = g.workArea;

        const double scale = GetDpiScale();
        g.cellW = static_cast<int>(std::lround(75.0 * scale));
        g.cellH = static_cast<int>(std::lround(103.0 * scale));

        HWND progman = FindWindowW(L"Progman", nullptr);
        HWND defView = progman ? FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr) : nullptr;
        HWND hostHwnd = defView ? progman : nullptr;
        if (!defView)
        {
            DesktopEnumResult found{};
            EnumWindows(FindWorkerWWithDefViewProc, reinterpret_cast<LPARAM>(&found));
            hostHwnd = found.hostHwnd;
            defView = found.defViewHwnd;
        }
        g.hostHwnd = hostHwnd ? hostHwnd : progman;
        g.defViewHwnd = defView;
        g.listViewHwnd = defView ? FindWindowExW(defView, nullptr, L"SysListView32", nullptr) : nullptr;

        bool gotSpacing = false;
        if (g.listViewHwnd)
        {
            LRESULT sp = SendMessageW(g.listViewHwnd, LVM_GETITEMSPACING, FALSE, 0);
            int cw = static_cast<int>(LOWORD(sp));
            int ch = static_cast<int>(HIWORD(sp));
            if (cw >= 40 && cw <= 260 && ch >= 40 && ch <= 280)
            {
                g.cellW = cw;
                g.cellH = ch;
                gotSpacing = true;
            }
        }
        if (!gotSpacing)
        {
            ICONMETRICSW im{};
            im.cbSize = sizeof(im);
            if (SystemParametersInfoW(SPI_GETICONMETRICS, sizeof(im), &im, 0))
            {
                if (im.iHorzSpacing >= 40 && im.iHorzSpacing <= 260) g.cellW = im.iHorzSpacing;
                if (im.iVertSpacing >= 40 && im.iVertSpacing <= 280) g.cellH = im.iVertSpacing;
            }
        }

        g.originX = g.workArea.left + 2;
        g.originY = g.workArea.top + 2;
        const int workW = std::max<int>(1, g.workArea.right - g.workArea.left);
        const int workH = std::max<int>(1, g.workArea.bottom - g.workArea.top);
        // Allow the final desktop column/row whenever >= 75% of a cell fits in workArea
        g.maxCols = std::max<int>(4, (workW + g.cellW / 4) / std::max<int>(1, g.cellW));
        g.maxRows = std::max<int>(3, (workH + g.cellH / 4) / std::max<int>(1, g.cellH));

        // Auto-sync app icon size with live Windows Desktop icon size (Small=32 / Medium=48 / Large=96 / Ctrl+Wheel)!
        int regIconPx = static_cast<int>(std::lround(48.0 * scale));
        {
            HKEY hBag = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\Shell\\Bags\\1\\Desktop", 0, KEY_QUERY_VALUE, &hBag) == ERROR_SUCCESS)
            {
                DWORD val = 0, cb = sizeof(val), type = 0;
                if (RegQueryValueExW(hBag, L"IconSize", nullptr, &type, reinterpret_cast<BYTE*>(&val), &cb) == ERROR_SUCCESS &&
                    type == REG_DWORD && val >= 16 && val <= 256)
                {
                    regIconPx = static_cast<int>(std::lround(static_cast<double>(val) * scale));
                }
                RegCloseKey(hBag);
            }
        }
        int estFromCell = std::clamp<int>(g.cellH - static_cast<int>(std::lround(55.0 * scale)), 24, 128);
        g.desktopIconPx = (gotSpacing && std::abs(regIconPx - estFromCell) > 18) ? estFromCell : regIconPx;
        return g;
    }

    void DesktopWidgetWindow::QueryDesktopMaxGrid(int32_t& outMaxCols, int32_t& outMaxRows)
    {
        RECT workArea{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
        if (workArea.right <= workArea.left || workArea.bottom <= workArea.top)
            workArea = RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };

        double scale = 1.0;
        if (HDC hdc = GetDC(nullptr))
        {
            int dpiX = GetDeviceCaps(hdc, LOGPIXELSX);
            if (dpiX > 0) scale = static_cast<double>(dpiX) / 96.0;
            ReleaseDC(nullptr, hdc);
        }
        int cellW = static_cast<int>(std::lround(75.0 * scale));
        int cellH = static_cast<int>(std::lround(103.0 * scale));

        HWND progman = FindWindowW(L"Progman", nullptr);
        HWND defView = progman ? FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr) : nullptr;
        if (!defView)
        {
            DesktopEnumResult found{};
            EnumWindows(FindWorkerWWithDefViewProc, reinterpret_cast<LPARAM>(&found));
            defView = found.defViewHwnd;
        }
        HWND listView = defView ? FindWindowExW(defView, nullptr, L"SysListView32", nullptr) : nullptr;

        bool gotSpacing = false;
        if (listView)
        {
            LRESULT sp = SendMessageW(listView, LVM_GETITEMSPACING, FALSE, 0);
            int cw = static_cast<int>(LOWORD(sp));
            int ch = static_cast<int>(HIWORD(sp));
            if (cw >= 40 && cw <= 260 && ch >= 40 && ch <= 280)
            {
                cellW = cw;
                cellH = ch;
                gotSpacing = true;
            }
        }
        if (!gotSpacing)
        {
            ICONMETRICSW im{};
            im.cbSize = sizeof(im);
            if (SystemParametersInfoW(SPI_GETICONMETRICS, sizeof(im), &im, 0))
            {
                if (im.iHorzSpacing >= 40 && im.iHorzSpacing <= 260) cellW = im.iHorzSpacing;
                if (im.iVertSpacing >= 40 && im.iVertSpacing <= 280) cellH = im.iVertSpacing;
            }
        }

        const int workW = std::max<int>(1, workArea.right - workArea.left);
        const int workH = std::max<int>(1, workArea.bottom - workArea.top);
        outMaxCols = std::clamp<int32_t>((workW + cellW / 4) / std::max<int>(1, cellW), 2, 64);
        outMaxRows = std::clamp<int32_t>((workH + cellH / 4) / std::max<int>(1, cellH), 2, 40);
    }

    void DesktopWidgetWindow::ComputeTileDesktopSlots(int32_t appCols, int32_t appRows, int& outSlotsW, int& outSlotsH) const
    {
        auto g = QueryDesktopGridMetrics();
        // Strict 1:1 mapping: N desktop icon columns x M desktop icon rows = EXACTLY N x M Android apps!
        // No artificial 6x6 cap: expands up to the full desktop grid (g.maxCols x g.maxRows).
        outSlotsW = std::clamp(appCols, 2, std::max(2, g.maxCols));
        outSlotsH = std::clamp(appRows, 2, std::max(2, g.maxRows));
    }

    RECT DesktopWidgetWindow::ComputeDesktopTileRect(
        DesktopGridMetrics const& g, int gridX, int gridY, int slotsW, int slotsH) const
    {
        slotsW = std::clamp(slotsW, 2, std::max(2, g.maxCols));
        slotsH = std::clamp(slotsH, 2, std::max(2, g.maxRows));
        gridX = std::clamp(gridX, 0, std::max(0, g.maxCols - slotsW));
        gridY = std::clamp(gridY, 0, std::max(0, g.maxRows - slotsH));

        RECT rc{};
        rc.left = std::max<LONG>(g.workArea.left + kDesktopTileInsetPx, g.originX + gridX * g.cellW + kDesktopTileInsetPx);
        rc.top = std::max<LONG>(g.workArea.top + kDesktopTileInsetPx, g.originY + gridY * g.cellH + kDesktopTileInsetPx);
        rc.right = std::min<LONG>(g.workArea.right - kDesktopTileInsetPx, g.originX + (gridX + slotsW) * g.cellW - kDesktopTileInsetPx);
        rc.bottom = std::min<LONG>(g.workArea.bottom - kDesktopTileInsetPx, g.originY + (gridY + slotsH) * g.cellH - kDesktopTileInsetPx);
        return rc;
    }

    DesktopWidgetWindow::TileMetrics DesktopWidgetWindow::GetTileMetrics(float clientW, float clientH) const
    {
        TileMetrics m{};
        const int cols = std::max(2, m_config.cols);
        const int rows = std::max(2, m_config.rows);

        const float vpW = std::max(80.0f, clientW - kBorderPad * 2.0f);
        const float vpH = std::max(60.0f, clientH - kHeaderH - kBorderPad);
        const float availW = std::max(60.0f, vpW - kScrollRailW - kGridPad * 2.0f);
        const float availH = std::max(60.0f, vpH - kGridPad * 2.0f);

        // Exact division so EXACTLY `cols x rows` COMPLETE tiles fill the viewport with ZERO half-cut peeking rows!
        // When shrunk to 2 rows, adaptively scales tile & icon size down so the window NEVER expands into a 3rd row!
        m.tileW = std::max(34.0f, (availW - kTileGap * (cols - 1)) / static_cast<float>(cols));
        m.tileH = std::max(36.0f, (availH - kTileGap * (rows - 1)) / static_cast<float>(rows));

        // Auto-match live Windows Desktop icon size when space permits, and smoothly shrink when compact (e.g. 2 rows)!
        auto g = QueryDesktopGridMetrics();
        const float labelReserve = (m.tileH < 66.0f) ? 18.0f : 22.0f;
        const float maxFitIcon = std::max(18.0f, std::min(m.tileW - 10.0f, m.tileH - labelReserve));
        m.iconPx = std::floor(std::clamp(static_cast<float>(g.desktopIconPx), 18.0f, maxFitIcon));
        m.labelFont = (m.tileH < 66.0f || m.iconPx <= 32.0f) ? 10.0f : 11.0f;
        m.showLabel = true;
        return m;
    }

    // Automatically moves Windows Desktop icons out of the desktop grid cells occupied by our tile!
    void DesktopWidgetWindow::DisplaceOverlappingDesktopIcons(
        DesktopGridMetrics const& g, int gridX, int gridY, int slotsW, int slotsH)
    {
        if (!g.listViewHwnd || g.maxCols <= 0 || g.maxRows <= 0)
            return;

        // Skip if user has Auto-Arrange enabled on Windows Desktop (Explorer overrides manual moves)
        LONG_PTR lvStyle = GetWindowLongPtrW(g.listViewHwnd, GWL_STYLE);
        if ((lvStyle & LVS_AUTOARRANGE) != 0)
            return;

        const int count = static_cast<int>(SendMessageW(g.listViewHwnd, LVM_GETITEMCOUNT, 0, 0));
        if (count <= 0 || count > 2000)
            return;

        DWORD explorerPid = 0;
        GetWindowThreadProcessId(g.listViewHwnd, &explorerPid);
        if (explorerPid == 0)
            return;

        HANDLE hProc = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, explorerPid);
        if (!hProc)
            return;

        void* remotePt = VirtualAllocEx(hProc, nullptr, sizeof(POINT), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!remotePt)
        {
            CloseHandle(hProc);
            return;
        }

        struct IconSlot { int index; int col; int row; bool overlaps; };
        std::vector<IconSlot> icons;
        icons.reserve(count);
        std::vector<uint8_t> occupied(static_cast<size_t>(g.maxCols) * g.maxRows, 0);

        // 1) Mark tile's occupied desktop slots
        for (int r = gridY; r < std::min(g.maxRows, gridY + slotsH); ++r)
        {
            for (int c = gridX; c < std::min(g.maxCols, gridX + slotsW); ++c)
            {
                if (r >= 0 && c >= 0)
                    occupied[static_cast<size_t>(r) * g.maxCols + c] = 1;
            }
        }

        // 2) Read every desktop icon's current grid slot
        for (int i = 0; i < count; ++i)
        {
            if (SendMessageW(g.listViewHwnd, LVM_GETITEMPOSITION, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(remotePt)))
            {
                POINT pt{};
                SIZE_T rd = 0;
                if (ReadProcessMemory(hProc, remotePt, &pt, sizeof(pt), &rd) && rd == sizeof(pt))
                {
                    int col = std::clamp<int>(static_cast<int>(std::lround((pt.x - g.originX) / static_cast<double>(g.cellW))), 0, g.maxCols - 1);
                    int row = std::clamp<int>(static_cast<int>(std::lround((pt.y - g.originY) / static_cast<double>(g.cellH))), 0, g.maxRows - 1);
                    bool hit = (col >= gridX && col < gridX + slotsW && row >= gridY && row < gridY + slotsH);
                    icons.push_back(IconSlot{ i, col, row, hit });
                    if (!hit)
                        occupied[static_cast<size_t>(row) * g.maxCols + col] = 1;
                }
            }
        }

        // 3) Move overlapping icons into the nearest free desktop grid slot!
        for (auto const& ic : icons)
        {
            if (!ic.overlaps) continue;
            int bestCol = -1, bestRow = -1;
            int bestDist2 = INT_MAX;
            for (int r = 0; r < g.maxRows; ++r)
            {
                for (int c = 0; c < g.maxCols; ++c)
                {
                    if (occupied[static_cast<size_t>(r) * g.maxCols + c])
                        continue;
                    int dc = c - ic.col;
                    int dr = r - ic.row;
                    int d2 = dc * dc + dr * dr;
                    if (d2 < bestDist2)
                    {
                        bestDist2 = d2;
                        bestCol = c;
                        bestRow = r;
                    }
                }
            }
            if (bestCol >= 0 && bestRow >= 0)
            {
                occupied[static_cast<size_t>(bestRow) * g.maxCols + bestCol] = 1;
                POINT dst{};
                dst.x = g.originX + bestCol * g.cellW;
                dst.y = g.originY + bestRow * g.cellH;
                SIZE_T wr = 0;
                if (WriteProcessMemory(hProc, remotePt, &dst, sizeof(dst), &wr) && wr == sizeof(dst))
                {
                    SendMessageW(g.listViewHwnd, LVM_SETITEMPOSITION32, static_cast<WPARAM>(ic.index), reinterpret_cast<LPARAM>(remotePt));
                }
            }
        }

        VirtualFreeEx(hProc, remotePt, 0, MEM_RELEASE);
        CloseHandle(hProc);
    }

    void DesktopWidgetWindow::EnsureGraphicsResources()
    {
        if (!m_d2dFactory)
            D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, reinterpret_cast<void**>(m_d2dFactory.put()));
        if (!m_d3dDevice)
        {
            const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
            D3D_FEATURE_LEVEL fl{};
            HRESULT hr = D3D11CreateDevice(
                nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0,
                D3D11_SDK_VERSION, m_d3dDevice.put(), &fl, nullptr);
            if (FAILED(hr))
            {
                D3D11CreateDevice(
                    nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0,
                    D3D11_SDK_VERSION, m_d3dDevice.put(), &fl, nullptr);
            }
        }
        if (m_d2dFactory && m_d3dDevice && !m_d2dDevice)
        {
            ComPtr<IDXGIDevice> dxgiDev;
            if (SUCCEEDED(m_d3dDevice->QueryInterface(IID_PPV_ARGS(dxgiDev.put()))) && dxgiDev)
                m_d2dFactory->CreateDevice(dxgiDev.get(), m_d2dDevice.put());
        }
        if (!m_dwriteFactory)
            DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(m_dwriteFactory.put()));
        if (!m_wicFactory)
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(m_wicFactory.put()));

        if (m_dwriteFactory && !m_tfHeader)
        {
            m_dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"zh-CN", m_tfHeader.put());
            if (m_tfHeader) m_tfHeader->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            m_dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, 10.5f, L"zh-CN", m_tfDot.put());
            if (m_tfDot)
            {
                m_tfDot->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                m_tfDot->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }

            m_dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"zh-CN", m_tfLabel.put());
            if (m_tfLabel)
            {
                m_tfLabel->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                m_tfLabel->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                m_tfLabel->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
                ComPtr<IDWriteInlineObject> ellipsis;
                if (SUCCEEDED(m_dwriteFactory->CreateEllipsisTrimmingSign(m_tfLabel.get(), ellipsis.put())))
                    m_tfLabel->SetTrimming(&trim, ellipsis.get());
            }

            m_dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"zh-CN", m_tfToast.put());
            if (m_tfToast)
            {
                m_tfToast->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                m_tfToast->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
    }

    void DesktopWidgetWindow::LoadWallpaperBlurCache()
    {
        // Obsolete: native DWM GPU real-time Acrylic (SetWindowCompositionAttribute) handles
        // live static/slideshow/video wallpaper blur directly in hardware with zero CPU cache!
    }

    void DesktopWidgetWindow::DecodeInstalledIconsCache()
    {
        EnsureGraphicsResources();
        if (!m_wicFactory) return;

        for (auto const& app : m_installedApps)
        {
            if (app.packageName.empty() || app.iconBase64.empty())
                continue;
            const size_t iconHash = std::hash<std::wstring>{}(app.iconBase64);
            auto existing = m_iconCache.find(app.packageName);
            if (existing != m_iconCache.end() && existing->second.iconHash == iconHash)
                continue;

            try
            {
                auto buf = CryptographicBuffer::DecodeFromBase64String(hstring{ app.iconBase64 });
                com_array<uint8_t> bytes;
                CryptographicBuffer::CopyToByteArray(buf, bytes);
                if (bytes.empty()) continue;

                ComPtr<IWICStream> stream;
                if (FAILED(m_wicFactory->CreateStream(stream.put())) || !stream) continue;
                if (FAILED(stream->InitializeFromMemory(bytes.data(), static_cast<DWORD>(bytes.size())))) continue;

                ComPtr<IWICBitmapDecoder> decoder;
                if (FAILED(m_wicFactory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnLoad, decoder.put())) || !decoder)
                    continue;
                ComPtr<IWICBitmapFrameDecode> frame;
                if (FAILED(decoder->GetFrame(0, frame.put())) || !frame) continue;

                ComPtr<IWICFormatConverter> conv;
                if (FAILED(m_wicFactory->CreateFormatConverter(conv.put())) || !conv) continue;
                if (FAILED(conv->Initialize(frame.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
                    continue;

                ComPtr<IWICBitmap> bmp;
                if (SUCCEEDED(m_wicFactory->CreateBitmapFromSource(conv.get(), WICBitmapCacheOnLoad, bmp.put())) && bmp)
                {
                    CachedIcon ci{};
                    ci.fullBitmap = bmp;
                    ci.iconHash = iconHash;
                    m_iconCache[app.packageName] = std::move(ci);
                }
            }
            catch (...) {}
        }
    }

    // High-quality WIC bicubic downscale to exact integer pixel size -> razor-sharp icons with zero bilinear blur!
    IWICBitmap* DesktopWidgetWindow::GetCrispScaledIcon(std::wstring const& pkg, int targetPx)
    {
        auto it = m_iconCache.find(pkg);
        if (it == m_iconCache.end() || !it->second.fullBitmap || targetPx <= 0)
            return nullptr;
        if (it->second.scaledBitmap && it->second.scaledPx == targetPx)
            return it->second.scaledBitmap.get();
        if (!m_wicFactory)
            return it->second.fullBitmap.get();

        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(m_wicFactory->CreateBitmapScaler(scaler.put())) && scaler &&
            SUCCEEDED(scaler->Initialize(it->second.fullBitmap.get(), static_cast<UINT>(targetPx), static_cast<UINT>(targetPx),
                                         WICBitmapInterpolationModeHighQualityCubic)))
        {
            ComPtr<IWICBitmap> scaled;
            if (SUCCEEDED(m_wicFactory->CreateBitmapFromSource(scaler.get(), WICBitmapCacheOnLoad, scaled.put())) && scaled)
            {
                it->second.scaledBitmap = scaled;
                it->second.scaledPx = targetPx;
                return it->second.scaledBitmap.get();
            }
        }
        return it->second.fullBitmap.get();
    }

    void DesktopWidgetWindow::EnsureWindowCreated()
    {
        if (m_hwnd)
            return;

        EnsureGraphicsResources();

        try
        {
            // Pure WinAppSDK Window shell (ZERO XAML controls, ZERO CoreMessaging.dll conflict!):
            //  - Gives 100% crash-free, zero-flicker Windows 11 native DesktopAcrylicController blur (identical to OpenWsa main window!)
            //  - Hosts our GPU Direct2D CompositionDrawingSurface directly via ElementCompositionPreview!
            //  - All mouse / drag / wheel / OLE APK drop events route straight to our proven Win32 HandleWindowMessage!
            m_hostWindow = winrt::Microsoft::UI::Xaml::Window();
            m_hostWindow.Title(openwsa::i18n::Tr(L"OpenWsa 桌面小组件"));

            m_hostGrid = winrt::Microsoft::UI::Xaml::Controls::Grid();
            // Invisible 1/255 alpha hit-target so WinUI 3 reliably routes 100% of pointer/wheel/drop events to m_hostGrid!
            m_hostGrid.Background(winrt::Microsoft::UI::Xaml::Media::SolidColorBrush(winrt::Windows::UI::Color{ 1, 0, 0, 0 }));
            m_hostGrid.AllowDrop(true);
            m_hostWindow.Content(m_hostGrid);

            auto weakSelf = weak_from_this();
            m_hostGrid.PointerPressed([weakSelf](auto const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args)
            {
                auto s = weakSelf.lock();
                if (!s || !s->m_hwnd) return;
                auto cp = args.GetCurrentPoint(s->m_hostGrid);
                auto props = cp.Properties();
                const double scale = s->GetDpiScale();
                const int px = static_cast<int>(std::lround(cp.Position().X * scale));
                const int py = static_cast<int>(std::lround(cp.Position().Y * scale));
                if (props.IsRightButtonPressed())
                {
                    s->m_pendingRightClick = true;
                    args.Handled(true);
                    return;
                }
                if (props.IsLeftButtonPressed())
                {
                    s->m_pendingRightClick = false;
                    s->HandleWindowMessage(s->m_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(px, py));
                    if (s->m_dragAction != DragAction::None)
                    {
                        try { s->m_hostGrid.CapturePointer(args.Pointer()); } catch (...) {}
                    }
                    args.Handled(true);
                }
            });
            m_hostGrid.PointerMoved([weakSelf](auto const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args)
            {
                auto s = weakSelf.lock();
                if (!s || !s->m_hwnd) return;
                auto cp = args.GetCurrentPoint(s->m_hostGrid);
                const double scale = s->GetDpiScale();
                const int px = static_cast<int>(std::lround(cp.Position().X * scale));
                const int py = static_cast<int>(std::lround(cp.Position().Y * scale));
                s->HandleWindowMessage(s->m_hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(px, py));

                // Update native WinUI 3 InputSystemCursor so edge resize (↔ / ↕), header move (✥), and badge (👆) are crystal clear!
                using winrt::Microsoft::UI::Input::InputSystemCursor;
                using winrt::Microsoft::UI::Input::InputSystemCursorShape;
                InputSystemCursorShape wantShape = InputSystemCursorShape::Arrow;
                if (s->m_dragAction == DragAction::ResizeLeft || s->m_dragAction == DragAction::ResizeRight)
                    wantShape = InputSystemCursorShape::SizeWestEast;
                else if (s->m_dragAction == DragAction::ResizeTop || s->m_dragAction == DragAction::ResizeBottom)
                    wantShape = InputSystemCursorShape::SizeNorthSouth;
                else if (s->m_dragAction == DragAction::MoveTile)
                    wantShape = InputSystemCursorShape::SizeAll;
                else if (s->m_dragAction == DragAction::None)
                {
                    POINT pt{ px, py };
                    int edge = s->HitTestEdge(pt, s->m_winW, s->m_winH);
                    if (edge == 1 || edge == 2) wantShape = InputSystemCursorShape::SizeWestEast;
                    else if (edge == 3 || edge == 4) wantShape = InputSystemCursorShape::SizeNorthSouth;
                    else if (s->HitTestDot(pt)) wantShape = InputSystemCursorShape::Hand;
                    else if (s->HitTestHeader(pt)) wantShape = InputSystemCursorShape::SizeAll;
                }
                if (s->m_curCursorShape != static_cast<int>(wantShape))
                {
                    s->m_curCursorShape = static_cast<int>(wantShape);
                    try
                    {
                        s->m_hostGrid.as<winrt::Microsoft::UI::Xaml::IUIElementProtected>()
                            .ProtectedCursor(InputSystemCursor::Create(wantShape));
                    }
                    catch (...) {}
                }
                args.Handled(true);
            });
            m_hostGrid.PointerReleased([weakSelf](auto const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args)
            {
                auto s = weakSelf.lock();
                if (!s || !s->m_hwnd) return;
                auto cp = args.GetCurrentPoint(s->m_hostGrid);
                const double scale = s->GetDpiScale();
                const int px = static_cast<int>(std::lround(cp.Position().X * scale));
                const int py = static_cast<int>(std::lround(cp.Position().Y * scale));
                try { s->m_hostGrid.ReleasePointerCaptures(); } catch (...) {}
                if (s->m_pendingRightClick)
                {
                    s->m_pendingRightClick = false;
                    s->HandleWindowMessage(s->m_hwnd, WM_RBUTTONUP, 0, MAKELPARAM(px, py));
                }
                else
                {
                    s->HandleWindowMessage(s->m_hwnd, WM_LBUTTONUP, 0, MAKELPARAM(px, py));
                }
                args.Handled(true);
            });
            m_hostGrid.PointerCanceled([weakSelf](auto const&, auto const&)
            {
                if (auto s = weakSelf.lock())
                {
                    try { s->m_hostGrid.ReleasePointerCaptures(); } catch (...) {}
                    s->EndActiveDrag(true);
                }
            });
            m_hostGrid.PointerCaptureLost([weakSelf](auto const&, auto const&)
            {
                if (auto s = weakSelf.lock())
                {
                    if (s->m_dragAction != DragAction::None)
                        s->EndActiveDrag(true);
                }
            });
            m_hostGrid.PointerWheelChanged([weakSelf](auto const&, winrt::Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args)
            {
                auto s = weakSelf.lock();
                if (!s || !s->m_hwnd) return;
                int delta = args.GetCurrentPoint(s->m_hostGrid).Properties().MouseWheelDelta();
                s->HandleWindowMessage(s->m_hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<short>(delta)), 0);
                args.Handled(true);
            });
            m_hostGrid.PointerExited([weakSelf](auto const&, auto const&)
            {
                if (auto s = weakSelf.lock(); s && s->m_hwnd)
                {
                    if (s->m_dragAction == DragAction::None && s->m_curCursorShape != static_cast<int>(winrt::Microsoft::UI::Input::InputSystemCursorShape::Arrow))
                    {
                        s->m_curCursorShape = static_cast<int>(winrt::Microsoft::UI::Input::InputSystemCursorShape::Arrow);
                        try
                        {
                            s->m_hostGrid.as<winrt::Microsoft::UI::Xaml::IUIElementProtected>()
                                .ProtectedCursor(winrt::Microsoft::UI::Input::InputSystemCursor::Create(winrt::Microsoft::UI::Input::InputSystemCursorShape::Arrow));
                        }
                        catch (...) {}
                    }
                    s->HandleWindowMessage(s->m_hwnd, WM_MOUSELEAVE, 0, 0);
                }
            });
            m_hostGrid.DragOver([weakSelf](auto const&, winrt::Microsoft::UI::Xaml::DragEventArgs const& args)
            {
                if (auto s = weakSelf.lock())
                {
                    if (args.DataView().Contains(winrt::Windows::ApplicationModel::DataTransfer::StandardDataFormats::StorageItems()))
                    {
                        args.AcceptedOperation(winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::Copy);
                        args.Handled(true);
                        s->OnExternalDragOver(true);
                    }
                }
            });
            m_hostGrid.DragLeave([weakSelf](auto const&, auto const&)
            {
                if (auto s = weakSelf.lock())
                    s->OnExternalDragOver(false);
            });
            m_hostGrid.Drop([weakSelf](auto const&, winrt::Microsoft::UI::Xaml::DragEventArgs const& args)
            {
                auto s = weakSelf.lock();
                if (!s) return;
                s->OnExternalDragOver(false);
                args.Handled(true);
                if (!args.DataView().Contains(winrt::Windows::ApplicationModel::DataTransfer::StandardDataFormats::StorageItems()))
                {
                    args.AcceptedOperation(winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::None);
                    return;
                }
                args.AcceptedOperation(winrt::Windows::ApplicationModel::DataTransfer::DataPackageOperation::Copy);
                auto deferral = args.GetDeferral();
                auto dq = s->m_dq;
                auto completed = std::make_shared<std::atomic<bool>>(false);
                auto completeDeferralOnUi = [dq, deferral, completed]()
                {
                    if (completed->exchange(true, std::memory_order_acq_rel))
                        return;
                    // CRITICAL: WinUI 3 DragOperationDeferral::Complete() is thread-affine and MUST run
                    // on the UI DispatcherQueue thread! Calling it directly from op.Completed()'s ThreadPool
                    // MTA thread threw RPC_E_WRONG_THREAD, leaving Explorer's "复制" drag ghost stuck on screen!
                    if (dq)
                    {
                        bool queued = false;
                        try
                        {
                            queued = dq.TryEnqueue([deferral]()
                            {
                                try { deferral.Complete(); } catch (...) {}
                            });
                        }
                        catch (...) {}
                        if (queued)
                            return;
                    }
                    try { deferral.Complete(); } catch (...) {}
                };
                try
                {
                    auto op = args.DataView().GetStorageItemsAsync();
                    op.Completed([weakSelf, dq, completeDeferralOnUi](auto const& asyncOp, auto status)
                    {
                        std::vector<std::wstring> apks;
                        try
                        {
                            if (status == winrt::Windows::Foundation::AsyncStatus::Completed)
                            {
                                for (auto const& item : asyncOp.GetResults())
                                {
                                    std::wstring p{ item.Path().c_str() };
                                    if (EndsWithApkIgnoreCase(p))
                                        apks.push_back(std::move(p));
                                }
                            }
                        }
                        catch (...) {}
                        // ALWAYS complete Explorer's OLE drop deferral on the UI thread FIRST so the
                        // floating "复制" drag ghost disappears immediately and never locks Desktop Shell!
                        completeDeferralOnUi();
                        if (!apks.empty() && dq)
                        {
                            try
                            {
                                dq.TryEnqueue([weakSelf, apks = std::move(apks)]()
                                {
                                    if (auto st = weakSelf.lock())
                                        st->OnExternalApkDrop(apks);
                                });
                            }
                            catch (...) {}
                        }
                    });
                }
                catch (...)
                {
                    completeDeferralOnUi();
                }
            });

            auto appWin = m_hostWindow.AppWindow();
            appWin.IsShownInSwitchers(false);
            if (auto presenter = appWin.Presenter().try_as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>())
            {
                presenter.SetBorderAndTitleBar(false, false);
                presenter.IsResizable(false);
                presenter.IsMinimizable(false);
                presenter.IsMaximizable(false);
            }

            if (auto native = m_hostWindow.try_as<IWindowNative>())
                native->get_WindowHandle(&m_hwnd);

            // Activate once so WinAppSDK initializes its Composition & child input bridges,
            // then strip ALL Win32 window borders/titlebar frames cleanly and make EVERY child bridge
            // hit-test transparent so 100% of mouse/drag/wheel/OLE events go straight to m_hwnd!
            if (m_hwnd)
            {
                LONG_PTR style = GetWindowLongPtrW(m_hwnd, GWL_STYLE);
                style &= ~(WS_CAPTION | WS_THICKFRAME | WS_BORDER | WS_DLGFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU);
                style |= WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
                SetWindowLongPtrW(m_hwnd, GWL_STYLE, style);

                LONG_PTR ex = GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
                ex &= ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);
                ex |= WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
                SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, ex);

                SetWindowSubclass(m_hwnd, DesktopTileSubclassProc, kWidgetMainSubclassId, reinterpret_cast<DWORD_PTR>(this));
                m_hostWindow.Activate();
                SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

                // Subclass WinUI child HWNDs for WM_SETCURSOR only (shows crisp resize/hand cursors on edges & dot!)
                m_bridgeChildHwnds.clear();
                struct ChildSubCtx { std::vector<HWND>* vec; DWORD_PTR selfPtr; };
                ChildSubCtx subCtx{ &m_bridgeChildHwnds, reinterpret_cast<DWORD_PTR>(this) };
                EnumChildWindows(m_hwnd, [](HWND child, LPARAM lp) -> BOOL
                {
                    auto* ctx = reinterpret_cast<ChildSubCtx*>(lp);
                    if (child && ctx && ctx->vec)
                    {
                        SetWindowSubclass(child, BridgePassThroughSubclassProc, kWidgetBridgeSubclassId, ctx->selfPtr);
                        ctx->vec->push_back(child);
                    }
                    return TRUE;
                }, reinterpret_cast<LPARAM>(&subCtx));

                EnsureCompositionVisuals();

                // NOTE: Do NOT call RegisterDragDrop(m_hwnd, m_dropTarget) alongside WinUI 3's m_hostGrid.AllowDrop(true)!
                // Dual OLE drop registration on the same window races with Explorer's IDropTargetHelper and orphans
                // the floating "复制" drag ghost on the Windows Desktop. m_hostGrid.Drop handles APK drops cleanly alone!
                SetTimer(m_hwnd, kTimerDesktopSync, 1500, nullptr);

                try
                {
                    auto weak = weak_from_this();
                    m_colorChangedToken = m_uiSettings.ColorValuesChanged([weak](auto const&, auto const&)
                    {
                        if (auto self = weak.lock())
                        {
                            if (self->m_dq)
                            {
                                self->m_dq.TryEnqueue([weak]()
                                {
                                    if (auto s = weak.lock())
                                    {
                                        s->UpdateAccentColorFromSystem();
                                        s->ApplyNativeDwmBackdrop();
                                        s->RenderLayered();
                                    }
                                });
                            }
                        }
                    });
                }
                catch (...) {}
            }
        }
        catch (...) {}
    }

    void DesktopWidgetWindow::EnsureCompositionVisuals()
    {
        if (!m_hwnd || !m_hostGrid || m_contentVisual)
            return;

        EnsureGraphicsResources();
        if (!m_d2dDevice)
            return;

        try
        {
            if (!m_compositor)
                m_compositor = winrt::Microsoft::UI::Xaml::Hosting::ElementCompositionPreview::GetElementVisual(m_hostGrid).Compositor();

            auto compInterop = m_compositor.as<winrt::Microsoft::UI::Composition::ICompositorInterop>();
            if (!m_compGraphicsDevice)
            {
                compInterop->CreateGraphicsDevice(m_d2dDevice.get(), &m_compGraphicsDevice);
            }

            if (m_compGraphicsDevice && !m_contentVisual)
            {
                const int initW = std::max(16, m_winW);
                const int initH = std::max(16, m_winH);
                m_compSurface = m_compGraphicsDevice.CreateDrawingSurface(
                    winrt::Windows::Foundation::Size{ static_cast<float>(initW), static_cast<float>(initH) },
                    winrt::Microsoft::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
                    winrt::Microsoft::Graphics::DirectX::DirectXAlphaMode::Premultiplied);
                m_surfaceW = initW;
                m_surfaceH = initH;

                auto brush = m_compositor.CreateSurfaceBrush(m_compSurface);
                brush.Stretch(winrt::Microsoft::UI::Composition::CompositionStretch::None);
                m_contentVisual = m_compositor.CreateSpriteVisual();
                m_contentVisual.Brush(brush);
                m_contentVisual.Size({ static_cast<float>(initW), static_cast<float>(initH) });
                winrt::Microsoft::UI::Xaml::Hosting::ElementCompositionPreview::SetElementChildVisual(m_hostGrid, m_contentVisual);
            }
        }
        catch (...) {}
    }

    void DesktopWidgetWindow::ApplyNativeDwmBackdrop()
    {
        if (!m_hwnd || !m_hostWindow) return;
        EnsureCompositionVisuals();

        const bool showOrbOnly = (m_config.mode == WidgetMode::FloatingOrb && !m_orbExpanded);
        const int32_t blurPct = std::clamp(m_config.blurLevel, 0, 100);
        const bool wantBlur = (!showOrbOnly && m_config.backdrop != WidgetBackdrop::PureTransparent && blurPct > 0);

        // Also attach WM_SETCURSOR hook to any child bridge WinUI may have lazily created after Activate()
        struct ChildSubCtx2 { std::vector<HWND>* vec; DWORD_PTR selfPtr; };
        ChildSubCtx2 subCtx2{ &m_bridgeChildHwnds, reinterpret_cast<DWORD_PTR>(this) };
        EnumChildWindows(m_hwnd, [](HWND child, LPARAM lp) -> BOOL
        {
            auto* ctx = reinterpret_cast<ChildSubCtx2*>(lp);
            if (child && ctx && ctx->vec && std::find(ctx->vec->begin(), ctx->vec->end(), child) == ctx->vec->end())
            {
                SetWindowSubclass(child, BridgePassThroughSubclassProc, kWidgetBridgeSubclassId, ctx->selfPtr);
                ctx->vec->push_back(child);
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&subCtx2));

        // Exact Windows 11 native 8px rounded corners + remove default system border
        constexpr DWORD kDwmwaCornerPref = 33;
        constexpr DWORD kDwmwaBorderColor = 34;
        constexpr DWORD kDwmwcpDoNotRound = 1;
        constexpr DWORD kDwmwcpRound = 2;
        constexpr COLORREF kDwmwaColorNone = 0xFFFFFFFEu;
        const DWORD cornerPref = showOrbOnly ? kDwmwcpDoNotRound : kDwmwcpRound;
        DwmSetWindowAttribute(m_hwnd, kDwmwaCornerPref, &cornerPref, sizeof(cornerPref));
        DwmSetWindowAttribute(m_hwnd, kDwmwaBorderColor, &kDwmwaColorNone, sizeof(kDwmwaColorNone));

        try
        {
            auto target = m_hostWindow.as<winrt::Microsoft::UI::Composition::ICompositionSupportsSystemBackdrop>();

            // Create OS Windows::UI::Composition::Compositor on a DEDICATED DispatcherQueue thread
            // (DQTYPE_THREAD_DEDICATED -> ZERO collision with WinUI 3's CoreMessagingXP.dll UI thread!):
            //  1) m_transparentBackdropBrush: pure alpha=0 brush
            //  2) m_blurEffectBrush: live 144Hz GPU HostBackdropBrush -> GaussianBlur (0..36px) -> ArithmeticComposite (0..1 alpha)
            //     At 0%: Fade.Source2Amount=0.0 -> RGBA(0,0,0,0) = 100% PURE CRYSTAL TRANSPARENT!
            //     Across 0%..100%: NEVER detaches SystemBackdrop or toggles DWM state -> ZERO black flash/tear!
            if (!m_osCompositor)
            {
                try
                {
                    if (!m_osDqController)
                        m_osDqController = winrt::Windows::System::DispatcherQueueController::CreateOnDedicatedThread();

                    if (m_osDqController)
                    {
                        HANDLE hDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                        if (hDone)
                        {
                            winrt::Windows::UI::Composition::Compositor createdComp{ nullptr };
                            winrt::Windows::UI::Composition::CompositionBrush createdTrans{ nullptr };
                            winrt::Windows::UI::Composition::CompositionEffectBrush createdBlur{ nullptr };
                            std::string diagNote;

                            bool enqueued = m_osDqController.DispatcherQueue().TryEnqueue([&]()
                            {
                                try
                                {
                                    createdComp = winrt::Windows::UI::Composition::Compositor();
                                    createdTrans = createdComp.CreateColorBrush(winrt::Windows::UI::Color{ 0, 0, 0, 0 });

                                    auto blurEffect = winrt::make_self<CustomGaussianBlurEffect>();
                                    blurEffect->m_name = L"Blur";
                                    blurEffect->m_blurAmount = 0.0f;
                                    blurEffect->m_source = winrt::Windows::UI::Composition::CompositionEffectSourceParameter(L"Backdrop");

                                    auto fadeEffect = winrt::make_self<CustomArithmeticCompositeEffect>();
                                    fadeEffect->m_name = L"Fade";
                                    fadeEffect->m_c1 = 0.0f;
                                    fadeEffect->m_c2 = 0.0f;
                                    fadeEffect->m_c3 = 0.0f;
                                    fadeEffect->m_c4 = 0.0f;
                                    fadeEffect->m_clampOutput = true;
                                    fadeEffect->m_source1 = winrt::Windows::UI::Composition::CompositionEffectSourceParameter(L"Clear");
                                    fadeEffect->m_source2 = blurEffect.as<winrt::Windows::Graphics::Effects::IGraphicsEffectSource>();

                                    auto factory = createdComp.CreateEffectFactory(
                                        fadeEffect.as<winrt::Windows::Graphics::Effects::IGraphicsEffect>(),
                                        { L"Blur.BlurAmount", L"Fade.Source2Amount" });
                                    auto effectBrush = factory.CreateBrush();
                                    effectBrush.SetSourceParameter(L"Backdrop", createdComp.CreateHostBackdropBrush());
                                    effectBrush.SetSourceParameter(L"Clear", createdTrans);
                                    createdBlur = effectBrush;
                                    diagNote = "OK: dedicated OS Compositor + GaussianBlur + ArithmeticComposite created";
                                }
                                catch (winrt::hresult_error const& e)
                                {
                                    diagNote = "FAIL hr=" + std::to_string(static_cast<int32_t>(e.code())) + " msg=" + winrt::to_string(e.message());
                                }
                                catch (...)
                                {
                                    diagNote = "FAIL unknown exception";
                                }
                                SetEvent(hDone);
                            });

                            if (enqueued)
                            {
                                WaitForSingleObject(hDone, 2000);
                                m_osCompositor = createdComp;
                                m_transparentBackdropBrush = createdTrans;
                                m_blurEffectBrush = createdBlur;
                                LogBlurDiag(diagNote);
                            }
                            else
                            {
                                LogBlurDiag("FAIL TryEnqueue on dedicated OS DQ");
                            }
                            CloseHandle(hDone);
                        }
                    }
                }
                catch (winrt::hresult_error const& e)
                {
                    LogBlurDiag("FAIL CreateOnDedicatedThread hr=" + std::to_string(static_cast<int32_t>(e.code())));
                }
                catch (...)
                {
                    LogBlurDiag("FAIL CreateOnDedicatedThread unknown");
                }
            }

            if (showOrbOnly)
            {
                if (m_acrylicController && m_acrylicAttached)
                {
                    m_acrylicController.RemoveAllSystemBackdropTargets();
                    m_acrylicAttached = false;
                }
                m_usingCustomBlurBrush = false;

                if (!m_usingOrbTransparentMode)
                {
                    HRGN rgn = CreateRectRgn(-2, -2, -1, -1);
                    DWM_BLURBEHIND bb{};
                    bb.dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION;
                    bb.fEnable = TRUE;
                    bb.hRgnBlur = rgn;
                    DwmEnableBlurBehindWindow(m_hwnd, &bb);
                    if (rgn) DeleteObject(rgn);

                    MARGINS fullGlass{ -1, -1, -1, -1 };
                    DwmExtendFrameIntoClientArea(m_hwnd, &fullGlass);

                    if (m_transparentBackdropBrush)
                        target.SystemBackdrop(m_transparentBackdropBrush);
                    else
                        target.SystemBackdrop(nullptr);

                    m_usingOrbTransparentMode = true;
                    InvalidateRect(m_hwnd, nullptr, TRUE);
                    UpdateWindow(m_hwnd);
                }
            }
            else if (m_blurEffectBrush)
            {
                const int32_t effectivePct = (m_config.backdrop == WidgetBackdrop::PureTransparent) ? 0 : blurPct;
                const float t = static_cast<float>(effectivePct) / 100.0f;

                // Two-stage ultra-natural continuous transition from 0% (100% pure crystal transparent!) -> 100% (deep silky blur):
                //  - 0%:           blurAlpha = 0.00, sigma = 0.00px -> outputs RGBA(0,0,0,0), 100% pure crystal clear wallpaper!
                //  - 1% -> 25%:    blurAlpha smoothsteps 0.00 -> 1.00 WHILE sigma gently grows 0.4px -> 6.5px (zero sudden jump!)
                //  - 25% -> 100%:  blurAlpha = 1.00, sigma smoothly climbs 6.5px -> 36.0px (airy glass -> heavy frosted blur!)
                float blurAlpha = 0.0f;
                float sigma = 0.0f;
                if (effectivePct > 0)
                {
                    const float u = std::clamp(t / 0.25f, 0.0f, 1.0f);
                    blurAlpha = u * u * (3.0f - 2.0f * u); // C1 smoothstep 0 -> 1 over 0%..25%
                    sigma = 0.35f + std::pow(t, 1.65f) * 71.65f; // 0.35px (1%) -> 23px (50%) -> 72px (100% deep creamy blur!)
                }

                m_blurEffectBrush.Properties().InsertScalar(L"Blur.BlurAmount", sigma);
                m_blurEffectBrush.Properties().InsertScalar(L"Fade.Source2Amount", blurAlpha);

                if (m_acrylicController && m_acrylicAttached)
                {
                    m_acrylicController.RemoveAllSystemBackdropTargets();
                    m_acrylicAttached = false;
                }
                if (m_usingOrbTransparentMode || !m_usingCustomBlurBrush)
                {
                    // CRITICAL: Keep BOTH off-screen 1x1 DwmEnableBlurBehindWindow AND DwmExtendFrameIntoClientArea(-1)
                    // permanently enabled so WinUIDesktopWin32WindowClass exposes a true per-pixel alpha channel to DWM:
                    //  - At Fade.Source2Amount=0.0 (0%) -> 100% crystal transparent with ZERO opaque GDI backing!
                    //  - Across 0%..100% -> NEVER toggles DWM state -> ZERO black bar tear/flash!
                    HRGN rgn = CreateRectRgn(-2, -2, -1, -1);
                    DWM_BLURBEHIND bb{};
                    bb.dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION;
                    bb.fEnable = TRUE;
                    bb.hRgnBlur = rgn;
                    DwmEnableBlurBehindWindow(m_hwnd, &bb);
                    if (rgn) DeleteObject(rgn);

                    MARGINS fullGlass{ -1, -1, -1, -1 };
                    DwmExtendFrameIntoClientArea(m_hwnd, &fullGlass);

                    target.SystemBackdrop(m_blurEffectBrush);
                    m_usingCustomBlurBrush = true;
                    m_usingOrbTransparentMode = false;
                    InvalidateRect(m_hwnd, nullptr, TRUE);
                    UpdateWindow(m_hwnd);
                }
            }
            else if (wantBlur && winrt::Microsoft::UI::Composition::SystemBackdrops::DesktopAcrylicController::IsSupported())
            {
                // Fallback path if GPU effect factory is unavailable on this driver
                if (!m_backdropConfig)
                {
                    m_backdropConfig = winrt::Microsoft::UI::Composition::SystemBackdrops::SystemBackdropConfiguration();
                    m_backdropConfig.IsInputActive(true);
                }
                m_backdropConfig.Theme(m_isDarkTheme
                    ? winrt::Microsoft::UI::Composition::SystemBackdrops::SystemBackdropTheme::Dark
                    : winrt::Microsoft::UI::Composition::SystemBackdrops::SystemBackdropTheme::Light);
                if (!m_acrylicController)
                    m_acrylicController = winrt::Microsoft::UI::Composition::SystemBackdrops::DesktopAcrylicController();
                const float t = static_cast<float>(blurPct) / 100.0f;
                m_acrylicController.Kind(blurPct >= 30
                    ? winrt::Microsoft::UI::Composition::SystemBackdrops::DesktopAcrylicKind::Base
                    : winrt::Microsoft::UI::Composition::SystemBackdrops::DesktopAcrylicKind::Thin);
                m_acrylicController.TintColor(m_isDarkTheme
                    ? winrt::Windows::UI::Color{ 255, 22, 24, 30 }
                    : winrt::Windows::UI::Color{ 255, 246, 248, 252 });
                m_acrylicController.FallbackColor(m_isDarkTheme
                    ? winrt::Windows::UI::Color{ 255, 28, 30, 36 }
                    : winrt::Windows::UI::Color{ 255, 244, 246, 250 });
                m_acrylicController.TintOpacity(m_isDarkTheme ? (0.02f + t * 0.44f) : (0.04f + t * 0.46f));
                m_acrylicController.LuminosityOpacity(m_isDarkTheme ? (0.18f + t * 0.74f) : (0.24f + t * 0.68f));
                m_acrylicController.SetSystemBackdropConfiguration(m_backdropConfig);
                if (!m_acrylicAttached)
                {
                    DWM_BLURBEHIND bb{};
                    bb.dwFlags = DWM_BB_ENABLE;
                    bb.fEnable = FALSE;
                    DwmEnableBlurBehindWindow(m_hwnd, &bb);
                    m_acrylicController.AddSystemBackdropTarget(target);
                    m_acrylicAttached = true;
                }
                m_usingOrbTransparentMode = false;
            }
            else
            {
                if (m_acrylicController && m_acrylicAttached)
                {
                    m_acrylicController.RemoveAllSystemBackdropTargets();
                    m_acrylicAttached = false;
                }
                HRGN rgn = CreateRectRgn(-2, -2, -1, -1);
                DWM_BLURBEHIND bb{};
                bb.dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION;
                bb.fEnable = TRUE;
                bb.hRgnBlur = rgn;
                DwmEnableBlurBehindWindow(m_hwnd, &bb);
                if (rgn) DeleteObject(rgn);
                MARGINS fullGlass{ -1, -1, -1, -1 };
                DwmExtendFrameIntoClientArea(m_hwnd, &fullGlass);
                if (m_transparentBackdropBrush)
                    target.SystemBackdrop(m_transparentBackdropBrush);
                else
                    target.SystemBackdrop(nullptr);
                m_usingOrbTransparentMode = true;
            }
        }
        catch (...) {}
    }

    void DesktopWidgetWindow::UpdateParentAndLayer()
    {
        if (!m_hwnd) return;

        const bool isOrbMode = (m_config.mode == WidgetMode::FloatingOrb);
        HWND desiredOwner = nullptr;
        if (!isOrbMode)
        {
            auto g = QueryDesktopGridMetrics();
            desiredOwner = g.hostHwnd ? g.hostHwnd : g.defViewHwnd;
        }

        // Only touch Win32 style / owner when mode or owner ACTUALLY changes -> ZERO drag flicker!
        if (!m_layerInitialized || m_layerWasOrb != isOrbMode || m_layerOwner != desiredOwner)
        {
            m_isEmbeddedInDesktop = false;

            LONG_PTR ex = GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
            ex |= WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
            if (isOrbMode) ex |= WS_EX_TOPMOST;
            else ex &= ~WS_EX_TOPMOST;
            SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, ex);

            SetWindowLongPtrW(m_hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(desiredOwner));

            m_layerInitialized = true;
            m_layerWasOrb = isOrbMode;
            m_layerOwner = desiredOwner;
            ApplyNativeDwmBackdrop();
        }
    }

    void DesktopWidgetWindow::SyncWindowGeometryForMode(bool displaceIcons)
    {
        if (!m_hwnd) return;

        UpdateParentAndLayer();
        auto g = QueryDesktopGridMetrics();
        m_lastDesktopCellW = g.cellW;
        m_lastDesktopCellH = g.cellH;
        m_lastDesktopIconPx = g.desktopIconPx;
        const bool isOrb = (m_config.mode == WidgetMode::FloatingOrb);
        const bool showOrbOnly = isOrb && !m_orbExpanded;

        if (showOrbOnly)
        {
            m_winW = kOrbPx;
            m_winH = kOrbPx;
            m_winX = (m_config.orbSide == 1) ? (g.workArea.left + 6) : (g.workArea.right - m_winW - 6);
            m_winY = (m_config.orbY >= g.workArea.top && m_config.orbY <= g.workArea.bottom - m_winH)
                ? m_config.orbY
                : (g.workArea.top + (g.workArea.bottom - g.workArea.top - m_winH) / 2);

            SetWindowPos(m_hwnd, HWND_TOPMOST, m_winX, m_winY, m_winW, m_winH, SWP_NOACTIVATE);
        }
        else if (isOrb)
        {
            int slotsW = 4, slotsH = 3;
            ComputeTileDesktopSlots(m_config.cols, m_config.rows, slotsW, slotsH);
            const int maxWorkW = std::max<int>(100, (g.workArea.right - g.workArea.left) - 20);
            const int maxWorkH = std::max<int>(100, (g.workArea.bottom - g.workArea.top) - 16);
            m_winW = std::clamp<int>(slotsW * g.cellW - kDesktopTileInsetPx * 2, 100, maxWorkW);
            m_winH = std::clamp<int>(slotsH * g.cellH - kDesktopTileInsetPx * 2, 100, maxWorkH);
            m_winX = (m_config.orbSide == 1) ? (g.workArea.left + 10) : (g.workArea.right - m_winW - 10);
            // Snap expanded side panel cleanly to desktop grid row boundaries so N rows aligns strictly to N desktop rows!
            int desiredY = (m_config.orbY >= g.workArea.top)
                ? (m_config.orbY - m_winH / 2 + kOrbPx / 2)
                : (g.workArea.top + (g.workArea.bottom - g.workArea.top - m_winH) / 2);
            int snappedGridY = std::clamp<int>(
                static_cast<int>(std::lround((desiredY - g.originY) / static_cast<double>(std::max(1, g.cellH)))),
                0, std::max<int>(0, g.maxRows - slotsH));
            int snappedY = g.originY + snappedGridY * g.cellH + kDesktopTileInsetPx;
            m_winY = std::clamp<int>(snappedY, g.workArea.top + kDesktopTileInsetPx,
                                     std::max<int>(g.workArea.top + kDesktopTileInsetPx, g.workArea.bottom - m_winH - kDesktopTileInsetPx));

            SetWindowPos(m_hwnd, HWND_TOPMOST, m_winX, m_winY, m_winW, m_winH, SWP_NOACTIVATE);
        }
        else
        {
            int slotsW = 4, slotsH = 3;
            ComputeTileDesktopSlots(m_config.cols, m_config.rows, slotsW, slotsH);

            int gx = 0, gy = 0;
            if (m_config.posX <= -90000 || m_config.posY <= -90000)
            {
                gx = std::max(0, g.maxCols - slotsW - 1);
                gy = 0;
            }
            else if (m_config.posX > 60 || m_config.posY > 40)
            {
                gx = std::clamp<int>(static_cast<int>(std::lround((m_config.posX - g.originX) / static_cast<double>(g.cellW))), 0, std::max(0, g.maxCols - slotsW));
                gy = std::clamp<int>(static_cast<int>(std::lround((m_config.posY - g.originY) / static_cast<double>(g.cellH))), 0, std::max(0, g.maxRows - slotsH));
            }
            else
            {
                gx = std::clamp<int>(m_config.posX, 0, std::max(0, g.maxCols - slotsW));
                gy = std::clamp<int>(m_config.posY, 0, std::max(0, g.maxRows - slotsH));
            }
            m_config.posX = gx;
            m_config.posY = gy;

            RECT screenRc = ComputeDesktopTileRect(g, gx, gy, slotsW, slotsH);
            m_winX = screenRc.left;
            m_winY = screenRc.top;
            m_winW = std::max<int>(100, screenRc.right - screenRc.left);
            m_winH = std::max<int>(100, screenRc.bottom - screenRc.top);

            SetWindowPos(m_hwnd, HWND_BOTTOM, m_winX, m_winY, m_winW, m_winH, SWP_NOACTIVATE);

            if (displaceIcons && m_visible)
            {
                DisplaceOverlappingDesktopIcons(g, gx, gy, slotsW, slotsH);
            }
        }

        ClampScrollOffsets();
        RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        RenderLayered();
    }

    void DesktopWidgetWindow::SetOrbExpanded(bool expanded)
    {
        if (m_config.mode != WidgetMode::FloatingOrb)
            expanded = false;
        if (m_orbExpanded == expanded)
            return;

        m_orbExpanded = expanded;
        if (m_hwnd)
        {
            LONG_PTR ex = GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE);
            if (expanded)
                ex &= ~WS_EX_NOACTIVATE;
            else
                ex |= WS_EX_NOACTIVATE;
            SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, ex);

            if (expanded)
            {
                m_orbPrevMouseDown = true; // ignore the opening click itself
                SetTimer(m_hwnd, kTimerOrbOutsideWatch, 35, nullptr);
            }
            else
            {
                KillTimer(m_hwnd, kTimerOrbOutsideWatch);
            }
        }

        ApplyNativeDwmBackdrop();
        SyncWindowGeometryForMode(false);
        if (expanded && m_hwnd)
        {
            SetForegroundWindow(m_hwnd);
        }
    }

    void DesktopWidgetWindow::DrawBlurredBackdrop(ID2D1RenderTarget* rt, float w, float h, float radius)
    {
        // Live GPU Gaussian blur is handled in hardware by m_blurEffectBrush (0.0px..36.0px on HostBackdropBrush).
        // Overlay a gentle, continuously scaled frosted tint (0.00 alpha at 0% -> silky tint at 100%) so 0%..100%
        // has ZERO step/jump in either blur radius or luminosity, and looks crisp in both Light & Dark themes!
        if (!rt || m_config.backdrop == WidgetBackdrop::PureTransparent || !m_usingCustomBlurBrush)
            return;

        const int32_t blurPct = std::clamp(m_config.blurLevel, 0, 100);
        if (blurPct <= 0)
            return;

        const float t = static_cast<float>(blurPct) / 100.0f;
        const float tintCurve = std::pow(t, 1.35f);
        const float tintAlpha = m_isDarkTheme ? (tintCurve * 0.28f) : (tintCurve * 0.36f);
        ComPtr<ID2D1SolidColorBrush> tintBrush;
        rt->CreateSolidColorBrush(
            m_isDarkTheme ? D2D1::ColorF(0.08f, 0.09f, 0.12f, tintAlpha)
                          : D2D1::ColorF(0.97f, 0.98f, 1.00f, tintAlpha),
            tintBrush.put());
        if (tintBrush)
        {
            const float vpX = kBorderPad;
            const float vpY = kHeaderH;
            const float vpW = std::max(60.0f, w - kBorderPad * 2.0f);
            const float vpH = std::max(40.0f, h - kHeaderH - kBorderPad);
            const float rInner = std::max(4.0f, radius - kBorderPad);
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(vpX, vpY, vpX + vpW, vpY + vpH), rInner, rInner),
                tintBrush.get());
        }
    }

    void DesktopWidgetWindow::DrawHeaderAndBorder(ID2D1RenderTarget* rt, float w, float h, bool hasPending, float slideT)
    {
        ComPtr<ID2D1SolidColorBrush> accentBrush;
        ComPtr<ID2D1SolidColorBrush> blackBrush;
        rt->CreateSolidColorBrush(m_accentColor, accentBrush.put());
        rt->CreateSolidColorBrush(D2D1::ColorF(0.07f, 0.07f, 0.07f, 1.0f), blackBrush.put());

        const bool rightTab = hasPending && (slideT >= 0.5f);
        const float rOut = kOuterRadius;       // 8.0px (matches Windows 11 DWMWCP_ROUND 1:1!)
        const float rIn = kOuterRadius - 1.0f; // 7.0px stroke center radius
        const float ins = 1.0f;

        auto addCornerArc = [](ID2D1GeometrySink* sink, float endX, float endY, float r, D2D1_SWEEP_DIRECTION dir)
        {
            sink->AddArc(D2D1::ArcSegment(
                D2D1::Point2F(endX, endY),
                D2D1::SizeF(r, r),
                0.0f,
                dir,
                D2D1_ARC_SIZE_SMALL));
        };

        // 1) Solid System-Accent Top Header Bar (clean 8px top corners matching Windows 11 DWMWCP_ROUND!)
        ComPtr<ID2D1PathGeometry> tabGeom;
        if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(tabGeom.put())))
        {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(tabGeom->Open(sink.put())))
            {
                sink->BeginFigure(D2D1::Point2F(0.0f, rOut), D2D1_FIGURE_BEGIN_FILLED);
                addCornerArc(sink.get(), rOut, 0.0f, rOut, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(w - rOut, 0.0f));
                addCornerArc(sink.get(), w, rOut, rOut, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                sink->AddLine(D2D1::Point2F(w, kHeaderH));
                sink->AddLine(D2D1::Point2F(0.0f, kHeaderH));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
            }
            rt->FillGeometry(tabGeom.get(), accentBrush.get());
        }

        // 2) Full 2px System-Accent Outer Border (exact 8px rounded corners)
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(ins, ins, w - ins, h - ins), rIn, rIn),
            accentBrush.get(), 2.0f);

        // 2b) Smooth concave top-left & top-right accent fillets flowing down from header bar
        //     so ALL 4 inner corners of the glass body are symmetrically rounded (r = 6px)!
        {
            const float xL = kBorderPad;
            const float xR = w - kBorderPad;
            const float yT = kHeaderH;
            const float rF = std::max(4.0f, kOuterRadius - kBorderPad); // 6.0px (matches bottom inner corners 1:1!)

            ComPtr<ID2D1PathGeometry> filletsGeom;
            if (SUCCEEDED(m_d2dFactory->CreatePathGeometry(filletsGeom.put())))
            {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(filletsGeom->Open(sink.put())))
                {
                    sink->BeginFigure(D2D1::Point2F(xL - 1.0f, yT - 0.5f), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(D2D1::Point2F(xL + rF, yT - 0.5f));
                    sink->AddLine(D2D1::Point2F(xL + rF, yT));
                    addCornerArc(sink.get(), xL, yT + rF, rF, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
                    sink->AddLine(D2D1::Point2F(xL - 1.0f, yT + rF));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);

                    sink->BeginFigure(D2D1::Point2F(xR + 1.0f, yT - 0.5f), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddLine(D2D1::Point2F(xR - rF, yT - 0.5f));
                    sink->AddLine(D2D1::Point2F(xR - rF, yT));
                    addCornerArc(sink.get(), xR, yT + rF, rF, D2D1_SWEEP_DIRECTION_CLOCKWISE);
                    sink->AddLine(D2D1::Point2F(xR + 1.0f, yT + rF));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sink->Close();
                }
                rt->FillGeometry(filletsGeom.get(), accentBrush.get());
            }
        }

        // 3) Black Title Text ("应用" left-aligned / "未安装" right-aligned)
        if (m_tfHeader)
        {
            if (!rightTab)
            {
                m_tfHeader->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                rt->DrawText(openwsa::i18n::Tr(L"应用"), 2, m_tfHeader.get(), D2D1::RectF(10.0f, 0.0f, w - kPocketW - 6.0f, kHeaderH), blackBrush.get());
            }
            else
            {
                m_tfHeader->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                rt->DrawText(openwsa::i18n::Tr(L"未安装"), 3, m_tfHeader.get(), D2D1::RectF(kPocketW + 6.0f, 0.0f, w - 10.0f, kHeaderH), blackBrush.get());
            }
        }

        // 4) Sleek In-Header Pending Switch Badge (dark circle with accent number tucked cleanly inside top bar!)
        if (hasPending)
        {
            const float cx = rightTab ? 15.0f : (w - 15.0f);
            const float cy = kHeaderH * 0.5f;
            const float r = m_hoverDot ? (kDotRadius + 0.6f) : kDotRadius;
            ComPtr<ID2D1SolidColorBrush> badgeBg;
            rt->CreateSolidColorBrush(D2D1::ColorF(0.08f, 0.09f, 0.12f, m_hoverDot ? 0.96f : 0.84f), badgeBg.put());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), badgeBg.get());

            std::wstring countStr = std::to_wstring(rightTab ? m_installedApps.size() : m_pendingApks.size());
            if (m_tfDot)
            {
                rt->DrawText(countStr.c_str(), static_cast<UINT32>(countStr.size()), m_tfDot.get(),
                             D2D1::RectF(cx - r, cy - r, cx + r, cy + r), accentBrush.get());
            }
        }
    }

    void DesktopWidgetWindow::DrawScrollbar(
        ID2D1RenderTarget* rt, float x, float y, float w, float h, float scrollY, float contentH, float viewH)
    {
        ComPtr<ID2D1SolidColorBrush> railBg, trackBrush, thumbBrush;
        rt->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.08f), railBg.put());
        rt->CreateSolidColorBrush(m_isDarkTheme ? D2D1::ColorF(1, 1, 1, 0.14f) : D2D1::ColorF(0, 0, 0, 0.12f), trackBrush.put());

        D2D1_COLOR_F tc = m_accentColor;
        const bool scrollable = (contentH > viewH + 1.0f);
        tc.a = scrollable ? 0.88f : 0.25f;
        rt->CreateSolidColorBrush(tc, thumbBrush.put());

        rt->FillRectangle(D2D1::RectF(x, y, x + w, y + h), railBg.get());
        const float tx = x + (w - 5.0f) * 0.5f;
        const float ty = y + 10.0f;
        const float th = std::max(10.0f, h - 20.0f);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + 5.0f, ty + th), 2.5f, 2.5f), trackBrush.get());

        float thumbH = th;
        float thumbTop = ty;
        if (scrollable)
        {
            thumbH = std::max(24.0f, (viewH / contentH) * th);
            float ratio = std::clamp(scrollY / std::max(1.0f, contentH - viewH), 0.0f, 1.0f);
            thumbTop = ty + ratio * (th - thumbH);
        }
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, thumbTop, tx + 5.0f, thumbTop + thumbH), 2.5f, 2.5f), thumbBrush.get());
    }

    void DesktopWidgetWindow::DrawAppPane(
        ID2D1RenderTarget* rt, float paneX, float paneY, float paneW, float paneH, bool isPending)
    {
        const float sbX = isPending ? paneX : (paneX + paneW - kScrollRailW);
        const float gridX0 = isPending ? (paneX + kScrollRailW + kGridPad) : (paneX + kGridPad);
        const float gridW = std::max(40.0f, paneW - kScrollRailW - kGridPad * 2.0f);

        auto tm = GetTileMetrics(paneW + kBorderPad * 2.0f, paneH + kHeaderH + kBorderPad);
        const int cols = std::max(2, m_config.cols);
        const size_t count = isPending ? m_pendingApks.size() : m_installedApps.size();
        const int totalRows = static_cast<int>((count + cols - 1) / cols);
        const float contentH = kGridPad * 2.0f + totalRows * tm.tileH + std::max(0, totalRows - 1) * kTileGap;
        const float scrollY = isPending ? m_pendingScrollY : m_installedScrollY;

        ComPtr<ID2D1SolidColorBrush> textBrush, hoverBrush, accentBrush, apkBgBrush, blackBrush;
        rt->CreateSolidColorBrush(m_isDarkTheme ? D2D1::ColorF(0.97f, 0.98f, 1.0f, 0.98f)
                                                : D2D1::ColorF(0.07f, 0.09f, 0.13f, 0.96f), textBrush.put());
        rt->CreateSolidColorBrush(m_isDarkTheme ? D2D1::ColorF(1, 1, 1, 0.14f) : D2D1::ColorF(0, 0, 0, 0.09f), hoverBrush.put());
        rt->CreateSolidColorBrush(m_accentColor, accentBrush.put());
        rt->CreateSolidColorBrush(D2D1::ColorF(0.18f, 0.22f, 0.30f, 0.88f), apkBgBrush.put());
        rt->CreateSolidColorBrush(D2D1::ColorF(0.07f, 0.07f, 0.07f, 1.0f), blackBrush.put());

        // Clip strictly to the inner grid content band so complete rows render cleanly with zero peeking pixels!
        rt->PushAxisAlignedClip(D2D1::RectF(gridX0 - kGridPad, paneY + kGridPad - 1.0f, gridX0 + gridW + kGridPad, paneY + paneH - kGridPad + 1.0f), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        int floatingOverlayIdx = -1;
        float floatingX = 0.0f, floatingY = 0.0f, floatingScale = 1.0f;

        for (size_t i = 0; i < count; ++i)
        {
            const int r = static_cast<int>(i) / cols;
            const int c = static_cast<int>(i) % cols;
            const float baseTx = std::floor(gridX0 + c * (tm.tileW + kTileGap));
            const float baseTy = std::floor(paneY + kGridPad + r * (tm.tileH + kTileGap) - scrollY);

            if (!isPending)
            {
                auto const& app = m_installedApps[i];
                // Currently lifted icon: draw subtle landing-slot placeholder here, draw floating icon on top in pass 2!
                if (m_dragTileLifted && app.packageName == m_dragTilePkg)
                {
                    floatingOverlayIdx = static_cast<int>(i);
                    floatingX = m_dragCursorX - m_dragGrabOffsetX;
                    floatingY = m_dragCursorY - m_dragGrabOffsetY;
                    floatingScale = m_dragLiftScale;

                    if (baseTy + tm.tileH > paneY + kGridPad - 1.0f && baseTy < paneY + paneH - kGridPad + 1.0f)
                    {
                        ComPtr<ID2D1SolidColorBrush> slotFill, slotRim;
                        rt->CreateSolidColorBrush(m_isDarkTheme ? D2D1::ColorF(1, 1, 1, 0.05f) : D2D1::ColorF(0, 0, 0, 0.05f), slotFill.put());
                        D2D1_COLOR_F rcCol = m_accentColor;
                        rcCol.a = 0.42f;
                        rt->CreateSolidColorBrush(rcCol, slotRim.put());
                        const float iconX0 = std::floor(baseTx + (tm.tileW - tm.iconPx) * 0.5f);
                        const float contentBlockH0 = tm.showLabel ? (tm.iconPx + 18.0f) : tm.iconPx;
                        const float iconY0 = std::floor(baseTy + std::max(2.0f, (tm.tileH - contentBlockH0) * 0.5f));
                        D2D1_ROUNDED_RECT slotRr = D2D1::RoundedRect(
                            D2D1::RectF(iconX0 + 1.0f, iconY0 + 1.0f, iconX0 + tm.iconPx - 1.0f, iconY0 + tm.iconPx - 1.0f),
                            tm.iconPx * 0.22f, tm.iconPx * 0.22f);
                        rt->FillRoundedRectangle(slotRr, slotFill.get());
                        rt->DrawRoundedRectangle(slotRr, slotRim.get(), 1.25f);
                    }
                    continue;
                }
                // Settling icon right after release: draw on top in pass 2 so it glides smoothly over neighbors!
                if (!m_dragTileLifted && !m_settlingPkg.empty() && app.packageName == m_settlingPkg)
                {
                    D2D1_POINT_2F off{ 0.0f, 0.0f };
                    if (auto itOff = m_tileAnimOffset.find(app.packageName); itOff != m_tileAnimOffset.end())
                        off = itOff->second;
                    floatingOverlayIdx = static_cast<int>(i);
                    floatingX = baseTx + off.x;
                    floatingY = baseTy + off.y;
                    floatingScale = m_settlingScale;
                    continue;
                }
            }

            // Apply smooth spring reflow offset for displaced neighbor icons
            float tx = baseTx;
            float ty = baseTy;
            if (!isPending && !m_tileAnimOffset.empty())
            {
                if (auto itOff = m_tileAnimOffset.find(m_installedApps[i].packageName); itOff != m_tileAnimOffset.end())
                {
                    tx += itOff->second.x;
                    ty += itOff->second.y;
                }
            }
            if (ty + tm.tileH <= paneY + kGridPad - 1.0f || ty >= paneY + paneH - kGridPad + 1.0f)
                continue;

            const bool hovered = (!m_dragTileLifted && m_hoverTileIndex == static_cast<int>(i) && m_hoverIsPending == isPending);
            if (hovered)
            {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + tm.tileW, ty + tm.tileH), 9.0f, 9.0f), hoverBrush.get());
            }

            // Integer pixel snapping + WIC HighQualityCubic pre-scaled bitmap -> razor-sharp icons!
            const bool isAnimating = (!isPending && m_tileAnimOffset.find(m_installedApps[i].packageName) != m_tileAnimOffset.end());
            const float iconX = isAnimating ? (tx + (tm.tileW - tm.iconPx) * 0.5f) : std::floor(tx + (tm.tileW - tm.iconPx) * 0.5f);
            const float contentBlockH = tm.showLabel ? (tm.iconPx + 18.0f) : tm.iconPx;
            const float iconY = isAnimating ? (ty + std::max(2.0f, (tm.tileH - contentBlockH) * 0.5f)) : std::floor(ty + std::max(2.0f, (tm.tileH - contentBlockH) * 0.5f));
            const D2D1_RECT_F iconRect = D2D1::RectF(iconX, iconY, iconX + tm.iconPx, iconY + tm.iconPx);

            if (!isPending)
            {
                auto const& app = m_installedApps[i];
                bool drewIcon = false;
                if (IWICBitmap* crispWic = GetCrispScaledIcon(app.packageName, static_cast<int>(tm.iconPx)))
                {
                    ComPtr<ID2D1Bitmap> d2dBmp;
                    if (SUCCEEDED(rt->CreateBitmapFromWicBitmap(crispWic, nullptr, d2dBmp.put())) && d2dBmp)
                    {
                        rt->DrawBitmap(d2dBmp.get(), iconRect, 1.0f,
                                       isAnimating ? D2D1_BITMAP_INTERPOLATION_MODE_LINEAR : D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
                        drewIcon = true;
                    }
                }
                if (!drewIcon)
                {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(iconRect, tm.iconPx * 0.24f, tm.iconPx * 0.24f), accentBrush.get());
                }

                if (tm.showLabel && m_tfLabel)
                {
                    std::wstring const& lbl = app.label.empty() ? app.packageName : app.label;
                    D2D1_RECT_F tr = D2D1::RectF(tx + 1.0f, iconY + tm.iconPx + 4.0f, tx + tm.tileW - 1.0f, ty + tm.tileH);
                    if (m_isDarkTheme)
                    {
                        ComPtr<ID2D1SolidColorBrush> shText;
                        rt->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.72f), shText.put());
                        rt->DrawText(lbl.c_str(), static_cast<UINT32>(lbl.size()), m_tfLabel.get(),
                                     D2D1::RectF(tr.left, tr.top + 1.0f, tr.right, tr.bottom + 1.0f), shText.get());
                    }
                    rt->DrawText(lbl.c_str(), static_cast<UINT32>(lbl.size()), m_tfLabel.get(), tr, textBrush.get());
                }
            }
            else
            {
                auto const& apk = m_pendingApks[i];
                const float ir = tm.iconPx * 0.24f;
                rt->FillRoundedRectangle(D2D1::RoundedRect(iconRect, ir, ir), apkBgBrush.get());
                rt->DrawRoundedRectangle(D2D1::RoundedRect(iconRect, ir, ir), accentBrush.get(), 1.5f);
                if (m_tfDot)
                {
                    ComPtr<ID2D1SolidColorBrush> whiteBrush;
                    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.95f), whiteBrush.put());
                    rt->DrawText(L"APK", 3, m_tfDot.get(), iconRect, whiteBrush.get());
                }
                // Down-arrow pending badge
                const float bx = iconRect.right - 5.0f;
                const float by = iconRect.bottom - 5.0f;
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, by), 6.5f, 6.5f), accentBrush.get());
                if (m_tfDot)
                {
                    rt->DrawText(L"↓", 1, m_tfDot.get(), D2D1::RectF(bx - 6.0f, by - 6.5f, bx + 6.0f, by + 6.5f), blackBrush.get());
                }

                if (tm.showLabel && m_tfLabel)
                {
                    rt->DrawText(apk.displayName.c_str(), static_cast<UINT32>(apk.displayName.size()), m_tfLabel.get(),
                                 D2D1::RectF(tx + 2.0f, iconY + tm.iconPx + 4.0f, tx + tm.tileW - 2.0f, ty + tm.tileH - 2.0f),
                                 textBrush.get());
                }
            }
        }

        rt->PopAxisAlignedClip();

        // Pass 2: Draw the picked-up / settling floating icon ON TOP of all other tiles with 3D lift scale & soft elevation shadow!
        if (!isPending && floatingOverlayIdx >= 0 && static_cast<size_t>(floatingOverlayIdx) < m_installedApps.size())
        {
            auto const& app = m_installedApps[static_cast<size_t>(floatingOverlayIdx)];
            const float contentBlockH = tm.showLabel ? (tm.iconPx + 18.0f) : tm.iconPx;
            const float baseIconX = floatingX + (tm.tileW - tm.iconPx) * 0.5f;
            const float baseIconY = floatingY + std::max(2.0f, (tm.tileH - contentBlockH) * 0.5f);
            const float centerX = baseIconX + tm.iconPx * 0.5f;
            const float centerY = baseIconY + tm.iconPx * 0.5f;
            const float liftT = std::clamp((floatingScale - 1.0f) / 0.15f, 0.0f, 1.0f);

            // Soft 3-layer floating shadow proportional to lift height
            if (liftT > 0.02f)
            {
                const float scaledIcon = tm.iconPx * floatingScale;
                const float sx0 = centerX - scaledIcon * 0.5f;
                const float sy0 = centerY - scaledIcon * 0.5f + 5.0f * liftT;
                const float sr = scaledIcon * 0.24f;
                const float alphas[3] = { 0.07f * liftT, 0.11f * liftT, 0.16f * liftT };
                const float spreads[3] = { 7.0f * liftT, 4.0f * liftT, 1.5f * liftT };
                for (int sIdx = 0; sIdx < 3; ++sIdx)
                {
                    ComPtr<ID2D1SolidColorBrush> shBrush;
                    rt->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, alphas[sIdx]), shBrush.put());
                    const float sp = spreads[sIdx];
                    rt->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(sx0 - sp, sy0 - sp * 0.5f, sx0 + scaledIcon + sp, sy0 + scaledIcon + sp * 1.15f), sr + sp * 0.4f, sr + sp * 0.4f),
                        shBrush.get());
                }
            }

            // Crisp scaled floating icon + label
            D2D1::Matrix3x2F prevTransform;
            rt->GetTransform(&prevTransform);
            rt->SetTransform(D2D1::Matrix3x2F::Scale(floatingScale, floatingScale, D2D1::Point2F(centerX, centerY)) * prevTransform);

            const D2D1_RECT_F iconRect = D2D1::RectF(baseIconX, baseIconY, baseIconX + tm.iconPx, baseIconY + tm.iconPx);
            bool drewIcon = false;
            const int crispTargetPx = std::max(16, static_cast<int>(std::lround(tm.iconPx * floatingScale)));
            if (IWICBitmap* crispWic = GetCrispScaledIcon(app.packageName, crispTargetPx))
            {
                ComPtr<ID2D1Bitmap> d2dBmp;
                if (SUCCEEDED(rt->CreateBitmapFromWicBitmap(crispWic, nullptr, d2dBmp.put())) && d2dBmp)
                {
                    rt->DrawBitmap(d2dBmp.get(), iconRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    drewIcon = true;
                }
            }
            if (!drewIcon)
            {
                rt->FillRoundedRectangle(D2D1::RoundedRect(iconRect, tm.iconPx * 0.24f, tm.iconPx * 0.24f), accentBrush.get());
            }
            if (tm.showLabel && m_tfLabel)
            {
                std::wstring const& lbl = app.label.empty() ? app.packageName : app.label;
                rt->DrawText(lbl.c_str(), static_cast<UINT32>(lbl.size()), m_tfLabel.get(),
                             D2D1::RectF(floatingX + 1.0f, baseIconY + tm.iconPx + 4.0f, floatingX + tm.tileW - 1.0f, floatingY + tm.tileH),
                             textBrush.get());
            }

            rt->SetTransform(prevTransform);
        }

        // Explicit mirrored draggable vertical scrollbar (RIGHT for Apps, LEFT for Uninstalled!)
        DrawScrollbar(rt, sbX, paneY, kScrollRailW, paneH, scrollY, contentH, paneH);
    }

    void DesktopWidgetWindow::RenderBox(ID2D1RenderTarget* rt, float w, float h)
    {
        const bool hasPending = !m_pendingApks.empty();
        DrawBlurredBackdrop(rt, w, h, kOuterRadius);

        // Sliding 2-pane content area clipped to the 4-corner rounded inner glass rect (r = 10px)
        const float vpX = kBorderPad;
        const float vpY = kHeaderH;
        const float vpW = std::max(60.0f, w - kBorderPad * 2.0f);
        const float vpH = std::max(40.0f, h - kHeaderH - kBorderPad);
        const float rInnerGlass = std::max(4.0f, kOuterRadius - kBorderPad);

        ComPtr<ID2D1RoundedRectangleGeometry> innerClipGeom;
        ComPtr<ID2D1Layer> innerLayer;
        bool pushedInnerLayer = false;
        if (SUCCEEDED(m_d2dFactory->CreateRoundedRectangleGeometry(
                D2D1::RoundedRect(D2D1::RectF(vpX, vpY, vpX + vpW, vpY + vpH), rInnerGlass, rInnerGlass),
                innerClipGeom.put())) &&
            innerClipGeom &&
            SUCCEEDED(rt->CreateLayer(nullptr, innerLayer.put())) &&
            innerLayer)
        {
            rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), innerClipGeom.get()), innerLayer.get());
            pushedInnerLayer = true;
        }
        else
        {
            rt->PushAxisAlignedClip(D2D1::RectF(vpX, vpY, vpX + vpW, vpY + vpH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        }

        const float slideOffset = -m_slideT * vpW;
        if (m_slideT < 0.999f)
            DrawAppPane(rt, vpX + slideOffset, vpY, vpW, vpH, false);
        if (hasPending && m_slideT > 0.001f)
            DrawAppPane(rt, vpX + vpW + slideOffset, vpY, vpW, vpH, true);

        if (pushedInnerLayer)
            rt->PopLayer();
        else
            rt->PopAxisAlignedClip();

        // Top compact flush accent header + open-corner accent border
        DrawHeaderAndBorder(rt, w, h, hasPending, m_slideT);

        // External APK drag-over banner (drawn cleanly inside the outer rounded frame with concentric corners!)
        if (m_dropHoverActive)
        {
            ComPtr<ID2D1SolidColorBrush> dimBrush, whiteBrush;
            rt->CreateSolidColorBrush(D2D1::ColorF(0.06f, 0.09f, 0.14f, 0.78f), dimBrush.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), whiteBrush.put());
            const float m = 6.0f;
            const float rInner = std::max(4.0f, kOuterRadius - m);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(m, kHeaderH + m, w - m, h - m), rInner, rInner), dimBrush.get());
            const bool vmRun = m_backend && m_backend->GetVmState() == VmState::Running;
            std::wstring msg = vmRun ? openwsa::i18n::Tr(L"松手立即静默安装 APK") : openwsa::i18n::Tr(L"松手加入「未安装」队列（不开机）");
            if (m_tfToast)
                rt->DrawText(msg.c_str(), static_cast<UINT32>(msg.size()), m_tfToast.get(), D2D1::RectF(m + 6.0f, kHeaderH + m, w - m - 6.0f, h - m), whiteBrush.get());
        }

        // Brief toast pill (exact concentric inset = 6px on left, right, AND bottom; corner radius = R_outer - 6 = 6px!)
        if (!m_toastText.empty() && GetTickCount64() < m_toastExpireTick)
        {
            ComPtr<ID2D1SolidColorBrush> pillBg, whiteBrush;
            rt->CreateSolidColorBrush(D2D1::ColorF(0.07f, 0.09f, 0.13f, 0.90f), pillBg.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), whiteBrush.put());
            const float m = 6.0f;
            const float rInner = std::max(4.0f, kOuterRadius - m);
            D2D1_RECT_F tr = D2D1::RectF(m, h - m - 24.0f, w - m, h - m);
            rt->FillRoundedRectangle(D2D1::RoundedRect(tr, rInner, rInner), pillBg.get());
            if (m_tfToast)
                rt->DrawText(m_toastText.c_str(), static_cast<UINT32>(m_toastText.size()), m_tfToast.get(),
                             D2D1::RectF(tr.left + 8.0f, tr.top, tr.right - 8.0f, tr.bottom), whiteBrush.get());
        }
    }

    void DesktopWidgetWindow::RenderOrb(ID2D1RenderTarget* rt, float w, float h)
    {
        const float cx = w * 0.5f;
        const float cy = h * 0.5f;
        const float r = std::min(w, h) * 0.5f - 3.0f;

        ComPtr<ID2D1SolidColorBrush> bgBrush, accentBrush, blackBrush, fgBrush;
        rt->CreateSolidColorBrush(m_isDarkTheme ? D2D1::ColorF(0.11f, 0.13f, 0.18f, 0.86f)
                                                : D2D1::ColorF(0.96f, 0.97f, 0.99f, 0.90f), bgBrush.put());
        rt->CreateSolidColorBrush(m_accentColor, accentBrush.put());
        rt->CreateSolidColorBrush(D2D1::ColorF(0.07f, 0.07f, 0.07f, 1.0f), blackBrush.put());
        rt->CreateSolidColorBrush(m_isDarkTheme ? D2D1::ColorF(1, 1, 1, 0.95f) : D2D1::ColorF(0.1f, 0.1f, 0.1f, 0.95f), fgBrush.put());

        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), bgBrush.get());
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), accentBrush.get(), 2.2f);

        // Crisp 2x2 grid glyph inside orb
        const float g = 6.5f;
        const float s = 5.0f;
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - g, cy - g, cx - g + s, cy - g + s), 1.5f, 1.5f), fgBrush.get());
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 1.5f, cy - g, cx + 1.5f + s, cy - g + s), 1.5f, 1.5f), fgBrush.get());
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - g, cy + 1.5f, cx - g + s, cy + 1.5f + s), 1.5f, 1.5f), fgBrush.get());
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 1.5f, cy + 1.5f, cx + 1.5f + s, cy + 1.5f + s), 1.5f, 1.5f), accentBrush.get());

        if (!m_pendingApks.empty())
        {
            const float bx = w - 11.0f;
            const float by = 11.0f;
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, by), 8.5f, 8.5f), accentBrush.get());
            std::wstring cnt = std::to_wstring(m_pendingApks.size());
            if (m_tfDot)
                rt->DrawText(cnt.c_str(), static_cast<UINT32>(cnt.size()), m_tfDot.get(),
                             D2D1::RectF(bx - 8.5f, by - 8.5f, bx + 8.5f, by + 8.5f), blackBrush.get());
        }
    }

    void DesktopWidgetWindow::PaintToDC(HDC)
    {
        // Unused: WS_EX_NOREDIRECTIONBITMAP draws directly via GPU DirectComposition (zero GDI flicker!)
    }

    void DesktopWidgetWindow::RenderLayered()
    {
        if (!m_hwnd || !m_visible || m_winW <= 0 || m_winH <= 0)
            return;

        EnsureCompositionVisuals();
        if (!m_compSurface || !m_contentVisual)
            return;

        try
        {
            auto surfaceInterop = m_compSurface.as<winrt::Microsoft::UI::Composition::ICompositionDrawingSurfaceInterop>();
            if (m_surfaceW != m_winW || m_surfaceH != m_winH)
            {
                if (SUCCEEDED(surfaceInterop->Resize(SIZE{ m_winW, m_winH })))
                {
                    m_surfaceW = m_winW;
                    m_surfaceH = m_winH;
                }
                m_contentVisual.Size({ static_cast<float>(m_winW), static_cast<float>(m_winH) });
            }

            POINT offset{};
            ComPtr<ID2D1DeviceContext> dc;
            if (SUCCEEDED(surfaceInterop->BeginDraw(nullptr, IID_PPV_ARGS(dc.put()), &offset)) && dc)
            {
                dc->SetDpi(96.0f, 96.0f);
                dc->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(offset.x), static_cast<float>(offset.y)));
                dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
                dc->Clear(D2D1::ColorF(0, 0, 0, 0));

                const bool showOrbOnly = (m_config.mode == WidgetMode::FloatingOrb && !m_orbExpanded);
                if (showOrbOnly)
                    RenderOrb(dc.get(), static_cast<float>(m_winW), static_cast<float>(m_winH));
                else
                    RenderBox(dc.get(), static_cast<float>(m_winW), static_cast<float>(m_winH));

                surfaceInterop->EndDraw();
            }
        }
        catch (...) {}
    }

    int DesktopWidgetWindow::HitTestEdge(POINT pt, int w, int h) const
    {
        if (m_config.mode != WidgetMode::FolderBox) return 0;
        if (pt.x <= kEdgeHitPx) return 1;            // Left
        if (pt.x >= w - kEdgeHitPx) return 2;        // Right
        if (pt.y <= kEdgeHitPx) return 3;            // Top
        if (pt.y >= h - kEdgeHitPx) return 4;        // Bottom
        return 0;
    }

    bool DesktopWidgetWindow::HitTestDot(POINT pt) const
    {
        if (m_pendingApks.empty()) return false;
        const bool rightTab = m_showingPending;
        const float cx = rightTab ? 15.0f : (static_cast<float>(m_winW) - 15.0f);
        const float cy = kHeaderH * 0.5f;
        const float dx = static_cast<float>(pt.x) - cx;
        const float dy = static_cast<float>(pt.y) - cy;
        return (dx * dx + dy * dy) <= ((kDotRadius + 4.0f) * (kDotRadius + 4.0f));
    }

    bool DesktopWidgetWindow::HitTestHeader(POINT pt) const
    {
        if (pt.y < 0 || pt.y > static_cast<int>(kHeaderH)) return false;
        if (HitTestDot(pt)) return false;
        return true;
    }

    bool DesktopWidgetWindow::HitTestScrollbar(POINT pt, float& outTrackTop, float& outTrackH) const
    {
        const float vpX = kBorderPad;
        const float vpY = kHeaderH;
        const float vpW = std::max(60.0f, static_cast<float>(m_winW) - kBorderPad * 2.0f);
        const float vpH = std::max(40.0f, static_cast<float>(m_winH) - kHeaderH - kBorderPad);
        const float sbX = m_showingPending ? vpX : (vpX + vpW - kScrollRailW);
        if (pt.x >= sbX - 2.0f && pt.x <= sbX + kScrollRailW + 2.0f && pt.y >= vpY && pt.y <= vpY + vpH)
        {
            outTrackTop = vpY + 10.0f;
            outTrackH = std::max(10.0f, vpH - 20.0f);
            return true;
        }
        return false;
    }

    int DesktopWidgetWindow::HitTestAppTile(POINT pt, bool& outIsPending) const
    {
        outIsPending = m_showingPending;
        const float vpX = kBorderPad;
        const float vpY = kHeaderH;
        const float vpH = std::max(40.0f, static_cast<float>(m_winH) - kHeaderH - kBorderPad);
        if (pt.y < vpY || pt.y > vpY + vpH) return -1;

        const float gridX0 = outIsPending ? (vpX + kScrollRailW + kGridPad) : (vpX + kGridPad);
        auto tm = GetTileMetrics(static_cast<float>(m_winW), static_cast<float>(m_winH));
        const int cols = std::max(2, m_config.cols);
        const float scrollY = outIsPending ? m_pendingScrollY : m_installedScrollY;
        const size_t count = outIsPending ? m_pendingApks.size() : m_installedApps.size();

        const float relX = static_cast<float>(pt.x) - gridX0;
        const float relY = static_cast<float>(pt.y) - (vpY + kGridPad) + scrollY;
        if (relX < 0 || relY < 0) return -1;

        const int col = static_cast<int>(relX / (tm.tileW + kTileGap));
        const int row = static_cast<int>(relY / (tm.tileH + kTileGap));
        if (col < 0 || col >= cols || row < 0) return -1;
        const size_t idx = static_cast<size_t>(row) * cols + col;
        return (idx < count) ? static_cast<int>(idx) : -1;
    }

    float DesktopWidgetWindow::GetMaxScroll(bool isPending) const
    {
        const float vpH = std::max(40.0f, static_cast<float>(m_winH) - kHeaderH - kBorderPad);
        auto tm = GetTileMetrics(static_cast<float>(m_winW), static_cast<float>(m_winH));
        const int cols = std::max(2, m_config.cols);
        const size_t count = isPending ? m_pendingApks.size() : m_installedApps.size();
        const int totalRows = static_cast<int>((count + cols - 1) / cols);
        const float contentH = kGridPad * 2.0f + totalRows * tm.tileH + std::max(0, totalRows - 1) * kTileGap;
        return std::max(0.0f, contentH - vpH);
    }

    void DesktopWidgetWindow::ClampScrollOffsets()
    {
        m_installedScrollY = std::clamp(m_installedScrollY, 0.0f, GetMaxScroll(false));
        m_pendingScrollY = std::clamp(m_pendingScrollY, 0.0f, GetMaxScroll(true));
    }

    void DesktopWidgetWindow::StartSlideAnimation(bool showPending)
    {
        if (m_pendingApks.empty()) showPending = false;
        m_showingPending = showPending;
        m_slideStartVal = m_slideT;
        m_slideTarget = showPending ? 1.0f : 0.0f;
        m_slideStartTick = GetTickCount64();
        if (m_hwnd)
            SetTimer(m_hwnd, kTimerSlideAnim, 16, nullptr);
        RenderLayered();
    }

    void DesktopWidgetWindow::EndActiveDrag(bool commit)
    {
        if (m_dragAction == DragAction::None)
            return;

        const DragAction finished = m_dragAction;
        m_dragAction = DragAction::None;
        if (m_hostGrid)
        {
            try { m_hostGrid.ReleasePointerCaptures(); } catch (...) {}
        }
        else if (GetCapture() == m_hwnd)
        {
            ReleaseCapture();
        }

        if (!commit)
        {
            m_dragTileLifted = false;
            m_dragTilePkg.clear();
            RenderLayered();
            return;
        }

        if (finished == DragAction::MoveTile ||
            finished == DragAction::ResizeLeft || finished == DragAction::ResizeRight ||
            finished == DragAction::ResizeTop || finished == DragAction::ResizeBottom)
        {
            // Push overlapping Windows Desktop icons cleanly into nearest free desktop grid slots!
            auto g = QueryDesktopGridMetrics();
            int slotsW = 4, slotsH = 3;
            ComputeTileDesktopSlots(m_config.cols, m_config.rows, slotsW, slotsH);
            DisplaceOverlappingDesktopIcons(g, m_config.posX, m_config.posY, slotsW, slotsH);
            if (m_onConfigChanged)
                m_onConfigChanged(m_config);
            RenderLayered();
        }
        else if (finished == DragAction::MoveOrb)
        {
            if (!m_dragMovedEnough)
            {
                SetOrbExpanded(true);
            }
            else
            {
                auto g = QueryDesktopGridMetrics();
                const int cx = m_winX + m_winW / 2;
                const int mid = (g.workArea.left + g.workArea.right) / 2;
                m_config.orbSide = (cx < mid) ? 1 : 0;
                m_config.orbY = std::clamp<int>(m_winY, g.workArea.top + 8, g.workArea.bottom - kOrbPx - 8);
                SyncWindowGeometryForMode(false);
                if (m_onConfigChanged)
                    m_onConfigChanged(m_config);
            }
        }
        else if (finished == DragAction::DragTileItem)
        {
            const bool wasLifted = m_dragTileLifted;
            std::wstring droppedPkg = m_dragTilePkg;
            m_dragTileLifted = false;
            m_dragTilePkg.clear();

            if (!m_dragMovedEnough && m_dragTileIdx >= 0)
            {
                if (!m_dragTileIsPending && static_cast<size_t>(m_dragTileIdx) < m_installedApps.size())
                {
                    if (m_backend)
                        m_backend->LaunchApp(m_installedApps[m_dragTileIdx].packageName);
                    if (m_config.mode == WidgetMode::FloatingOrb && m_orbExpanded)
                    {
                        SetOrbExpanded(false);
                    }
                }
                else if (m_dragTileIsPending && static_cast<size_t>(m_dragTileIdx) < m_pendingApks.size())
                {
                    InstallPendingApkAt(static_cast<size_t>(m_dragTileIdx));
                }
            }
            else if (m_dragMovedEnough && !m_dragTileIsPending)
            {
                // Smooth landing animation from floating cursor position right into final grid slot!
                if (wasLifted && !droppedPkg.empty() && m_dragTileIdx >= 0 &&
                    static_cast<size_t>(m_dragTileIdx) < m_installedApps.size())
                {
                    auto tm = GetTileMetrics(static_cast<float>(m_winW), static_cast<float>(m_winH));
                    const int cols = std::max(2, m_config.cols);
                    const float gridX0 = kBorderPad + kGridPad;
                    const float gridY0 = kHeaderH + kGridPad;
                    const int r = m_dragTileIdx / cols;
                    const int c = m_dragTileIdx % cols;
                    const float targetX = std::floor(gridX0 + c * (tm.tileW + kTileGap));
                    const float targetY = std::floor(gridY0 + r * (tm.tileH + kTileGap) - m_installedScrollY);
                    const float ghostX = m_dragCursorX - m_dragGrabOffsetX;
                    const float ghostY = m_dragCursorY - m_dragGrabOffsetY;
                    m_tileAnimOffset[droppedPkg] = D2D1::Point2F(ghostX - targetX, ghostY - targetY);
                    m_settlingPkg = droppedPkg;
                    m_settlingScale = m_dragLiftScale;
                    m_tileAnimLastTick = GetTickCount64();
                    if (m_hwnd)
                        SetTimer(m_hwnd, kTimerTileAnim, 16, nullptr);
                }

                std::vector<std::wstring> ord;
                ord.reserve(m_installedApps.size());
                for (auto const& a : m_installedApps) ord.push_back(a.packageName);
                WsaAppsStore::SaveWidgetOrder(ord);
            }
            RenderLayered();
        }
    }

    void DesktopWidgetWindow::StartExternalShortcutDrag(size_t installedIndex)
    {
        if (installedIndex >= m_installedApps.size()) return;
        std::wstring lnkPath = WsaAppsStore::StageDragShortcutForApp(m_installedApps[installedIndex]);
        if (lnkPath.empty()) return;

        PIDLIST_ABSOLUTE pidl = nullptr;
        if (FAILED(SHParseDisplayName(lnkPath.c_str(), nullptr, &pidl, 0, nullptr)) || !pidl)
            return;

        ComPtr<IShellFolder> folder;
        PCUITEMID_CHILD child = nullptr;
        if (SUCCEEDED(SHBindToParent(pidl, IID_PPV_ARGS(folder.put()), &child)) && folder && child)
        {
            ComPtr<IDataObject> dataObj;
            if (SUCCEEDED(folder->GetUIObjectOf(m_hwnd, 1, &child, IID_IDataObject, nullptr, reinterpret_cast<void**>(dataObj.put()))) && dataObj)
            {
                auto* src = new SimpleDropSource();
                DWORD effect = DROPEFFECT_NONE;
                DoDragDrop(dataObj.get(), src, DROPEFFECT_COPY, &effect);
                src->Release();
            }
        }
        CoTaskMemFree(pidl);
    }

    void DesktopWidgetWindow::ShowContextMenuAt(POINT screenPt, int tileIndex, bool isPending)
    {
        if (tileIndex < 0) return;
        HMENU menu = CreatePopupMenu();
        if (!menu) return;

        if (!isPending)
        {
            AppendMenuW(menu, MF_STRING, kMenuCmdOpen, openwsa::i18n::Tr(L"打开"));
            AppendMenuW(menu, MF_STRING, kMenuCmdShortcut, openwsa::i18n::Tr(L"发送到桌面快捷方式"));
            AppendMenuW(menu, MF_STRING, kMenuCmdPinFirst, openwsa::i18n::Tr(L"移到最前面"));
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, kMenuCmdAppSettings, openwsa::i18n::Tr(L"应用设置"));
        }
        else
        {
            AppendMenuW(menu, MF_STRING, kMenuCmdInstallApk, openwsa::i18n::Tr(L"立即安装"));
            AppendMenuW(menu, MF_STRING, kMenuCmdRemoveApk, openwsa::i18n::Tr(L"移出未安装列表"));
        }

        SetForegroundWindow(m_hwnd);
        m_inContextMenu = true;
        UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, screenPt.x, screenPt.y, 0, m_hwnd, nullptr);
        m_inContextMenu = false;
        DestroyMenu(menu);

        if (!isPending && static_cast<size_t>(tileIndex) < m_installedApps.size())
        {
            auto app = m_installedApps[tileIndex];
            if (cmd == kMenuCmdOpen && m_backend) m_backend->LaunchApp(app.packageName);
            else if (cmd == kMenuCmdShortcut)
            {
                ShowStatusToast(WsaAppsStore::CreateDesktopShortcutForApp(app) ? openwsa::i18n::Tr(L"已在桌面创建快捷方式") : openwsa::i18n::Tr(L"创建快捷方式失败"));
            }
            else if (cmd == kMenuCmdPinFirst)
            {
                std::vector<std::wstring> ord{ app.packageName };
                for (auto const& a : m_installedApps)
                    if (a.packageName != app.packageName) ord.push_back(a.packageName);
                WsaAppsStore::SaveWidgetOrder(ord);
                ApplySavedOrderToInstalledApps();
                RenderLayered();
            }
            else if (cmd == kMenuCmdAppSettings && m_backend) m_backend->OpenAppSettings(app.packageName);
        }
        else if (isPending && static_cast<size_t>(tileIndex) < m_pendingApks.size())
        {
            if (cmd == kMenuCmdInstallApk) InstallPendingApkAt(static_cast<size_t>(tileIndex));
            else if (cmd == kMenuCmdRemoveApk) RemovePendingApkAt(static_cast<size_t>(tileIndex));
        }
    }

    LRESULT DesktopWidgetWindow::HandleWindowMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        switch (msg)
        {
        case WM_ERASEBKGND:
            return 1;

        case WM_WINDOWPOSCHANGING:
        {
            if (m_config.mode == WidgetMode::FolderBox)
            {
                auto* wp = reinterpret_cast<WINDOWPOS*>(lParam);
                if (wp)
                {
                    wp->hwndInsertAfter = HWND_BOTTOM;
                    wp->flags |= SWP_NOACTIVATE;
                }
            }
            return 0;
        }

        case WM_PAINT:
        {
            ValidateRect(hwnd, nullptr);
            return 0;
        }

        case WM_MOUSEACTIVATE:
            // Desktop tile NEVER steals focus or raises above other apps!
            return (m_config.mode == WidgetMode::FolderBox) ? MA_NOACTIVATE : MA_ACTIVATE;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && !m_inContextMenu &&
                m_config.mode == WidgetMode::FloatingOrb && m_orbExpanded)
            {
                SetOrbExpanded(false);
            }
            return 0;

        case WM_SETCURSOR:
        {
            if (LOWORD(lParam) == HTCLIENT)
            {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                int edge = HitTestEdge(pt, m_winW, m_winH);
                if (edge == 1 || edge == 2) { SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return TRUE; }
                if (edge == 3 || edge == 4) { SetCursor(LoadCursorW(nullptr, IDC_SIZENS)); return TRUE; }
                if (HitTestDot(pt)) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                return TRUE;
            }
            break;
        }

        case WM_MOUSEWHEEL:
        {
            if (m_config.mode == WidgetMode::FloatingOrb && !m_orbExpanded)
                return 0;
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            auto tm = GetTileMetrics(static_cast<float>(m_winW), static_cast<float>(m_winH));
            const float rowStep = tm.tileH + kTileGap;
            float& sy = m_showingPending ? m_pendingScrollY : m_installedScrollY;
            const int stepDir = (delta > 0) ? -1 : 1;
            const int curRow = static_cast<int>(std::lround(sy / std::max(1.0f, rowStep)));
            sy = std::max(0.0f, (curRow + stepDir) * rowStep);
            ClampScrollOffsets();
            RenderLayered();
            return 0;
        }

        case WM_LBUTTONDOWN:
        {
            POINT pt{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
            GetCursorPos(&m_dragStartScreen);
            m_dragMovedEnough = false;

            if (m_config.mode == WidgetMode::FloatingOrb && !m_orbExpanded)
            {
                m_dragAction = DragAction::MoveOrb;
                m_dragStartWinX = m_winX;
                m_dragStartWinY = m_winY;
                if (!m_hostGrid) SetCapture(hwnd);
                return 0;
            }

            // 1) Dot click -> smooth mirrored slide between "应用" <-> "未安装"
            if (HitTestDot(pt))
            {
                StartSlideAnimation(!m_showingPending);
                return 0;
            }

            // 2) Edge resize (left/right/top/bottom -> cell-by-cell desktop icon grid snapping!)
            int edge = HitTestEdge(pt, m_winW, m_winH);
            if (edge != 0)
            {
                int slotsW = 4, slotsH = 3;
                ComputeTileDesktopSlots(m_config.cols, m_config.rows, slotsW, slotsH);
                m_dragStartGX = m_config.posX;
                m_dragStartGY = m_config.posY;
                m_dragStartSlotsW = slotsW;
                m_dragStartSlotsH = slotsH;
                m_dragAction = (edge == 1) ? DragAction::ResizeLeft :
                               (edge == 2) ? DragAction::ResizeRight :
                               (edge == 3) ? DragAction::ResizeTop : DragAction::ResizeBottom;
                if (!m_hostGrid) SetCapture(hwnd);
                return 0;
            }

            // 3) Header bar -> Option A cell-by-cell tile move (or collapse expanded orb)
            if (HitTestHeader(pt))
            {
                if (m_config.mode == WidgetMode::FloatingOrb && m_orbExpanded)
                {
                    SetOrbExpanded(false);
                    return 0;
                }
                int slotsW = 4, slotsH = 3;
                ComputeTileDesktopSlots(m_config.cols, m_config.rows, slotsW, slotsH);
                m_dragStartGX = m_config.posX;
                m_dragStartGY = m_config.posY;
                m_dragStartSlotsW = slotsW;
                m_dragStartSlotsH = slotsH;
                m_dragAction = DragAction::MoveTile;
                if (!m_hostGrid) SetCapture(hwnd);
                return 0;
            }

            // 4) Custom mirrored vertical scrollbar drag
            float trackTop = 0.0f, trackH = 1.0f;
            if (HitTestScrollbar(pt, trackTop, trackH))
            {
                float maxS = GetMaxScroll(m_showingPending);
                if (maxS > 0.5f)
                {
                    const float viewH = std::max(40.0f, static_cast<float>(m_winH) - kHeaderH - kBorderPad);
                    const float contentH = viewH + maxS;
                    const float thumbH = std::clamp((viewH / std::max(1.0f, contentH)) * trackH, 24.0f, trackH);
                    const float travel = std::max(1.0f, trackH - thumbH);
                    float& sy = m_showingPending ? m_pendingScrollY : m_installedScrollY;
                    float ratio = std::clamp((static_cast<float>(pt.y) - trackTop - thumbH * 0.5f) / travel, 0.0f, 1.0f);
                    sy = ratio * maxS;
                    m_dragStartScrollY = sy;
                    m_dragAction = DragAction::DragScrollbar;
                    if (!m_hostGrid) SetCapture(hwnd);
                    RenderLayered();
                }
                return 0;
            }

            // 5) App icon click / smooth spring-physics reorder / drag-out desktop shortcut!
            bool isPending = false;
            int tileIdx = HitTestAppTile(pt, isPending);
            if (tileIdx >= 0)
            {
                m_dragTileIdx = tileIdx;
                m_dragTileIsPending = isPending;
                m_dragTileLifted = false;
                m_dragLiftScale = 1.0f;
                m_dragCursorX = static_cast<float>(pt.x);
                m_dragCursorY = static_cast<float>(pt.y);
                if (!isPending && static_cast<size_t>(tileIdx) < m_installedApps.size())
                {
                    m_dragTilePkg = m_installedApps[static_cast<size_t>(tileIdx)].packageName;
                    auto tm = GetTileMetrics(static_cast<float>(m_winW), static_cast<float>(m_winH));
                    const int cols = std::max(2, m_config.cols);
                    const int r = tileIdx / cols;
                    const int c = tileIdx % cols;
                    const float slotX = std::floor(kBorderPad + kGridPad + c * (tm.tileW + kTileGap));
                    const float slotY = std::floor(kHeaderH + kGridPad + r * (tm.tileH + kTileGap) - m_installedScrollY);
                    m_dragGrabOffsetX = static_cast<float>(pt.x) - slotX;
                    m_dragGrabOffsetY = static_cast<float>(pt.y) - slotY;
                }
                else
                {
                    m_dragTilePkg.clear();
                }
                m_dragAction = DragAction::DragTileItem;
                if (!m_hostGrid) SetCapture(hwnd);
                return 0;
            }
            return 0;
        }

        case WM_MOUSEMOVE:
        {
            POINT pt{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };

            // ZERO-STICKY GUARANTEE: if physical left mouse button is up, immediately stop any drag!
            if (m_dragAction != DragAction::None && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0)
            {
                EndActiveDrag(true);
                return 0;
            }

            if (m_dragAction == DragAction::None)
            {
                bool isPend = false;
                int hIdx = (m_config.mode == WidgetMode::FloatingOrb && !m_orbExpanded) ? -1 : HitTestAppTile(pt, isPend);
                bool hDot = (m_config.mode == WidgetMode::FloatingOrb && !m_orbExpanded) ? false : HitTestDot(pt);
                if (hIdx != m_hoverTileIndex || isPend != m_hoverIsPending || hDot != m_hoverDot)
                {
                    m_hoverTileIndex = hIdx;
                    m_hoverIsPending = isPend;
                    m_hoverDot = hDot;
                    TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                    TrackMouseEvent(&tme);
                    RenderLayered();
                }
                return 0;
            }

            POINT curScreen{};
            GetCursorPos(&curScreen);
            const int dx = curScreen.x - m_dragStartScreen.x;
            const int dy = curScreen.y - m_dragStartScreen.y;
            if (std::abs(dx) > 6 || std::abs(dy) > 6)
                m_dragMovedEnough = true;

            if (m_dragAction == DragAction::MoveTile)
            {
                auto g = QueryDesktopGridMetrics();
                int dCols = static_cast<int>(std::lround(dx / static_cast<double>(g.cellW)));
                int dRows = static_cast<int>(std::lround(dy / static_cast<double>(g.cellH)));
                int newGX = std::clamp(m_dragStartGX + dCols, 0, std::max(0, g.maxCols - m_dragStartSlotsW));
                int newGY = std::clamp(m_dragStartGY + dRows, 0, std::max(0, g.maxRows - m_dragStartSlotsH));
                if (newGX != m_config.posX || newGY != m_config.posY)
                {
                    m_config.posX = newGX;
                    m_config.posY = newGY;
                    SyncWindowGeometryForMode(false);
                }
            }
            else if (m_dragAction == DragAction::ResizeLeft || m_dragAction == DragAction::ResizeRight ||
                     m_dragAction == DragAction::ResizeTop || m_dragAction == DragAction::ResizeBottom)
            {
                auto g = QueryDesktopGridMetrics();
                int newGX = m_dragStartGX;
                int newGY = m_dragStartGY;
                int newSlotsW = m_dragStartSlotsW;
                int newSlotsH = m_dragStartSlotsH;

                if (m_dragAction == DragAction::ResizeLeft)
                {
                    int rightCol = m_dragStartGX + m_dragStartSlotsW;
                    int dCols = static_cast<int>(std::lround(dx / static_cast<double>(g.cellW)));
                    newGX = (curScreen.x <= g.workArea.left + 24)
                        ? 0
                        : std::clamp(m_dragStartGX + dCols, 0, std::max(0, rightCol - 2));
                    newSlotsW = rightCol - newGX;
                }
                else if (m_dragAction == DragAction::ResizeRight)
                {
                    int dCols = static_cast<int>(std::lround(dx / static_cast<double>(g.cellW)));
                    newSlotsW = (curScreen.x >= g.workArea.right - 24)
                        ? std::max(2, g.maxCols - m_dragStartGX)
                        : std::clamp(m_dragStartSlotsW + dCols, 2, std::max(2, g.maxCols - m_dragStartGX));
                }
                else if (m_dragAction == DragAction::ResizeTop)
                {
                    int bottomRow = m_dragStartGY + m_dragStartSlotsH;
                    int dRows = static_cast<int>(std::lround(dy / static_cast<double>(g.cellH)));
                    newGY = (curScreen.y <= g.workArea.top + 24)
                        ? 0
                        : std::clamp(m_dragStartGY + dRows, 0, std::max(0, bottomRow - 2));
                    newSlotsH = bottomRow - newGY;
                }
                else if (m_dragAction == DragAction::ResizeBottom)
                {
                    int dRows = static_cast<int>(std::lround(dy / static_cast<double>(g.cellH)));
                    newSlotsH = (curScreen.y >= g.workArea.bottom - 24)
                        ? std::max(2, g.maxRows - m_dragStartGY)
                        : std::clamp(m_dragStartSlotsH + dRows, 2, std::max(2, g.maxRows - m_dragStartGY));
                }

                // Exact 1:1 mapping: N desktop columns x M desktop rows = EXACTLY N x M Android apps!
                int32_t newCols = std::clamp(newSlotsW, 2, std::max(2, g.maxCols));
                int32_t newRows = std::clamp(newSlotsH, 2, std::max(2, g.maxRows));
                if (newGX != m_config.posX || newGY != m_config.posY || newCols != m_config.cols || newRows != m_config.rows)
                {
                    m_config.posX = newGX;
                    m_config.posY = newGY;
                    m_config.cols = newCols;
                    m_config.rows = newRows;
                    SyncWindowGeometryForMode(false);
                }
            }
            else if (m_dragAction == DragAction::DragScrollbar)
            {
                const float viewH = std::max(40.0f, static_cast<float>(m_winH) - kHeaderH - kBorderPad);
                const float trackH = std::max(10.0f, viewH - 20.0f);
                const float maxS = GetMaxScroll(m_showingPending);
                if (maxS > 0.5f)
                {
                    const float contentH = viewH + maxS;
                    const float thumbH = std::clamp((viewH / std::max(1.0f, contentH)) * trackH, 24.0f, trackH);
                    const float travel = std::max(1.0f, trackH - thumbH);
                    float& sy = m_showingPending ? m_pendingScrollY : m_installedScrollY;
                    sy = std::clamp(m_dragStartScrollY + (dy / travel) * maxS, 0.0f, maxS);
                    RenderLayered();
                }
            }
            else if (m_dragAction == DragAction::MoveOrb && m_dragMovedEnough)
            {
                m_winX = m_dragStartWinX + dx;
                m_winY = m_dragStartWinY + dy;
                SetWindowPos(hwnd, HWND_TOPMOST, m_winX, m_winY, m_winW, m_winH, SWP_NOACTIVATE);
                RenderLayered();
            }
            else if (m_dragAction == DragAction::DragTileItem && m_dragMovedEnough && !m_dragTileIsPending)
            {
                m_dragCursorX = static_cast<float>(pt.x);
                m_dragCursorY = static_cast<float>(pt.y);

                // If cursor leaves the widget rect -> cleanly drop lift & launch native Shell DoDragDrop onto Windows Desktop!
                if (pt.x < -12 || pt.x > m_winW + 12 || pt.y < -12 || pt.y > m_winH + 12)
                {
                    int idx = m_dragTileIdx;
                    m_dragAction = DragAction::None;
                    m_dragTileLifted = false;
                    m_dragTilePkg.clear();
                    m_settlingPkg.clear();
                    m_tileAnimOffset.clear();
                    KillTimer(hwnd, kTimerTileAnim);
                    if (m_hostGrid) { try { m_hostGrid.ReleasePointerCaptures(); } catch (...) {} }
                    if (GetCapture() == hwnd) ReleaseCapture();
                    RenderLayered();
                    if (idx >= 0 && static_cast<size_t>(idx) < m_installedApps.size())
                        StartExternalShortcutDrag(static_cast<size_t>(idx));
                    return 0;
                }

                // Pick up the tile off the grid with 3D lift + 60fps spring reflow!
                if (!m_dragTileLifted)
                {
                    m_dragTileLifted = true;
                    m_settlingPkg.clear();
                    m_hoverTileIndex = -1;
                    m_tileAnimLastTick = GetTickCount64();
                    SetTimer(hwnd, kTimerTileAnim, 16, nullptr);
                }

                // Compute target slot from the floating icon's visual center so neighbors smoothly glide out of the way!
                const size_t appCount = m_installedApps.size();
                if (appCount > 1 && m_dragTileIdx >= 0 && static_cast<size_t>(m_dragTileIdx) < appCount)
                {
                    auto tm = GetTileMetrics(static_cast<float>(m_winW), static_cast<float>(m_winH));
                    const int cols = std::max(2, m_config.cols);
                    const int totalRows = static_cast<int>((appCount + cols - 1) / cols);
                    const float gridX0 = kBorderPad + kGridPad;
                    const float gridY0 = kHeaderH + kGridPad;
                    const float centerX = (m_dragCursorX - m_dragGrabOffsetX) + tm.tileW * 0.5f;
                    const float centerY = (m_dragCursorY - m_dragGrabOffsetY) + tm.tileH * 0.5f;
                    const float cellStepX = std::max(1.0f, tm.tileW + kTileGap);
                    const float cellStepY = std::max(1.0f, tm.tileH + kTileGap);

                    const int tCol = std::clamp<int>(static_cast<int>(std::floor((centerX - gridX0) / cellStepX)), 0, cols - 1);
                    const int tRow = std::clamp<int>(static_cast<int>(std::floor((centerY - gridY0 + m_installedScrollY) / cellStepY)), 0, std::max(0, totalRows - 1));
                    const int targetIdx = std::min<int>(tRow * cols + tCol, static_cast<int>(appCount) - 1);

                    const ULONGLONG nowTick = GetTickCount64();
                    if (targetIdx != m_dragTileIdx && (nowTick - m_lastReorderTick) >= 45)
                    {
                        const int oldIdx = m_dragTileIdx;
                        auto slotPos = [&](int idx) -> D2D1_POINT_2F
                        {
                            const int r = idx / cols;
                            const int c = idx % cols;
                            return D2D1::Point2F(std::floor(gridX0 + c * cellStepX), std::floor(gridY0 + r * cellStepY));
                        };

                        // Record old positions of every neighbor that is about to shift
                        const int lo = std::min(oldIdx, targetIdx);
                        const int hi = std::max(oldIdx, targetIdx);
                        std::unordered_map<std::wstring, D2D1_POINT_2F> oldPos;
                        for (int k = lo; k <= hi; ++k)
                        {
                            if (k == oldIdx) continue;
                            oldPos[m_installedApps[static_cast<size_t>(k)].packageName] = slotPos(k);
                        }

                        // Move dragged app into targetIdx
                        auto item = std::move(m_installedApps[static_cast<size_t>(oldIdx)]);
                        m_installedApps.erase(m_installedApps.begin() + oldIdx);
                        m_installedApps.insert(m_installedApps.begin() + targetIdx, std::move(item));
                        m_dragTileIdx = targetIdx;
                        m_lastReorderTick = nowTick;

                        // Seed relative animation offsets for all shifted neighbors -> silky glide with ZERO jump!
                        for (int k = lo; k <= hi; ++k)
                        {
                            if (k == targetIdx) continue;
                            auto const& pkg = m_installedApps[static_cast<size_t>(k)].packageName;
                            if (auto itOld = oldPos.find(pkg); itOld != oldPos.end())
                            {
                                D2D1_POINT_2F np = slotPos(k);
                                auto& off = m_tileAnimOffset[pkg];
                                off.x += (itOld->second.x - np.x);
                                off.y += (itOld->second.y - np.y);
                            }
                        }
                        m_tileAnimLastTick = nowTick;
                        SetTimer(hwnd, kTimerTileAnim, 16, nullptr);
                    }
                }
                RenderLayered();
            }
            return 0;
        }

        case WM_LBUTTONUP:
            EndActiveDrag(true);
            return 0;

        case WM_CAPTURECHANGED:
        case WM_CANCELMODE:
            if (m_dragAction != DragAction::None)
                EndActiveDrag(true);
            return 0;

        case WM_MOUSELEAVE:
            if (m_hoverTileIndex != -1 || m_hoverDot)
            {
                m_hoverTileIndex = -1;
                m_hoverDot = false;
                RenderLayered();
            }
            return 0;

        case WM_RBUTTONUP:
        {
            if (m_config.mode == WidgetMode::FloatingOrb && !m_orbExpanded)
                return 0;
            POINT pt{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
            bool isPend = false;
            int idx = HitTestAppTile(pt, isPend);
            if (idx >= 0)
            {
                POINT scr{};
                GetCursorPos(&scr);
                ShowContextMenuAt(scr, idx, isPend);
            }
            return 0;
        }

        case WM_TIMER:
        {
            if (wParam == kTimerSlideAnim)
            {
                const float elapsed = static_cast<float>(GetTickCount64() - m_slideStartTick);
                const float p = std::clamp(elapsed / 300.0f, 0.0f, 1.0f);
                const float ease = 1.0f - std::pow(1.0f - p, 3.0f);
                m_slideT = m_slideStartVal + (m_slideTarget - m_slideStartVal) * ease;
                if (p >= 1.0f)
                {
                    m_slideT = m_slideTarget;
                    KillTimer(hwnd, kTimerSlideAnim);
                }
                RenderLayered();
                return 0;
            }
            if (wParam == kTimerToastHide)
            {
                KillTimer(hwnd, kTimerToastHide);
                m_toastText.clear();
                RenderLayered();
                return 0;
            }
            if (wParam == kTimerOrbOutsideWatch)
            {
                if (!m_visible || m_config.mode != WidgetMode::FloatingOrb || !m_orbExpanded)
                {
                    KillTimer(hwnd, kTimerOrbOutsideWatch);
                    return 0;
                }
                if (m_inContextMenu || m_dragAction != DragAction::None)
                    return 0;
                const bool anyBtnDown =
                    ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) ||
                    ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0) ||
                    ((GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0);
                if (anyBtnDown && !m_orbPrevMouseDown)
                {
                    POINT pt{};
                    RECT rc{};
                    if (GetCursorPos(&pt) && GetWindowRect(hwnd, &rc) && !PtInRect(&rc, pt))
                    {
                        SetOrbExpanded(false);
                        return 0;
                    }
                }
                m_orbPrevMouseDown = anyBtnDown;
                return 0;
            }
            if (wParam == kTimerDesktopSync)
            {
                if (m_visible && m_config.mode == WidgetMode::FolderBox && m_dragAction == DragAction::None)
                {
                    auto g = QueryDesktopGridMetrics();
                    if (g.cellW != m_lastDesktopCellW || g.cellH != m_lastDesktopCellH || g.desktopIconPx != m_lastDesktopIconPx)
                    {
                        SyncWindowGeometryForMode(false);
                    }
                }
                return 0;
            }
            if (wParam == kTimerTileAnim)
            {
                const ULONGLONG now = GetTickCount64();
                const float dt = std::clamp(static_cast<float>(now - m_tileAnimLastTick) / 1000.0f, 0.004f, 0.05f);
                m_tileAnimLastTick = now;

                const float posDecay = std::exp(-dt * 17.5f);
                bool anyActive = false;

                // 1) Spring-animate picked-up icon lift scale (1.0 -> 1.15)
                if (m_dragTileLifted)
                {
                    // Zero-sticky safety check inside animation tick too
                    if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0)
                    {
                        EndActiveDrag(true);
                        return 0;
                    }
                    m_dragLiftScale = 1.15f + (m_dragLiftScale - 1.15f) * std::exp(-dt * 22.0f);
                    if (std::abs(m_dragLiftScale - 1.15f) < 0.002f) m_dragLiftScale = 1.15f;
                    anyActive = true;

                    // Gentle edge auto-scroll when carrying an icon near the top or bottom of a scrollable list!
                    const float maxS = GetMaxScroll(false);
                    if (maxS > 0.5f)
                    {
                        if (m_dragCursorY < kHeaderH + 22.0f && m_installedScrollY > 0.0f)
                        {
                            m_installedScrollY = std::max(0.0f, m_installedScrollY - dt * 240.0f);
                        }
                        else if (m_dragCursorY > static_cast<float>(m_winH) - kBorderPad - 22.0f && m_installedScrollY < maxS)
                        {
                            m_installedScrollY = std::min(maxS, m_installedScrollY + dt * 240.0f);
                        }
                    }
                }

                // 2) Spring-animate settling icon scale back down to 1.0 on drop
                if (!m_settlingPkg.empty())
                {
                    m_settlingScale = 1.0f + (m_settlingScale - 1.0f) * std::exp(-dt * 20.0f);
                    if (std::abs(m_settlingScale - 1.0f) < 0.003f)
                    {
                        m_settlingScale = 1.0f;
                        if (m_tileAnimOffset.find(m_settlingPkg) == m_tileAnimOffset.end())
                            m_settlingPkg.clear();
                    }
                    else
                    {
                        anyActive = true;
                    }
                }

                // 3) Smoothly glide every displaced & settling icon toward its target grid slot
                for (auto it = m_tileAnimOffset.begin(); it != m_tileAnimOffset.end(); )
                {
                    it->second.x *= posDecay;
                    it->second.y *= posDecay;
                    if (std::abs(it->second.x) < 0.35f && std::abs(it->second.y) < 0.35f)
                    {
                        if (it->first == m_settlingPkg && std::abs(m_settlingScale - 1.0f) < 0.005f)
                            m_settlingPkg.clear();
                        it = m_tileAnimOffset.erase(it);
                    }
                    else
                    {
                        anyActive = true;
                        ++it;
                    }
                }

                RenderLayered();
                if (!anyActive)
                    KillTimer(hwnd, kTimerTileAnim);
                return 0;
            }
            break;
        }

        case WM_SETTINGCHANGE:
            if (wParam == SPI_SETDESKWALLPAPER)
            {
                LoadWallpaperBlurCache();
                RenderLayered();
            }
            break;
        }

        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void DesktopWidgetWindow::OnExternalDragOver(bool active)
    {
        if (active && m_config.mode == WidgetMode::FloatingOrb && !m_orbExpanded)
        {
            SetOrbExpanded(true);
        }
        if (m_dropHoverActive != active)
        {
            m_dropHoverActive = active;
            RenderLayered();
        }
    }

    void DesktopWidgetWindow::OnExternalApkDrop(std::vector<std::wstring> const& apkPaths)
    {
        if (apkPaths.empty()) return;

        const bool vmRunning = m_backend && m_backend->GetVmState() == VmState::Running;
        if (vmRunning)
        {
            for (auto const& p : apkPaths)
            {
                std::wstring name = std::filesystem::path(p).stem().wstring();
                EnqueueApkInstall(p, name, false, false);
            }
            return;
        }

        size_t added = 0;
        for (auto const& p : apkPaths)
        {
            bool exists = false;
            for (auto const& cur : m_pendingApks)
            {
                if (_wcsicmp(cur.filePath.c_str(), p.c_str()) == 0) { exists = true; break; }
            }
            if (!exists)
            {
                PendingApkEntry entry{};
                entry.filePath = p;
                entry.displayName = std::filesystem::path(p).stem().wstring();
                m_pendingApks.push_back(std::move(entry));
                ++added;
            }
        }
        if (added > 0)
        {
            WsaAppsStore::SavePendingApks(m_pendingApks);
            ClampScrollOffsets();
            ShowStatusToast(openwsa::i18n::Tr(L"已加入「未安装」（未开机，点右上小点查看）"));
            RenderLayered();
        }
    }

    void DesktopWidgetWindow::InstallPendingApkAt(size_t index)
    {
        if (index >= m_pendingApks.size()) return;
        auto entry = m_pendingApks[index];
        EnqueueApkInstall(entry.filePath, entry.displayName, true, true);
    }

    void DesktopWidgetWindow::EnqueueApkInstall(
        std::wstring apkPath, std::wstring displayName, bool wakeVmIfNeeded, bool removeFromPendingOnSuccess)
    {
        for (auto const& q : m_installQueue)
        {
            if (_wcsicmp(q.apkPath.c_str(), apkPath.c_str()) == 0)
                return;
        }
        m_installQueue.push_back(PendingInstallJob{
            std::move(apkPath), std::move(displayName), wakeVmIfNeeded, removeFromPendingOnSuccess
        });
        if (!m_isInstalling)
        {
            PumpInstallQueue();
        }
        else
        {
            ShowStatusToast(openwsa::i18n::Tr(L"已加入安装队列（等待 ") + std::to_wstring(m_installQueue.size()) + openwsa::i18n::Tr(L" 个）"), 2200);
        }
    }

    void DesktopWidgetWindow::PumpInstallQueue()
    {
        if (m_isInstalling || m_installQueue.empty())
            return;
        auto job = std::move(m_installQueue.front());
        m_installQueue.pop_front();
        InstallApkInBackground(std::move(job.apkPath), std::move(job.displayName), job.wakeVmIfNeeded, job.removeFromPendingOnSuccess);
    }

    void DesktopWidgetWindow::RemovePendingApkAt(size_t index)
    {
        if (index >= m_pendingApks.size()) return;
        m_pendingApks.erase(m_pendingApks.begin() + static_cast<ptrdiff_t>(index));
        WsaAppsStore::SavePendingApks(m_pendingApks);
        if (m_pendingApks.empty()) StartSlideAnimation(false);
        ClampScrollOffsets();
        RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        RenderLayered();
    }

    void DesktopWidgetWindow::InstallApkInBackground(
        std::wstring apkPath, std::wstring displayName, bool wakeVmIfNeeded, bool removeFromPendingOnSuccess)
    {
        if (m_isInstalling)
        {
            ShowStatusToast(openwsa::i18n::Tr(L"正在安装另一个应用，请稍候..."));
            return;
        }
        m_isInstalling = true;
        ShowStatusToast(openwsa::i18n::Tr(L"正在安装 ") + displayName + L"...", 45000);

        auto weak = weak_from_this();
        auto backend = m_backend;
        std::thread([weak, backend, apkPath = std::move(apkPath), displayName = std::move(displayName), wakeVmIfNeeded, removeFromPendingOnSuccess]()
        {
            if (wakeVmIfNeeded && backend && backend->GetVmState() != VmState::Running)
            {
                try { backend->StartVm().get(); } catch (...) {}
                for (int i = 0; i < 45; ++i)
                {
                    if (backend->GetVmState() == VmState::Running && backend->IsBridgeConnected())
                        break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                }
            }

            std::wstring msg;
            bool ok = false;
            try
            {
                ok = WsaAppsStore::InstallApkViaAdb(apkPath, msg);
            }
            catch (...)
            {
                ok = false;
                msg = openwsa::i18n::Tr(L"安装过程异常中断");
            }

            if (auto self = weak.lock())
            {
                if (self->m_dq)
                {
                    self->m_dq.TryEnqueue([weak, apkPath, displayName, ok, msg, removeFromPendingOnSuccess]()
                    {
                        auto s = weak.lock();
                        if (!s) return;
                        s->m_isInstalling = false;
                        if (ok)
                        {
                            if (removeFromPendingOnSuccess)
                            {
                                auto it = std::remove_if(s->m_pendingApks.begin(), s->m_pendingApks.end(),
                                    [&](PendingApkEntry const& e) { return _wcsicmp(e.filePath.c_str(), apkPath.c_str()) == 0; });
                                if (it != s->m_pendingApks.end())
                                {
                                    s->m_pendingApks.erase(it, s->m_pendingApks.end());
                                    WsaAppsStore::SavePendingApks(s->m_pendingApks);
                                    if (s->m_pendingApks.empty()) s->StartSlideAnimation(false);
                                }
                            }
                            s->ShowStatusToast(displayName + openwsa::i18n::Tr(L" 安装成功"));
                            if (s->m_onRefreshApps) s->m_onRefreshApps();
                        }
                        else
                        {
                            s->ShowStatusToast(displayName + openwsa::i18n::Tr(L"：") + msg, 3600);
                        }
                        s->RenderLayered();
                        s->PumpInstallQueue();
                    });
                }
                else
                {
                    self->m_isInstalling = false;
                }
            }
        }).detach();
    }

    void DesktopWidgetWindow::ShowStatusToast(std::wstring const& text, int durationMs)
    {
        m_toastText = text;
        m_toastExpireTick = GetTickCount64() + static_cast<ULONGLONG>(durationMs);
        if (m_hwnd)
            SetTimer(m_hwnd, kTimerToastHide, static_cast<UINT>(durationMs), nullptr);
        RenderLayered();
    }

    void DesktopWidgetWindow::ApplySavedOrderToInstalledApps()
    {
        auto order = WsaAppsStore::LoadWidgetOrder();
        if (order.empty() || m_installedApps.empty())
            return;

        std::unordered_map<std::wstring, size_t> rank;
        rank.reserve(order.size());
        for (size_t i = 0; i < order.size(); ++i)
            rank[order[i]] = i;

        std::stable_sort(m_installedApps.begin(), m_installedApps.end(), [&](InstalledAppInfo const& a, InstalledAppInfo const& b)
        {
            auto ia = rank.find(a.packageName);
            auto ib = rank.find(b.packageName);
            const size_t ra = (ia != rank.end()) ? ia->second : SIZE_MAX;
            const size_t rb = (ib != rank.end()) ? ib->second : SIZE_MAX;
            return ra < rb;
        });
    }

    void DesktopWidgetWindow::ApplyConfig(WidgetConfig const& cfg)
    {
        const bool wasVisible = m_visible;
        const bool modeChanged = (cfg.mode != m_config.mode);
        const bool geometryChanged = !wasVisible || modeChanged ||
            (cfg.cols != m_config.cols) || (cfg.rows != m_config.rows) ||
            (cfg.posX != m_config.posX) || (cfg.posY != m_config.posY) ||
            (cfg.orbSide != m_config.orbSide) || (cfg.orbY != m_config.orbY);
        const bool backdropChanged = (cfg.backdrop != m_config.backdrop || cfg.blurLevel != m_config.blurLevel);
        auto g = QueryDesktopGridMetrics();
        m_config = cfg;
        m_config.alwaysOnTop = false; // FolderBox always stays cleanly on Windows Desktop layer
        m_config.iconSize = WidgetIconSize::Medium;
        m_config.blurLevel = std::clamp(m_config.blurLevel, 0, 100);
        m_config.cols = std::clamp(m_config.cols, 2, std::max(2, g.maxCols));
        m_config.rows = std::clamp(m_config.rows, 2, std::max(2, g.maxRows));
        if (modeChanged)
        {
            m_orbExpanded = false;
            if (m_hwnd) KillTimer(m_hwnd, kTimerOrbOutsideWatch);
        }

        if (!m_config.enabled)
        {
            Hide();
            return;
        }

        EnsureWindowCreated();
        m_visible = true;
        if (!wasVisible)
            ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);

        if (backdropChanged || modeChanged || !wasVisible)
            ApplyNativeDwmBackdrop();

        if (geometryChanged)
            SyncWindowGeometryForMode(true);
        else
            RenderLayered();
    }

    void DesktopWidgetWindow::SetInstalledApps(std::vector<InstalledAppInfo> const& apps)
    {
        m_installedApps = apps;
        ApplySavedOrderToInstalledApps();
        DecodeInstalledIconsCache();
        ClampScrollOffsets();
        if (m_visible)
            RenderLayered();
    }

    void DesktopWidgetWindow::Show()
    {
        EnsureWindowCreated();
        if (!m_hwnd) return;
        m_visible = true;
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
        SyncWindowGeometryForMode(true);
    }

    void DesktopWidgetWindow::Hide()
    {
        m_visible = false;
        m_orbExpanded = false;
        if (m_hwnd)
        {
            KillTimer(m_hwnd, kTimerOrbOutsideWatch);
            ShowWindow(m_hwnd, SW_HIDE);
        }
    }

    void DesktopWidgetWindow::Destroy()
    {
        m_visible = false;
        if (m_colorChangedToken.value != 0)
        {
            try { m_uiSettings.ColorValuesChanged(m_colorChangedToken); } catch (...) {}
            m_colorChangedToken.value = 0;
        }
        if (m_acrylicController)
        {
            try { m_acrylicController.Close(); } catch (...) {}
            m_acrylicController = nullptr;
        }
        m_acrylicAttached = false;
        m_usingCustomBlurBrush = false;
        m_usingOrbTransparentMode = false;
        m_blurEffectBrush = nullptr;
        m_transparentBackdropBrush = nullptr;
        m_osCompositor = nullptr;
        if (m_osDqController)
        {
            try { m_osDqController.ShutdownQueueAsync(); } catch (...) {}
            m_osDqController = nullptr;
        }
        m_backdropConfig = nullptr;
        m_contentVisual = nullptr;
        m_compSurface = nullptr;
        m_compGraphicsDevice = nullptr;
        m_compositor = nullptr;
        m_layerInitialized = false;
        m_surfaceW = 0;
        m_surfaceH = 0;
        for (HWND child : m_bridgeChildHwnds)
        {
            if (child && IsWindow(child))
                RemoveWindowSubclass(child, BridgePassThroughSubclassProc, kWidgetBridgeSubclassId);
        }
        m_bridgeChildHwnds.clear();
        if (m_hwnd)
        {
            RemoveWindowSubclass(m_hwnd, DesktopTileSubclassProc, kWidgetMainSubclassId);
            KillTimer(m_hwnd, kTimerSlideAnim);
            KillTimer(m_hwnd, kTimerToastHide);
            KillTimer(m_hwnd, kTimerDesktopSync);
            KillTimer(m_hwnd, kTimerTileAnim);
            KillTimer(m_hwnd, kTimerOrbOutsideWatch);
            if (m_oleRegistered)
            {
                RevokeDragDrop(m_hwnd);
                m_oleRegistered = false;
            }
            if (m_dropTarget)
            {
                m_dropTarget->owner = nullptr;
                m_dropTarget->Release();
                m_dropTarget = nullptr;
            }
            m_hwnd = nullptr;
        }
        if (m_hostWindow)
        {
            try { m_hostWindow.Close(); } catch (...) {}
            m_hostWindow = nullptr;
        }
        m_hostGrid = nullptr;
        m_iconCache.clear();
    }
}
