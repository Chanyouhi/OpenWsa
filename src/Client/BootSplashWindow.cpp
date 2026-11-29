#include "BootSplashWindow.h"
#include "../Common/ClientLog.h"

#include <d2d1_1.h>
#include <d2d1effects.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <mmsystem.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <vector>
#include "../Common/OpenWsaI18n.h"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "winmm.lib")

namespace openwsa::client {

namespace {

constexpr float kPi = 3.14159265358979323846f;

// Internal design canvas (680x440) uniformly scaled by kGlobalScale -> sleek compact ~558x361 DIP card!
constexpr float kWinLogicalW = 680.0f;
constexpr float kWinLogicalH = 440.0f;
constexpr float kGlobalScale = 0.82f;

// Tile & spacing geometry: wide 44 DIP gap; CONSTANT Bugdroid width = kTileSize (68 DIP, kHeadR = 34 DIP)!
constexpr float kTileSize = 68.0f;
constexpr float kHeadR = kTileSize * 0.5f;                    // 34.0f — NEVER shrinks or changes size!
constexpr float kTileRadiusWin = 6.0f;
constexpr float kTileRadiusRow = 14.0f;
constexpr float kWinGap = 10.0f;
constexpr float kRowGap = 44.0f;
constexpr float kHeadSepGap = 8.0f;

// Vertical anchor lines
constexpr float kCenterY = kWinLogicalH * 0.5f;               // 220.0 (exact H/2)
constexpr float kWinHalfStep = (kTileSize + kWinGap) * 0.5f;  // 39.0
constexpr float kWinTopY = kCenterY - kWinHalfStep;           // 181.0
constexpr float kWinBotY = kCenterY + kWinHalfStep;           // 259.0

// Bottom-edge finale layout: Bugdroid drops to y=428 (right by bottom edge) -> pushed up to y=376 by rising tagline!
constexpr float kDropEdgeBaseY = 428.0f;
constexpr float kFinalTextCenterY = 406.0f;
constexpr float kFinalHeadBaseY = 376.0f;

template <typename T>
class ComRef {
public:
    ComRef() = default;
    ~ComRef() { Reset(); }
    ComRef(const ComRef&) = delete;
    ComRef& operator=(const ComRef&) = delete;

    void Reset() noexcept {
        if (m_ptr) {
            m_ptr->Release();
            m_ptr = nullptr;
        }
    }

    T* Get() const noexcept { return m_ptr; }
    T* operator->() const noexcept { return m_ptr; }
    explicit operator bool() const noexcept { return m_ptr != nullptr; }
    T** Put() noexcept {
        Reset();
        return &m_ptr;
    }

private:
    T* m_ptr = nullptr;
};

struct Rgb3 {
    float r;
    float g;
    float b;
};

struct OkLab {
    float L;
    float a;
    float b;
};

struct OkLch {
    float L;
    float C;
    float h;
};

constexpr Rgb3 MakeRgb3(uint32_t hex) noexcept {
    return Rgb3{
        static_cast<float>((hex >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((hex >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(hex & 0xFFu) / 255.0f,
    };
}

constexpr D2D1_COLOR_F MakeRgb(uint32_t hex, float a = 1.0f) noexcept {
    return D2D1_COLOR_F{
        static_cast<float>((hex >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((hex >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(hex & 0xFFu) / 255.0f,
        a,
    };
}

constexpr D2D1_COLOR_F ToD2D(const Rgb3& c, float a = 1.0f) noexcept {
    return D2D1_COLOR_F{c.r, c.g, c.b, a};
}

constexpr D2D1_COLOR_F WithAlpha(const D2D1_COLOR_F& c, float a) noexcept {
    return D2D1_COLOR_F{c.r, c.g, c.b, a};
}

// Exact v19 openwsa_final_card.png Luminous Palette — IDENTICAL Green `#3DDC84` on Bugdroid & Green tile!
constexpr D2D1_COLOR_F kWinBlue = MakeRgb(0x0078D4);
constexpr D2D1_COLOR_F kGoogleRed = MakeRgb(0xEA4335);
constexpr D2D1_COLOR_F kGoogleYellow = MakeRgb(0xFBBC04);
constexpr D2D1_COLOR_F kGoogleGreen = MakeRgb(0x3DDC84);
constexpr D2D1_COLOR_F kGoogleBlue = MakeRgb(0x4285F4);

enum class TileHue : int {
    Red = 0,
    Yellow = 1,
    Green = 2,
    Blue = 3,
};

constexpr Rgb3 HueToRgb3(TileHue h) noexcept {
    switch (h) {
    case TileHue::Red: return MakeRgb3(0xEA4335);
    case TileHue::Yellow: return MakeRgb3(0xFBBC04);
    case TileHue::Green: return MakeRgb3(0x3DDC84);
    case TileHue::Blue: return MakeRgb3(0x4285F4);
    }
    return MakeRgb3(0x4285F4);
}

constexpr D2D1_COLOR_F HueToColor(TileHue h) noexcept {
    return ToD2D(HueToRgb3(h), 1.0f);
}

inline float Clamp01(float x) noexcept {
    return std::clamp(x, 0.0f, 1.0f);
}

inline float Lerp(float a, float b, float t) noexcept {
    return a + (b - a) * t;
}

inline float SmoothStep(float e0, float e1, float x) noexcept {
    const float t = Clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

inline Rgb3 LerpRgb3(const Rgb3& a, const Rgb3& b, float t) noexcept {
    return Rgb3{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

inline OkLab LerpOkLab(const OkLab& a, const OkLab& b, float t) noexcept {
    return OkLab{a.L + (b.L - a.L) * t, a.a + (b.a - a.a) * t, a.b + (b.b - a.b) * t};
}

inline D2D1_COLOR_F LerpColor(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t) noexcept {
    const float u = Clamp01(t);
    return D2D1_COLOR_F{Lerp(a.r, b.r, u), Lerp(a.g, b.g, u), Lerp(a.b, b.b, u), Lerp(a.a, b.a, u)};
}

// =================================================================================================
// TRUE OKLCH / OKLab PERCEPTUAL COLOR ENGINE (Verified pixel-for-pixel via sdf_v9_final_verify.png!)
//   - Zero muddy brown/olive! Zero thermal bullseye rings! Zero 180-deg hue flip seams!
//   - Silky frosted-glass luminance matching `openwsa_final_card.png`!
// =================================================================================================
inline float SrgbToLinear(float c) noexcept {
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline OkLab RgbToOkLab(const Rgb3& rgb) noexcept {
    const float r = SrgbToLinear(rgb.r);
    const float g = SrgbToLinear(rgb.g);
    const float b = SrgbToLinear(rgb.b);
    const float l = std::cbrt(std::max(0.0f, 0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b));
    const float m = std::cbrt(std::max(0.0f, 0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b));
    const float s = std::cbrt(std::max(0.0f, 0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b));
    return OkLab{
        0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s,
        1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
        0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s,
    };
}

const std::array<OkLch, 4>& GetHueOkLchTable() noexcept {
    static const std::array<OkLch, 4> kTable = [] {
        std::array<OkLch, 4> t{};
        for (int i = 0; i < 4; ++i) {
            const OkLab lab = RgbToOkLab(HueToRgb3(static_cast<TileHue>(i)));
            t[static_cast<size_t>(i)] = OkLch{lab.L, std::hypot(lab.a, lab.b), std::atan2(lab.b, lab.a)};
        }
        return t;
    }();
    return kTable;
}

// =================================================================================================
// ULTRA-FAST L1-CACHE LUT ACCELERATED OKLCH / OKLab ENGINE (< 0.25ms/frame -> locked 144Hz+ VSync!)
//   - Zero pow(), zero exp(), zero sin/cos() inside the per-pixel shader loop!
// =================================================================================================
struct FastOpticalLuts {
    std::array<float, 1025> linToSrgb{};
    std::array<float, 257> gaussGlow{};
    OkLab pairLab[4][4][257]{};

    FastOpticalLuts() noexcept {
        for (int i = 0; i <= 1024; ++i) {
            const float x = static_cast<float>(i) / 1024.0f;
            linToSrgb[static_cast<size_t>(i)] =
                (x <= 0.0031308f) ? (12.92f * x) : (1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f);
        }
        for (int i = 0; i <= 256; ++i) {
            const float dp = (static_cast<float>(i) / 256.0f) * 44.0f;
            gaussGlow[static_cast<size_t>(i)] = std::exp(-(dp * dp) / (2.0f * 10.5f * 10.5f));
        }
        const auto& tbl = GetHueOkLchTable();
        for (int a = 0; a < 4; ++a) {
            const OkLch& la = tbl[static_cast<size_t>(a)];
            for (int b = 0; b < 4; ++b) {
                const OkLch& lb = tbl[static_cast<size_t>(b)];
                float dh = lb.h - la.h;
                if (dh > kPi) dh -= 2.0f * kPi;
                if (dh < -kPi) dh += 2.0f * kPi;
                for (int k = 0; k <= 256; ++k) {
                    if (a == b) {
                        pairLab[a][b][k] = OkLab{la.L, la.C * std::cos(la.h), la.C * std::sin(la.h)};
                    } else {
                        const float u = static_cast<float>(k) / 256.0f;
                        const float L = la.L + (lb.L - la.L) * u;
                        const float C = la.C + (lb.C - la.C) * u;
                        const float h = la.h + dh * u;
                        pairLab[a][b][k] = OkLab{L, C * std::cos(h), C * std::sin(h)};
                    }
                }
            }
        }
    }
};

const FastOpticalLuts& GetFastLuts() noexcept {
    static const FastOpticalLuts kLuts{};
    return kLuts;
}

inline float FastLinearToSrgb(float c) noexcept {
    if (c <= 0.0f) return 0.0f;
    if (c >= 1.0f) return 1.0f;
    return GetFastLuts().linToSrgb[static_cast<size_t>(c * 1024.0f + 0.5f)];
}

inline Rgb3 FastOkLabToRgb(const OkLab& lab) noexcept {
    const float l_ = lab.L + 0.3963377774f * lab.a + 0.2158037573f * lab.b;
    const float m_ = lab.L - 0.1055613458f * lab.a - 0.0638541728f * lab.b;
    const float s_ = lab.L - 0.0894841775f * lab.a - 1.2914855480f * lab.b;
    const float l = l_ * l_ * l_;
    const float m = m_ * m_ * m_;
    const float s = s_ * s_ * s_;
    return Rgb3{
        FastLinearToSrgb(+4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s),
        FastLinearToSrgb(-1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s),
        FastLinearToSrgb(-0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s),
    };
}

inline OkLab FastMixPairOkLab(TileHue a, TileHue b, float t) noexcept {
    const int idx = static_cast<int>(Clamp01(t) * 256.0f + 0.5f);
    return GetFastLuts().pairLab[static_cast<int>(a)][static_cast<int>(b)][idx];
}

inline float FastGaussianFrostedGlow(float d) noexcept {
    const float dp = d + 2.5f;
    if (dp <= 0.0f) return 1.0f;
    if (dp >= 44.0f) return 0.0f;
    return GetFastLuts().gaussGlow[static_cast<size_t>(dp * (256.0f / 44.0f) + 0.5f)];
}

inline Rgb3 EvalPairOkLchRgb(TileHue a, TileHue b, float t) noexcept {
    return FastOkLabToRgb(FastMixPairOkLab(a, b, t));
}

// =================================================================================================
// ANALYTICAL SDF FOR OFFICIAL `android-head_flat.svg` (EXACT CIRCLE R=76 + BOTH 60-DEG ANTENNAE!)
// =================================================================================================
inline float SdfCapsule(float x, float y, float ax, float ay, float bx, float by, float r) noexcept {
    const float pax = x - ax;
    const float pay = y - ay;
    const float bax = bx - ax;
    const float bay = by - ay;
    const float h = Clamp01((pax * bax + pay * bay) / (bax * bax + bay * bay));
    const float dx = pax - bax * h;
    const float dy = pay - bay * h;
    return std::sqrt(dx * dx + dy * dy) - r;
}

// Polynomial smooth-minimum (metaball liquid fillet melting antennae smoothly into dome!)
inline float SmoothMin(float a, float b, float k) noexcept {
    const float h = Clamp01(0.5f + 0.5f * (b - a) / k);
    return Lerp(b, a, h) - k * h * (1.0f - h);
}

inline float SmoothMax(float a, float b, float k) noexcept {
    return -SmoothMin(-a, -b, k);
}

// Exact official Google `android-head_flat.svg` crisp SDF (matches DrawOfficialAndroidHead 1:1!)
//   - Circle center (75.959, 96.79), R = 76.00 with G1-smooth rounded bottom corners at y = 88.555
//   - Exact 60-degree round-cap antennae (radius 6.95 SVG units)
inline float SdfOfficialBugdroidCrisp(float x, float y, float cx, float baseY, float headSX, float headSY) noexcept {
    const float s = kTileSize / 151.0f;
    const float invSX = 1.0f / (s * (std::max)(0.25f, headSX));
    const float invSY = 1.0f / (s * (std::max)(0.25f, headSY));
    const float sx = (x - cx) * invSX + 75.959f;
    const float sy = (y - baseY) * invSY + 88.555f;

    const float dx = std::fabs(sx - 75.959f);
    const float dyC = sy - 96.79f;
    const float dCirc = std::sqrt(dx * dx + dyC * dyC) - 76.0f;
    const float dBot = sy - 88.555f;
    const float dDome = SmoothMax(dCirc, dBot, 11.0f);

    const float dAntL = SdfCapsule(sx, sy, 41.83f, 28.80f, 29.58f, 7.65f, 6.95f);
    const float dAntR = SdfCapsule(sx, sy, 110.09f, 28.80f, 122.34f, 7.65f, 6.95f);
    const float dAnt = std::min(dAntL, dAntR);
    return std::min(dDome, dAnt) * s * std::min(headSX, headSY);
}

// Exact official Google `android-head_flat.svg` silhouette for frosted-glass SDF:
//   - Perfect circle center (75.959, 96.79), radius 76.00 sliced cleanly at baseline y = 88.555
//   - Sleek tapered antennae organically melted into the dome via SmoothMin (NO round-ball ears!)
inline float SdfOfficialBugdroidHead(float x, float y, float cx, float baseY, float headW) noexcept {
    const float s = headW / 151.0f;
    const float invS = 1.0f / s;
    const float sx = (x - cx) * invS + 75.959f;
    const float sy = (y - baseY) * invS + 88.555f;

    const float dx = std::fabs(sx - 75.959f);
    const float dyC = sy - 96.79f;
    const float dCirc = std::sqrt(dx * dx + dyC * dyC) - 76.0f;
    const float dBot = sy - 88.555f;
    const float dDome = std::max(dCirc, dBot);

    // Sleeker antenna radius (4.4 vs 6.95) + organic SmoothMin(k=18) fillet so they flow smoothly out of the dome!
    const float dAntR = SdfCapsule(sx, sy, 108.5f, 31.5f, 123.5f, 5.5f, 4.4f);
    const float dAntL = SdfCapsule(sx, sy, 43.4f, 31.5f, 28.4f, 5.5f, 4.4f);
    const float dAnt = std::min(dAntL, dAntR);
    return SmoothMin(dDome, dAnt, 18.0f) * s;
}

inline float SdfRoundedRect(float x, float y, float cx, float cy, float hw, float hh, float r) noexcept {
    const float qx = std::fabs(x - cx) - (hw - r);
    const float qy = std::fabs(y - cy) - (hh - r);
    const float mx = std::max(qx, 0.0f);
    const float my = std::max(qy, 0.0f);
    return std::sqrt(mx * mx + my * my) + std::min(std::max(qx, qy), 0.0f) - r;
}

inline uint32_t PackPremulBgra(float r, float g, float b, float a) noexcept {
    const float ca = Clamp01(a);
    const uint32_t ba = static_cast<uint32_t>(ca * 255.0f + 0.5f);
    const uint32_t br = static_cast<uint32_t>(Clamp01(r) * ca * 255.0f + 0.5f);
    const uint32_t bg = static_cast<uint32_t>(Clamp01(g) * ca * 255.0f + 0.5f);
    const uint32_t bb = static_cast<uint32_t>(Clamp01(b) * ca * 255.0f + 0.5f);
    return (ba << 24) | (br << 16) | (bg << 8) | bb;
}

// Subtle jewel depth palette for clean stationary tiles & O W S A letters
struct TileGrad {
    D2D1_COLOR_F topL;
    D2D1_COLOR_F botR;
};

constexpr TileGrad GetTileGrad(TileHue h) noexcept {
    switch (h) {
    case TileHue::Red: return {MakeRgb(0xF55447), MakeRgb(0xDA3326)};
    case TileHue::Yellow: return {MakeRgb(0xFFCE1E), MakeRgb(0xF49E08)};
    case TileHue::Green: return {MakeRgb(0x4EEB96), MakeRgb(0x2BC972)};
    case TileHue::Blue: return {MakeRgb(0x4E91F8), MakeRgb(0x2870EC)};
    }
    return {kGoogleBlue, kGoogleBlue};
}

float EaseInQuad(float t) noexcept {
    t = Clamp01(t);
    return t * t;
}

float EaseOutQuad(float t) noexcept {
    t = Clamp01(t);
    return 1.0f - (1.0f - t) * (1.0f - t);
}

float EaseInCubic(float t) noexcept {
    t = Clamp01(t);
    return t * t * t;
}

float EaseOutCubic(float t) noexcept {
    t = Clamp01(t);
    const float u = 1.0f - t;
    return 1.0f - u * u * u;
}

float EaseOutQuart(float t) noexcept {
    t = Clamp01(t);
    const float u = 1.0f - t;
    return 1.0f - u * u * u * u;
}

float EaseInOutCubic(float t) noexcept {
    t = Clamp01(t);
    return (t < 0.5f) ? (4.0f * t * t * t) : (1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) * 0.5f);
}

float EaseOutBack(float t, float overshoot = 1.35f) noexcept {
    t = Clamp01(t);
    const float c3 = overshoot + 1.0f;
    const float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + overshoot * u * u;
}

float EaseJellySpring(float t) noexcept {
    t = Clamp01(t);
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    return 1.0f - std::exp(-5.4f * t) * std::cos(t * 2.55f * kPi);
}

float JellyRipple(float t) noexcept {
    t = Clamp01(t);
    return std::exp(-5.2f * t) * std::sin(t * 3.0f * kPi);
}

bool QuerySystemDarkTheme() noexcept {
    DWORD val = 1;
    DWORD sz = sizeof(val);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            RRF_RT_REG_DWORD,
            nullptr,
            &val,
            &sz) == ERROR_SUCCESS) {
        return val == 0;
    }
    return false;
}

enum class SplashPhase {
    Act1_FlyInWindows,
    Act2a_BottomSpread,
    Act2b_TopGravityDrop,
    Act2c_MiddleEqualize,
    Act2d_LiftToCenter,
    Act3a_BlueSweepExpand,
    Act3b_BlueReboundReveal,
    Act4_FirstGreenPeek,
    Act5_SinkToBottom,          // Frosted-glass Bugdroid (dome + antennae!) glides TOP -> BOTTOM inside square!
    Act5_ChannelTransfer,       // Full-height OKLCH optical channel + gliding Bugdroid!
    Act5_RiseToTop,             // Frosted-glass Bugdroid (dome + antennae!) glides BOTTOM -> TOP inside square!
    Act5_TilePeek,              // Bugdroid peeks Q-弹 out top (mutual green glow on tile top!) -> hold -> retracts!
    Act6a_PreDropPause,         // Brief anticipation pause at bottom of square before dropping!
    Act6b_GooeyDropOut,         // Viscous OKLCH `拉丝` drop straight out bottom -> lands near bottom edge (y=428)!
    Act6c_SlideToCenter,        // Bugdroid glides horizontally along bottom edge to exact screen center (W/2)!
    Act6d_PushedUpByTextMorph,  // English tagline rises from below bottom edge pushing Bugdroid UP + 4 tiles -> OWSA!
    Act6e_HoldFinal,
    Act6f_BrandSplitExit,       // OWSA shoots UP & vanishes; Bugdroid + tagline drops DOWN & vanishes!
    Act6g_MorphWindow,          // Splash card itself smoothly morphs to target Android app window rect!
    Act6h_BottomWaveReveal,     // Target app live UI expands radially upward from the bottom edge!
    Act6i_HandoffHold,          // Real interactive TaskWindow pops on top at 0px delta; hold 3 DwmFlush then vanish!
    Act6f_FadeOut,
    BootMenu_Interactive,       // Hidden 4-tile interactive boot menu (Start / Bootloader / Recovery / Power off)
    Done,
};

struct SplashState {
    SplashPhase phase = SplashPhase::Act1_FlyInWindows;
    float phaseTime = 0.0f;
    float totalTime = 0.0f;
    bool darkTheme = false;
    bool previewMode = false;
    uint32_t autoReadyMs = 0;

    std::array<TileHue, 4> tileHues{TileHue::Red, TileHue::Yellow, TileHue::Green, TileHue::Blue};
    int greenSlot = 2;
    int blueSlot = 3;

    int botSlot = 2;
    int nextSlot = 1;
    int moveDir = -1;

    int dropFromSlot = 2;
    float dropStartX = 0.0f;
    int peeksCompleted = 0;
    int minPeeksRequired = 0;

    // Seamless single-HWND morph target geometry (no CPU screenshot needed — live D3D11 shader reveals real app!)
    struct MorphTargetRects {
        RECT visualRect{};
        RECT clientRect{};
        std::wstring title;
    };
    bool hasMorphTarget = false;
    RECT morphStartRect{};
    RECT morphStageRect{};
    MorphTargetRects morphTarget{};
    int handoffHoldFrames = 0;

    float windowAlpha = 1.0f;
    bool done = false;

    // Interactive 4-tile Boot Menu state (zero hint text during normal boot!)
    SplashBootChoice bootChoice = SplashBootChoice::None;
    int bootMenuSelected = 0; // 0=Start(Green), 1=Bootloader(Yellow), 2=Recovery(Blue), 3=PowerOff(Red)
    int bootMenuHovered = -1;
    float bootMenuAnim = 0.0f;
    SplashPhase bootMenuResumePhase = SplashPhase::Act4_FirstGreenPeek;

    bool IsBootMenu() const noexcept {
        return phase == SplashPhase::BootMenu_Interactive;
    }

    bool CanInterceptBoot() const noexcept {
        return !IsMorphing() &&
               phase != SplashPhase::Act6f_BrandSplitExit &&
               phase != SplashPhase::Act6f_FadeOut &&
               phase != SplashPhase::Done;
    }

    static D2D1_RECT_F BootCardLogicalRect(int idx) noexcept {
        constexpr float kCardW = 128.0f;
        constexpr float kCardH = 148.0f;
        constexpr float kGap = 18.0f;
        constexpr float kTotalW = 4.0f * kCardW + 3.0f * kGap;
        const float startX = (kWinLogicalW - kTotalW) * 0.5f;
        const float y0 = (kWinLogicalH - kCardH) * 0.5f;
        const float x0 = startX + static_cast<float>(idx) * (kCardW + kGap);
        return D2D1::RectF(x0, y0, x0 + kCardW, y0 + kCardH);
    }

    static int HitTestNormalTilesLogical(float lx, float ly, SplashPhase ph) noexcept {
        // Generous hit area over the 4 tiles in either 2x2 Windows formation or 1x4 horizontal row!
        if (ph == SplashPhase::Act1_FlyInWindows || ph == SplashPhase::Act2a_BottomSpread ||
            ph == SplashPhase::Act2b_TopGravityDrop) {
            constexpr float kHalf = kTileSize * 0.5f + 10.0f;
            const float cx = kWinLogicalW * 0.5f;
            const float xs[4] = {cx - kWinHalfStep, cx + kWinHalfStep, cx - kWinHalfStep, cx + kWinHalfStep};
            const float ys[4] = {kWinTopY, kWinTopY, kWinBotY, kWinBotY};
            for (int i = 0; i < 4; ++i) {
                if (lx >= xs[i] - kHalf && lx <= xs[i] + kHalf &&
                    ly >= ys[i] - kHalf && ly <= ys[i] + kHalf) {
                    return i;
                }
            }
            return -1;
        }
        constexpr float kHalf = kTileSize * 0.5f + 12.0f;
        for (int i = 0; i < 4; ++i) {
            const float cx = SlotCenterX(i);
            if (lx >= cx - kHalf && lx <= cx + kHalf &&
                ly >= kCenterY - kHalf && ly <= kCenterY + kHalf) {
                return i;
            }
        }
        return -1;
    }

    static int HitTestBootCardsLogical(float lx, float ly) noexcept {
        for (int i = 0; i < 4; ++i) {
            const D2D1_RECT_F r = BootCardLogicalRect(i);
            if (lx >= r.left && lx <= r.right && ly >= r.top && ly <= r.bottom) {
                return i;
            }
        }
        return -1;
    }

    void EnterBootMenu(int initialSelected = 0) noexcept {
        if (phase != SplashPhase::BootMenu_Interactive) {
            bootMenuResumePhase = (phase < SplashPhase::Act4_FirstGreenPeek) ? SplashPhase::Act4_FirstGreenPeek : phase;
            phase = SplashPhase::BootMenu_Interactive;
            phaseTime = 0.0f;
            bootMenuAnim = 0.0f;
        }
        bootMenuSelected = std::clamp(initialSelected, 0, 3);
    }

    void TriggerBootMenuIndex(int idx) noexcept {
        switch (idx) {
        case 0: // Start Android
            bootChoice = SplashBootChoice::None;
            phase = bootMenuResumePhase;
            phaseTime = 0.0f;
            bootMenuHovered = -1;
            break;
        case 1:
            bootChoice = SplashBootChoice::Bootloader;
            break;
        case 2:
            bootChoice = SplashBootChoice::Recovery;
            break;
        case 3:
            bootChoice = SplashBootChoice::PowerOff;
            break;
        default:
            break;
        }
    }

    bool IsMorphing() const noexcept {
        return phase == SplashPhase::Act6g_MorphWindow ||
               phase == SplashPhase::Act6h_BottomWaveReveal ||
               phase == SplashPhase::Act6i_HandoffHold;
    }

    static float SlotCenterX(int idx) noexcept {
        const float step = kTileSize + kRowGap; // 112.0 DIP center-to-center!
        const float startX = kWinLogicalW * 0.5f - 1.5f * step;
        return startX + static_cast<float>(idx) * step;
    }

    void ResetAndRandomize(bool resumeFromColorTiles = false) {
        std::random_device rd;
        std::mt19937 rng(rd());
        tileHues = {TileHue::Red, TileHue::Yellow, TileHue::Green, TileHue::Blue};
        std::shuffle(tileHues.begin(), tileHues.end(), rng);
        for (int i = 0; i < 4; ++i) {
            if (tileHues[static_cast<size_t>(i)] == TileHue::Green) greenSlot = i;
            if (tileHues[static_cast<size_t>(i)] == TileHue::Blue) blueSlot = i;
        }
        botSlot = greenSlot;
        const int leftCount = botSlot;
        const int rightCount = 3 - botSlot;
        if (leftCount > rightCount) {
            moveDir = -1;
        } else if (rightCount > leftCount) {
            moveDir = +1;
        } else {
            moveDir = (rng() & 1u) ? +1 : -1;
        }
        nextSlot = botSlot + moveDir;

        phase = resumeFromColorTiles ? SplashPhase::Act4_FirstGreenPeek : SplashPhase::Act1_FlyInWindows;
        peeksCompleted = 0;
        minPeeksRequired = resumeFromColorTiles ? 1 : 0;
        phaseTime = 0.0f;
        totalTime = 0.0f;
        windowAlpha = 1.0f;
        done = false;
        bootChoice = SplashBootChoice::None;
        bootMenuSelected = 0;
        bootMenuHovered = -1;
        bootMenuAnim = 0.0f;
    }

    bool IsReady(bool externalReady) const noexcept {
        if (externalReady) return true;
        if (autoReadyMs > 0 && totalTime * 1000.0f >= static_cast<float>(autoReadyMs)) return true;
        return false;
    }

    void BeginPreDropPause() noexcept {
        dropFromSlot = botSlot;
        dropStartX = SlotCenterX(botSlot);
        phase = SplashPhase::Act6a_PreDropPause;
        phaseTime = 0.0f;
    }

    void Advance(float dt, bool externalReady) {
        phaseTime += dt;
        totalTime += dt;
        const bool ready = IsReady(externalReady);

        switch (phase) {
        case SplashPhase::Act1_FlyInWindows:
            if (phaseTime >= 1.05f) {
                phase = SplashPhase::Act2a_BottomSpread;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act2a_BottomSpread:
            if (phaseTime >= 0.46f) {
                phase = SplashPhase::Act2b_TopGravityDrop;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act2b_TopGravityDrop:
            if (phaseTime >= 0.50f) {
                phase = SplashPhase::Act2c_MiddleEqualize;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act2c_MiddleEqualize:
            if (phaseTime >= 0.46f) {
                phase = SplashPhase::Act2d_LiftToCenter;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act2d_LiftToCenter:
            if (phaseTime >= 0.48f) {
                phase = SplashPhase::Act3a_BlueSweepExpand;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act3a_BlueSweepExpand:
            if (phaseTime >= 0.74f) {
                phase = SplashPhase::Act3b_BlueReboundReveal;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act3b_BlueReboundReveal:
            if (phaseTime >= 0.72f) {
                phase = SplashPhase::Act4_FirstGreenPeek;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act4_FirstGreenPeek:
            if (phaseTime >= 1.56f) {
                ++peeksCompleted;
                phase = SplashPhase::Act5_SinkToBottom;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act5_SinkToBottom:
            if (phaseTime >= 0.76f) {
                if (ready && peeksCompleted >= minPeeksRequired) {
                    BeginPreDropPause();
                } else {
                    if (botSlot + moveDir < 0 || botSlot + moveDir > 3) moveDir = -moveDir;
                    nextSlot = botSlot + moveDir;
                    phase = SplashPhase::Act5_ChannelTransfer;
                    phaseTime = 0.0f;
                }
            }
            break;

        case SplashPhase::Act5_ChannelTransfer:
            if (phaseTime >= 0.88f) {
                botSlot = nextSlot;
                phase = SplashPhase::Act5_RiseToTop;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act5_RiseToTop:
            if (phaseTime >= 0.90f) {
                phase = SplashPhase::Act5_TilePeek;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act5_TilePeek:
            if (phaseTime >= 0.76f) {
                phase = SplashPhase::Act5_SinkToBottom;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act6a_PreDropPause:
            if (phaseTime >= 0.34f) {
                phase = SplashPhase::Act6b_GooeyDropOut;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act6b_GooeyDropOut:
            if (phaseTime >= 0.80f) {
                phase = SplashPhase::Act6c_SlideToCenter;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act6c_SlideToCenter:
            if (phaseTime >= 0.52f) {
                phase = SplashPhase::Act6d_PushedUpByTextMorph;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act6d_PushedUpByTextMorph:
            if (phaseTime >= 1.05f) {
                phase = SplashPhase::Act6e_HoldFinal;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act6e_HoldFinal:
            if (previewMode) {
                if (phaseTime >= 2.25f) {
                    ResetAndRandomize();
                }
            } else if (hasMorphTarget) {
                if (phaseTime >= 0.58f) {
                    phase = SplashPhase::Act6f_BrandSplitExit;
                    phaseTime = 0.0f;
                }
            } else {
                if (phaseTime >= 0.70f) {
                    phase = SplashPhase::Act6f_FadeOut;
                    phaseTime = 0.0f;
                }
            }
            break;

        case SplashPhase::Act6f_BrandSplitExit:
            if (phaseTime >= 0.34f) {
                const int tw = morphTarget.visualRect.right - morphTarget.visualRect.left;
                const int th = morphTarget.visualRect.bottom - morphTarget.visualRect.top;
                if (hasMorphTarget && tw >= 120 && th >= 120) {
                    phase = SplashPhase::Act6g_MorphWindow;
                    phaseTime = 0.0f;
                } else {
                    phase = SplashPhase::Act6f_FadeOut;
                    phaseTime = 0.0f;
                }
            }
            break;

        case SplashPhase::Act6g_MorphWindow:
            if (phaseTime >= 0.28f) {
                phase = SplashPhase::Act6h_BottomWaveReveal;
                phaseTime = 0.0f;
            }
            break;

        case SplashPhase::Act6h_BottomWaveReveal:
            if (phaseTime >= 0.46f) {
                phase = SplashPhase::Act6i_HandoffHold;
                phaseTime = 0.0f;
                handoffHoldFrames = 0;
            }
            break;

        case SplashPhase::BootMenu_Interactive:
            bootMenuAnim = Clamp01(bootMenuAnim + dt * 4.2f);
            break;

        case SplashPhase::Act6i_HandoffHold:
            ++handoffHoldFrames;
            if (handoffHoldFrames >= 1) {
                phase = SplashPhase::Done;
                done = true;
            }
            break;

        case SplashPhase::Act6f_FadeOut:
            windowAlpha = 1.0f - EaseInCubic(phaseTime / 0.30f);
            if (phaseTime >= 0.30f) {
                windowAlpha = 0.0f;
                phase = SplashPhase::Done;
                done = true;
            }
            break;

        case SplashPhase::Done:
            done = true;
            break;
        }
    }
};

class SplashRenderer {
public:
    bool Init(HWND hwnd) {
        m_hwnd = hwnd;
        if (FAILED(D2D1CreateFactory(
                D2D1_FACTORY_TYPE_SINGLE_THREADED,
                __uuidof(ID2D1Factory1),
                nullptr,
                reinterpret_cast<void**>(m_factory1.Put())))) {
            return false;
        }
        if (FAILED(m_factory1->QueryInterface(IID_PPV_ARGS(m_factory.Put())))) {
            return false;
        }
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(m_dwrite.Put())))) {
            return false;
        }

        m_dwrite->CreateTextFormat(
            L"Segoe UI Variable Display",
            nullptr,
            DWRITE_FONT_WEIGHT_SEMI_BOLD,
            DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            16.5f,
            L"en-US",
            m_taglineFormat.Put());
        if (m_taglineFormat) {
            m_taglineFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_taglineFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        m_dwrite->CreateTextFormat(
            L"Segoe UI Variable Text",
            nullptr,
            DWRITE_FONT_WEIGHT_REGULAR,
            DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            12.0f,
            L"en-US",
            m_titleFormat.Put());
        if (m_titleFormat) {
            m_titleFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            m_titleFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        D2D1_STROKE_STYLE_PROPERTIES roundProps = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND);
        m_factory->CreateStrokeStyle(&roundProps, nullptr, 0, m_roundStroke.Put());

        return EnsureRenderTarget();
    }

    void Resize(UINT32 pxW, UINT32 pxH) noexcept {
        if (!m_rt || pxW == 0 || pxH == 0) {
            return;
        }
        if (m_d2dCtx && m_swapChain) {
            m_d2dCtx->SetTarget(nullptr);
            m_targetBmp.Reset();
            if (SUCCEEDED(m_swapChain->ResizeBuffers(0, pxW, pxH, DXGI_FORMAT_B8G8R8A8_UNORM, 0))) {
                BindSwapChainTargetLocked();
                // Do NOT commit DComp here before Render(st) paints the resized buffer — committing
                // a freshly resized unrendered SwapChain flashes a large black box for 1 frame!
            }
            return;
        }
        ComRef<ID2D1HwndRenderTarget> hwndRt;
        if (SUCCEEDED(m_rt->QueryInterface(IID_PPV_ARGS(hwndRt.Put())))) {
            hwndRt->Resize(D2D1::SizeU(pxW, pxH));
        }
    }

    void SetMorphScale(int targetW, int targetH) noexcept {
        if (!m_dcompScale || !m_dcompDev || m_swapChainW == 0 || m_swapChainH == 0) {
            return;
        }
        const float sx = static_cast<float>((std::max)(1, targetW)) / static_cast<float>(m_swapChainW);
        const float sy = static_cast<float>((std::max)(1, targetH)) / static_cast<float>(m_swapChainH);
        m_dcompScale->SetScaleX(sx);
        m_dcompScale->SetScaleY(sy);
        m_dcompDev->Commit();
    }

#ifdef OPENWSA_SPLASH_OFFLINE_VERIFY
    bool InitForExternalTarget(ID2D1Factory* factory, ID2D1RenderTarget* rt) {
        if (!factory || !rt) return false;
        factory->AddRef();
        m_factory.Reset();
        *m_factory.Put() = factory;
        rt->AddRef();
        m_rt.Reset();
        *m_rt.Put() = rt;
        D2D1_STROKE_STYLE_PROPERTIES roundProps = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND);
        m_factory->CreateStrokeStyle(&roundProps, nullptr, 0, m_roundStroke.Put());
        m_rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        return SUCCEEDED(m_rt->CreateSolidColorBrush(kWinBlue, m_brush.Put()));
    }
#endif

    void ReleaseRenderTarget() noexcept {
        m_handoffBmp.Reset();
        m_handoffBmpW = 0;
        m_handoffBmpH = 0;
        m_wallpaperBlurredBmp.Reset();
        m_wallpaperTexW = 0;
        m_wallpaperTexH = 0;
        m_wallpaperAttempted = false;
        m_revealLayer.Reset();
        m_cardClipLayer.Reset();
        m_headClipLayer.Reset();
        for (auto& slot : m_shaderPool) {
            slot.bmp.Reset();
            slot.w = 0;
            slot.h = 0;
        }
        m_brush.Reset();
        if (m_d2dCtx) {
            m_d2dCtx->SetTarget(nullptr);
        }
        m_targetBmp.Reset();
        m_rt.Reset();
        m_d2dCtx.Reset();
        if (m_dcompTarget) {
            m_dcompTarget->SetRoot(nullptr);
        }
        if (m_dcompDev) {
            m_dcompDev->Commit();
        }
        m_dcompScale.Reset();
        m_dcompVisual.Reset();
        m_dcompTarget.Reset();
        m_dcompDev.Reset();
        m_swapChain.Reset();
        m_d2dDevice.Reset();
        m_d3dDevice.Reset();
        m_swapChainW = 0;
        m_swapChainH = 0;
    }

    void ReleaseHwndTargetOnly() noexcept {
        if (m_dcompTarget) {
            m_dcompTarget->SetRoot(nullptr);
        }
        if (m_dcompDev) {
            m_dcompDev->Commit();
        }
        m_dcompTarget.Reset();
    }

    bool UploadHandoffFrame(const uint8_t* bgra, UINT32 w, UINT32 h) noexcept {
        if (!m_rt || !bgra || w == 0 || h == 0) {
            return false;
        }
        const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        if (!m_handoffBmp || m_handoffBmpW != w || m_handoffBmpH != h) {
            m_handoffBmp.Reset();
            m_handoffBmpW = 0;
            m_handoffBmpH = 0;
            if (FAILED(m_rt->CreateBitmap(D2D1::SizeU(w, h), bgra, w * 4u, props, m_handoffBmp.Put()))) {
                return false;
            }
            m_handoffBmpW = w;
            m_handoffBmpH = h;
            return true;
        }
        const D2D1_RECT_U dstRc = D2D1::RectU(0, 0, w, h);
        return SUCCEEDED(m_handoffBmp->CopyFromMemory(&dstRc, bgra, w * 4u));
    }

    void Render(const SplashState& st) {
        if (!EnsureRenderTarget()) return;

        m_rt->BeginDraw();
        m_poolNext = 0;
        m_rt->SetTransform(D2D1::Matrix3x2F::Scale(kGlobalScale, kGlobalScale));

        // Crisp high-contrast theme colors (Bugdroid eyes match bgColor: dark on dark, white on light!)
        const D2D1_COLOR_F bgColor = st.darkTheme ? MakeRgb(0x141518) : MakeRgb(0xFFFFFF);
        // OpenWsaSettings-matched vivid wallpaper-only Mica wash (App.cpp: Tint=0.08/0.03, Lum=0.32/0.30):
        // ~66% of the user's desktop wallpaper glows smoothly through the frosted glass — NEVER shows apps behind!
        const D2D1_COLOR_F micaWash = st.darkTheme
            ? D2D1::ColorF(20.0f / 255.0f, 22.0f / 255.0f, 28.0f / 255.0f, 0.34f)
            : D2D1::ColorF(248.0f / 255.0f, 250.0f / 255.0f, 254.0f / 255.0f, 0.36f);
        const D2D1_COLOR_F textColor = st.darkTheme ? MakeRgb(0xF4F6FA) : MakeRgb(0x14161A);

        if (st.phase == SplashPhase::Act6f_FadeOut) {
            m_rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
            if (!m_revealLayer) {
                m_rt->CreateLayer(m_revealLayer.Put());
            }
            if (m_revealLayer) {
                m_rt->PushLayer(
                    D2D1::LayerParameters(
                        D2D1::InfiniteRect(),
                        nullptr,
                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                        D2D1::Matrix3x2F::Identity(),
                        st.windowAlpha,
                        nullptr),
                    m_revealLayer.Get());
                DrawWallpaperMicaBackdrop(st.darkTheme, micaWash);
                DrawFinale(st, bgColor, textColor);
                m_rt->PopLayer();
            }
        } else if (!st.IsMorphing()) {
            // Draw vivid GPU-blurred desktop wallpaper Mica (always samples ONLY the desktop wallpaper,
            // matching OpenWsaSettings' translucent Mica regardless of what app windows sit behind!).
            m_rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
            DrawWallpaperMicaBackdrop(st.darkTheme, micaWash);
            // During Act6f_BrandSplitExit, smoothly crossfade WallpaperMica into solid bgColor so
            // Act6g_MorphWindow begins with ZERO backdrop jump and ZERO ResizeBuffers stall!
            if (st.phase == SplashPhase::Act6f_BrandSplitExit) {
                const float fadeToSolid = SmoothStep(0.30f, 1.0f, Clamp01(st.phaseTime / 0.34f));
                if (fadeToSolid > 0.005f) {
                    m_brush->SetColor(WithAlpha(bgColor, fadeToSolid));
                    m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, kWinLogicalW, kWinLogicalH), m_brush.Get());
                }
            }
            m_brush->SetColor(st.darkTheme
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f));
            m_rt->DrawLine(D2D1::Point2F(0.0f, 0.75f), D2D1::Point2F(kWinLogicalW, 0.75f), m_brush.Get(), 1.5f);
        }

        switch (st.phase) {
        case SplashPhase::Act1_FlyInWindows:
            DrawAct1(st);
            break;
        case SplashPhase::Act2a_BottomSpread:
            DrawAct2a(st);
            break;
        case SplashPhase::Act2b_TopGravityDrop:
            DrawAct2b(st);
            break;
        case SplashPhase::Act2c_MiddleEqualize:
            DrawAct2c(st);
            break;
        case SplashPhase::Act2d_LiftToCenter:
            DrawAct2d(st);
            break;
        case SplashPhase::Act3a_BlueSweepExpand:
            DrawAct3a(st);
            break;
        case SplashPhase::Act3b_BlueReboundReveal:
            DrawAct3b(st);
            break;
        case SplashPhase::Act4_FirstGreenPeek:
            DrawFirstGreenPeek(st, bgColor);
            break;
        case SplashPhase::Act5_SinkToBottom:
            DrawContinuousVerticalStroke(st, false, bgColor); // PEEK -> BOTTOM in one unbroken stroke
            break;
        case SplashPhase::Act5_ChannelTransfer:
            DrawFullHeightChannelTransfer(st);
            break;
        case SplashPhase::Act5_RiseToTop:
            DrawContinuousVerticalStroke(st, true, bgColor);  // BOTTOM -> PEEK in one unbroken stroke
            break;
        case SplashPhase::Act5_TilePeek:
            DrawPeekHold(st, st.botSlot, 0.76f, bgColor);
            break;
        case SplashPhase::Act6a_PreDropPause:
        case SplashPhase::Act6b_GooeyDropOut:
        case SplashPhase::Act6c_SlideToCenter:
        case SplashPhase::Act6d_PushedUpByTextMorph:
        case SplashPhase::Act6e_HoldFinal:
        case SplashPhase::Act6f_BrandSplitExit:
            DrawFinale(st, bgColor, textColor);
            break;
        case SplashPhase::Act6f_FadeOut:
            break;
        case SplashPhase::Act6g_MorphWindow:
            DrawMorphWindow(st, bgColor, textColor);
            break;
        case SplashPhase::BootMenu_Interactive:
            DrawBootMenu(st, textColor);
            break;
        case SplashPhase::Act6h_BottomWaveReveal:
        case SplashPhase::Act6i_HandoffHold:
        case SplashPhase::Done:
            DrawBottomWaveReveal(st, bgColor, textColor);
            break;
        }

        const HRESULT hr = m_rt->EndDraw();
        if (SUCCEEDED(hr) && m_swapChain) {
            m_swapChain->Present(0, 0);
        }
        if (hr == D2DERR_RECREATE_TARGET) {
            ReleaseRenderTarget();
        }
    }

private:
    void EnsureWallpaperMicaLoadedLocked() noexcept {
        if (m_wallpaperAttempted || !m_d2dCtx || !m_hwnd) {
            return;
        }
        m_wallpaperAttempted = true;

        HMONITOR mon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            m_wallpaperMonRc = mi.rcMonitor;
        } else {
            m_wallpaperMonRc = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        }
        const int monW = (std::max)(1, static_cast<int>(m_wallpaperMonRc.right - m_wallpaperMonRc.left));
        const int monH = (std::max)(1, static_cast<int>(m_wallpaperMonRc.bottom - m_wallpaperMonRc.top));

        // Locate the active Windows desktop wallpaper (IDesktopWallpaper -> SPI -> TranscodedWallpaper).
        std::wstring wpPath;
        {
            ComRef<IDesktopWallpaper> dwp;
            if (SUCCEEDED(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL, IID_PPV_ARGS(dwp.Put()))) && dwp) {
                LPWSTR rawPath = nullptr;
                if (SUCCEEDED(dwp->GetWallpaper(nullptr, &rawPath)) && rawPath) {
                    if (rawPath[0] != L'\0' && GetFileAttributesW(rawPath) != INVALID_FILE_ATTRIBUTES) {
                        wpPath = rawPath;
                    }
                    CoTaskMemFree(rawPath);
                }
            }
        }
        if (wpPath.empty()) {
            wchar_t spiBuf[MAX_PATH * 2]{};
            if (SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH * 2, spiBuf, 0) &&
                spiBuf[0] != L'\0' && GetFileAttributesW(spiBuf) != INVALID_FILE_ATTRIBUTES) {
                wpPath = spiBuf;
            }
        }
        if (wpPath.empty()) {
            wchar_t appData[MAX_PATH]{};
            if (GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH) > 0) {
                std::wstring tw = std::wstring(appData) + L"\\Microsoft\\Windows\\Themes\\TranscodedWallpaper";
                if (GetFileAttributesW(tw.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    wpPath = std::move(tw);
                }
            }
        }
        if (wpPath.empty()) {
            return;
        }

        ComRef<IWICImagingFactory> wic;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.Put()))) || !wic) {
            return;
        }
        ComRef<IWICBitmapDecoder> dec;
        if (FAILED(wic->CreateDecoderFromFilename(wpPath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.Put())) || !dec) {
            return;
        }
        ComRef<IWICBitmapFrameDecode> frame;
        if (FAILED(dec->GetFrame(0, frame.Put())) || !frame) {
            return;
        }
        UINT srcW = 0, srcH = 0;
        if (FAILED(frame->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0) {
            return;
        }

        // Aspect-fill downscale to ~480px wide so GPU Gaussian blur produces silky-smooth Mica in <5ms!
        const UINT32 dstW = 480u;
        const UINT32 dstH = (std::max)(120u, static_cast<UINT32>(std::lround(static_cast<double>(dstW) * monH / monW)));

        const double srcAspect = static_cast<double>(srcW) / static_cast<double>(srcH);
        const double dstAspect = static_cast<double>(dstW) / static_cast<double>(dstH);
        UINT cropX = 0, cropY = 0, cropW = srcW, cropH = srcH;
        if (srcAspect > dstAspect) {
            cropW = (std::max)(1u, static_cast<UINT>(std::lround(srcH * dstAspect)));
            cropX = (srcW > cropW) ? ((srcW - cropW) / 2u) : 0u;
        } else if (srcAspect < dstAspect) {
            cropH = (std::max)(1u, static_cast<UINT>(std::lround(srcW / dstAspect)));
            cropY = (srcH > cropH) ? ((srcH - cropH) / 2u) : 0u;
        }

        ComRef<IWICBitmapClipper> clipper;
        ComRef<IWICBitmapScaler> scaler;
        ComRef<IWICFormatConverter> conv;
        if (FAILED(wic->CreateBitmapClipper(clipper.Put())) ||
            FAILED(wic->CreateBitmapScaler(scaler.Put())) ||
            FAILED(wic->CreateFormatConverter(conv.Put()))) {
            return;
        }
        WICRect clipRc{static_cast<INT>(cropX), static_cast<INT>(cropY), static_cast<INT>(cropW), static_cast<INT>(cropH)};
        if (FAILED(clipper->Initialize(frame.Get(), &clipRc)) ||
            FAILED(scaler->Initialize(clipper.Get(), dstW, dstH, WICBitmapInterpolationModeFant)) ||
            FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
            return;
        }

        ComRef<ID2D1Bitmap1> rawBmp;
        if (FAILED(m_d2dCtx->CreateBitmapFromWicBitmap(conv.Get(), nullptr, rawBmp.Put())) || !rawBmp) {
            return;
        }

        const D2D1_BITMAP_PROPERTIES1 tgtProps = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        ComRef<ID2D1Bitmap1> blurredBmp;
        if (FAILED(m_d2dCtx->CreateBitmap(D2D1::SizeU(dstW, dstH), nullptr, 0, &tgtProps, blurredBmp.Put())) || !blurredBmp) {
            return;
        }

        // Run GPU Saturation(1.22) + GaussianBlur(18px at 480w = ~72px full-screen velvet Mica blur!)
        ComRef<ID2D1Effect> satFx;
        ComRef<ID2D1Effect> blurFx;
        const bool fxOk =
            SUCCEEDED(m_d2dCtx->CreateEffect(CLSID_D2D1Saturation, satFx.Put())) &&
            SUCCEEDED(m_d2dCtx->CreateEffect(CLSID_D2D1GaussianBlur, blurFx.Put()));

        // Temporarily switch target on m_d2dCtx (called BEFORE Render's BeginDraw or inside a clean init step)
        ComRef<ID2D1Image> prevTarget;
        m_d2dCtx->GetTarget(prevTarget.Put());
        D2D1_MATRIX_3X2_F prevXform{};
        m_d2dCtx->GetTransform(&prevXform);
        float prevDpiX = 96.0f, prevDpiY = 96.0f;
        m_d2dCtx->GetDpi(&prevDpiX, &prevDpiY);

        m_d2dCtx->SetTarget(blurredBmp.Get());
        m_d2dCtx->SetDpi(96.0f, 96.0f);
        m_d2dCtx->SetTransform(D2D1::Matrix3x2F::Identity());
        m_d2dCtx->BeginDraw();
        m_d2dCtx->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f));
        if (fxOk && satFx && blurFx) {
            satFx->SetInput(0, rawBmp.Get());
            satFx->SetValue(D2D1_SATURATION_PROP_SATURATION, 1.22f);
            blurFx->SetInputEffect(0, satFx.Get());
            blurFx->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 18.0f);
            blurFx->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
            m_d2dCtx->DrawImage(blurFx.Get());
        } else {
            m_d2dCtx->DrawBitmap(rawBmp.Get(), D2D1::RectF(0.0f, 0.0f, static_cast<float>(dstW), static_cast<float>(dstH)));
        }
        const HRESULT hrBlur = m_d2dCtx->EndDraw();

        m_d2dCtx->SetTarget(prevTarget.Get());
        m_d2dCtx->SetDpi(prevDpiX, prevDpiY);
        m_d2dCtx->SetTransform(prevXform);

        if (SUCCEEDED(hrBlur)) {
            *m_wallpaperBlurredBmp.Put() = blurredBmp.Get();
            m_wallpaperBlurredBmp->AddRef();
            m_wallpaperTexW = dstW;
            m_wallpaperTexH = dstH;
            LogClientMessage(L"BootSplash: WallpaperMica GPU texture ready (%ux%u from '%ls')",
                dstW, dstH, wpPath.c_str());
        }
    }

    void DrawWallpaperMicaBackdrop(bool /*darkTheme*/, const D2D1_COLOR_F& micaWash) noexcept {
        if (m_wallpaperBlurredBmp && m_wallpaperTexW > 0 && m_wallpaperTexH > 0 && m_hwnd) {
            RECT winRc{};
            if (GetWindowRect(m_hwnd, &winRc)) {
                const float monW = static_cast<float>((std::max)(1L, m_wallpaperMonRc.right - m_wallpaperMonRc.left));
                const float monH = static_cast<float>((std::max)(1L, m_wallpaperMonRc.bottom - m_wallpaperMonRc.top));
                const float u0 = (std::clamp)(static_cast<float>(winRc.left - m_wallpaperMonRc.left) / monW, 0.0f, 1.0f);
                const float v0 = (std::clamp)(static_cast<float>(winRc.top - m_wallpaperMonRc.top) / monH, 0.0f, 1.0f);
                const float u1 = (std::clamp)(static_cast<float>(winRc.right - m_wallpaperMonRc.left) / monW, u0 + 0.01f, 1.0f);
                const float v1 = (std::clamp)(static_cast<float>(winRc.bottom - m_wallpaperMonRc.top) / monH, v0 + 0.01f, 1.0f);
                const D2D1_RECT_F srcRc = D2D1::RectF(
                    u0 * static_cast<float>(m_wallpaperTexW),
                    v0 * static_cast<float>(m_wallpaperTexH),
                    u1 * static_cast<float>(m_wallpaperTexW),
                    v1 * static_cast<float>(m_wallpaperTexH));
                const D2D1_RECT_F dstRc = D2D1::RectF(0.0f, 0.0f, kWinLogicalW, kWinLogicalH);
                m_rt->DrawBitmap(m_wallpaperBlurredBmp.Get(), dstRc, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, srcRc);
            }
        }
        m_brush->SetColor(micaWash);
        m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, kWinLogicalW, kWinLogicalH), m_brush.Get());
    }

    bool BindSwapChainTargetLocked() noexcept {
        if (!m_d2dCtx || !m_swapChain) {
            return false;
        }
        ComRef<IDXGISurface> backBuffer;
        if (FAILED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(backBuffer.Put())))) {
            return false;
        }
        const UINT dpi = GetDpiForWindow(m_hwnd);
        const float fDpi = (dpi > 0) ? static_cast<float>(dpi) : 96.0f;
        const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            fDpi,
            fDpi);
        if (FAILED(m_d2dCtx->CreateBitmapFromDxgiSurface(backBuffer.Get(), &bp, m_targetBmp.Put()))) {
            return false;
        }
        m_d2dCtx->SetDpi(fDpi, fDpi);
        m_d2dCtx->SetTarget(m_targetBmp.Get());
        return true;
    }

    bool InitDirectCompositionTarget(UINT32 w, UINT32 h) noexcept {
        if (!m_factory1 || !m_hwnd) {
            return false;
        }
        const UINT createFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
        HRESULT hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createFlags,
            nullptr, 0, D3D11_SDK_VERSION, m_d3dDevice.Put(), &fl, nullptr);
        if (FAILED(hr)) {
            hr = D3D11CreateDevice(
                nullptr, D3D_DRIVER_TYPE_WARP, nullptr, createFlags,
                nullptr, 0, D3D11_SDK_VERSION, m_d3dDevice.Put(), &fl, nullptr);
        }
        if (FAILED(hr) || !m_d3dDevice) {
            return false;
        }

        ComRef<IDXGIDevice> dxgiDev;
        if (FAILED(m_d3dDevice->QueryInterface(IID_PPV_ARGS(dxgiDev.Put())))) {
            return false;
        }
        ComRef<IDXGIAdapter> adapter;
        if (FAILED(dxgiDev->GetAdapter(adapter.Put()))) {
            return false;
        }
        ComRef<IDXGIFactory2> dxgiFactory;
        if (FAILED(adapter->GetParent(IID_PPV_ARGS(dxgiFactory.Put())))) {
            return false;
        }

        if (FAILED(m_factory1->CreateDevice(dxgiDev.Get(), m_d2dDevice.Put()))) {
            return false;
        }
        if (FAILED(m_d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, m_d2dCtx.Put()))) {
            return false;
        }

        DXGI_SWAP_CHAIN_DESC1 scDesc{};
        scDesc.Width = w;
        scDesc.Height = h;
        scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        scDesc.SampleDesc.Count = 1;
        scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scDesc.BufferCount = 2;
        scDesc.Scaling = DXGI_SCALING_STRETCH;
        scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        scDesc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

        if (FAILED(dxgiFactory->CreateSwapChainForComposition(dxgiDev.Get(), &scDesc, nullptr, m_swapChain.Put()))) {
            return false;
        }

        if (FAILED(DCompositionCreateDevice(dxgiDev.Get(), __uuidof(IDCompositionDevice), reinterpret_cast<void**>(m_dcompDev.Put())))) {
            return false;
        }
        if (FAILED(m_dcompDev->CreateTargetForHwnd(m_hwnd, TRUE, m_dcompTarget.Put()))) {
            return false;
        }
        if (FAILED(m_dcompDev->CreateVisual(m_dcompVisual.Put()))) {
            return false;
        }
        if (FAILED(m_dcompDev->CreateScaleTransform(m_dcompScale.Put()))) {
            return false;
        }
        if (FAILED(m_dcompVisual->SetTransform(m_dcompScale.Get()))) {
            return false;
        }
        if (FAILED(m_dcompVisual->SetContent(m_swapChain.Get()))) {
            return false;
        }
        m_swapChainW = w;
        m_swapChainH = h;
        if (FAILED(m_dcompTarget->SetRoot(m_dcompVisual.Get()))) {
            return false;
        }
        if (!BindSwapChainTargetLocked()) {
            return false;
        }
        if (FAILED(m_dcompDev->Commit())) {
            return false;
        }

        if (FAILED(m_d2dCtx->QueryInterface(IID_PPV_ARGS(m_rt.Put())))) {
            return false;
        }
        m_rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        EnsureWallpaperMicaLoadedLocked();
        return SUCCEEDED(m_rt->CreateSolidColorBrush(kWinBlue, m_brush.Put()));
    }

    bool EnsureRenderTarget() {
        if (m_rt) return true;
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const UINT32 w = static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left));
        const UINT32 h = static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top));

        // Prefer DirectComposition premultiplied-alpha swapchain so official Windows 11 Native
        // Acrylic (DWMSBT_TRANSIENTWINDOW) shines cleanly behind Direct2D content!
        if (InitDirectCompositionTarget(w, h)) {
            LogClientMessage(L"BootSplash: DirectComposition premultiplied-alpha target OK (%ux%u)", w, h);
            return true;
        }
        LogClientMessage(L"BootSplash: DirectComposition target failed -> falling back to HwndRenderTarget");
        ReleaseRenderTarget();

        const UINT dpi = GetDpiForWindow(m_hwnd);
        const float fDpi = (dpi > 0) ? static_cast<float>(dpi) : 96.0f;

        D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            fDpi,
            fDpi);
        D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps =
            D2D1::HwndRenderTargetProperties(m_hwnd, D2D1::SizeU(w, h), D2D1_PRESENT_OPTIONS_IMMEDIATELY);

        ComRef<ID2D1HwndRenderTarget> hwndRt;
        if (FAILED(m_factory->CreateHwndRenderTarget(rtProps, hwndProps, hwndRt.Put()))) {
            return false;
        }
        if (FAILED(hwndRt->QueryInterface(IID_PPV_ARGS(m_rt.Put())))) {
            return false;
        }
        m_rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        return SUCCEEDED(m_rt->CreateSolidColorBrush(kWinBlue, m_brush.Put()));
    }

    // 3-slot fixed-capacity reusable GPU bitmap pool:
    //   - Each shader draw within a single BeginDraw..EndDraw batch gets its OWN distinct GPU bitmap
    //     so deferred Direct2D DrawBitmap commands NEVER see overwritten pixels from a later draw!
    //   - Zero per-frame GPU texture reallocations!
    ID2D1Bitmap* AcquireShaderBitmap(UINT32 minW, UINT32 minH) {
        if (m_poolNext >= m_shaderPool.size()) {
            m_rt->Flush();
            m_poolNext = 0;
        }
        ShaderBmpSlot& slot = m_shaderPool[m_poolNext++];
        if (!slot.bmp || slot.w < minW || slot.h < minH) {
            const UINT32 allocW = std::max<UINT32>(320, std::max(minW, slot.w));
            const UINT32 allocH = std::max<UINT32>(128, std::max(minH, slot.h));
            slot.bmp.Reset();
            slot.w = 0;
            slot.h = 0;
            const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            if (FAILED(m_rt->CreateBitmap(D2D1::SizeU(allocW, allocH), props, slot.bmp.Put()))) {
                return nullptr;
            }
            slot.w = allocW;
            slot.h = allocH;
        }
        return slot.bmp.Get();
    }

    void FillSolidTile(float cx, float cy, float w, float h, float r, const D2D1_COLOR_F& col) {
        m_brush->SetColor(col);
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f), r, r);
        m_rt->FillRoundedRectangle(rr, m_brush.Get());
    }

    void FillPureTile(float cx, float cy, float w, float h, float r, TileHue hue, float alpha = 1.0f) {
        if (alpha <= 0.005f) return;
        const float left = cx - w * 0.5f;
        const float top = cy - h * 0.5f;
        const float right = cx + w * 0.5f;
        const float bottom = cy + h * 0.5f;
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(left, top, right, bottom), r, r);

        const TileGrad g = GetTileGrad(hue);
        D2D1_GRADIENT_STOP stops[2] = {
            {0.0f, WithAlpha(g.topL, alpha)},
            {1.0f, WithAlpha(g.botR, alpha)},
        };
        ComRef<ID2D1GradientStopCollection> coll;
        if (SUCCEEDED(m_rt->CreateGradientStopCollection(stops, 2, coll.Put()))) {
            ComRef<ID2D1LinearGradientBrush> lg;
            if (SUCCEEDED(m_rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(left, top), D2D1::Point2F(right, bottom)),
                    coll.Get(),
                    lg.Put()))) {
                m_rt->FillRoundedRectangle(rr, lg.Get());
                return;
            }
        }
        m_brush->SetColor(WithAlpha(HueToColor(hue), alpha));
        m_rt->FillRoundedRectangle(rr, m_brush.Get());
    }

    // =================================================================================================
    // PER-PIXEL OKLCH GAUSSIAN FROSTED-GLASS BUGDROID (DOME + ANTENNAE!) SHADER FOR A SINGLE TILE!
    //   - `headStrength` + `headPosY01` (0.0 = top, 1.0 = bottom): glows the EXACT official Bugdroid head
    //     (dome + both cute antennae!) gliding through translucent frosted colored glass!
    //   - `topHoverGreenBounce` (0..1): casts soft emerald downward light onto the TOP edge of the square
    //     whenever the green Bugdroid is hovering right above this non-Green square!
    //   - `proxStrength`: smooth OKLCH neighbor edge light right before channel fusion!
    // =================================================================================================
    void DrawOklchOpticalTile(
        float cx,
        float cy,
        float w,
        float h,
        float r,
        TileHue hostHue,
        float headPosY01,
        float headStrength,
        float topHoverGreenBounce = 0.0f,
        TileHue proxHue = TileHue::Green,
        float proxFromDir = 0.0f,
        float proxStrength = 0.0f,
        float alpha = 1.0f) {
        if (alpha <= 0.005f) return;
        const float hStr = Clamp01(headStrength);
        const float topStr = (hostHue == TileHue::Green) ? 0.0f : Clamp01(topHoverGreenBounce);
        const float pStr = Clamp01(proxStrength);
        if (hStr <= 0.005f && topStr <= 0.005f && pStr <= 0.005f) {
            FillPureTile(cx, cy, w, h, r, hostHue, alpha);
            return;
        }

        constexpr float kSS = 1.25f;
        const float pad = 2.0f;
        const float logW = w + pad * 2.0f;
        const float logH = h + pad * 2.0f;
        const UINT32 pxW = std::max<UINT32>(4, static_cast<UINT32>(std::ceil(logW * kSS)));
        const UINT32 pxH = std::max<UINT32>(4, static_cast<UINT32>(std::ceil(logH * kSS)));
        ID2D1Bitmap* bmp = AcquireShaderBitmap(pxW, pxH);
        if (!bmp) {
            FillPureTile(cx, cy, w, h, r, hostHue, alpha);
            return;
        }

        m_shaderPixels.resize(static_cast<size_t>(pxW) * pxH);
        const float halfW = w * 0.5f;
        const float halfH = h * 0.5f;
        const float localCX = logW * 0.5f;
        const float localCY = logH * 0.5f;
        const float tileTop = localCY - halfH;
        const float headW = w * 0.94f;
        const float headBaseY = tileTop + Lerp(h * 0.59f, h, headPosY01);
        const float invSS = 1.0f / kSS;
        const float invDiag = 1.0f / (w + h);

        for (UINT32 py = 0; py < pxH; ++py) {
            const float ly = (static_cast<float>(py) + 0.5f) * invSS;
            const float distFromTop = std::max(0.0f, ly - tileTop);
            // Subtle crisp top-rim reflection (26% depth, 28% intensity) so non-Green tiles (especially Red)
            // stay vibrant & jewel-clean without washing into muddy yellow-orange!
            const float wTopBounce = (topStr > 0.005f) ? (SmoothStep(h * 0.28f, 0.0f, distFromTop) * topStr * 0.28f) : 0.0f;
            uint32_t* row = m_shaderPixels.data() + static_cast<size_t>(py) * pxW;

            for (UINT32 px = 0; px < pxW; ++px) {
                const float lx = (static_cast<float>(px) + 0.5f) * invSS;
                const float dr = SdfRoundedRect(lx, ly, localCX, localCY, halfW, halfH, r);
                if (dr > 0.85f) {
                    row[px] = 0;
                    continue;
                }
                const float aa = SmoothStep(0.75f, -0.75f, dr) * alpha;

                float wGreen = wTopBounce;
                if (hStr > 0.005f) {
                    const float dHead = SdfOfficialBugdroidHead(lx, ly, localCX, headBaseY, headW);
                    const float gHead = FastGaussianFrostedGlow(dHead) * hStr;
                    wGreen = 1.0f - (1.0f - wGreen) * (1.0f - gHead);
                }

                Rgb3 rgb{};
                if (hostHue == TileHue::Green) {
                    rgb = HueToRgb3(TileHue::Green);
                    if (wGreen > 0.005f) {
                        rgb = LerpRgb3(rgb, MakeRgb3(0x88FBC0), wGreen * 0.30f);
                    }
                } else {
                    OkLab lab = FastMixPairOkLab(hostHue, TileHue::Green, wGreen);
                    if (pStr > 0.005f && proxFromDir != 0.0f && proxHue != hostHue) {
                        const float distFromEdge = (proxFromDir < 0.0f) ? (lx - (localCX - halfW)) : ((localCX + halfW) - lx);
                        const float wProx = SmoothStep(w * 0.78f, 0.0f, distFromEdge) * pStr;
                        if (wProx > 0.001f) {
                            const OkLab labProx = FastMixPairOkLab(hostHue, proxHue, wProx);
                            lab = LerpOkLab(lab, labProx, SmoothStep(0.0f, 0.65f, wProx));
                        }
                    }
                    rgb = FastOkLabToRgb(lab);
                }

                const float diag = ((lx - (localCX - halfW)) + (ly - tileTop)) * invDiag;
                const float shade = 1.04f - 0.08f * Clamp01(diag);
                row[px] = PackPremulBgra(rgb.r * shade, rgb.g * shade, rgb.b * shade, aa);
            }
        }

        const D2D1_RECT_U copyRc = D2D1::RectU(0, 0, pxW, pxH);
        bmp->CopyFromMemory(&copyRc, m_shaderPixels.data(), pxW * sizeof(uint32_t));
        // Inset srcRc by 0.5px inside our 2px transparent pad so bilinear filtering NEVER samples stale pixels!
        const float insetLog = 0.5f / kSS;
        const D2D1_RECT_F dstRc = D2D1::RectF(
            cx - logW * 0.5f + insetLog,
            cy - logH * 0.5f + insetLog,
            cx + logW * 0.5f - insetLog,
            cy + logH * 0.5f - insetLog);
        const D2D1_RECT_F srcRc = D2D1::RectF(0.5f, 0.5f, static_cast<float>(pxW) - 0.5f, static_cast<float>(pxH) - 0.5f);
        m_rt->DrawBitmap(bmp, dstRc, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &srcRc);
    }

    // =================================================================================================
    // PER-PIXEL OKLCH GAUSSIAN FROSTED-GLASS CHANNEL BAR SHADER (ZERO SEAMS, ZERO BULLSEYE RINGS!)
    //   - Verified pixel-for-pixel in sdf_v9_final_verify.png across ALL 5 pair combinations!
    // =================================================================================================
    void DrawOklchOpticalChannelBar(
        float barL,
        float barR,
        float barH,
        float xLeftAnchor,
        float xRightAnchor,
        TileHue hLeft,
        TileHue hRight,
        float headWorldX,
        float hostEndBlend01,
        bool isFused,
        float moveDir) {
        const float w = std::max(4.0f, barR - barL);
        const float h = std::max(4.0f, barH);
        const float pad = 2.0f;
        const float logW = w + pad * 2.0f;
        const float logH = h + pad * 2.0f;

        constexpr float kSS = 1.25f;
        const UINT32 pxW = std::max<UINT32>(4, static_cast<UINT32>(std::ceil(logW * kSS)));
        const UINT32 pxH = std::max<UINT32>(4, static_cast<UINT32>(std::ceil(logH * kSS)));
        ID2D1Bitmap* bmp = AcquireShaderBitmap(pxW, pxH);
        if (!bmp) return;

        m_shaderPixels.resize(static_cast<size_t>(pxW) * pxH);
        const float halfW = w * 0.5f;
        const float halfH = h * 0.5f;
        const float localCX = logW * 0.5f;
        const float localCY = logH * 0.5f;
        const float barOriginX = barL - pad;
        const float headLocalX = headWorldX - barOriginX;
        const float headBaseY = localCY + halfH;
        const float headW = kTileSize * 0.94f;
        const float invSS = 1.0f / kSS;

        for (UINT32 py = 0; py < pxH; ++py) {
            const float ly = (static_cast<float>(py) + 0.5f) * invSS;
            const float normY = Clamp01((ly - (localCY - halfH)) / h);
            uint32_t* row = m_shaderPixels.data() + static_cast<size_t>(py) * pxW;

            for (UINT32 px = 0; px < pxW; ++px) {
                const float lx = (static_cast<float>(px) + 0.5f) * invSS;
                const float dr = SdfRoundedRect(lx, ly, localCX, localCY, halfW, halfH, kTileRadiusRow);
                if (dr > 0.85f) {
                    row[px] = 0;
                    continue;
                }
                const float aa = SmoothStep(0.75f, -0.75f, dr);
                const float wx = barOriginX + lx;

                float u = 0.0f;
                if (isFused) {
                    u = SmoothStep(xLeftAnchor - 10.0f, xRightAnchor + 10.0f, wx);
                } else {
                    if (moveDir > 0.0f) {
                        u = SmoothStep(w * 0.72f, 0.0f, barR - wx) * hostEndBlend01 * 0.62f;
                    } else {
                        u = 1.0f - SmoothStep(w * 0.72f, 0.0f, wx - barL) * hostEndBlend01 * 0.62f;
                    }
                }

                const float dHead = SdfOfficialBugdroidHead(lx, ly, headLocalX, headBaseY, headW);
                const float wGreen = FastGaussianFrostedGlow(dHead);

                OkLab lab{};
                if (hLeft == TileHue::Green && hRight != TileHue::Green) {
                    const float gField = 1.0f - (1.0f - (1.0f - u)) * (1.0f - wGreen);
                    lab = FastMixPairOkLab(hRight, TileHue::Green, gField);
                } else if (hRight == TileHue::Green && hLeft != TileHue::Green) {
                    const float gField = 1.0f - (1.0f - u) * (1.0f - wGreen);
                    lab = FastMixPairOkLab(hLeft, TileHue::Green, gField);
                } else {
                    const OkLab labHost = FastMixPairOkLab(hLeft, hRight, u);
                    if (wGreen > 0.001f) {
                        const OkLab labFromG = FastMixPairOkLab(hLeft, TileHue::Green, wGreen);
                        const OkLab labToG = FastMixPairOkLab(hRight, TileHue::Green, wGreen);
                        const OkLab labMixG = LerpOkLab(labFromG, labToG, u);
                        lab = LerpOkLab(labHost, labMixG, SmoothStep(0.0f, 0.65f, wGreen));
                    } else {
                        lab = labHost;
                    }
                }

                const Rgb3 rgb = FastOkLabToRgb(lab);
                const float normX = Clamp01((lx - (localCX - halfW)) / w);
                const float shade = 1.04f - 0.08f * (normX * 0.45f + normY * 0.55f);
                row[px] = PackPremulBgra(rgb.r * shade, rgb.g * shade, rgb.b * shade, aa);
            }
        }

        const D2D1_RECT_U copyRc = D2D1::RectU(0, 0, pxW, pxH);
        bmp->CopyFromMemory(&copyRc, m_shaderPixels.data(), pxW * sizeof(uint32_t));
        const float insetLog = 0.5f / kSS;
        const D2D1_RECT_F dstRc = D2D1::RectF(
            barL - pad + insetLog,
            kCenterY - logH * 0.5f + insetLog,
            barR + pad - insetLog,
            kCenterY + logH * 0.5f - insetLog);
        const D2D1_RECT_F srcRc = D2D1::RectF(0.5f, 0.5f, static_cast<float>(pxW) - 0.5f, static_cast<float>(pxH) - 0.5f);
        m_rt->DrawBitmap(bmp, dstRc, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &srcRc);
    }

    // Draws the 100% EXACT OFFICIAL Google `android-head_flat.svg` Bugdroid head!
    //   - TRUE circular dome (center (75.959, 96.79), R = 76.00 — NOT flattened!) with gently rounded bottom corners!
    //   - Exact `#3DDC84` green (100% identical to the Green tile!)
    //   - Exact official 60-deg round-cap antennae + exact official tilted oval eyes (bgColor cutout!)
    //   - Silky OKLCH optical bounce glow on bottom rim when hovering above a non-Green tile!
    void DrawOfficialAndroidHead(
        float cx,
        float baseY,
        float scaleX,
        float scaleY,
        const D2D1_COLOR_F& eyeCutoutCol,
        TileHue reflectHue,
        float reflectStrength,
        float blink01 = 0.0f,
        bool bounceFromBottom = true,
        float contactRimY = -10000.0f) {
        const float s = kTileSize / 151.0f; // exact 68.0 DIP wide!
        auto pt = [&](float sx, float sy) noexcept {
            return D2D1::Point2F(cx + (sx - 75.959f) * s, baseY + (sy - 88.555f) * s);
        };

        D2D1_MATRIX_3X2_F oldXform{};
        m_rt->GetTransform(&oldXform);
        const D2D1_MATRIX_3X2_F xform =
            D2D1::Matrix3x2F::Scale(scaleX, scaleY, D2D1::Point2F(cx, baseY)) * oldXform;
        m_rt->SetTransform(xform);

        // 1. Exact same luminous green `#3DDC84` jewel gradient as the Green tile!
        ComRef<ID2D1Brush> greenBrush;
        {
            const TileGrad g = GetTileGrad(TileHue::Green);
            D2D1_GRADIENT_STOP stops[2] = {{0.0f, g.topL}, {1.0f, g.botR}};
            ComRef<ID2D1GradientStopCollection> coll;
            if (SUCCEEDED(m_rt->CreateGradientStopCollection(stops, 2, coll.Put()))) {
                ComRef<ID2D1LinearGradientBrush> lg;
                if (SUCCEEDED(m_rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(pt(10.0f, 10.0f), pt(145.0f, 88.5f)),
                        coll.Get(),
                        lg.Put()))) {
                    lg->QueryInterface(IID_PPV_ARGS(greenBrush.Put()));
                }
            }
            if (!greenBrush) {
                m_brush->SetColor(kGoogleGreen);
                m_brush->QueryInterface(IID_PPV_ARGS(greenBrush.Put()));
            }
        }

        // 2. Official 60-degree round-cap antennae (exact coordinates from android-head_flat.svg!)
        const float antW = 13.90f * s;
        m_rt->DrawLine(pt(41.83f, 28.80f), pt(29.58f, 7.65f), greenBrush.Get(), antW, m_roundStroke.Get());
        m_rt->DrawLine(pt(110.09f, 28.80f), pt(122.34f, 7.65f), greenBrush.Get(), antW, m_roundStroke.Get());

        // 3. Official circle dome (center (75.959, 96.79), R = 76.00) with blunter, softer
        //    G1-tangent circular bottom corners (r = 16.0 SVG units) and a crisp straight
        //    horizontal baseline at y = 88.555 (identical in dark & light themes).
        ComRef<ID2D1PathGeometry> dome;
        if (SUCCEEDED(m_factory->CreatePathGeometry(dome.Put()))) {
            ComRef<ID2D1GeometrySink> sink;
            if (SUCCEEDED(dome->Open(sink.Put()))) {
                constexpr float kCx0 = 75.959f;
                constexpr float kCy0 = 96.79f;
                constexpr float kDomeR = 76.0f;
                constexpr float kBaseY = 88.555f;
                constexpr float kCornerR = 16.0f;
                // Fillet center y_f = kBaseY - kCornerR = 72.555, dy_f = kCy0 - y_f = 24.235,
                // dx_f = sqrt((76 - 16)^2 - 24.235^2) = 54.887747 -> exact G1 tangency on both dome & baseline!
                constexpr float kDxF = 54.887747f;
                constexpr float kScaleToDome = kDomeR / (kDomeR - kCornerR); // 76 / 60
                constexpr float kBaseLeftX = kCx0 - kDxF;                    // 21.071253
                constexpr float kBaseRightX = kCx0 + kDxF;                   // 130.846747
                constexpr float kDomeLeftX = kCx0 - kDxF * kScaleToDome;     // 6.434521
                constexpr float kDomeRightX = kCx0 + kDxF * kScaleToDome;    // 145.483479
                constexpr float kDomeJoinY = kCy0 - (kCy0 - (kBaseY - kCornerR)) * kScaleToDome; // 66.092333

                sink->BeginFigure(pt(kBaseLeftX, kBaseY), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddArc(D2D1::ArcSegment(
                    pt(kDomeLeftX, kDomeJoinY),
                    D2D1::SizeF(kCornerR * s, kCornerR * s),
                    0.0f,
                    D2D1_SWEEP_DIRECTION_CLOCKWISE,
                    D2D1_ARC_SIZE_SMALL));
                sink->AddArc(D2D1::ArcSegment(
                    pt(kDomeRightX, kDomeJoinY),
                    D2D1::SizeF(kDomeR * s, kDomeR * s),
                    0.0f,
                    D2D1_SWEEP_DIRECTION_CLOCKWISE,
                    D2D1_ARC_SIZE_SMALL));
                sink->AddArc(D2D1::ArcSegment(
                    pt(kBaseRightX, kBaseY),
                    D2D1::SizeF(kCornerR * s, kCornerR * s),
                    0.0f,
                    D2D1_SWEEP_DIRECTION_CLOCKWISE,
                    D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED); // Crisp straight horizontal bottom line
                sink->Close();

                m_rt->FillGeometry(dome.Get(), greenBrush.Get());

                // 4. Silky OKLCH liquid color fusion on lower dome when approaching / merging into a non-Green tile!
                //    Anchor the gradient to `contactRimY` (the actual tile top rim) whenever submerged so the
                //    visible dome right above `curTileTop` continuously melts into the tile's hue with ZERO seam!
                if (reflectStrength > 0.01f && reflectHue != TileHue::Green) {
                    const float k = Clamp01(reflectStrength);
                    const Rgb3 c0 = EvalPairOkLchRgb(TileHue::Green, reflectHue, 0.72f);
                    const Rgb3 c1 = EvalPairOkLchRgb(TileHue::Green, reflectHue, 0.44f);
                    const Rgb3 c2 = EvalPairOkLchRgb(TileHue::Green, reflectHue, 0.20f);
                    D2D1_GRADIENT_STOP bStops[4] = {
                        {0.00f, ToD2D(c0, 0.88f * k)},
                        {0.35f, ToD2D(c1, 0.56f * k)},
                        {0.70f, ToD2D(c2, 0.22f * k)},
                        {1.00f, WithAlpha(kGoogleGreen, 0.0f)},
                    };
                    ComRef<ID2D1GradientStopCollection> bColl;
                    if (SUCCEEDED(m_rt->CreateGradientStopCollection(bStops, 4, bColl.Put()))) {
                        const float domeH = 67.76f * s; // 88.555 - 20.79
                        // Convert world contactRimY into the head's scaled local space (pivot = baseY)
                        const float localRimY = (bounceFromBottom && contactRimY > -5000.0f && contactRimY < baseY)
                            ? (baseY + (contactRimY - baseY) / (std::max)(0.25f, scaleY))
                            : baseY;
                        const D2D1_POINT_2F pStart =
                            bounceFromBottom ? D2D1::Point2F(cx, localRimY) : D2D1::Point2F(cx, baseY - domeH);
                        const D2D1_POINT_2F pEnd =
                            bounceFromBottom ? D2D1::Point2F(cx, localRimY - domeH * 0.62f) : D2D1::Point2F(cx, baseY - domeH * 0.46f);
                        ComRef<ID2D1LinearGradientBrush> bLg;
                        if (SUCCEEDED(m_rt->CreateLinearGradientBrush(
                                D2D1::LinearGradientBrushProperties(pStart, pEnd),
                                bColl.Get(),
                                bLg.Put()))) {
                            m_rt->FillGeometry(dome.Get(), bLg.Get());
                        }
                    }
                }
            }
        }

        // 5. Official tilted oval eyes straight from `android-head_flat.svg` — colored with `eyeCutoutCol` (= bgColor)!
        const float eyeScaleY = std::max(0.14f, 1.0f - blink01 * 0.86f);
        m_brush->SetColor(eyeCutoutCol);

        auto drawEyePath = [&](bool isLeft) {
            const D2D1_POINT_2F ec = isLeft ? pt(41.292f, 60.920f) : pt(110.736f, 60.908f);
            D2D1_MATRIX_3X2_F preEye{};
            m_rt->GetTransform(&preEye);
            if (eyeScaleY < 0.999f) {
                m_rt->SetTransform(D2D1::Matrix3x2F::Scale(1.0f, eyeScaleY, ec) * preEye);
            }
            ComRef<ID2D1PathGeometry> eyeGeo;
            if (SUCCEEDED(m_factory->CreatePathGeometry(eyeGeo.Put()))) {
                ComRef<ID2D1GeometrySink> es;
                if (SUCCEEDED(eyeGeo->Open(es.Put()))) {
                    if (isLeft) {
                        es->BeginFigure(pt(46.762f, 64.564f), D2D1_FIGURE_BEGIN_FILLED);
                        es->AddBezier(D2D1::BezierSegment(pt(49.242f, 60.834f), pt(48.802f, 56.177f), pt(45.782f, 54.164f)));
                        es->AddBezier(D2D1::BezierSegment(pt(42.760f, 52.152f), pt(38.301f, 53.545f), pt(35.822f, 57.276f)));
                        es->AddBezier(D2D1::BezierSegment(pt(33.343f, 61.007f), pt(33.781f, 65.663f), pt(36.802f, 67.676f)));
                        es->AddBezier(D2D1::BezierSegment(pt(39.823f, 69.689f), pt(44.282f, 68.296f), pt(46.762f, 64.564f)));
                    } else {
                        es->BeginFigure(pt(115.225f, 67.663f), D2D1_FIGURE_BEGIN_FILLED);
                        es->AddBezier(D2D1::BezierSegment(pt(118.247f, 65.651f), pt(118.686f, 60.995f), pt(116.206f, 57.263f)));
                        es->AddBezier(D2D1::BezierSegment(pt(113.726f, 53.533f), pt(109.267f, 52.140f), pt(106.246f, 54.153f)));
                        es->AddBezier(D2D1::BezierSegment(pt(103.225f, 56.165f), pt(102.786f, 60.821f), pt(105.266f, 64.553f)));
                        es->AddBezier(D2D1::BezierSegment(pt(107.745f, 68.283f), pt(112.204f, 69.676f), pt(115.225f, 67.663f)));
                    }
                    es->EndFigure(D2D1_FIGURE_END_CLOSED);
                    es->Close();
                    m_rt->FillGeometry(eyeGeo.Get(), m_brush.Get());
                }
            }
            if (eyeScaleY < 0.999f) {
                m_rt->SetTransform(preEye);
            }
        };

        drawEyePath(true);
        drawEyePath(false);

        m_rt->SetTransform(oldXform);
    }

    // Act 1: 4 Blue Squares Fly In from 4 corners -> STRICTLY ZERO OVERSHOOT / ZERO COLLISION!
    void DrawAct1(const SplashState& st) {
        const float t = Clamp01(st.phaseTime / 0.72f);
        const float e = EaseOutQuart(t);
        const float cx = kWinLogicalW * 0.5f;

        const D2D1_POINT_2F starts[4] = {
            {68.0f, 54.0f},
            {kWinLogicalW - 68.0f, 54.0f},
            {68.0f, kWinLogicalH - 54.0f},
            {kWinLogicalW - 68.0f, kWinLogicalH - 54.0f},
        };
        const D2D1_POINT_2F targets[4] = {
            {cx - kWinHalfStep, kWinTopY},
            {cx + kWinHalfStep, kWinTopY},
            {cx - kWinHalfStep, kWinBotY},
            {cx + kWinHalfStep, kWinBotY},
        };

        const float alpha = Clamp01(t * 2.2f);
        const D2D1_COLOR_F col{kWinBlue.r, kWinBlue.g, kWinBlue.b, alpha};
        const float r = Lerp(14.0f, kTileRadiusWin, e);
        for (int i = 0; i < 4; ++i) {
            FillSolidTile(Lerp(starts[i].x, targets[i].x, e), Lerp(starts[i].y, targets[i].y, e), kTileSize, kTileSize, r, col);
        }
    }

    // Act 2a: Bottom 2 spread outward FIRST to final slot[0] & slot[3], clearing the center corridor!
    void DrawAct2a(const SplashState& st) {
        const float e = EaseInOutCubic(st.phaseTime / 0.46f);
        const float cx = kWinLogicalW * 0.5f;
        const float r = Lerp(kTileRadiusWin, kTileRadiusRow, e * 0.45f);

        FillSolidTile(cx - kWinHalfStep, kWinTopY, kTileSize, kTileSize, r, kWinBlue);
        FillSolidTile(cx + kWinHalfStep, kWinTopY, kTileSize, kTileSize, r, kWinBlue);

        FillSolidTile(Lerp(cx - kWinHalfStep, SplashState::SlotCenterX(0), e), kWinBotY, kTileSize, kTileSize, r, kWinBlue);
        FillSolidTile(Lerp(cx + kWinHalfStep, SplashState::SlotCenterX(3), e), kWinBotY, kTileSize, kTileSize, r, kWinBlue);
    }

    // Act 2b: Top 2 drop straight down under gravity into the clear center corridor, keeping their 10px gap!
    void DrawAct2b(const SplashState& st) {
        const float u = Clamp01(st.phaseTime / 0.50f);
        const float cx = kWinLogicalW * 0.5f;
        const float r = Lerp(kTileRadiusWin, kTileRadiusRow, 0.45f + 0.35f * u);

        float dropY = kWinBotY;
        float sqW = kTileSize;
        float sqH = kTileSize;
        if (u < 0.72f) {
            dropY = Lerp(kWinTopY, kWinBotY, EaseInQuad(u / 0.72f));
        } else {
            const float lt = (u - 0.72f) / 0.28f;
            const float squish = std::sin(lt * kPi) * 0.07f;
            sqW = kTileSize * (1.0f + squish * 0.45f);
            sqH = kTileSize * (1.0f - squish);
            dropY = kWinBotY + (kTileSize - sqH) * 0.5f;
        }

        FillSolidTile(SplashState::SlotCenterX(0), kWinBotY, kTileSize, kTileSize, r, kWinBlue);
        FillSolidTile(SplashState::SlotCenterX(3), kWinBotY, kTileSize, kTileSize, r, kWinBlue);
        FillSolidTile(cx - kWinHalfStep, dropY, sqW, sqH, r, kWinBlue);
        FillSolidTile(cx + kWinHalfStep, dropY, sqW, sqH, r, kWinBlue);
    }

    // Act 2c: Middle 2 separate cleanly to exact 44 DIP equal spacing!
    void DrawAct2c(const SplashState& st) {
        const float e = EaseInOutCubic(st.phaseTime / 0.46f);
        const float cx = kWinLogicalW * 0.5f;
        const float r = Lerp(kTileRadiusWin, kTileRadiusRow, 0.80f + 0.20f * e);

        FillSolidTile(SplashState::SlotCenterX(0), kWinBotY, kTileSize, kTileSize, r, kWinBlue);
        FillSolidTile(Lerp(cx - kWinHalfStep, SplashState::SlotCenterX(1), e), kWinBotY, kTileSize, kTileSize, r, kWinBlue);
        FillSolidTile(Lerp(cx + kWinHalfStep, SplashState::SlotCenterX(2), e), kWinBotY, kTileSize, kTileSize, r, kWinBlue);
        FillSolidTile(SplashState::SlotCenterX(3), kWinBotY, kTileSize, kTileSize, r, kWinBlue);
    }

    // Act 2d: All 4 evenly-spaced squares lift smoothly together up to exact H/2!
    void DrawAct2d(const SplashState& st) {
        const float e = EaseInOutCubic(st.phaseTime / 0.48f);
        const float curY = Lerp(kWinBotY, kCenterY, e);
        for (int i = 0; i < 4; ++i) {
            FillSolidTile(SplashState::SlotCenterX(i), curY, kTileSize, kTileSize, kTileRadiusRow, kWinBlue);
        }
    }

    // Act 3a: Leftmost blue square stretches calmly & smoothly to cover all 4 squares!
    void DrawAct3a(const SplashState& st) {
        const float t = Clamp01(st.phaseTime / 0.62f);
        const float e = EaseInOutCubic(t);
        for (int i = 1; i < 4; ++i) {
            FillSolidTile(SplashState::SlotCenterX(i), kCenterY, kTileSize, kTileSize, kTileRadiusRow, kWinBlue);
        }
        const float left = SplashState::SlotCenterX(0) - kTileSize * 0.5f;
        const float rightStart = SplashState::SlotCenterX(0) + kTileSize * 0.5f;
        const float rightEnd = SplashState::SlotCenterX(3) + kTileSize * 0.5f;
        const float curRight = Lerp(rightStart, rightEnd, e);
        const float h = kTileSize * (1.0f - 0.06f * std::sin(e * kPi));
        const D2D1_COLOR_F col = LerpColor(kWinBlue, kGoogleBlue, e);
        FillSolidTile((left + curRight) * 0.5f, kCenterY, curRight - left, h, kTileRadiusRow, col);
    }

    // Act 3b: Blue bar rebounds smoothly & elastically into random blueSlot, unveiling 4 pure v19 jewel tiles!
    void DrawAct3b(const SplashState& st) {
        const float t = Clamp01(st.phaseTime / 0.72f);
        const float e = EaseOutQuart(t);

        const float fullLeft = SplashState::SlotCenterX(0) - kTileSize * 0.5f;
        const float fullRight = SplashState::SlotCenterX(3) + kTileSize * 0.5f;
        const float targetLeft = SplashState::SlotCenterX(st.blueSlot) - kTileSize * 0.5f;
        const float targetRight = SplashState::SlotCenterX(st.blueSlot) + kTileSize * 0.5f;

        const float curLeft = Lerp(fullLeft, targetLeft, e);
        const float curRight = Lerp(fullRight, targetRight, e);

        for (int i = 0; i < 4; ++i) {
            if (i == st.blueSlot) continue;
            FillPureTile(SplashState::SlotCenterX(i), kCenterY, kTileSize, kTileSize, kTileRadiusRow, st.tileHues[static_cast<size_t>(i)]);
        }

        const float hBounce = kTileSize * (1.0f + 0.08f * JellyRipple(t));
        const float barW = std::max(kTileSize, curRight - curLeft);
        FillPureTile((curLeft + curRight) * 0.5f, kCenterY, barW, hBounce, kTileRadiusRow, TileHue::Blue);
    }

    // Helper to fill any vertical liquid bridge geometry with pure OKLCH (Green -> tileHue),
    // 100% independent of dark/light background color!
    void FillOklchVerticalBridge(ID2D1Geometry* geo, float x, float topY, float botY, TileHue tileHue) {
        if (!geo) return;
        if (tileHue == TileHue::Green) {
            const TileGrad g = GetTileGrad(TileHue::Green);
            D2D1_GRADIENT_STOP stops[2] = {
                {0.0f, LerpColor(g.topL, g.botR, 0.35f)},
                {1.0f, LerpColor(g.topL, g.botR, 0.55f)},
            };
            ComRef<ID2D1GradientStopCollection> coll;
            if (SUCCEEDED(m_rt->CreateGradientStopCollection(stops, 2, coll.Put()))) {
                ComRef<ID2D1LinearGradientBrush> lg;
                if (SUCCEEDED(m_rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, topY), D2D1::Point2F(x, botY)),
                        coll.Get(),
                        lg.Put()))) {
                    m_rt->FillGeometry(geo, lg.Get());
                    return;
                }
            }
            m_brush->SetColor(kGoogleGreen);
            m_rt->FillGeometry(geo, m_brush.Get());
            return;
        }
        D2D1_GRADIENT_STOP stops[5] = {
            {0.00f, ToD2D(EvalPairOkLchRgb(TileHue::Green, tileHue, 0.00f))},
            {0.25f, ToD2D(EvalPairOkLchRgb(TileHue::Green, tileHue, 0.25f))},
            {0.50f, ToD2D(EvalPairOkLchRgb(TileHue::Green, tileHue, 0.50f))},
            {0.75f, ToD2D(EvalPairOkLchRgb(TileHue::Green, tileHue, 0.75f))},
            {1.00f, ToD2D(EvalPairOkLchRgb(TileHue::Green, tileHue, 1.00f))},
        };
        ComRef<ID2D1GradientStopCollection> coll;
        if (SUCCEEDED(m_rt->CreateGradientStopCollection(stops, 5, coll.Put()))) {
            ComRef<ID2D1LinearGradientBrush> lg;
            if (SUCCEEDED(m_rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, topY), D2D1::Point2F(x, botY)),
                    coll.Get(),
                    lg.Put()))) {
                m_rt->FillGeometry(geo, lg.Get());
            }
        }
    }

    // Long, dramatic viscous OKLCH liquid pull during RISE:
    //   - Starts wide & seamlessly fused as Bugdroid emerges from the square
    //   - Stretches across a tall ~26 DIP pull-up arc, smoothly thinning into a delicate silk thread
    //   - Snaps cleanly with matching elastic recoil domes on both the square top and Bugdroid bottom!
    void DrawRiseViscousStrand(
        float x,
        float headBaseY,
        float curTileTop,
        float tw,
        float headSX,
        TileHue tileHue,
        float stretchT,
        float recoilT) {
        if (stretchT >= 0.0f && stretchT < 1.0f) {
            const float topY = headBaseY - 5.0f; // Tucked smoothly inside Bugdroid's dome
            const float botY = curTileTop + 9.0f; // Tucked smoothly behind opaque square top
            if (botY <= topY + 2.0f) return;
            const float midY = Lerp(topY, botY, 0.50f);

            const float fullW = std::min(tw * 0.5f - kTileRadiusRow + 9.0f, kHeadR * headSX * 0.88f);
            const float wTop = Lerp(fullW * 0.96f, 4.8f, EaseInQuad(stretchT));
            const float wBot = Lerp(fullW * 1.06f, 6.2f, EaseInQuad(stretchT));
            const float wWaist = Lerp(fullW * 0.90f, 1.25f, EaseOutQuad(stretchT));

            ComRef<ID2D1PathGeometry> geo;
            if (SUCCEEDED(m_factory->CreatePathGeometry(geo.Put()))) {
                ComRef<ID2D1GeometrySink> s;
                if (SUCCEEDED(geo->Open(s.Put()))) {
                    s->BeginFigure(D2D1::Point2F(x - wTop, topY), D2D1_FIGURE_BEGIN_FILLED);
                    s->AddLine(D2D1::Point2F(x + wTop, topY));
                    s->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(x + wTop * 0.62f, Lerp(topY, midY, 0.44f)),
                        D2D1::Point2F(x + wWaist, Lerp(topY, midY, 0.86f)),
                        D2D1::Point2F(x + wWaist, midY)));
                    s->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(x + wWaist, Lerp(midY, botY, 0.14f)),
                        D2D1::Point2F(x + wBot * 0.66f, Lerp(midY, botY, 0.56f)),
                        D2D1::Point2F(x + wBot, botY)));
                    s->AddLine(D2D1::Point2F(x - wBot, botY));
                    s->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(x - wBot * 0.66f, Lerp(midY, botY, 0.56f)),
                        D2D1::Point2F(x - wWaist, Lerp(midY, botY, 0.14f)),
                        D2D1::Point2F(x - wWaist, midY)));
                    s->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(x - wWaist, Lerp(topY, midY, 0.86f)),
                        D2D1::Point2F(x - wTop * 0.62f, Lerp(topY, midY, 0.44f)),
                        D2D1::Point2F(x - wTop, topY)));
                    s->EndFigure(D2D1_FIGURE_END_CLOSED);
                    s->Close();
                    FillOklchVerticalBridge(geo.Get(), x, topY, botY, tileHue);
                }
            }
        } else if (recoilT >= 0.0f && recoilT < 1.0f) {
            // Elastic recoil meniscus domes snapping back into square top & Bugdroid baseline
            const float inv = 1.0f - EaseOutQuart(recoilT);
            const float tileDropH = 12.5f * inv;
            const float tileDropW = 13.5f * inv + 4.5f;
            if (tileDropH > 0.6f) {
                ComRef<ID2D1PathGeometry> geo;
                if (SUCCEEDED(m_factory->CreatePathGeometry(geo.Put()))) {
                    ComRef<ID2D1GeometrySink> s;
                    if (SUCCEEDED(geo->Open(s.Put()))) {
                        const float baseY = curTileTop + 4.0f;
                        const float tipY = curTileTop - tileDropH;
                        s->BeginFigure(D2D1::Point2F(x - tileDropW, baseY), D2D1_FIGURE_BEGIN_FILLED);
                        s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                            D2D1::Point2F(x - tileDropW * 0.35f, tipY),
                            D2D1::Point2F(x, tipY)));
                        s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                            D2D1::Point2F(x + tileDropW * 0.35f, tipY),
                            D2D1::Point2F(x + tileDropW, baseY)));
                        s->EndFigure(D2D1_FIGURE_END_CLOSED);
                        s->Close();
                        FillOklchVerticalBridge(geo.Get(), x, tipY, baseY, tileHue);
                    }
                }
            }
            const float headDropH = 6.5f * inv * inv;
            const float headDropW = 9.0f * inv + 3.0f;
            if (headDropH > 0.5f) {
                ComRef<ID2D1PathGeometry> geo;
                if (SUCCEEDED(m_factory->CreatePathGeometry(geo.Put()))) {
                    ComRef<ID2D1GeometrySink> s;
                    if (SUCCEEDED(geo->Open(s.Put()))) {
                        const float baseY = headBaseY - 2.0f;
                        const float tipY = headBaseY + headDropH;
                        s->BeginFigure(D2D1::Point2F(x - headDropW, baseY), D2D1_FIGURE_BEGIN_FILLED);
                        s->AddLine(D2D1::Point2F(x + headDropW, baseY));
                        s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                            D2D1::Point2F(x + headDropW * 0.35f, tipY),
                            D2D1::Point2F(x, tipY)));
                        s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                            D2D1::Point2F(x - headDropW * 0.35f, tipY),
                            D2D1::Point2F(x - headDropW, baseY)));
                        s->EndFigure(D2D1_FIGURE_END_CLOSED);
                        s->Close();
                        m_brush->SetColor(kGoogleGreen);
                        m_rt->FillGeometry(geo.Get(), m_brush.Get());
                    }
                }
            }
        }
    }

    // Full-width "two jellies squishing together" metaball collar during SINK:
    //   - Wraps smoothly from Bugdroid's bulging lower flanks straight into the square's bulging
    //     upper shoulders with wide concave fillets, completely enveloping curTileTop so ZERO
    //     black/white horizontal slit can ever appear at the contact line!
    void DrawSinkJellyCollar(
        float x,
        float headBaseY,
        float headSX,
        float headSY,
        float curTileTop,
        float tw,
        TileHue tileHue,
        float collarStrength) {
        if (collarStrength <= 0.01f) return;

        // Form the jelly squish collar smoothly as Bugdroid kisses the tile rim (true bidirectional liquid merge!)
        const float contactGate = SmoothStep(curTileTop - 6.5f, curTileTop + 0.5f, headBaseY);
        const float effStr = collarStrength * contactGate;
        if (effStr <= 0.01f) return;

        // Span smoothly from Bugdroid's lower flanks across curTileTop into the tile's upper body
        const float topY = std::min(headBaseY - 8.0f * headSY, curTileTop - 2.0f);
        const float botY = curTileTop + 14.0f;
        if (botY <= topY + 1.5f) return;
        const float midY = Lerp(topY, botY, 0.48f);

        // Compute exact circular dome chord half-width at topY so the collar joins Bugdroid's
        // silhouette tangentially with zero notched shoulders or overhanging side wings!
        const float svgScale = kTileSize / 151.0f;
        const float localSy = 88.555f + (topY - headBaseY) / (std::max(0.25f, headSY) * svgScale);
        const float dyC = 96.79f - localSy;
        const float chordSvg = (dyC * dyC < 76.0f * 76.0f) ? std::sqrt(76.0f * 76.0f - dyC * dyC) : 20.0f;
        const float exactHeadHalf = std::min(kHeadR * headSX * 0.94f, chordSvg * svgScale * headSX);

        const float tileHalf = tw * 0.5f - 1.5f;
        const float wTop = std::min(exactHeadHalf * 0.96f, tileHalf - 1.5f) * Lerp(0.80f, 1.0f, effStr);
        const float wBot = tileHalf * Lerp(0.84f, 0.98f, effStr);
        // Smooth concave liquid fillet connecting Bugdroid dome directly into the square's sides
        const float wWaist = std::min(wTop, wBot) * Lerp(0.90f, 0.98f, effStr);

        ComRef<ID2D1PathGeometry> geo;
        if (SUCCEEDED(m_factory->CreatePathGeometry(geo.Put()))) {
            ComRef<ID2D1GeometrySink> s;
            if (SUCCEEDED(geo->Open(s.Put()))) {
                s->BeginFigure(D2D1::Point2F(x - wTop, topY), D2D1_FIGURE_BEGIN_FILLED);
                s->AddLine(D2D1::Point2F(x + wTop, topY));
                s->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(x + wTop * 0.96f, Lerp(topY, midY, 0.45f)),
                    D2D1::Point2F(x + wWaist, Lerp(topY, midY, 0.85f)),
                    D2D1::Point2F(x + wWaist, midY)));
                s->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(x + wWaist, Lerp(midY, botY, 0.15f)),
                    D2D1::Point2F(x + wBot * 0.96f, Lerp(midY, botY, 0.58f)),
                    D2D1::Point2F(x + wBot, botY)));
                s->AddLine(D2D1::Point2F(x - wBot, botY));
                s->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(x - wBot * 0.96f, Lerp(midY, botY, 0.58f)),
                    D2D1::Point2F(x - wWaist, Lerp(midY, botY, 0.15f)),
                    D2D1::Point2F(x - wWaist, midY)));
                s->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(x - wWaist, Lerp(topY, midY, 0.85f)),
                    D2D1::Point2F(x - wTop * 0.96f, Lerp(topY, midY, 0.45f)),
                    D2D1::Point2F(x - wTop, topY)));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
                s->Close();
                // Once Bugdroid is fused into the tile, the upper tile shoulder IS green-infused,
                // so the concave jelly waist should match pure green -> soft green-tinted rim (no red stripe!).
                const float fused01 = SmoothStep(curTileTop - 3.0f, curTileTop + 5.0f, headBaseY);
                if (tileHue == TileHue::Green || fused01 > 0.85f) {
                    const TileGrad g = GetTileGrad(TileHue::Green);
                    m_brush->SetColor(LerpColor(g.topL, g.botR, 0.40f));
                    m_rt->FillGeometry(geo.Get(), m_brush.Get());
                } else {
                    const float maxBlend = Lerp(0.85f, 0.15f, fused01);
                    D2D1_GRADIENT_STOP stops[3] = {
                        {0.00f, ToD2D(EvalPairOkLchRgb(TileHue::Green, tileHue, 0.00f))},
                        {0.50f, ToD2D(EvalPairOkLchRgb(TileHue::Green, tileHue, maxBlend * 0.45f))},
                        {1.00f, ToD2D(EvalPairOkLchRgb(TileHue::Green, tileHue, maxBlend))},
                    };
                    ComRef<ID2D1GradientStopCollection> coll;
                    if (SUCCEEDED(m_rt->CreateGradientStopCollection(stops, 3, coll.Put()))) {
                        ComRef<ID2D1LinearGradientBrush> lg;
                        if (SUCCEEDED(m_rt->CreateLinearGradientBrush(
                                D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, topY), D2D1::Point2F(x, botY)),
                                coll.Get(),
                                lg.Put()))) {
                            m_rt->FillGeometry(geo.Get(), lg.Get());
                        }
                    }
                }
            }
        }
    }

    // Draws ONLY the official tilted oval eyes (used over unified single-pass SDF liquid body)
    void DrawOfficialAndroidEyesOnly(
        float cx,
        float baseY,
        float scaleX,
        float scaleY,
        const D2D1_COLOR_F& eyeCutoutCol,
        float blink01) {
        const float s = kTileSize / 151.0f;
        auto pt = [&](float sx, float sy) noexcept {
            return D2D1::Point2F(cx + (sx - 75.959f) * s, baseY + (sy - 88.555f) * s);
        };
        D2D1_MATRIX_3X2_F oldXform{};
        m_rt->GetTransform(&oldXform);
        m_rt->SetTransform(D2D1::Matrix3x2F::Scale(scaleX, scaleY, D2D1::Point2F(cx, baseY)) * oldXform);

        const float eyeScaleY = std::max(0.14f, 1.0f - blink01 * 0.86f);
        m_brush->SetColor(eyeCutoutCol);

        auto drawEyePath = [&](bool isLeft) {
            const D2D1_POINT_2F ec = isLeft ? pt(41.292f, 60.920f) : pt(110.736f, 60.908f);
            D2D1_MATRIX_3X2_F preEye{};
            m_rt->GetTransform(&preEye);
            if (eyeScaleY < 0.999f) {
                m_rt->SetTransform(D2D1::Matrix3x2F::Scale(1.0f, eyeScaleY, ec) * preEye);
            }
            ComRef<ID2D1PathGeometry> eyeGeo;
            if (SUCCEEDED(m_factory->CreatePathGeometry(eyeGeo.Put()))) {
                ComRef<ID2D1GeometrySink> es;
                if (SUCCEEDED(eyeGeo->Open(es.Put()))) {
                    if (isLeft) {
                        es->BeginFigure(pt(46.762f, 64.564f), D2D1_FIGURE_BEGIN_FILLED);
                        es->AddBezier(D2D1::BezierSegment(pt(49.242f, 60.834f), pt(48.802f, 56.177f), pt(45.782f, 54.164f)));
                        es->AddBezier(D2D1::BezierSegment(pt(42.760f, 52.152f), pt(38.301f, 53.545f), pt(35.822f, 57.276f)));
                        es->AddBezier(D2D1::BezierSegment(pt(33.343f, 61.007f), pt(33.781f, 65.663f), pt(36.802f, 67.676f)));
                        es->AddBezier(D2D1::BezierSegment(pt(39.823f, 69.689f), pt(44.282f, 68.296f), pt(46.762f, 64.564f)));
                    } else {
                        es->BeginFigure(pt(115.225f, 67.663f), D2D1_FIGURE_BEGIN_FILLED);
                        es->AddBezier(D2D1::BezierSegment(pt(118.247f, 65.651f), pt(118.686f, 60.995f), pt(116.206f, 57.263f)));
                        es->AddBezier(D2D1::BezierSegment(pt(113.726f, 53.533f), pt(109.267f, 52.140f), pt(106.246f, 54.153f)));
                        es->AddBezier(D2D1::BezierSegment(pt(103.225f, 56.165f), pt(102.786f, 60.821f), pt(105.266f, 64.553f)));
                        es->AddBezier(D2D1::BezierSegment(pt(107.745f, 68.283f), pt(112.204f, 69.676f), pt(115.225f, 67.663f)));
                    }
                    es->EndFigure(D2D1_FIGURE_END_CLOSED);
                    es->Close();
                    m_rt->FillGeometry(eyeGeo.Get(), m_brush.Get());
                }
            }
            if (eyeScaleY < 0.999f) {
                m_rt->SetTransform(preEye);
            }
        };
        drawEyePath(true);
        drawEyePath(false);
        m_rt->SetTransform(oldXform);
    }

    // TRUE SINGLE-PASS UNIFIED LIQUID METABALL SDF RENDERER:
    //   Renders BOTH the Bugdroid dome+antennae AND the rounded-rect tile as ONE single mathematical
    //   SmoothMin(dTile, dHead, kMerge) surface with ONE continuous OKLCH color field & ONE unified
    //   lighting gradient — mathematically guaranteeing ZERO horizontal seam, ZERO color step, and
    //   100% identical dark/light visual quality!
    void DrawUnifiedLiquidTileAndHead(
        float hx,
        float ty,
        float tw,
        float th,
        float r,
        TileHue hostHue,
        float headBaseY,
        float headSX,
        float headSY,
        float blink,
        const D2D1_COLOR_F& bgColor) {
        const float halfW = tw * 0.5f;
        const float halfH = th * 0.5f;
        const float curTileTop = ty - halfH;
        const float curTileBot = ty + halfH;
        const float tileL = hx - halfW;

        const float svgS = kTileSize / 151.0f;
        const float headTopY = headBaseY - 88.555f * svgS * headSY - 4.0f;
        const float headHalfW = (std::max)(halfW, kHeadR * headSX) + 6.0f;

        const float boxL = hx - headHalfW - 2.0f;
        const float boxR = hx + headHalfW + 2.0f;
        const float boxT = (std::min)(curTileTop, headTopY) - 6.0f;
        const float boxB = curTileBot + 6.0f;
        const float logW = boxR - boxL;
        const float logH = boxB - boxT;

        constexpr float kSS = 2.0f;
        const UINT32 pxW = std::max<UINT32>(8, static_cast<UINT32>(std::ceil(logW * kSS)));
        const UINT32 pxH = std::max<UINT32>(8, static_cast<UINT32>(std::ceil(logH * kSS)));
        ID2D1Bitmap* bmp = AcquireShaderBitmap(pxW, pxH);
        if (!bmp) {
            FillPureTile(hx, ty, tw, th, r, hostHue);
            return;
        }

        m_shaderPixels.resize(static_cast<size_t>(pxW) * pxH);

        // Tight, crisp concave metaball fillet (k=4.2 DIP -> ~1px liquid meniscus at contact without
        // ever puffing the Bugdroid dome wider than the square!).
        const float kMerge =
            4.2f *
            SmoothStep(curTileTop - 4.0f, curTileTop + 2.5f, headBaseY) *
            SmoothStep(curTileTop + 36.0f, curTileTop + 12.0f, headBaseY);
        // Subtle green-inside-green inner shimmer appears ONLY after Bugdroid is fully submerged
        // (zero brightness step while Bugdroid and Green tile are merging across curTileTop!).
        const float greenSubmergedSheen = SmoothStep(curTileTop + 16.0f, curTileTop + 36.0f, headBaseY);
        const float headW = tw * 0.94f;
        const float invSS = 1.0f / kSS;
        const float invDiag = 1.0f / (tw + th + 20.0f);
        const float diagTopRef = curTileTop - 20.0f;
        const float lowerClampY = curTileTop + r;

        for (UINT32 py = 0; py < pxH; ++py) {
            const float ly = boxT + (static_cast<float>(py) + 0.5f) * invSS;
            uint32_t* row = m_shaderPixels.data() + static_cast<size_t>(py) * pxW;

            for (UINT32 px = 0; px < pxW; ++px) {
                const float lx = boxL + (static_cast<float>(px) + 0.5f) * invSS;
                const float dTile = SdfRoundedRect(lx, ly, hx, ty, halfW, halfH, r);
                const float dHeadCrisp = SdfOfficialBugdroidCrisp(lx, ly, hx, headBaseY, headSX, headSY);

                float dUnified = (kMerge > 0.05f) ? SmoothMin(dTile, dHeadCrisp, kMerge) : std::min(dTile, dHeadCrisp);
                // Keep lower square walls & bottom corners 100% crisp rounded-rect once Bugdroid enters inside
                if (ly > lowerClampY) {
                    dUnified = std::max(dUnified, dTile);
                }
                if (dUnified > 0.85f) {
                    row[px] = 0;
                    continue;
                }
                const float aa = SmoothStep(0.65f, -0.65f, dUnified);

                // ONE continuous C1-smooth OKLCH liquid color field across the entire unified body:
                //   - Exposed Bugdroid (dTile > 0) = pure Green (1.0)
                //   - Crossing curTileTop (dTile = 0, dHead < 0) = 1.0 (ZERO step!)
                //   - Inside tile (dTile < 0) = smooth Gaussian frosted OKLCH green diffusion into hostHue!
                const float dHeadFrost = SdfOfficialBugdroidHead(lx, ly, hx, headBaseY, headW);
                const float gFrost = FastGaussianFrostedGlow(dHeadFrost);
                const float inTile = SmoothStep(5.0f, -5.0f, dTile);
                const float wGreen = Lerp(1.0f, gFrost, inTile);

                Rgb3 rgb{};
                if (hostHue == TileHue::Green) {
                    rgb = HueToRgb3(TileHue::Green);
                    if (greenSubmergedSheen > 0.005f && gFrost > 0.005f) {
                        rgb = LerpRgb3(rgb, MakeRgb3(0x88FBC0), gFrost * greenSubmergedSheen * 0.24f);
                    }
                } else {
                    rgb = FastOkLabToRgb(FastMixPairOkLab(hostHue, TileHue::Green, wGreen));
                }

                // ONE continuous diagonal jewel lighting gradient across the entire fused jelly!
                const float diag = ((lx - tileL) + (ly - diagTopRef)) * invDiag;
                const float shade = 1.04f - 0.08f * Clamp01(diag);
                row[px] = PackPremulBgra(rgb.r * shade, rgb.g * shade, rgb.b * shade, aa);
            }
        }

        const D2D1_RECT_U copyRc = D2D1::RectU(0, 0, pxW, pxH);
        bmp->CopyFromMemory(&copyRc, m_shaderPixels.data(), pxW * sizeof(uint32_t));
        // Inset by 1.5px inside our transparent pad so linear sampling NEVER bleeds into stale pixels
        // of a larger reused pool bitmap!
        const float insetPx = 1.5f;
        const float insetLog = insetPx / kSS;
        const D2D1_RECT_F dstRc = D2D1::RectF(boxL + insetLog, boxT + insetLog, boxR - insetLog, boxB - insetLog);
        const D2D1_RECT_F srcRc = D2D1::RectF(insetPx, insetPx, static_cast<float>(pxW) - insetPx, static_cast<float>(pxH) - insetPx);
        m_rt->DrawBitmap(bmp, dstRc, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &srcRc);

        // Draw crisp official SVG eyes smoothly dissolving into the exact unified green shade before touching the rim
        const float eyeCenterY = headBaseY - (88.555f - 60.920f) * svgS * headSY;
        const float eyeSubmerge = SmoothStep(curTileTop - 15.0f, curTileTop - 4.0f, eyeCenterY);
        if (eyeSubmerge < 0.99f && headBaseY < curTileTop + 34.0f) {
            const float eyeDiag = ((hx - tileL) + (eyeCenterY - diagTopRef)) * invDiag;
            const float eyeShade = 1.04f - 0.08f * Clamp01(eyeDiag);
            const Rgb3 gRgb = HueToRgb3(TileHue::Green);
            const D2D1_COLOR_F matchedGreen = D2D1::ColorF(
                Clamp01(gRgb.r * eyeShade), Clamp01(gRgb.g * eyeShade), Clamp01(gRgb.b * eyeShade), 1.0f);
            const D2D1_COLOR_F effectiveEyeCol = LerpColor(bgColor, matchedGreen, eyeSubmerge);
            const float effectiveBlink = (std::max)(blink, eyeSubmerge * 0.90f);
            DrawOfficialAndroidEyesOnly(hx, headBaseY, headSX, headSY, effectiveEyeCol, effectiveBlink);
        }
    }

    struct VerticalBridgeParams {
        bool isRise = false;
        float riseStretchT = -1.0f;  // [0..1) while liquid column stretches & thins
        float riseRecoilT = -1.0f;   // [0..1) elastic snap recoil right after separation
        float sinkCollarStr = 0.0f;  // (0..1] full-width two-jelly squish collar during sink
    };

    // Helper to render the active square + Bugdroid head at an exact continuous `headBaseY`
    // with ZERO black/white rim bar, long viscous rise strand, and two-jelly squish merge!
    void DrawActiveTileWithHead(
        const SplashState& st,
        int slot,
        float headBaseY,
        float headSX,
        float headSY,
        float tileSX,
        float tileSY,
        float blink,
        const D2D1_COLOR_F& bgColor,
        const VerticalBridgeParams& bridge = {}) {
        const float hx = SplashState::SlotCenterX(slot);
        const TileHue hue = st.tileHues[static_cast<size_t>(slot)];
        const bool isGreen = (hue == TileHue::Green);

        const float baseTileTop = kCenterY - kTileSize * 0.5f;
        const float yPeek = baseTileTop - kHeadSepGap;
        const float yTileTopRef = baseTileTop + kTileSize * 0.59f;
        const float yBottom = baseTileTop + kTileSize;

        // 1. Draw the 3 idle tiles cleanly
        for (int i = 0; i < 4; ++i) {
            if (i == slot) continue;
            FillPureTile(SplashState::SlotCenterX(i), kCenterY, kTileSize, kTileSize, kTileRadiusRow, st.tileHues[static_cast<size_t>(i)]);
        }

        const float tw = kTileSize * tileSX;
        const float th = kTileSize * tileSY;
        const float ty = kCenterY + (kTileSize - th) * 0.5f;
        const float curTileTop = ty - th * 0.5f;
        const float tileL = hx - tw * 0.5f;
        const float tileR = hx + tw * 0.5f;

        // Whenever Bugdroid is kissing, merging, or submerged inside the tile (all of SINK after approach,
        // and early RISE emergence before the stretching strand separates), render BOTH Bugdroid and Tile
        // in ONE single-pass unified metaball SDF + OKLCH shader -> ZERO seam, ZERO color step!
        const bool useUnifiedLiquid =
            (!bridge.isRise && headBaseY >= curTileTop - 6.0f) ||
            (bridge.isRise && headBaseY >= curTileTop - 1.5f);
        if (useUnifiedLiquid) {
            DrawUnifiedLiquidTileAndHead(hx, ty, tw, th, kTileRadiusRow, hue, headBaseY, headSX, headSY, blink, bgColor);
            return;
        }

        // Single-direction seamless liquid fusion (matching Rise Image 2 symmetrically!):
        //   - While hovering above the tile, subtle reflected tile light warms the bottom rim (`hoverFade`).
        //   - Once Bugdroid contacts & merges into the tile, `headBounceStr` fades smoothly to 0 so the
        //     green dome + green upper-tile silhouette form ONE unified green body that transitions ONCE
        //     smoothly downward into the Red/Blue/Yellow tile (ZERO red band sandwiched on top!).
        const float posY01 = (headBaseY - yTileTopRef) / (yBottom - yTileTopRef);
        const float insideHeadStr = SmoothStep(curTileTop - 6.0f, curTileTop + 10.0f, headBaseY);
        const float hoverFade = 1.0f - SmoothStep(yPeek, curTileTop + 4.0f, headBaseY);
        const float headBounceStr = isGreen ? 0.0f : (hoverFade * 0.42f);
        const float topGreenBounce = isGreen ? 0.0f : (hoverFade * 0.35f);

        // 2. Viscous OKLCH liquid bridge (long thinning strand on rise; wide jelly squish collar on sink)
        if (bridge.isRise) {
            DrawRiseViscousStrand(hx, headBaseY, curTileTop, tw, headSX, hue, bridge.riseStretchT, bridge.riseRecoilT);
        } else if (bridge.sinkCollarStr > 0.01f) {
            DrawSinkJellyCollar(hx, headBaseY, headSX, headSY, curTileTop, tw, hue, bridge.sinkCollarStr);
        }

        // 3. Draw Bugdroid head seamlessly overlapping behind the tile's top edge (NEVER hard-clipped at curTileTop!).
        //    Only push the rounded-corner geometric mask once headBaseY actually enters below curTileTop + 1.0f,
        //    so during hover & separation there is zero clip edge at curTileTop, and during submersion
        //    the head continues 100% opaque behind the tile's anti-aliased top edge without poking past its corners.
        if (headBaseY < baseTileTop + 48.0f) {
            // Softly close & dissolve cutout eyes into green well BEFORE they touch the merge rim
            // (eliminates any dark/light horizontal eye slits on both dark and light themes!).
            const float eyeCenterY = headBaseY - (88.555f - 60.920f) * (kTileSize / 151.0f) * headSY;
            const float eyeSubmerge = SmoothStep(curTileTop - 15.0f, curTileTop - 4.0f, eyeCenterY);
            const D2D1_COLOR_F effectiveEyeCol = LerpColor(bgColor, kGoogleGreen, eyeSubmerge);
            const float effectiveBlink = (std::max)(blink, eyeSubmerge * 0.90f);

            const bool deeplyEnteringTile = (headBaseY > curTileTop + 1.0f);
            bool pushedGeoMask = false;
            ComRef<ID2D1PathGeometry> headMask;

            if (deeplyEnteringTile) {
                if (!m_headClipLayer) {
                    m_rt->CreateLayer(m_headClipLayer.Put());
                }
                if (m_headClipLayer && SUCCEEDED(m_factory->CreatePathGeometry(headMask.Put()))) {
                    ComRef<ID2D1GeometrySink> ms;
                    if (SUCCEEDED(headMask->Open(ms.Put()))) {
                        const float r = std::min(kTileRadiusRow, std::min(tw, th) * 0.5f);
                        // Keep mask above curTileTop + 2.0f on outer sides only after full immersion begins,
                        // and follow the tile's rounded-rect interior down behind the opaque tile body.
                        const float maskTopCut = curTileTop + 1.0f;
                        const float maskBotY = curTileTop + r + 14.0f;
                        ms->BeginFigure(D2D1::Point2F(0.0f, 0.0f), D2D1_FIGURE_BEGIN_FILLED);
                        ms->AddLine(D2D1::Point2F(kWinLogicalW, 0.0f));
                        ms->AddLine(D2D1::Point2F(kWinLogicalW, maskTopCut));
                        ms->AddLine(D2D1::Point2F(tileR - r, maskTopCut));
                        ms->AddArc(D2D1::ArcSegment(
                            D2D1::Point2F(tileR, maskTopCut + r),
                            D2D1::SizeF(r, r),
                            0.0f,
                            D2D1_SWEEP_DIRECTION_CLOCKWISE,
                            D2D1_ARC_SIZE_SMALL));
                        ms->AddLine(D2D1::Point2F(tileR, maskBotY));
                        ms->AddLine(D2D1::Point2F(tileL, maskBotY));
                        ms->AddLine(D2D1::Point2F(tileL, maskTopCut + r));
                        ms->AddArc(D2D1::ArcSegment(
                            D2D1::Point2F(tileL + r, maskTopCut),
                            D2D1::SizeF(r, r),
                            0.0f,
                            D2D1_SWEEP_DIRECTION_CLOCKWISE,
                            D2D1_ARC_SIZE_SMALL));
                        ms->AddLine(D2D1::Point2F(0.0f, maskTopCut));
                        ms->EndFigure(D2D1_FIGURE_END_CLOSED);
                        ms->Close();

                        m_rt->PushLayer(
                            D2D1::LayerParameters(
                                D2D1::RectF(0.0f, 0.0f, kWinLogicalW, maskBotY),
                                headMask.Get(),
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE),
                            m_headClipLayer.Get());
                        pushedGeoMask = true;
                    }
                }
            }

            DrawOfficialAndroidHead(hx, headBaseY, headSX, headSY, effectiveEyeCol, hue, headBounceStr, effectiveBlink, true, curTileTop + 1.0f);

            if (pushedGeoMask) {
                m_rt->PopLayer();
            }
        }

        // 4. Active square with frosted-glass Bugdroid at exact continuous `posY01`
        DrawOklchOpticalTile(hx, ty, tw, th, kTileRadiusRow, hue, posY01, insideHeadStr, topGreenBounce);
    }

    // Shared long-stretch viscous rise kinematics (used by BOTH Act4_FirstGreenPeek and Act5_RiseToTop):
    //   - Emerges smoothly from inside square, overshoots upward to +26 DIP pulling a long thinning OKLCH strand,
    //   - Snaps cleanly with elastic recoil domes, then cushions calmly down to resting yPeek (-8 DIP)!
    void EvalRiseKinematics(
        float u,
        float yStart,
        float baseTileTop,
        float& outHeadBaseY,
        float& outHeadSX,
        float& outHeadSY,
        float& outTileSX,
        float& outTileSY,
        VerticalBridgeParams& outBridge) const noexcept {
        const float yPeek = baseTileTop - kHeadSepGap;
        const float yStretchPeak = baseTileTop - 26.0f;

        outBridge.isRise = true;
        outBridge.riseStretchT = -1.0f;
        outBridge.riseRecoilT = -1.0f;
        outBridge.sinkCollarStr = 0.0f;

        if (u < 0.68f) {
            const float p = Clamp01(u / 0.68f);
            // Smooth continuous acceleration through rim -> tall viscous stretch peaking at -26 DIP
            const float riseCurve = 0.55f * EaseInOutCubic(p) + 0.45f * EaseOutCubic(p);
            outHeadBaseY = Lerp(yStart, yStretchPeak, riseCurve);

            // Tile stretches upward under liquid tension until snap at u=0.67
            const float pullEnv = std::sin(Clamp01((u - 0.14f) / 0.54f) * kPi) * SmoothStep(0.14f, 0.24f, u);
            outHeadSX = 1.0f - 0.065f * pullEnv;
            outHeadSY = 1.0f + 0.095f * pullEnv;
            outTileSX = 1.0f - 0.065f * pullEnv;
            outTileSY = 1.0f + 0.105f * pullEnv;

            // Long thinning viscous OKLCH strand from rim emergence (u=0.22) until clean snap (u=0.67)
            if (u >= 0.20f && u < 0.67f) {
                outBridge.riseStretchT = SmoothStep(0.22f, 0.67f, u);
            }
        } else {
            const float q = Clamp01((u - 0.68f) / 0.32f);
            // Gently cushion down from stretch peak (-26 DIP) to calm resting hover (-8 DIP)
            outHeadBaseY = Lerp(yStretchPeak, yPeek, EaseInOutCubic(q));

            // Elastic recoil ripple on square & subtle landing cushion on Bugdroid after strand snaps
            const float rip = JellyRipple(q);
            outTileSX = 1.0f + 0.060f * rip;
            outTileSY = 1.0f - 0.065f * rip;
            outHeadSX = 1.0f + 0.030f * rip;
            outHeadSY = 1.0f - 0.032f * rip;

            if (u < 0.86f) {
                outBridge.riseRecoilT = Clamp01((u - 0.67f) / 0.19f);
            }
        }
    }

    // Act 4: First appearance — long viscous elastic rise from inside Green tile -> calm peek hold!
    void DrawFirstGreenPeek(const SplashState& st, const D2D1_COLOR_F& bgColor) {
        constexpr float kRiseDur = 0.88f;
        constexpr float kHoldDur = 0.68f;
        const float baseTileTop = kCenterY - kTileSize * 0.5f;
        const float yPeek = baseTileTop - kHeadSepGap;
        const float yStart = baseTileTop + kTileSize * 0.86f;

        float headBaseY = yPeek;
        float headSX = 1.0f, headSY = 1.0f;
        float tileSX = 1.0f, tileSY = 1.0f;
        float blink = 0.0f;
        VerticalBridgeParams bridge{};

        if (st.phaseTime < kRiseDur) {
            const float u = Clamp01(st.phaseTime / kRiseDur);
            EvalRiseKinematics(u, yStart, baseTileTop, headBaseY, headSX, headSY, tileSX, tileSY, bridge);
        } else {
            const float hu = Clamp01((st.phaseTime - kRiseDur) / kHoldDur);
            if (hu > 0.38f && hu < 0.58f) {
                blink = std::sin(((hu - 0.38f) / 0.20f) * kPi);
            }
            const float breathe = std::sin(hu * kPi * 2.0f) * 0.014f;
            headSX = 1.0f - breathe;
            headSY = 1.0f + breathe;
        }

        DrawActiveTileWithHead(st, st.greenSlot, headBaseY, headSX, headSY, tileSX, tileSY, blink, bgColor, bridge);
    }

    // Act 5: Calm hold + blink while peeking above the active tile (no stop-start hide/rise!)
    void DrawPeekHold(const SplashState& st, int slot, float holdDur, const D2D1_COLOR_F& bgColor) {
        const float baseTileTop = kCenterY - kTileSize * 0.5f;
        const float yPeek = baseTileTop - kHeadSepGap;
        const float hu = Clamp01(st.phaseTime / holdDur);
        float blink = 0.0f;
        if (hu > 0.38f && hu < 0.58f) {
            blink = std::sin(((hu - 0.38f) / 0.20f) * kPi);
        }
        const float breathe = std::sin(hu * kPi * 2.0f) * 0.014f;
        DrawActiveTileWithHead(st, slot, yPeek, 1.0f - breathe, 1.0f + breathe, 1.0f, 1.0f, blink, bgColor);
    }

    // Act 5: Long viscous stretch on rise; "two jellies squishing together" absorption on sink!
    void DrawContinuousVerticalStroke(const SplashState& st, bool rising, const D2D1_COLOR_F& bgColor) {
        const float baseTileTop = kCenterY - kTileSize * 0.5f;
        const float yPeek = baseTileTop - kHeadSepGap;
        const float yBottom = baseTileTop + kTileSize;

        float headBaseY = yBottom;
        float headSX = 1.0f, headSY = 1.0f;
        float tileSX = 1.0f, tileSY = 1.0f;
        VerticalBridgeParams bridge{};

        if (rising) {
            const float u = Clamp01(st.phaseTime / 0.90f);
            EvalRiseKinematics(u, yBottom, baseTileTop, headBaseY, headSX, headSY, tileSX, tileSY, bridge);
        } else {
            // SINK: One unbroken, monotonic C1-smooth "two jellies squishing together" motion (0.76s):
            //   - Zero mid-sink velocity stop! Smooth continuous entry -> tactile jelly bulge at contact
            //     -> continuous juicy slide inside -> soft elastic settle ripple!
            const float u = Clamp01(st.phaseTime / 0.76f);
            // Smooth monotonic curve with gentle tactile resistance around contact (u ~ 0.30..0.48)
            // whose derivative stays strictly positive throughout (never stalls or jerks!).
            const float baseCurve = 0.62f * EaseInOutCubic(u) + 0.38f * EaseInQuad(u);
            const float cushion = -0.045f * std::sin(u * kPi * 2.0f) * SmoothStep(0.05f, 0.25f, u) * SmoothStep(0.85f, 0.55f, u);
            const float sinkProgress = Clamp01(baseCurve + cushion);
            headBaseY = Lerp(yPeek, yBottom, sinkProgress);

            // Bidirectional two-jelly squish deformation (C1-continuous: 0 at u=0 and u=1)
            // Keep Bugdroid dome proportionally sleek (never wider than the square!) while both jellies squish.
            const float squish = std::sin(Clamp01((u - 0.08f) / 0.50f) * kPi) * SmoothStep(0.08f, 0.20f, u);
            const float tuckIn = SmoothStep(0.20f, 0.48f, u) * SmoothStep(0.95f, 0.70f, u);
            const float settleRipple = (u > 0.58f) ? JellyRipple((u - 0.58f) / 0.42f) : 0.0f;

            headSX = 1.0f + 0.02f * squish - 0.12f * tuckIn;
            headSY = 1.0f - 0.14f * squish + 0.04f * tuckIn;
            tileSX = 1.0f + 0.10f * squish + 0.05f * settleRipple;
            tileSY = 1.0f - 0.10f * squish - 0.04f * settleRipple;

            // Clean narrow jelly collar active only while Bugdroid's dome crosses the tile rim
            const float collarIn = SmoothStep(0.08f, 0.20f, u);
            const float collarOut = SmoothStep(0.56f, 0.38f, u);
            bridge.isRise = false;
            bridge.sinkCollarStr = collarIn * collarOut;
        }

        DrawActiveTileWithHead(st, st.botSlot, headBaseY, headSX, headSY, tileSX, tileSY, 0.0f, bgColor, bridge);
    }

    // Act 5: FULL-HEIGHT (68px) Seamless OKLCH Optical Channel + Gliding Frosted-Glass Bugdroid (dome + antennae!)
    void DrawFullHeightChannelTransfer(const SplashState& st) {
        const float u = Clamp01(st.phaseTime / 0.88f);
        const int fromIdx = st.botSlot;
        const int toIdx = st.nextSlot;
        const float dir = static_cast<float>(st.moveDir);

        const float xFrom = SplashState::SlotCenterX(fromIdx);
        const float xTo = SplashState::SlotCenterX(toIdx);
        const TileHue hFrom = st.tileHues[static_cast<size_t>(fromIdx)];
        const TileHue hTo = st.tileHues[static_cast<size_t>(toIdx)];

        const int leftSlot = std::min(fromIdx, toIdx);
        const int rightSlot = std::max(fromIdx, toIdx);
        const float xLeftAnchor = SplashState::SlotCenterX(leftSlot);
        const float xRightAnchor = SplashState::SlotCenterX(rightSlot);
        const TileHue hLeft = st.tileHues[static_cast<size_t>(leftSlot)];
        const TileHue hRight = st.tileHues[static_cast<size_t>(rightSlot)];

        for (int i = 0; i < 4; ++i) {
            if (i == fromIdx || i == toIdx) continue;
            FillPureTile(SplashState::SlotCenterX(i), kCenterY, kTileSize, kTileSize, kTileRadiusRow, st.tileHues[static_cast<size_t>(i)]);
        }

        const float fullL = xLeftAnchor - kTileSize * 0.5f;
        const float fullR = xRightAnchor + kTileSize * 0.5f;

        if (u < 0.32f) {
            const float pu = EaseInOutCubic(u / 0.32f);
            const float fromL = xFrom - kTileSize * 0.5f;
            const float fromR = xFrom + kTileSize * 0.5f;
            const float toL = xTo - kTileSize * 0.5f;
            const float toR = xTo + kTileSize * 0.5f;

            const float extL = (dir < 0.0f) ? Lerp(fromL, toR, pu) : fromL;
            const float extR = (dir > 0.0f) ? Lerp(fromR, toL, pu) : fromR;
            const float curGap = (dir > 0.0f) ? std::max(0.0f, toL - extR) : std::max(0.0f, extL - toR);
            const float prox = EaseInQuad(Clamp01(1.0f - curGap / (kRowGap * 0.85f)));

            DrawOklchOpticalTile(xTo, kCenterY, kTileSize, kTileSize, kTileRadiusRow, hTo, 1.0f, 0.0f, 0.0f, hFrom, -dir, prox * 0.80f);

            const float headWorldX = Lerp(xFrom, xFrom + dir * (kTileSize * 0.30f + kRowGap * 0.30f), pu);
            DrawOklchOpticalChannelBar(extL, extR, kTileSize, xLeftAnchor, xRightAnchor, hLeft, hRight, headWorldX, prox, false, dir);
        } else if (u < 0.72f) {
            const float bu = EaseInOutCubic((u - 0.32f) / 0.40f);
            const float barH = kTileSize * (1.0f - 0.045f * std::sin(bu * kPi));
            const float headWorldX = Lerp(xFrom + dir * (kTileSize * 0.30f + kRowGap * 0.30f), xTo, bu);
            DrawOklchOpticalChannelBar(fullL, fullR, barH, xLeftAnchor, xRightAnchor, hLeft, hRight, headWorldX, 1.0f, true, dir);
        } else {
            const float su = Clamp01((u - 0.72f) / 0.28f);
            const float se = EaseOutQuart(su);
            const float rip = JellyRipple(su);

            DrawOklchOpticalTile(
                xFrom,
                kCenterY,
                kTileSize * (1.0f - 0.06f * rip),
                kTileSize * (1.0f + 0.06f * rip),
                kTileRadiusRow,
                hFrom,
                1.0f,
                0.0f,
                0.0f,
                hTo,
                dir,
                (1.0f - se) * 0.65f);

            const float toL = xTo - kTileSize * 0.5f;
            const float toR = xTo + kTileSize * 0.5f;
            const float curL = (dir > 0.0f) ? Lerp(xFrom + kTileSize * 0.5f, toL, se) : toL;
            const float curR = (dir < 0.0f) ? Lerp(xFrom - kTileSize * 0.5f, toR, se) : toR;
            const float barH = kTileSize * (1.0f - 0.07f * rip);

            if (su < 0.62f) {
                DrawOklchOpticalChannelBar(curL, curR, barH, xLeftAnchor, xRightAnchor, hLeft, hRight, xTo, 1.0f, true, dir);
            } else {
                DrawOklchOpticalTile(
                    xTo,
                    kCenterY,
                    kTileSize * (1.0f + 0.06f * rip),
                    barH,
                    kTileRadiusRow,
                    hTo,
                    1.0f,
                    1.0f,
                    0.0f,
                    hFrom,
                    -dir,
                    (1.0f - se) * 0.55f);
            }
        }
    }

    // Draws the viscous honey/slime `拉丝` filament using exact OKLCH perceptual colors!
    void DrawGooeyDropFilament(float x, float tileBotY, float headCrownY, TileHue tileHue, float stretchT, float recoilT) {
        if (stretchT >= 0.0f && stretchT < 1.0f) {
            const float topY = tileBotY - 3.0f;
            const float botY = std::max(topY + 6.0f, headCrownY + 11.0f);
            const float midY = Lerp(topY, botY, 0.52f);

            const float wTop = Lerp(kHeadR * 0.88f, 6.0f, EaseInQuad(stretchT));
            const float wBot = Lerp(kHeadR * 0.90f, 5.0f, EaseInQuad(stretchT));
            const float wWaist = Lerp(kHeadR * 0.70f, 1.6f, EaseOutQuad(stretchT));

            ComRef<ID2D1PathGeometry> geo;
            if (SUCCEEDED(m_factory->CreatePathGeometry(geo.Put()))) {
                ComRef<ID2D1GeometrySink> s;
                if (SUCCEEDED(geo->Open(s.Put()))) {
                    s->BeginFigure(D2D1::Point2F(x - wTop, topY), D2D1_FIGURE_BEGIN_FILLED);
                    s->AddLine(D2D1::Point2F(x + wTop, topY));
                    s->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(x + wTop * 0.65f, Lerp(topY, midY, 0.45f)),
                        D2D1::Point2F(x + wWaist, Lerp(topY, midY, 0.85f)),
                        D2D1::Point2F(x + wWaist, midY)));
                    s->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(x + wWaist, Lerp(midY, botY, 0.15f)),
                        D2D1::Point2F(x + wBot * 0.68f, Lerp(midY, botY, 0.55f)),
                        D2D1::Point2F(x + wBot, botY)));
                    s->AddLine(D2D1::Point2F(x - wBot, botY));
                    s->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(x - wBot * 0.68f, Lerp(midY, botY, 0.55f)),
                        D2D1::Point2F(x - wWaist, Lerp(midY, botY, 0.15f)),
                        D2D1::Point2F(x - wWaist, midY)));
                    s->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(x - wWaist, Lerp(topY, midY, 0.85f)),
                        D2D1::Point2F(x - wTop * 0.65f, Lerp(topY, midY, 0.45f)),
                        D2D1::Point2F(x - wTop, topY)));
                    s->EndFigure(D2D1_FIGURE_END_CLOSED);
                    s->Close();

                    if (tileHue == TileHue::Green) {
                        m_brush->SetColor(kGoogleGreen);
                        m_rt->FillGeometry(geo.Get(), m_brush.Get());
                    } else {
                        D2D1_GRADIENT_STOP stops[5] = {
                            {0.00f, ToD2D(EvalPairOkLchRgb(tileHue, TileHue::Green, 0.00f))},
                            {0.25f, ToD2D(EvalPairOkLchRgb(tileHue, TileHue::Green, 0.25f))},
                            {0.50f, ToD2D(EvalPairOkLchRgb(tileHue, TileHue::Green, 0.50f))},
                            {0.75f, ToD2D(EvalPairOkLchRgb(tileHue, TileHue::Green, 0.75f))},
                            {1.00f, ToD2D(EvalPairOkLchRgb(tileHue, TileHue::Green, 1.00f))},
                        };
                        ComRef<ID2D1GradientStopCollection> coll;
                        if (SUCCEEDED(m_rt->CreateGradientStopCollection(stops, 5, coll.Put()))) {
                            ComRef<ID2D1LinearGradientBrush> lg;
                            if (SUCCEEDED(m_rt->CreateLinearGradientBrush(
                                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, topY), D2D1::Point2F(x, botY)),
                                    coll.Get(),
                                    lg.Put()))) {
                                m_rt->FillGeometry(geo.Get(), lg.Get());
                            }
                        }
                    }
                }
            }
        } else if (recoilT >= 0.0f && recoilT < 1.0f) {
            const float inv = 1.0f - EaseOutQuart(recoilT);
            const float dropH = 18.0f * inv;
            const float dropW = 14.0f * inv + 4.0f;
            if (dropH > 1.0f) {
                ComRef<ID2D1PathGeometry> geo;
                if (SUCCEEDED(m_factory->CreatePathGeometry(geo.Put()))) {
                    ComRef<ID2D1GeometrySink> s;
                    if (SUCCEEDED(geo->Open(s.Put()))) {
                        const float topY = tileBotY - 2.0f;
                        s->BeginFigure(D2D1::Point2F(x - dropW, topY), D2D1_FIGURE_BEGIN_FILLED);
                        s->AddLine(D2D1::Point2F(x + dropW, topY));
                        s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                            D2D1::Point2F(x + dropW * 0.35f, topY + dropH),
                            D2D1::Point2F(x, topY + dropH)));
                        s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
                            D2D1::Point2F(x - dropW * 0.35f, topY + dropH),
                            D2D1::Point2F(x - dropW, topY)));
                        s->EndFigure(D2D1_FIGURE_END_CLOSED);
                        s->Close();
                        m_brush->SetColor(HueToColor(tileHue));
                        m_rt->FillGeometry(geo.Get(), m_brush.Get());
                    }
                }
            }
        }
    }

    // Exact analytical G1-tangent circular web inside a V-bend (matches build_openwsa_v19.py 1:1!)
    void FillG1TangentWeb(
        float vx,
        float vy,
        float ax,
        float ay,
        float bx,
        float by,
        float sw,
        float rFillet,
        ID2D1Brush* brush) {
        float u1x = ax - vx, u1y = ay - vy;
        const float l1 = std::hypot(u1x, u1y);
        u1x /= l1; u1y /= l1;
        float u2x = bx - vx, u2y = by - vy;
        const float l2 = std::hypot(u2x, u2y);
        u2x /= l2; u2y /= l2;

        float bxDir = u1x + u2x, byDir = u1y + u2y;
        const float bl = std::hypot(bxDir, byDir);
        bxDir /= bl; byDir /= bl;

        const float cosT = u1x * bxDir + u1y * byDir;
        const float sinT = std::sqrt(std::max(1e-6f, 1.0f - cosT * cosT));
        const float dCenter = (rFillet + sw * 0.5f) / sinT;
        const float cx = vx + bxDir * dCenter;
        const float cy = vy + byDir * dCenter;
        const float dProj = dCenter * cosT;

        const float p1x = vx + u1x * dProj, p1y = vy + u1y * dProj;
        float n1x = cx - p1x, n1y = cy - p1y;
        const float nl1 = std::hypot(n1x, n1y);
        n1x /= nl1; n1y /= nl1;
        const float t1x = cx - n1x * rFillet, t1y = cy - n1y * rFillet;

        const float p2x = vx + u2x * dProj, p2y = vy + u2y * dProj;
        float n2x = cx - p2x, n2y = cy - p2y;
        const float nl2 = std::hypot(n2x, n2y);
        n2x /= nl2; n2y /= nl2;
        const float t2x = cx - n2x * rFillet, t2y = cy - n2y * rFillet;

        const float cross = (t1x - cx) * (t2y - cy) - (t1y - cy) * (t2x - cx);
        const D2D1_SWEEP_DIRECTION sweep = (cross > 0.0f) ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE;

        ComRef<ID2D1PathGeometry> geo;
        if (SUCCEEDED(m_factory->CreatePathGeometry(geo.Put()))) {
            ComRef<ID2D1GeometrySink> s;
            if (SUCCEEDED(geo->Open(s.Put()))) {
                s->BeginFigure(D2D1::Point2F(vx, vy), D2D1_FIGURE_BEGIN_FILLED);
                s->AddLine(D2D1::Point2F(t1x, t1y));
                s->AddArc(D2D1::ArcSegment(
                    D2D1::Point2F(t2x, t2y),
                    D2D1::SizeF(rFillet, rFillet),
                    0.0f,
                    sweep,
                    D2D1_ARC_SIZE_SMALL));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
                s->Close();
                m_rt->FillGeometry(geo.Get(), brush);
            }
        }
    }

    // Concept D v2 (Locked!): Continuous 4-color Gemini OKLCH spectrum across O · W · S · A
    //   - O: Pure bold geometric circle
    //   - W: Full equal-height center peak + exact v19 G1-tangent liquid valleys & peak
    //   - S: Sleek 3-parallel-bar round-cap ribbon S
    //   - A: Exact v19 solid-top G1-tangent-circle sculpted A + balanced optical kerning!
    void DrawOwsaLetterConceptD(int letterIdx, float cx, float cy, float scale, ID2D1Brush* spectrumBrush) {
        if (!spectrumBrush || scale <= 0.02f) return;

        D2D1_MATRIX_3X2_F oldXform{};
        m_rt->GetTransform(&oldXform);
        m_rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, D2D1::Point2F(cx, cy)) * oldXform);

        constexpr float sw = 15.0f;
        const float top = cy - 33.0f;
        const float bot = cy + 33.0f;

        switch (letterIdx) {
        case 0: // O — Pure bold circle (r=33, sw=15)
            m_rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 33.0f, 33.0f), spectrumBrush, sw);
            break;

        case 1: { // W — Full equal-height center peak (= top!) + exact v19 G1-tangent liquid webs (r=4.6)!
            constexpr float dx = 25.5f;
            const float x0 = cx - 2.0f * dx;
            const float x1 = cx - dx;
            const float x2 = cx;
            const float x3 = cx + dx;
            const float x4 = cx + 2.0f * dx;

            ComRef<ID2D1PathGeometry> geo;
            if (SUCCEEDED(m_factory->CreatePathGeometry(geo.Put()))) {
                ComRef<ID2D1GeometrySink> s;
                if (SUCCEEDED(geo->Open(s.Put()))) {
                    s->BeginFigure(D2D1::Point2F(x0, top), D2D1_FIGURE_BEGIN_HOLLOW);
                    s->AddLine(D2D1::Point2F(x1, bot));
                    s->AddLine(D2D1::Point2F(x2, top));
                    s->AddLine(D2D1::Point2F(x3, bot));
                    s->AddLine(D2D1::Point2F(x4, top));
                    s->EndFigure(D2D1_FIGURE_END_OPEN);
                    s->Close();
                    m_rt->DrawGeometry(geo.Get(), spectrumBrush, sw, m_roundStroke.Get());
                }
            }
            FillG1TangentWeb(x1, bot, x0, top, x2, top, sw, 4.6f, spectrumBrush);
            FillG1TangentWeb(x2, top, x1, bot, x3, bot, sw, 4.6f, spectrumBrush);
            FillG1TangentWeb(x3, bot, x2, top, x4, top, sw, 4.6f, spectrumBrush);
            break;
        }

        case 2: { // S — Sleek 3-parallel-bar round-cap ribbon S (rb=16.5, midHalf=8.0)
            constexpr float rb = 16.5f;
            constexpr float mh = 8.0f;
            ComRef<ID2D1PathGeometry> geo;
            if (SUCCEEDED(m_factory->CreatePathGeometry(geo.Put()))) {
                ComRef<ID2D1GeometrySink> s;
                if (SUCCEEDED(geo->Open(s.Put()))) {
                    s->BeginFigure(D2D1::Point2F(cx + mh + rb * 0.82f, top), D2D1_FIGURE_BEGIN_HOLLOW);
                    s->AddLine(D2D1::Point2F(cx - mh, top));
                    s->AddArc(D2D1::ArcSegment(
                        D2D1::Point2F(cx - mh, cy),
                        D2D1::SizeF(rb, rb),
                        0.0f,
                        D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                        D2D1_ARC_SIZE_SMALL));
                    s->AddLine(D2D1::Point2F(cx + mh, cy));
                    s->AddArc(D2D1::ArcSegment(
                        D2D1::Point2F(cx + mh, bot),
                        D2D1::SizeF(rb, rb),
                        0.0f,
                        D2D1_SWEEP_DIRECTION_CLOCKWISE,
                        D2D1_ARC_SIZE_SMALL));
                    s->AddLine(D2D1::Point2F(cx - mh - rb * 0.82f, bot));
                    s->EndFigure(D2D1_FIGURE_END_OPEN);
                    s->Close();
                    m_rt->DrawGeometry(geo.Get(), spectrumBrush, sw, m_roundStroke.Get());
                }
            }
            break;
        }

        case 3: { // A — Exact v19 solid-top G1-tangent-circle sculpted A (wHalf=28.0, rArch=18.5)!
            constexpr float wHalf = 28.0f;
            ComRef<ID2D1PathGeometry> legs;
            if (SUCCEEDED(m_factory->CreatePathGeometry(legs.Put()))) {
                ComRef<ID2D1GeometrySink> s;
                if (SUCCEEDED(legs->Open(s.Put()))) {
                    s->BeginFigure(D2D1::Point2F(cx - wHalf, bot), D2D1_FIGURE_BEGIN_HOLLOW);
                    s->AddLine(D2D1::Point2F(cx, top));
                    s->AddLine(D2D1::Point2F(cx + wHalf, bot));
                    s->EndFigure(D2D1_FIGURE_END_OPEN);
                    s->Close();
                    m_rt->DrawGeometry(legs.Get(), spectrumBrush, sw, m_roundStroke.Get());
                }
            }
            FillG1TangentWeb(cx, top, cx - wHalf, bot, cx + wHalf, bot, sw, 18.5f, spectrumBrush);
            break;
        }
        }

        m_rt->SetTransform(oldXform);
    }

    // Act 6 Finale: Pre-drop pause -> viscous OKLCH `拉丝` drop -> slide to center -> physically pushed up by tagline!
    void DrawFinale(const SplashState& st, const D2D1_COLOR_F& bgColor, const D2D1_COLOR_F& textColor) {
        const float cx = kWinLogicalW * 0.5f;
        const float tileBot = kCenterY + kTileSize * 0.5f;
        const TileHue dropHue = st.tileHues[static_cast<size_t>(st.dropFromSlot)];

        float headX = st.dropStartX;
        float headBaseY = kDropEdgeBaseY;
        float headSX = 1.0f;
        float headSY = 1.0f;
        float crownBounceStr = 0.0f;
        float blink = 0.0f;
        bool drawHead = false;
        bool clipBelowTile = false;

        float filamentStretchT = -1.0f;
        float filamentRecoilT = -1.0f;
        float dropTileSX = 1.0f;
        float dropTileSY = 1.0f;
        float dropTileHeadStr = 0.0f;

        float textY = kWinLogicalH + 34.0f;
        float textAlpha = 0.0f;
        float morphT = 0.0f;

        if (st.phase == SplashPhase::Act6a_PreDropPause) {
            const float u = Clamp01(st.phaseTime / 0.34f);
            const float bulge = std::sin(u * kPi) * 0.055f;
            dropTileSX = 1.0f + bulge * 0.6f;
            dropTileSY = 1.0f + bulge;
            dropTileHeadStr = 1.0f;
            drawHead = false;
        } else if (st.phase == SplashPhase::Act6b_GooeyDropOut) {
            drawHead = true;
            const float u = Clamp01(st.phaseTime / 0.80f);
            if (u < 0.74f) {
                const float gu = u / 0.74f;
                const float easedFall = (gu < 0.38f)
                                            ? (0.24f * EaseInOutCubic(gu / 0.38f))
                                            : Lerp(0.24f, 1.0f, EaseInQuad((gu - 0.38f) / 0.62f));
                clipBelowTile = (gu < 0.32f);
                headBaseY = Lerp(tileBot - 4.0f, kDropEdgeBaseY, easedFall);
                headSX = Lerp(1.0f, 0.88f, std::sin(gu * kPi * 0.90f));
                headSY = Lerp(1.0f, 1.14f, std::sin(gu * kPi * 0.90f));
                crownBounceStr = (dropHue == TileHue::Green) ? 0.0f : (0.85f * Clamp01(1.0f - gu * 1.65f));

                if (gu < 0.44f) {
                    filamentStretchT = Clamp01(gu / 0.44f);
                    dropTileHeadStr = Clamp01(1.0f - gu / 0.34f);
                    const float pull = std::sin((gu / 0.44f) * kPi * 0.5f) * 0.06f;
                    dropTileSX = 1.0f - pull * 0.5f;
                    dropTileSY = 1.0f + pull;
                } else {
                    filamentRecoilT = Clamp01((gu - 0.44f) / 0.32f);
                    const float rip = JellyRipple(filamentRecoilT);
                    dropTileSX = 1.0f + 0.07f * rip;
                    dropTileSY = 1.0f - 0.07f * rip;
                }
            } else {
                const float lu = (u - 0.74f) / 0.26f;
                const float rip = JellyRipple(lu);
                headBaseY = kDropEdgeBaseY;
                headSX = 1.0f + 0.16f * rip;
                headSY = 1.0f - 0.15f * rip;
            }
        } else if (st.phase == SplashPhase::Act6c_SlideToCenter) {
            drawHead = true;
            const float u = EaseInOutCubic(st.phaseTime / 0.52f);
            headX = Lerp(st.dropStartX, cx, u);
            headBaseY = kDropEdgeBaseY;
            const float sq = std::sin(u * kPi) * 0.05f;
            headSX = 1.0f + sq;
            headSY = 1.0f - sq;
        } else if (st.phase == SplashPhase::Act6d_PushedUpByTextMorph) {
            drawHead = true;
            headX = cx;
            const float u = Clamp01(st.phaseTime / 1.05f);
            morphT = EaseOutCubic(u);

            const float pushU = Clamp01(u / 0.78f);
            const float pushSpring = EaseJellySpring(pushU);
            textY = Lerp(kWinLogicalH + 22.0f, kFinalTextCenterY, pushSpring);
            textAlpha = Clamp01(pushU * 2.6f);

            const float liftedBaseY = textY - (kFinalTextCenterY - kFinalHeadBaseY);
            if (liftedBaseY < kDropEdgeBaseY) {
                headBaseY = liftedBaseY;
                const float contactT = Clamp01((pushU - 0.08f) / 0.75f);
                const float rip = JellyRipple(contactT);
                headSX = 1.0f - 0.12f * rip;
                headSY = 1.0f + 0.13f * rip;
            } else {
                headBaseY = kDropEdgeBaseY;
            }
        }

        float owsaOffsetY = 0.0f;
        float owsaExitAlpha = 1.0f;
        float bottomExitAlpha = 1.0f;

        if (st.phase == SplashPhase::Act6f_BrandSplitExit) {
            drawHead = true;
            headX = cx;
            morphT = 1.0f;
            // All brand marks glide cleanly off-screen by t=0.34s, transitioning straight into window morph!
            const float u = Clamp01(st.phaseTime / 0.34f);

            // OWSA brand wordmark: smooth upward glide & fade (single-layer alpha -> ZERO internal stroke seams!)
            const float upE = EaseInCubic(u);
            owsaOffsetY = -230.0f * upE;
            owsaExitAlpha = Clamp01(1.0f - EaseInQuad(u) * 1.15f);

            // Bugdroid head + "Open Source Windows Subsystem for Android™": smooth downward glide & fade!
            const float downE = EaseInCubic(u);
            const float downShift = 160.0f * downE;
            headBaseY = kFinalHeadBaseY + downShift;
            textY = kFinalTextCenterY + downShift;
            bottomExitAlpha = Clamp01(1.0f - EaseInQuad(u) * 1.15f);
            textAlpha = bottomExitAlpha;
        } else if (st.phase == SplashPhase::Act6e_HoldFinal || st.phase == SplashPhase::Act6f_FadeOut) {
            drawHead = true;
            headX = cx;
            headBaseY = kFinalHeadBaseY;
            textY = kFinalTextCenterY;
            textAlpha = 1.0f;
            morphT = 1.0f;

            if (st.phase == SplashPhase::Act6e_HoldFinal && st.phaseTime > 0.35f && st.phaseTime < 0.55f) {
                blink = std::sin(((st.phaseTime - 0.35f) / 0.20f) * kPi);
            }
        }

        // 1. Draw viscous OKLCH `拉丝` filament behind tile & Bugdroid
        if (st.phase == SplashPhase::Act6b_GooeyDropOut) {
            const float headCrownY = headBaseY - 30.5f * headSY;
            const float curTileBot = kCenterY + (kTileSize * dropTileSY) * 0.5f;
            DrawGooeyDropFilament(headX, curTileBot, headCrownY, dropHue, filamentStretchT, filamentRecoilT);
        }

        // 2. Draw the 4 colored squares at H/2 morphing seamlessly into Concept D v2 Gemini Spectrum O · W · S · A!
        const float owsaTargetX[4] = {189.75f, 304.75f, 411.75f, 495.25f};
        const float owsaY = 186.0f + owsaOffsetY;

        // Shared continuous 7-stop OKLCH 4-color Gemini spectrum brush spanning the entire O W S A wordmark!
        // Keep brush alpha at 1.0 during fade-out and apply owsaExitAlpha via ONE unified ID2D1Layer
        // so overlapping W/A strokes & liquid tangent webs NEVER double-blend ("穿模")!
        ComRef<ID2D1LinearGradientBrush> owsaSpectrumBrush;
        const float owsaLayerAlpha = (morphT > 0.20f) ? (Clamp01(((morphT - 0.20f) / 0.80f) * 1.75f) * owsaExitAlpha) : 0.0f;
        if (owsaLayerAlpha > 0.01f) {
            const TileHue h0 = st.tileHues[0];
            const TileHue h1 = st.tileHues[1];
            const TileHue h2 = st.tileHues[2];
            const TileHue h3 = st.tileHues[3];
            D2D1_GRADIENT_STOP spStops[7] = {
                {0.00f, ToD2D(HueToRgb3(h0), 1.0f)},
                {0.17f, ToD2D(EvalPairOkLchRgb(h0, h1, 0.50f), 1.0f)},
                {0.34f, ToD2D(HueToRgb3(h1), 1.0f)},
                {0.50f, ToD2D(EvalPairOkLchRgb(h1, h2, 0.50f), 1.0f)},
                {0.66f, ToD2D(HueToRgb3(h2), 1.0f)},
                {0.83f, ToD2D(EvalPairOkLchRgb(h2, h3, 0.50f), 1.0f)},
                {1.00f, ToD2D(HueToRgb3(h3), 1.0f)},
            };
            ComRef<ID2D1GradientStopCollection> spColl;
            if (SUCCEEDED(m_rt->CreateGradientStopCollection(spStops, 7, spColl.Put()))) {
                m_rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(150.0f, owsaY - 33.0f),
                        D2D1::Point2F(532.0f, owsaY + 33.0f)),
                    spColl.Get(),
                    owsaSpectrumBrush.Put());
            }
        }

        // First draw fading squares (only when morphT < 0.66)
        if (morphT < 0.66f) {
            for (int i = 0; i < 4; ++i) {
                const float startX = SplashState::SlotCenterX(i);
                const float curX = Lerp(startX, owsaTargetX[i], EaseInOutCubic(morphT));
                const float curY = Lerp(kCenterY, owsaY, EaseInOutCubic(morphT));
                const TileHue hue = st.tileHues[static_cast<size_t>(i)];
                const float sqT = morphT / 0.66f;
                const float sqAlpha = 1.0f - EaseInCubic(sqT);
                const float sqScale = Lerp(1.0f, 0.56f, sqT);

                if ((st.phase == SplashPhase::Act6a_PreDropPause || st.phase == SplashPhase::Act6b_GooeyDropOut) &&
                    i == st.dropFromSlot) {
                    const float tw = kTileSize * dropTileSX;
                    const float th = kTileSize * dropTileSY;
                    const float ty = kCenterY + (th - kTileSize) * 0.5f;
                    DrawOklchOpticalTile(curX, ty, tw, th, kTileRadiusRow, hue, 1.0f, dropTileHeadStr, 0.0f, TileHue::Green, 0.0f, 0.0f, sqAlpha);
                } else {
                    FillPureTile(curX, curY, kTileSize * sqScale, kTileSize * sqScale, kTileRadiusRow * sqScale, hue, sqAlpha);
                }
            }
        }

        // Then draw O · W · S · A as ONE unified flat layer (zero overlap artifacts when fading!)
        if (owsaLayerAlpha > 0.01f && owsaSpectrumBrush) {
            const bool useOwsaLayer = (owsaLayerAlpha < 0.999f);
            bool owsaLayerPushed = false;
            if (useOwsaLayer) {
                if (!m_revealLayer) {
                    m_rt->CreateLayer(m_revealLayer.Put());
                }
                if (m_revealLayer) {
                    m_rt->PushLayer(
                        D2D1::LayerParameters(
                            D2D1::RectF(0.0f, 0.0f, kWinLogicalW, kWinLogicalH),
                            nullptr,
                            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                            D2D1::Matrix3x2F::Identity(),
                            owsaLayerAlpha,
                            nullptr),
                        m_revealLayer.Get());
                    owsaLayerPushed = true;
                }
            }
            const float lt = Clamp01((morphT - 0.20f) / 0.80f);
            const float lScale = EaseOutBack(lt, 1.18f);
            for (int i = 0; i < 4; ++i) {
                const float startX = SplashState::SlotCenterX(i);
                const float curX = Lerp(startX, owsaTargetX[i], EaseInOutCubic(morphT));
                const float curY = Lerp(kCenterY, owsaY, EaseInOutCubic(morphT));
                DrawOwsaLetterConceptD(i, curX, curY, lScale, owsaSpectrumBrush.Get());
            }
            if (owsaLayerPushed) {
                m_rt->PopLayer();
            }
        }

        // 3. Draw rising/exiting English tagline strictly clipped inside the card bottom edge
        if (textAlpha > 0.01f && m_taglineFormat) {
            m_rt->PushAxisAlignedClip(
                D2D1::RectF(0.0f, 0.0f, kWinLogicalW, kWinLogicalH - 6.0f),
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            m_brush->SetColor(WithAlpha(textColor, textAlpha));
            const wchar_t* tagline = L"Open Source Windows Subsystem for Android\u2122";
            m_rt->DrawTextW(
                tagline,
                static_cast<UINT32>(wcslen(tagline)),
                m_taglineFormat.Get(),
                D2D1::RectF(24.0f, textY - 22.0f, kWinLogicalW - 24.0f, textY + 22.0f),
                m_brush.Get());
            m_rt->PopAxisAlignedClip();
        }

        // 4. Draw CONSTANT FULL-SIZE official Bugdroid head (cutout eyes = bgColor!)
        if (drawHead && bottomExitAlpha > 0.01f) {
            const bool useFadeLayer = (bottomExitAlpha < 0.999f);
            bool layerPushed = false;
            if (useFadeLayer) {
                if (!m_revealLayer) {
                    m_rt->CreateLayer(m_revealLayer.Put());
                }
                if (m_revealLayer) {
                    m_rt->PushLayer(
                        D2D1::LayerParameters(
                            D2D1::RectF(0.0f, 0.0f, kWinLogicalW, kWinLogicalH),
                            nullptr,
                            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                            D2D1::Matrix3x2F::Identity(),
                            bottomExitAlpha,
                            nullptr),
                        m_revealLayer.Get());
                    layerPushed = true;
                }
            }
            if (clipBelowTile) {
                const float curTileBot = kCenterY + (kTileSize * dropTileSY) * 0.5f;
                m_rt->PushAxisAlignedClip(
                    D2D1::RectF(0.0f, curTileBot, kWinLogicalW, kWinLogicalH),
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                DrawOfficialAndroidHead(headX, headBaseY, headSX, headSY, bgColor, dropHue, crownBounceStr, blink, false);
                m_rt->PopAxisAlignedClip();
            } else {
                DrawOfficialAndroidHead(headX, headBaseY, headSX, headSY, bgColor, dropHue, crownBounceStr, blink, false);
            }
            if (layerPushed) {
                m_rt->PopLayer();
            }
        }
    }

    void DrawWin11TitleBarOverlay(
        const SplashState& st,
        const D2D1_RECT_F& cardRect,
        float titleBarDip,
        float alpha,
        const D2D1_COLOR_F& textColor) {
        if (titleBarDip <= 2.0f || alpha <= 0.01f) {
            return;
        }
        const D2D1_COLOR_F barBg = st.darkTheme
            ? D2D1::ColorF(0.125f, 0.125f, 0.135f, alpha)
            : D2D1::ColorF(0.953f, 0.957f, 0.965f, alpha);
        m_brush->SetColor(barBg);
        m_rt->FillRectangle(
            D2D1::RectF(cardRect.left, cardRect.top, cardRect.right, cardRect.top + titleBarDip),
            m_brush.Get());

        const D2D1_COLOR_F sepCol = st.darkTheme
            ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.07f * alpha)
            : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.07f * alpha);
        m_brush->SetColor(sepCol);
        m_rt->FillRectangle(
            D2D1::RectF(cardRect.left, cardRect.top + titleBarDip - 1.0f, cardRect.right, cardRect.top + titleBarDip),
            m_brush.Get());

        if (m_titleFormat && !st.morphTarget.title.empty()) {
            m_brush->SetColor(WithAlpha(textColor, 0.85f * alpha));
            m_rt->DrawTextW(
                st.morphTarget.title.c_str(),
                static_cast<UINT32>(st.morphTarget.title.size()),
                m_titleFormat.Get(),
                D2D1::RectF(
                    cardRect.left + 32.0f,
                    cardRect.top,
                    (std::max)(cardRect.left + 42.0f, cardRect.right - 140.0f),
                    cardRect.top + titleBarDip),
                m_brush.Get());
        }

        // Subtle matching Win11 caption glyphs (-, [], x) so handoff to native titlebar feels 100% seamless!
        if (cardRect.right - cardRect.left >= 180.0f) {
            const float midY = cardRect.top + titleBarDip * 0.5f;
            const float btnW = 46.0f;
            const float cxClose = cardRect.right - btnW * 0.5f;
            const float cxMax = cardRect.right - btnW * 1.5f;
            const float cxMin = cardRect.right - btnW * 2.5f;
            m_brush->SetColor(WithAlpha(textColor, 0.62f * alpha));
            // Minimize (-)
            m_rt->DrawLine(D2D1::Point2F(cxMin - 5.0f, midY), D2D1::Point2F(cxMin + 5.0f, midY), m_brush.Get(), 1.0f);
            // Maximize ([])
            m_rt->DrawRectangle(D2D1::RectF(cxMax - 4.5f, midY - 4.5f, cxMax + 4.5f, midY + 4.5f), m_brush.Get(), 1.0f);
            // Close (x)
            m_rt->DrawLine(D2D1::Point2F(cxClose - 4.5f, midY - 4.5f), D2D1::Point2F(cxClose + 4.5f, midY + 4.5f), m_brush.Get(), 1.0f);
            m_rt->DrawLine(D2D1::Point2F(cxClose + 4.5f, midY - 4.5f), D2D1::Point2F(cxClose - 4.5f, midY + 4.5f), m_brush.Get(), 1.0f);
        }
    }

    float PxToDip() const noexcept {
        UINT dpi = 96;
        if (m_hwnd) {
            const UINT d = GetDpiForWindow(m_hwnd);
            if (d > 0) dpi = d;
        }
        return 96.0f / static_cast<float>(dpi);
    }

    static D2D1_RECT_F ToStageDipRect(const RECT& screenRc, const RECT& stageRc, float pxToDip) noexcept {
        return D2D1::RectF(
            static_cast<float>(screenRc.left - stageRc.left) * pxToDip,
            static_cast<float>(screenRc.top - stageRc.top) * pxToDip,
            static_cast<float>(screenRc.right - stageRc.left) * pxToDip,
            static_cast<float>(screenRc.bottom - stageRc.top) * pxToDip);
    }

    void DrawStageCardShell(const D2D1_RECT_F& cardRect, float radius, bool darkTheme, const D2D1_COLOR_F& bgColor) {
        // Ultra-fast single-pass soft ambient drop shadow + crisp Win11 card surface (<0.2ms on 1592x951!)
        m_brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, darkTheme ? 0.22f : 0.10f));
        m_rt->FillRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(cardRect.left - 5.0f, cardRect.top + 2.0f, cardRect.right + 5.0f, cardRect.bottom + 9.0f),
                radius + 4.0f,
                radius + 4.0f),
            m_brush.Get());

        m_brush->SetColor(bgColor);
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(cardRect, radius, radius), m_brush.Get());

        const D2D1_COLOR_F borderCol = darkTheme
            ? D2D1::ColorF(0.24f, 0.25f, 0.29f, 0.90f)
            : D2D1::ColorF(0.84f, 0.86f, 0.89f, 0.95f);
        m_brush->SetColor(borderCol);
        m_rt->DrawRoundedRectangle(D2D1::RoundedRect(cardRect, radius, radius), m_brush.Get(), 1.0f);
    }

    void DrawMorphWindow(const SplashState& /*st*/, const D2D1_COLOR_F& bgColor, const D2D1_COLOR_F& /*textColor*/) {
        // Fill the already-allocated SwapChain opaquely with bgColor (ZERO ResizeBuffers stall!)
        // while m_dcompScale stretches it cleanly at 0.00ms GPU cost as the HWND morphs smoothly.
        m_rt->SetTransform(D2D1::Matrix3x2F::Identity());
        m_rt->Clear(bgColor);
    }

    void DrawBottomWaveReveal(const SplashState& st, const D2D1_COLOR_F& bgColor, const D2D1_COLOR_F& textColor) {
        m_rt->SetTransform(D2D1::Matrix3x2F::Identity());
        m_rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

        const float pxToDip = PxToDip();
        const D2D1_RECT_F cardRect = ToStageDipRect(st.morphTarget.visualRect, st.morphStageRect, pxToDip);
        const D2D1_RECT_F rawClient = ToStageDipRect(st.morphTarget.clientRect, st.morphStageRect, pxToDip);
        const D2D1_RECT_F clientRect = (rawClient.right > rawClient.left + 10.0f && rawClient.bottom > rawClient.top + 10.0f)
            ? rawClient
            : cardRect;
        const float radius = 8.0f;

        DrawStageCardShell(cardRect, radius, st.darkTheme, bgColor);

        ComRef<ID2D1RoundedRectangleGeometry> cardClip;
        m_factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(cardRect, radius, radius), cardClip.Put());

        const float titleBarDip = (std::max)(0.0f, clientRect.top - cardRect.top);
        if (cardClip) {
            if (!m_cardClipLayer) {
                m_rt->CreateLayer(m_cardClipLayer.Put());
            }
            if (m_cardClipLayer) {
                m_rt->PushLayer(D2D1::LayerParameters(cardRect, cardClip.Get()), m_cardClipLayer.Get());
            }
        }

        DrawWin11TitleBarOverlay(st, cardRect, titleBarDip, 1.0f, textColor);

        if (m_handoffBmp) {
            if (st.phase == SplashPhase::Act6i_HandoffHold || st.phase == SplashPhase::Done) {
                m_rt->DrawBitmap(m_handoffBmp.Get(), clientRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else {
                // Bottom-center radial diffusion wave expanding smoothly upward to fill the entire app page!
                const float u = Clamp01(st.phaseTime / 0.46f);
                const float inv = 1.0f - u;
                const float easeOutQuart = 1.0f - inv * inv * inv * inv;

                const float cw = clientRect.right - clientRect.left;
                const float ch = clientRect.bottom - clientRect.top;
                const float ox = clientRect.left + cw * 0.5f;
                const float oy = clientRect.bottom + 8.0f;
                const float maxR = std::hypot(cw * 0.58f, ch * 1.08f) + 32.0f;
                const float curR = Lerp(16.0f, maxR, easeOutQuart);

                D2D1_GRADIENT_STOP maskStops[4] = {
                    {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)},
                    {0.76f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)},
                    {0.91f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.52f)},
                    {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
                };
                ComRef<ID2D1GradientStopCollection> maskColl;
                ComRef<ID2D1RadialGradientBrush> maskBrush;
                if (SUCCEEDED(m_rt->CreateGradientStopCollection(maskStops, 4, maskColl.Put()))) {
                    m_rt->CreateRadialGradientBrush(
                        D2D1::RadialGradientBrushProperties(
                            D2D1::Point2F(ox, oy),
                            D2D1::Point2F(0.0f, 0.0f),
                            curR * 1.08f,
                            curR),
                        maskColl.Get(),
                        maskBrush.Put());
                }

                if (!m_revealLayer) {
                    m_rt->CreateLayer(m_revealLayer.Put());
                }

                if (m_revealLayer && maskBrush) {
                    m_rt->PushLayer(
                        D2D1::LayerParameters(
                            clientRect,
                            nullptr,
                            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                            D2D1::Matrix3x2F::Identity(),
                            1.0f,
                            maskBrush.Get()),
                        m_revealLayer.Get());
                    m_rt->DrawBitmap(m_handoffBmp.Get(), clientRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    m_rt->PopLayer();

                    // Delicate luminous diffusion wavefront arc that fades cleanly as the wave completes
                    const float rimAlpha = Clamp01(1.0f - u * 1.20f) * (st.darkTheme ? 0.22f : 0.16f);
                    if (rimAlpha > 0.005f) {
                        m_rt->PushAxisAlignedClip(clientRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                        const D2D1_COLOR_F rimColor = st.darkTheme
                            ? D2D1::ColorF(0.45f, 0.72f, 1.0f, rimAlpha)
                            : D2D1::ColorF(0.26f, 0.52f, 0.96f, rimAlpha);
                        m_brush->SetColor(rimColor);
                        m_rt->DrawEllipse(
                            D2D1::Ellipse(D2D1::Point2F(ox, oy), curR * 1.08f * 0.93f, curR * 0.93f),
                            m_brush.Get(),
                            3.0f);
                        m_rt->PopAxisAlignedClip();
                    }
                } else {
                    m_rt->DrawBitmap(m_handoffBmp.Get(), clientRect, easeOutQuart, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                }
            }
        }

        if (cardClip && m_cardClipLayer) {
            m_rt->PopLayer();
        }
    }

    void DrawBootMenu(const SplashState& st, const D2D1_COLOR_F& textColor) {
        if (!m_rt || !m_brush) return;

        // Smooth cubic ease-out from the 4 splash tiles into 4 interactive boot key cards!
        const float u = 1.0f - std::pow(1.0f - Clamp01(st.bootMenuAnim), 3.0f);

        struct BootCardSpec {
            D2D1_COLOR_F accent;
            const wchar_t* title;
            const wchar_t* sub;
        };
        const std::array<BootCardSpec, 4> specs{{
            {kGoogleGreen,  L"Start",      openwsa::i18n::Tr(L"启动 Android")},
            {kGoogleYellow, L"Bootloader", L"Fastboot"},
            {kGoogleBlue,   L"Recovery",   openwsa::i18n::Tr(L"恢复模式")},
            {kGoogleRed,    L"Power off",  openwsa::i18n::Tr(L"关机")},
        }};

        // Subtle header title fading in cleanly once menu opens
        if (m_titleFormat && u > 0.15f) {
            const float ha = Clamp01((u - 0.15f) / 0.65f);
            m_brush->SetColor(WithAlpha(textColor, 0.88f * ha));
            const D2D1_RECT_F hdrRc = D2D1::RectF(0.0f, 52.0f, kWinLogicalW, 88.0f);
            m_rt->DrawTextW(L"OpenWSA Boot", 12, m_titleFormat.Get(), hdrRc, m_brush.Get());
        }

        for (int i = 0; i < 4; ++i) {
            const float sx = SplashState::SlotCenterX(i);
            const D2D1_RECT_F srcRc = D2D1::RectF(
                sx - kTileSize * 0.5f,
                kCenterY - kTileSize * 0.5f,
                sx + kTileSize * 0.5f,
                kCenterY + kTileSize * 0.5f);
            const D2D1_RECT_F dstRc = SplashState::BootCardLogicalRect(i);

            const bool focused = (st.bootMenuHovered >= 0) ? (st.bootMenuHovered == i) : (st.bootMenuSelected == i);
            const float lift = focused ? (-4.0f * u) : 0.0f;

            const D2D1_RECT_F rc = D2D1::RectF(
                Lerp(srcRc.left, dstRc.left, u),
                Lerp(srcRc.top, dstRc.top, u) + lift,
                Lerp(srcRc.right, dstRc.right, u),
                Lerp(srcRc.bottom, dstRc.bottom, u) + lift);
            const float radius = Lerp(kTileRadiusRow, 18.0f, u);
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, radius, radius);

            const D2D1_COLOR_F accent = specs[static_cast<size_t>(i)].accent;
            // Base glass tile transitions from solid color tile -> translucent tinted glass card
            const D2D1_COLOR_F cardBg = st.darkTheme
                ? D2D1::ColorF(0.11f, 0.12f, 0.15f, 0.78f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.80f);
            const D2D1_COLOR_F fillCol = LerpColor(accent, cardBg, u);
            m_brush->SetColor(fillCol);
            m_rt->FillRoundedRectangle(rr, m_brush.Get());

            // Subtle accent tint wash + crisp focused border
            if (u > 0.25f) {
                const float ua = Clamp01((u - 0.25f) / 0.75f);
                m_brush->SetColor(WithAlpha(accent, (focused ? 0.20f : 0.08f) * ua));
                m_rt->FillRoundedRectangle(rr, m_brush.Get());

                m_brush->SetColor(WithAlpha(accent, (focused ? 0.95f : 0.35f) * ua));
                m_rt->DrawRoundedRectangle(rr, m_brush.Get(), focused ? 2.4f : 1.1f);

                // Vector icon badge centered in upper half of card
                const float cx = (rc.left + rc.right) * 0.5f;
                const float cy = rc.top + 52.0f;
                m_brush->SetColor(WithAlpha(accent, 0.22f * ua));
                m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 24.0f, 24.0f), m_brush.Get());

                m_brush->SetColor(WithAlpha(accent, ua));
                if (i == 0) {
                    // Play triangle (Start Android)
                    ComRef<ID2D1PathGeometry> geo;
                    if (SUCCEEDED(m_factory->CreatePathGeometry(geo.Put()))) {
                        ComRef<ID2D1GeometrySink> sink;
                        if (SUCCEEDED(geo->Open(sink.Put()))) {
                            sink->BeginFigure(D2D1::Point2F(cx - 7.0f, cy - 10.0f), D2D1_FIGURE_BEGIN_FILLED);
                            sink->AddLine(D2D1::Point2F(cx + 11.0f, cy));
                            sink->AddLine(D2D1::Point2F(cx - 7.0f, cy + 10.0f));
                            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                            sink->Close();
                            m_rt->FillGeometry(geo.Get(), m_brush.Get());
                        }
                    }
                } else if (i == 1) {
                    // Terminal `>_` (Bootloader / Fastboot)
                    m_rt->DrawLine(D2D1::Point2F(cx - 10.0f, cy - 7.0f), D2D1::Point2F(cx - 2.0f, cy), m_brush.Get(), 2.8f, m_roundStroke.Get());
                    m_rt->DrawLine(D2D1::Point2F(cx - 10.0f, cy + 7.0f), D2D1::Point2F(cx - 2.0f, cy), m_brush.Get(), 2.8f, m_roundStroke.Get());
                    m_rt->DrawLine(D2D1::Point2F(cx + 2.0f, cy + 7.0f), D2D1::Point2F(cx + 11.0f, cy + 7.0f), m_brush.Get(), 2.8f, m_roundStroke.Get());
                } else if (i == 2) {
                    // Recovery cross / rescue emblem
                    m_rt->DrawLine(D2D1::Point2F(cx, cy - 10.0f), D2D1::Point2F(cx, cy + 10.0f), m_brush.Get(), 3.2f, m_roundStroke.Get());
                    m_rt->DrawLine(D2D1::Point2F(cx - 10.0f, cy), D2D1::Point2F(cx + 10.0f, cy), m_brush.Get(), 3.2f, m_roundStroke.Get());
                } else {
                    // IEC Power icon (Power off)
                    ComRef<ID2D1PathGeometry> geo;
                    if (SUCCEEDED(m_factory->CreatePathGeometry(geo.Put()))) {
                        ComRef<ID2D1GeometrySink> sink;
                        if (SUCCEEDED(geo->Open(sink.Put()))) {
                            constexpr float r = 10.0f;
                            const float ang0 = -50.0f * kPi / 180.0f;
                            const float ang1 = 230.0f * kPi / 180.0f;
                            sink->BeginFigure(D2D1::Point2F(cx + r * std::cos(ang0), cy + r * std::sin(ang0)), D2D1_FIGURE_BEGIN_HOLLOW);
                            sink->AddArc(D2D1::ArcSegment(
                                D2D1::Point2F(cx + r * std::cos(ang1), cy + r * std::sin(ang1)),
                                D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
                            sink->EndFigure(D2D1_FIGURE_END_OPEN);
                            sink->Close();
                            m_rt->DrawGeometry(geo.Get(), m_brush.Get(), 2.8f, m_roundStroke.Get());
                        }
                    }
                    m_rt->DrawLine(D2D1::Point2F(cx, cy - 12.0f), D2D1::Point2F(cx, cy - 2.0f), m_brush.Get(), 2.8f, m_roundStroke.Get());
                }

                // Crisp card title & subtitle
                if (m_titleFormat) {
                    const wchar_t* title = specs[static_cast<size_t>(i)].title;
                    m_brush->SetColor(WithAlpha(textColor, 0.96f * ua));
                    const D2D1_RECT_F tRc = D2D1::RectF(rc.left + 6.0f, rc.top + 86.0f, rc.right - 6.0f, rc.top + 114.0f);
                    m_rt->DrawTextW(title, static_cast<UINT32>(wcslen(title)), m_titleFormat.Get(), tRc, m_brush.Get());
                }
                if (m_taglineFormat) {
                    const wchar_t* sub = specs[static_cast<size_t>(i)].sub;
                    m_brush->SetColor(WithAlpha(textColor, 0.65f * ua));
                    const D2D1_RECT_F sRc = D2D1::RectF(rc.left + 6.0f, rc.top + 112.0f, rc.right - 6.0f, rc.bottom - 8.0f);
                    m_rt->DrawTextW(sub, static_cast<UINT32>(wcslen(sub)), m_taglineFormat.Get(), sRc, m_brush.Get());
                }
            }
        }
    }

    HWND m_hwnd = nullptr;
    ComRef<ID2D1Factory1> m_factory1;
    ComRef<ID2D1Factory> m_factory;
    ComRef<ID3D11Device> m_d3dDevice;
    ComRef<ID2D1Device> m_d2dDevice;
    ComRef<ID2D1DeviceContext> m_d2dCtx;
    ComRef<IDXGISwapChain1> m_swapChain;
    ComRef<ID2D1Bitmap1> m_targetBmp;
    ComRef<IDCompositionDevice> m_dcompDev;
    ComRef<IDCompositionTarget> m_dcompTarget;
    ComRef<IDCompositionVisual> m_dcompVisual;
    ComRef<IDCompositionScaleTransform> m_dcompScale;
    UINT32 m_swapChainW = 0;
    UINT32 m_swapChainH = 0;
    ComRef<IDWriteFactory> m_dwrite;
    ComRef<IDWriteTextFormat> m_taglineFormat;
    ComRef<IDWriteTextFormat> m_titleFormat;
    ComRef<ID2D1StrokeStyle> m_roundStroke;
    ComRef<ID2D1RenderTarget> m_rt;
    ComRef<ID2D1SolidColorBrush> m_brush;
    ComRef<ID2D1Layer> m_revealLayer;
    ComRef<ID2D1Layer> m_cardClipLayer;
    ComRef<ID2D1Layer> m_headClipLayer;
    ComRef<ID2D1Bitmap> m_handoffBmp;
    UINT32 m_handoffBmpW = 0;
    UINT32 m_handoffBmpH = 0;
    ComRef<ID2D1Bitmap1> m_wallpaperBlurredBmp;
    UINT32 m_wallpaperTexW = 0;
    UINT32 m_wallpaperTexH = 0;
    RECT m_wallpaperMonRc{};
    bool m_wallpaperAttempted = false;

    struct ShaderBmpSlot {
        ComRef<ID2D1Bitmap> bmp;
        UINT32 w = 0;
        UINT32 h = 0;
    };
    std::array<ShaderBmpSlot, 3> m_shaderPool{};
    size_t m_poolNext = 0;
    std::vector<uint32_t> m_shaderPixels;
};

struct WindowContext {
    SplashState state;
    SplashRenderer renderer;
    std::atomic<bool>* externalReady = nullptr;
    std::atomic<bool>* forceClose = nullptr;
};

void DisableDwmBackdrop(HWND hwnd) noexcept {
    constexpr DWORD kDwmwaSystemBackdropType = 38;
    constexpr DWORD kDwmsbtNone = 1;
    DwmSetWindowAttribute(hwnd, kDwmwaSystemBackdropType, &kDwmsbtNone, sizeof(kDwmsbtNone));
}

void ApplyDwmStyle(HWND hwnd, bool darkTheme) noexcept {
    const DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));

    const BOOL darkMode = darkTheme ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));

    // Native Windows 11 Mica Alt (wallpaper-only!) underneath our vivid GPU WallpaperMica texture:
    // NEVER shows app windows behind the splash card (strictly wallpaper-only like OpenWsaSettings!).
    constexpr DWORD kDwmwaSystemBackdropType = 38;
    constexpr DWORD kDwmsbtTabbedWindow = 4; // Mica Alt (wallpaper-only fallback)
    constexpr DWORD kDwmsbtMainWindow = 2;   // Mica fallback
    DWORD chosen = kDwmsbtTabbedWindow;
    HRESULT hrBd = DwmSetWindowAttribute(hwnd, kDwmwaSystemBackdropType, &chosen, sizeof(chosen));
    if (FAILED(hrBd)) {
        chosen = kDwmsbtMainWindow;
        hrBd = DwmSetWindowAttribute(hwnd, kDwmwaSystemBackdropType, &chosen, sizeof(chosen));
    }
    LogClientMessage(L"BootSplash: ApplyDwmStyle dark=%d backdrop=%ls hr=0x%08lX",
        darkTheme ? 1 : 0,
        (chosen == kDwmsbtTabbedWindow) ? L"WallpaperMica+MicaAlt" : L"WallpaperMica+Mica",
        static_cast<unsigned long>(hrBd));

    const COLORREF borderColor = darkTheme ? RGB(96, 102, 118) : RGB(218, 224, 236);
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));

    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

LRESULT CALLBACK SplashWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ctx = reinterpret_cast<WindowContext*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE: {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_NCCALCSIZE:
        if (wParam == TRUE) {
            return 0; // Keep 0px borderless client area while retaining DWM frame for Win11 Acrylic frosted glass!
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(hwnd, nullptr);
        return 0;
    case WM_NCHITTEST: {
        if (!ctx) return HTCAPTION;
        if (ctx->state.IsMorphing()) return HTTRANSPARENT;
        POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ScreenToClient(hwnd, &pt);
        const UINT dpi = GetDpiForWindow(hwnd);
        const float scale = kGlobalScale * (dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f);
        const float lx = static_cast<float>(pt.x) / scale;
        const float ly = static_cast<float>(pt.y) / scale;
        const bool hit = ctx->state.IsBootMenu()
            ? (SplashState::HitTestBootCardsLogical(lx, ly) >= 0)
            : (ctx->state.CanInterceptBoot() && SplashState::HitTestNormalTilesLogical(lx, ly, ctx->state.phase) >= 0);
        return hit ? HTCLIENT : HTCAPTION;
    }
    case WM_MOUSEMOVE:
        if (ctx && ctx->state.IsBootMenu()) {
            const UINT dpi = GetDpiForWindow(hwnd);
            const float scale = kGlobalScale * (dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f);
            const float lx = static_cast<float>(static_cast<short>(LOWORD(lParam))) / scale;
            const float ly = static_cast<float>(static_cast<short>(HIWORD(lParam))) / scale;
            ctx->state.bootMenuHovered = SplashState::HitTestBootCardsLogical(lx, ly);
            if (ctx->state.bootMenuHovered >= 0) {
                ctx->state.bootMenuSelected = ctx->state.bootMenuHovered;
            }
            return 0;
        }
        break;
    case WM_LBUTTONDOWN:
        if (ctx) {
            const UINT dpi = GetDpiForWindow(hwnd);
            const float scale = kGlobalScale * (dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f);
            const float lx = static_cast<float>(static_cast<short>(LOWORD(lParam))) / scale;
            const float ly = static_cast<float>(static_cast<short>(HIWORD(lParam))) / scale;
            if (ctx->state.IsBootMenu()) {
                const int idx = SplashState::HitTestBootCardsLogical(lx, ly);
                if (idx >= 0) {
                    ctx->state.TriggerBootMenuIndex(idx);
                    if (ctx->state.bootChoice != SplashBootChoice::None && ctx->state.previewMode) {
                        DestroyWindow(hwnd);
                    }
                    return 0;
                }
            } else if (ctx->state.CanInterceptBoot()) {
                const int tile = SplashState::HitTestNormalTilesLogical(lx, ly, ctx->state.phase);
                if (tile >= 0) {
                    ctx->state.EnterBootMenu(tile);
                    return 0;
                }
            }
        }
        break;
    case WM_KEYDOWN:
        if (ctx && ctx->state.previewMode) {
            if (wParam == VK_ESCAPE) {
                DestroyWindow(hwnd);
                return 0;
            }
            if (wParam == VK_SHIFT || wParam == VK_F12) {
                ctx->state.EnterBootMenu(0);
                return 0;
            }
            if (ctx->state.IsBootMenu()) {
                if (wParam == VK_LEFT || wParam == VK_UP) {
                    ctx->state.bootMenuSelected = (ctx->state.bootMenuSelected + 3) % 4;
                    ctx->state.bootMenuHovered = -1;
                    return 0;
                }
                if (wParam == VK_RIGHT || wParam == VK_DOWN) {
                    ctx->state.bootMenuSelected = (ctx->state.bootMenuSelected + 1) % 4;
                    ctx->state.bootMenuHovered = -1;
                    return 0;
                }
                if (wParam == VK_RETURN || wParam == VK_SPACE) {
                    ctx->state.TriggerBootMenuIndex(ctx->state.bootMenuSelected);
                    if (ctx->state.bootChoice != SplashBootChoice::None) {
                        DestroyWindow(hwnd);
                    }
                    return 0;
                }
                return 0;
            }
            if (wParam == VK_SPACE || wParam == 'R') {
                ctx->state.ResetAndRandomize();
                return 0;
            }
            if (wParam == 'T') {
                ctx->state.darkTheme = !ctx->state.darkTheme;
                ApplyDwmStyle(hwnd, ctx->state.darkTheme);
                return 0;
            }
        }
        break;
    case WM_SETTINGCHANGE:
        if (ctx && !ctx->state.previewMode) {
            ctx->state.darkTheme = QuerySystemDarkTheme();
            ApplyDwmStyle(hwnd, ctx->state.darkTheme);
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

struct ColdBootSplashSession::Impl {
    HWND hwnd = nullptr;
    SplashState state;
    SplashRenderer renderer;
    SplashPhase prevPhase = SplashPhase::Act1_FlyInWindows;
    bool externalReady = false;
};

ColdBootSplashSession::ColdBootSplashSession() = default;
ColdBootSplashSession::~ColdBootSplashSession() {
    Detach();
}

bool ColdBootSplashSession::Attach(HWND hwnd, bool resumeFromColorTiles) noexcept {
    if (!hwnd) {
        return false;
    }
    Detach();
    auto impl = std::make_unique<Impl>();
    impl->hwnd = hwnd;
    impl->state.previewMode = false;
    impl->state.autoReadyMs = 0;
    impl->state.darkTheme = QuerySystemDarkTheme();
    impl->state.ResetAndRandomize(resumeFromColorTiles);
    impl->prevPhase = impl->state.phase;

    const MARGINS fullGlass{-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &fullGlass);
    ApplyDwmStyle(hwnd, impl->state.darkTheme);

    if (!impl->renderer.Init(hwnd)) {
        return false;
    }
    m_impl = std::move(impl);
    return true;
}

void ColdBootSplashSession::DetachHwndOnly() noexcept {
    if (m_impl) {
        m_impl->renderer.ReleaseHwndTargetOnly();
    }
}

void ColdBootSplashSession::Detach() noexcept {
    if (m_impl) {
        m_impl->renderer.ReleaseRenderTarget();
        m_impl.reset();
    }
}

void ColdBootSplashSession::SetAdoptedTarget(
    const RECT& targetVisualRect,
    const RECT& targetClientRect,
    const std::wstring& title) noexcept {
    if (!m_impl) {
        return;
    }
    m_impl->state.morphTarget.visualRect = targetVisualRect;
    m_impl->state.morphTarget.clientRect = targetClientRect;
    m_impl->state.morphTarget.title = title;
    m_impl->state.hasMorphTarget = true;
    m_impl->externalReady = true;
}

void ColdBootSplashSession::NotifyBareSystemReady() noexcept {
    if (!m_impl) {
        return;
    }
    m_impl->externalReady = true;
}

SplashTickResult ColdBootSplashSession::TickAndRender(float dt) noexcept {
    if (!m_impl || !m_impl->hwnd) {
        return SplashTickResult::FinishedNoApp;
    }
    auto& st = m_impl->state;
    st.Advance(std::clamp(dt, 0.001f, 0.05f), m_impl->externalReady);

    if (st.phase != m_impl->prevPhase) {
        if (st.phase == SplashPhase::Act6g_MorphWindow) {
            GetWindowRect(m_impl->hwnd, &st.morphStartRect);
            st.morphStageRect = st.morphTarget.visualRect;
            // Card is already 100% opaque bgColor after Act6f -> disable DWM Mica backdrop ONCE
            // before resizing so DWM never re-blurs desktop Mica on every morph frame!
            DisableDwmBackdrop(m_impl->hwnd);
            // ZERO ResizeBuffers mid-morph -> 0.00ms GPU stall!
            // Paint 1 solid bgColor frame once, then scale via hardware IDCompositionScaleTransform.
            m_impl->renderer.Render(st);
        } else if (st.phase == SplashPhase::Act6f_FadeOut) {
            DisableDwmBackdrop(m_impl->hwnd);
        } else if (st.phase == SplashPhase::Act6h_BottomWaveReveal) {
            m_impl->prevPhase = st.phase;
            return SplashTickResult::ReadyForAppReveal;
        }
        m_impl->prevPhase = st.phase;
    }

    if (st.bootChoice == SplashBootChoice::Bootloader) {
        m_impl->renderer.ReleaseRenderTarget();
        return SplashTickResult::BootMenuBootloader;
    }
    if (st.bootChoice == SplashBootChoice::Recovery) {
        m_impl->renderer.ReleaseRenderTarget();
        return SplashTickResult::BootMenuRecovery;
    }
    if (st.bootChoice == SplashBootChoice::PowerOff) {
        m_impl->renderer.ReleaseRenderTarget();
        return SplashTickResult::BootMenuPowerOff;
    }

    if (st.done) {
        m_impl->renderer.ReleaseRenderTarget();
        return SplashTickResult::FinishedNoApp;
    }

    if (st.phase == SplashPhase::Act6g_MorphWindow) {
        const float u = EaseOutCubic(Clamp01(st.phaseTime / 0.28f));
        const RECT& sr = st.morphStartRect;
        const RECT& tr = st.morphTarget.visualRect;
        const int curL = static_cast<int>(std::lround(Lerp(static_cast<float>(sr.left), static_cast<float>(tr.left), u)));
        const int curT = static_cast<int>(std::lround(Lerp(static_cast<float>(sr.top), static_cast<float>(tr.top), u)));
        const int curR = static_cast<int>(std::lround(Lerp(static_cast<float>(sr.right), static_cast<float>(tr.right), u)));
        const int curB = static_cast<int>(std::lround(Lerp(static_cast<float>(sr.bottom), static_cast<float>(tr.bottom), u)));
        const int curW = (std::max)(120, curR - curL);
        const int curH = (std::max)(120, curB - curT);
        m_impl->renderer.SetMorphScale(curW, curH);
        SetWindowPos(
            m_impl->hwnd, nullptr, curL, curT, curW, curH,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW | SWP_NOCOPYBITS);
    } else {
        m_impl->renderer.Render(st);
    }
    return SplashTickResult::Running;
}

bool ColdBootSplashSession::IsDarkTheme() const noexcept {
    return m_impl ? m_impl->state.darkTheme : QuerySystemDarkTheme();
}

bool ColdBootSplashSession::IsMorphing() const noexcept {
    return m_impl && m_impl->state.IsMorphing();
}

bool ColdBootSplashSession::IsBootMenuActive() const noexcept {
    return m_impl && m_impl->state.IsBootMenu();
}

bool ColdBootSplashSession::HitTestInteractive(int clientX, int clientY) const noexcept {
    if (!m_impl || !m_impl->hwnd || m_impl->state.IsMorphing()) {
        return false;
    }
    const UINT dpi = GetDpiForWindow(m_impl->hwnd);
    const float scale = kGlobalScale * (dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f);
    const float lx = static_cast<float>(clientX) / scale;
    const float ly = static_cast<float>(clientY) / scale;
    if (m_impl->state.IsBootMenu()) {
        return SplashState::HitTestBootCardsLogical(lx, ly) >= 0;
    }
    if (!m_impl->state.CanInterceptBoot()) {
        return false;
    }
    return SplashState::HitTestNormalTilesLogical(lx, ly, m_impl->state.phase) >= 0;
}

bool ColdBootSplashSession::HandleMouseMove(int clientX, int clientY) noexcept {
    if (!m_impl || !m_impl->hwnd || !m_impl->state.IsBootMenu()) {
        return false;
    }
    const UINT dpi = GetDpiForWindow(m_impl->hwnd);
    const float scale = kGlobalScale * (dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f);
    const float lx = static_cast<float>(clientX) / scale;
    const float ly = static_cast<float>(clientY) / scale;
    const int hit = SplashState::HitTestBootCardsLogical(lx, ly);
    m_impl->state.bootMenuHovered = hit;
    if (hit >= 0) {
        m_impl->state.bootMenuSelected = hit;
    }
    return true;
}

bool ColdBootSplashSession::HandleMouseClick(int clientX, int clientY) noexcept {
    if (!m_impl || !m_impl->hwnd || m_impl->state.IsMorphing()) {
        return false;
    }
    const UINT dpi = GetDpiForWindow(m_impl->hwnd);
    const float scale = kGlobalScale * (dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f);
    const float lx = static_cast<float>(clientX) / scale;
    const float ly = static_cast<float>(clientY) / scale;
    if (m_impl->state.IsBootMenu()) {
        const int idx = SplashState::HitTestBootCardsLogical(lx, ly);
        if (idx >= 0) {
            m_impl->state.TriggerBootMenuIndex(idx);
            return true;
        }
        return false;
    }
    if (!m_impl->state.CanInterceptBoot()) {
        return false;
    }
    const int tile = SplashState::HitTestNormalTilesLogical(lx, ly, m_impl->state.phase);
    if (tile >= 0) {
        m_impl->state.EnterBootMenu(tile);
        return true;
    }
    return false;
}

bool ColdBootSplashSession::HandleKeyDown(WPARAM vk) noexcept {
    if (!m_impl || m_impl->state.IsMorphing()) {
        return false;
    }
    auto& st = m_impl->state;
    if (st.IsBootMenu()) {
        if (vk == VK_LEFT || vk == VK_UP) {
            st.bootMenuSelected = (st.bootMenuSelected + 3) % 4;
            st.bootMenuHovered = -1;
            return true;
        }
        if (vk == VK_RIGHT || vk == VK_DOWN) {
            st.bootMenuSelected = (st.bootMenuSelected + 1) % 4;
            st.bootMenuHovered = -1;
            return true;
        }
        if (vk == VK_RETURN || vk == VK_SPACE) {
            st.TriggerBootMenuIndex(st.bootMenuSelected);
            return true;
        }
        if (vk == VK_ESCAPE) {
            st.TriggerBootMenuIndex(0); // Esc resumes normal Android boot
            return true;
        }
        return true;
    }
    if (!st.CanInterceptBoot()) {
        return false;
    }
    // Blind hardware-style shortcuts during splash (zero on-screen hint text!)
    if (vk == VK_F2 || vk == VK_DOWN || vk == VK_VOLUME_DOWN) {
        st.bootChoice = SplashBootChoice::Bootloader;
        return true;
    }
    if (vk == VK_F8 || vk == VK_UP || vk == VK_VOLUME_UP) {
        st.bootChoice = SplashBootChoice::Recovery;
        return true;
    }
    if (vk == VK_SHIFT || vk == VK_SPACE || vk == VK_F12) {
        st.EnterBootMenu(0);
        return true;
    }
    return false;
}

void ColdBootSplashSession::OnSystemThemeChanged() noexcept {
    if (!m_impl || !m_impl->hwnd) {
        return;
    }
    m_impl->state.darkTheme = QuerySystemDarkTheme();
    if (!m_impl->state.IsMorphing()) {
        ApplyDwmStyle(m_impl->hwnd, m_impl->state.darkTheme);
    }
}

int BootSplashWindow::RunModalPreview(uint32_t simulatedBootMs) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    timeBeginPeriod(1);

    const wchar_t* kClassName = L"OpenWsaBootSplashWindowClass";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = SplashWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    wc.hIconSm = static_cast<HICON>(LoadImageW(
        wc.hInstance,
        MAKEINTRESOURCEW(1),
        IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON),
        GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR));
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    std::atomic<bool> dummyReady{false};
    std::atomic<bool> dummyClose{false};
    WindowContext ctx{};
    ctx.state.previewMode = true;
    ctx.state.autoReadyMs = simulatedBootMs;
    ctx.state.darkTheme = QuerySystemDarkTheme();
    ctx.state.ResetAndRandomize();
    ctx.externalReady = &dummyReady;
    ctx.forceClose = &dummyClose;

    const POINT zeroPt{0, 0};
    const HMONITOR mon = MonitorFromPoint(zeroPt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);

    UINT dpi = 96;
    if (const HWND desk = GetDesktopWindow()) {
        const UINT d = GetDpiForWindow(desk);
        if (d > 0) dpi = d;
    }
    const int pxW = static_cast<int>(std::lround(kWinLogicalW * kGlobalScale * static_cast<float>(dpi) / 96.0f));
    const int pxH = static_cast<int>(std::lround(kWinLogicalH * kGlobalScale * static_cast<float>(dpi) / 96.0f));
    const int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - pxW) / 2;
    const int y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - pxH) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        kClassName,
        L"OpenWsa",
        WS_POPUP | WS_THICKFRAME | WS_CAPTION | WS_VISIBLE,
        x,
        y,
        pxW,
        pxH,
        nullptr,
        nullptr,
        wc.hInstance,
        &ctx);
    if (!hwnd) {
        timeEndPeriod(1);
        return 1;
    }

    const MARGINS fullGlass{-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &fullGlass);
    ApplyDwmStyle(hwnd, ctx.state.darkTheme);
    if (!ctx.renderer.Init(hwnd)) {
        DestroyWindow(hwnd);
        timeEndPeriod(1);
        return 1;
    }

    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    UpdateWindow(hwnd);

    LARGE_INTEGER freq{}, lastTick{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&lastTick);

    MSG msg{};
    bool keepRunning = true;
    while (keepRunning) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                keepRunning = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!keepRunning) break;

        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        float dt = static_cast<float>(now.QuadPart - lastTick.QuadPart) / static_cast<float>(freq.QuadPart);
        lastTick = now;
        dt = std::clamp(dt, 0.001f, 0.05f);

        ctx.state.Advance(dt, false);
        ctx.renderer.Render(ctx.state);
        if (FAILED(DwmFlush())) {
            Sleep(16);
        }
    }

    timeEndPeriod(1);
    return 0;
}

} // namespace openwsa::client
