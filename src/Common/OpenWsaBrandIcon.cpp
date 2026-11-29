#include "OpenWsaBrandIcon.h"

#include <objidl.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>

using std::max;
using std::min;
#include <gdiplus.h>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")

namespace openwsa::brand {
namespace {

using namespace Gdiplus;

struct GdiplusRuntime {
    ULONG_PTR token = 0;
    bool ok = false;
    GdiplusRuntime() noexcept {
        GdiplusStartupInput input{};
        ok = (GdiplusStartup(&token, &input, nullptr) == Ok);
    }
    // Intentionally omit GdiplusShutdown at static teardown to avoid loader-lock deadlocks.
};

bool EnsureGdiplus() noexcept {
    static GdiplusRuntime rt;
    return rt.ok;
}

bool GetPngEncoderClsid(CLSID& outClsid) noexcept {
    static std::mutex m;
    static bool cached = false;
    static CLSID cachedClsid{};
    std::lock_guard<std::mutex> lock(m);
    if (cached) {
        outClsid = cachedClsid;
        return true;
    }
    UINT num = 0;
    UINT size = 0;
    if (GetImageEncodersSize(&num, &size) != Ok || size == 0) {
        return false;
    }
    std::vector<uint8_t> buf(size);
    auto* codecs = reinterpret_cast<ImageCodecInfo*>(buf.data());
    if (GetImageEncoders(num, size, codecs) != Ok) {
        return false;
    }
    for (UINT i = 0; i < num; ++i) {
        if (codecs[i].MimeType && wcscmp(codecs[i].MimeType, L"image/png") == 0) {
            cachedClsid = codecs[i].Clsid;
            cached = true;
            outClsid = cachedClsid;
            return true;
        }
    }
    return false;
}

std::unique_ptr<GraphicsPath> BuildCharPath(const wchar_t* ch, const wchar_t* fontName, REAL em) noexcept {
    FontFamily ff(fontName);
    const FontFamily* useFf = &ff;
    FontFamily fallback(L"Segoe UI");
    if (ff.GetLastStatus() != Ok) {
        useFf = &fallback;
    }
    StringFormat sf(StringFormat::GenericTypographic());
    sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsMeasureTrailingSpaces);

    auto p = std::make_unique<GraphicsPath>();
    p->AddString(ch, -1, useFf, FontStyleBold, em, PointF(0.0f, 0.0f), &sf);
    RectF b{};
    p->GetBounds(&b);
    Matrix m;
    m.Translate(-b.X, -b.Y);
    p->Transform(&m);
    return p;
}

void AddCapsuleLine(GraphicsPath& target, REAL x1, REAL y1, REAL x2, REAL y2, REAL width) noexcept {
    GraphicsPath seg;
    seg.AddLine(x1, y1, x2, y2);
    Pen pen(Color(255, 255, 255, 255), width);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    seg.Widen(&pen);
    target.AddPath(&seg, FALSE);
}

void DrawRoundedNeoWSA(Graphics& g, REAL x, REAL y, REAL h, const Color& col) noexcept {
    const GraphicsState st = g.Save();
    g.TranslateTransform(x, y);

    const REAL sw = h * 0.205f;
    Pen pen(col, sw);
    pen.SetLineJoin(LineJoinRound);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);

    const REAL wW = h * 1.12f;
    const REAL wS = h * 0.74f;
    const REAL wA = h * 0.84f;
    const REAL sp = h * 0.32f;
    const REAL top = sw * 0.55f;
    const REAL bot = h - sw * 0.55f;
    const REAL mid = h * 0.50f;

    // W
    {
        GraphicsPath wp;
        const PointF pts[5] = {
            PointF(0.0f,       top),
            PointF(wW * 0.24f, bot),
            PointF(wW * 0.50f, top + h * 0.22f),
            PointF(wW * 0.76f, bot),
            PointF(wW,         top),
        };
        wp.AddLines(pts, 5);
        g.DrawPath(&pen, &wp);
    }

    // S
    const REAL sx0 = wW + sp;
    {
        const REAL rS = (bot - top) * 0.25f;
        GraphicsPath spPath;
        spPath.AddLine(sx0 + wS - rS * 0.2f, top, sx0 + rS, top);
        spPath.AddArc(sx0, top, rS * 2.0f, rS * 2.0f, 270.0f, -180.0f);
        spPath.AddLine(sx0 + rS, mid, sx0 + wS - rS, mid);
        spPath.AddArc(sx0 + wS - rS * 2.0f, mid, rS * 2.0f, rS * 2.0f, 270.0f, 180.0f);
        spPath.AddLine(sx0 + wS - rS, bot, sx0 + rS * 0.2f, bot);
        g.DrawPath(&pen, &spPath);
    }

    // Crossbar-free architectural Lambda A
    const REAL ax0 = sx0 + wS + sp;
    {
        GraphicsPath ap;
        const PointF pts[3] = {
            PointF(ax0,              bot),
            PointF(ax0 + wA * 0.50f, top),
            PointF(ax0 + wA,         bot),
        };
        ap.AddLines(pts, 3);
        g.DrawPath(&pen, &ap);
    }

    g.Restore(st);
}

// Draws the exact v8.6 OpenWSA square brand emblem into dstRect on Graphics g.
void DrawOpenWsaTile(Graphics& g, const RectF& dstRect, COLORREF accentRgb) noexcept {
    const GraphicsState outerSt = g.Save();
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetCompositingQuality(CompositingQualityHighQuality);

    // Map 768x768 canonical v8.6 logical coordinate space onto dstRect
    constexpr REAL kTileW = 768.0f;
    g.TranslateTransform(dstRect.X, dstRect.Y);
    g.ScaleTransform(dstRect.Width / kTileW, dstRect.Height / kTileW);

    const Color darkCol(255, 22, 23, 25);
    const Color accentCol(255, GetRValue(accentRgb), GetGValue(accentRgb), GetBValue(accentRgb));
    SolidBrush darkBrush(darkCol);
    SolidBrush accentBrush(accentCol);

    // 1. Pure sharp 90-degree dark charcoal square tile
    const RectF tileRect(0.0f, 0.0f, kTileW, kTileW);
    g.FillRectangle(&darkBrush, tileRect);
    g.SetClip(tileRect, CombineModeIntersect);

    // 2. Pure sharp 90-degree right-side accent square (v8.6 exact proportion)
    const REAL sqSide = kTileW * 0.44f;
    const REAL sqX    = kTileW * 0.49f;
    const REAL sqY    = (kTileW - sqSide) * 0.52f;
    const RectF sqRect(sqX, sqY, sqSide, sqSide);
    g.FillRectangle(&accentBrush, sqRect);

    // 3. Unified 3D Perspective Source Space
    const REAL flatH  = 300.0f;
    const REAL oW     = flatH * 0.64f;
    const REAL oR     = oW * 0.5f;
    const REAL oBodyH = (std::max)(8.0f, flatH - oW);

    GraphicsPath bodyPath(FillModeWinding);
    GraphicsPath antPath(FillModeWinding);
    GraphicsPath eyeCutPath;
    GraphicsPath seamCutPath;
    GraphicsPath bellyCutPath;

    const REAL svgS  = oW / 152.0f;
    const REAL svgOx = oW * 0.5f - (75.959f * svgS);
    const REAL svgOy = -(20.79f * svgS);
    auto pt = [svgOx, svgOy, svgS](REAL sx, REAL sy) -> PointF {
        return PointF(svgOx + sx * svgS, svgOy + sy * svgS);
    };

    // 3a. Official 60-degree round-cap Bugdroid antennae (separate winding path -> zero XOR artifacts)
    const REAL antW = 14.5f * svgS;
    const PointF pL1 = pt(41.83f, 28.80f), pL2 = pt(29.58f, 7.65f);
    const PointF pR1 = pt(110.09f, 28.80f), pR2 = pt(122.34f, 7.65f);
    AddCapsuleLine(antPath, pL1.X, pL1.Y, pL2.X, pL2.Y, antW);
    AddCapsuleLine(antPath, pR1.X, pR1.Y, pR2.X, pR2.Y, antW);

    // 3b. Solid Bugdroid Capsule O
    {
        GraphicsPath cap;
        cap.AddArc(0.0f, 0.0f, oW, oW, 180.0f, 180.0f);
        cap.AddLine(oW, oR, oW, oR + oBodyH);
        cap.AddArc(0.0f, oBodyH, oW, oW, 0.0f, 180.0f);
        cap.AddLine(0.0f, oR + oBodyH, 0.0f, oR);
        cap.CloseFigure();
        bodyPath.AddPath(&cap, FALSE);
    }

    // 3c. Official expressive tilted-oval 4-Bezier Bugdroid eyes (1.22x boosted)
    {
        GraphicsPath eyeL;
        eyeL.AddBezier(pt(46.762f, 64.564f), pt(49.242f, 60.834f), pt(48.802f, 56.177f), pt(45.782f, 54.164f));
        eyeL.AddBezier(pt(45.782f, 54.164f), pt(42.760f, 52.152f), pt(38.301f, 53.545f), pt(35.822f, 57.276f));
        eyeL.AddBezier(pt(35.822f, 57.276f), pt(33.343f, 61.007f), pt(33.781f, 65.663f), pt(36.802f, 67.676f));
        eyeL.AddBezier(pt(36.802f, 67.676f), pt(39.823f, 69.689f), pt(44.282f, 68.296f), pt(46.762f, 64.564f));
        eyeL.CloseFigure();

        GraphicsPath eyeR;
        eyeR.AddBezier(pt(115.225f, 67.663f), pt(118.247f, 65.651f), pt(118.686f, 60.995f), pt(116.206f, 57.263f));
        eyeR.AddBezier(pt(116.206f, 57.263f), pt(113.726f, 53.533f), pt(109.267f, 52.140f), pt(106.246f, 54.153f));
        eyeR.AddBezier(pt(106.246f, 54.153f), pt(103.225f, 56.165f), pt(102.786f, 60.821f), pt(105.266f, 64.553f));
        eyeR.AddBezier(pt(105.266f, 64.553f), pt(107.745f, 68.283f), pt(112.204f, 69.676f), pt(115.225f, 67.663f));
        eyeR.CloseFigure();

        GraphicsPath* eyes[2] = { &eyeL, &eyeR };
        for (GraphicsPath* ep : eyes) {
            RectF eb{};
            ep->GetBounds(&eb);
            const REAL ecx = eb.X + eb.Width * 0.5f;
            const REAL ecy = eb.Y + eb.Height * 0.5f;
            Matrix em;
            em.Translate(ecx, ecy);
            em.Scale(1.22f, 1.22f);
            em.Translate(-ecx, -ecy);
            ep->Transform(&em);
            eyeCutPath.AddPath(ep, FALSE);
        }
    }

    // 3d. Neck seam (3D-receding)
    const REAL seamY = svgOy + 86.0f * svgS;
    const REAL seamH = (std::max)(10.0f, 13.0f * svgS);
    seamCutPath.AddRectangle(RectF(-4.0f, seamY, oW + 8.0f, seamH));

    // 3e. Lower belly hollow cutout (v8.6: 0.98x thickened flat top bar + 100% sharp 90-deg flat top + concentric semicircle bottom)
    const REAL bellyHollowRatio = 0.50f;
    const REAL cutW    = oW * bellyHollowRatio;
    const REAL wall    = (oW - cutW) * 0.5f;
    const REAL cutTopY = seamY + seamH + (wall * 0.98f);
    const REAL cutBotY = flatH - (wall * 0.92f);
    const REAL cutX    = wall;
    const REAL botR    = cutW * 0.50f;
    bellyCutPath.AddLine(cutX, cutTopY, cutX + cutW, cutTopY);
    bellyCutPath.AddLine(cutX + cutW, cutTopY, cutX + cutW, cutBotY - botR);
    bellyCutPath.AddArc(cutX, cutBotY - botR * 2.0f, cutW, cutW, 0.0f, 180.0f);
    bellyCutPath.AddLine(cutX, cutBotY - botR, cutX, cutTopY);
    bellyCutPath.CloseFigure();

    // 3f. P, E, N in the exact same flat space
    auto pP = BuildCharPath(L"P", L"Segoe UI", 300.0f);
    auto pE = BuildCharPath(L"E", L"Segoe UI", 300.0f);
    auto pN = BuildCharPath(L"N", L"Segoe UI", 300.0f);

    REAL cx = oW + 24.0f;
    const REAL gap = 20.0f;
    GraphicsPath* letters[3] = { pP.get(), pE.get(), pN.get() };
    for (GraphicsPath* lp : letters) {
        RectF b{};
        lp->GetBounds(&b);
        if (b.Height > 0.01f) {
            const REAL sy = flatH / b.Height;
            const REAL sx = sy * 0.86f;
            Matrix m;
            m.Translate(cx, 0.0f);
            m.Scale(sx, sy);
            lp->Transform(&m);
        }
        RectF nb{};
        lp->GetBounds(&nb);
        bodyPath.AddPath(lp, FALSE);
        cx += nb.Width + gap;
    }

    const REAL flatW = cx - gap;
    const RectF srcRect(0.0f, 0.0f, flatW, flatH);

    // 4. Unified single-vanishing-point 3D Perspective Homography
    const REAL xLeft     = 54.0f;
    REAL xRight          = sqX + sqSide * 0.88f;
    const REAL leftTopY  = sqY - sqSide * 0.05f;
    const REAL leftBotY  = sqY + sqSide * 1.12f;
    const REAL leftH     = leftBotY - leftTopY;
    const REAL rightH    = leftH * 0.34f;
    const REAL rightTopY = sqY + sqSide * 0.10f;
    const REAL rightBotY = rightTopY + rightH;

    PointF destPts[4] = {
        PointF(xLeft,  leftTopY),
        PointF(xRight, rightTopY),
        PointF(xLeft,  leftBotY),
        PointF(xRight, rightBotY),
    };

    Matrix idMat;
    for (int iter = 0; iter < 6; ++iter) {
        destPts[1] = PointF(xRight, rightTopY);
        destPts[3] = PointF(xRight, rightBotY);
        std::unique_ptr<GraphicsPath> probe(pP->Clone());
        if (probe) {
            probe->Warp(destPts, 4, srcRect, &idMat, WarpModePerspective);
            RectF pb{};
            probe->GetBounds(&pb);
            const REAL pMid = pb.X + pb.Width * 0.44f;
            xRight += (sqX - pMid) * 1.7f;
            xRight = (std::max)(sqX + sqSide * 0.72f, (std::min)(sqX + sqSide * 0.94f, xRight));
        }
    }
    destPts[1] = PointF(xRight, rightTopY);
    destPts[3] = PointF(xRight, rightBotY);

    bodyPath.Warp(destPts, 4, srcRect, &idMat, WarpModePerspective);
    antPath.Warp(destPts, 4, srcRect, &idMat, WarpModePerspective);
    eyeCutPath.Warp(destPts, 4, srcRect, &idMat, WarpModePerspective);
    seamCutPath.Warp(destPts, 4, srcRect, &idMat, WarpModePerspective);
    bellyCutPath.Warp(destPts, 4, srcRect, &idMat, WarpModePerspective);

    // 5. Render outer unified 3D OPEN
    g.FillPath(&accentBrush, &antPath);
    g.FillPath(&accentBrush, &bodyPath);
    g.FillPath(&darkBrush, &eyeCutPath);
    g.FillPath(&darkBrush, &seamCutPath);
    g.FillPath(&darkBrush, &bellyCutPath);

    // 6. Invert inside accent square + draw RoundedNeo W S Λ
    {
        const GraphicsState st = g.Save();
        g.SetClip(sqRect, CombineModeIntersect);
        g.FillPath(&darkBrush, &antPath);
        g.FillPath(&darkBrush, &bodyPath);

        const REAL wsaH      = 44.0f;
        const REAL wsaTotalW = wsaH * 3.40f;
        const REAL wsaX      = sqX + sqSide - wsaTotalW - (sqSide * 0.12f);
        const REAL wsaY      = sqY + sqSide - wsaH - (sqSide * 0.145f);
        DrawRoundedNeoWSA(g, wsaX, wsaY, wsaH, darkCol);
        g.Restore(st);
    }

    g.Restore(outerSt);
}

std::unique_ptr<Bitmap> RenderMasterSquareBitmap(int masterPx, COLORREF accentRgb) noexcept {
    if (!EnsureGdiplus() || masterPx <= 0) {
        return nullptr;
    }
    auto bmp = std::make_unique<Bitmap>(masterPx, masterPx, PixelFormat32bppARGB);
    if (bmp->GetLastStatus() != Ok) {
        return nullptr;
    }
    Graphics g(bmp.get());
    DrawOpenWsaTile(g, RectF(0.0f, 0.0f, static_cast<REAL>(masterPx), static_cast<REAL>(masterPx)), accentRgb);
    return bmp;
}

std::unique_ptr<Bitmap> DownsampleBitmap(Bitmap& master, int targetW, int targetH, bool fillDarkBg, bool transparentSplash) noexcept {
    auto out = std::make_unique<Bitmap>(targetW, targetH, PixelFormat32bppARGB);
    if (out->GetLastStatus() != Ok) {
        return nullptr;
    }
    Graphics g(out.get());
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetCompositingQuality(CompositingQualityHighQuality);

    if (fillDarkBg) {
        g.Clear(Color(255, 22, 23, 25));
    } else {
        g.Clear(Color(0, 0, 0, 0));
    }

    if (targetW == targetH) {
        g.DrawImage(&master, RectF(0.0f, 0.0f, static_cast<REAL>(targetW), static_cast<REAL>(targetH)),
                    0.0f, 0.0f, static_cast<REAL>(master.GetWidth()), static_cast<REAL>(master.GetHeight()), UnitPixel);
    } else {
        const REAL minSide = static_cast<REAL>((std::min)(targetW, targetH));
        const REAL badgeSz = transparentSplash ? (minSide * 0.56f) : minSide;
        const REAL bx = (static_cast<REAL>(targetW) - badgeSz) * 0.5f;
        const REAL by = (static_cast<REAL>(targetH) - badgeSz) * 0.5f;
        g.DrawImage(&master, RectF(bx, by, badgeSz, badgeSz),
                    0.0f, 0.0f, static_cast<REAL>(master.GetWidth()), static_cast<REAL>(master.GetHeight()), UnitPixel);
    }
    return out;
}

bool EncodeBitmapToPngBytes(Bitmap& bmp, std::vector<uint8_t>& outPng) noexcept {
    outPng.clear();
    CLSID pngClsid{};
    if (!GetPngEncoderClsid(pngClsid)) {
        return false;
    }
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) || !stream) {
        return false;
    }
    const Status st = bmp.Save(stream, &pngClsid, nullptr);
    bool ok = false;
    if (st == Ok) {
        HGLOBAL hMem = nullptr;
        if (SUCCEEDED(GetHGlobalFromStream(stream, &hMem)) && hMem) {
            const SIZE_T sz = GlobalSize(hMem);
            if (sz > 0) {
                if (const void* ptr = GlobalLock(hMem)) {
                    outPng.resize(sz);
                    std::memcpy(outPng.data(), ptr, sz);
                    GlobalUnlock(hMem);
                    ok = true;
                }
            }
        }
    }
    stream->Release();
    return ok;
}

bool WriteBytesAtomically(const std::filesystem::path& path, const std::vector<uint8_t>& data) noexcept {
    if (path.empty() || data.empty()) {
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);

    std::filesystem::path tmp = path;
    tmp += L".tmp";

    HANDLE hFile = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const BOOL okW = WriteFile(hFile, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
                     written == static_cast<DWORD>(data.size());
    CloseHandle(hFile);
    if (!okW) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        // Fallback: direct overwrite if replace failed due to sharing
        const BOOL copied = CopyFileW(tmp.c_str(), path.c_str(), FALSE);
        DeleteFileW(tmp.c_str());
        return copied != FALSE;
    }
    return true;
}

bool BuildMultiResIcoBytes(Bitmap& master, std::vector<uint8_t>& outIco) noexcept {
    outIco.clear();
    static constexpr int kSizes[] = { 16, 20, 24, 32, 48, 64, 128, 256 };
    constexpr size_t kCount = sizeof(kSizes) / sizeof(kSizes[0]);

    std::vector<std::vector<uint8_t>> frames(kCount);
    for (size_t i = 0; i < kCount; ++i) {
        auto frameBmp = DownsampleBitmap(master, kSizes[i], kSizes[i], false, false);
        if (!frameBmp || !EncodeBitmapToPngBytes(*frameBmp, frames[i])) {
            return false;
        }
    }

    const uint32_t headerBytes = static_cast<uint32_t>(6 + kCount * 16);
    size_t totalBytes = headerBytes;
    for (const auto& f : frames) totalBytes += f.size();
    outIco.resize(totalBytes, 0);

    // ICONDIR
    outIco[0] = 0; outIco[1] = 0;
    outIco[2] = 1; outIco[3] = 0;
    outIco[4] = static_cast<uint8_t>(kCount & 0xFFu);
    outIco[5] = static_cast<uint8_t>((kCount >> 8) & 0xFFu);

    uint32_t offset = headerBytes;
    for (size_t i = 0; i < kCount; ++i) {
        const size_t entryOff = 6 + i * 16;
        const int sz = kSizes[i];
        outIco[entryOff + 0] = (sz >= 256) ? 0 : static_cast<uint8_t>(sz);
        outIco[entryOff + 1] = (sz >= 256) ? 0 : static_cast<uint8_t>(sz);
        outIco[entryOff + 2] = 0;
        outIco[entryOff + 3] = 0;
        outIco[entryOff + 4] = 1; outIco[entryOff + 5] = 0;   // planes = 1
        outIco[entryOff + 6] = 32; outIco[entryOff + 7] = 0;  // bitCount = 32
        const uint32_t len = static_cast<uint32_t>(frames[i].size());
        std::memcpy(outIco.data() + entryOff + 8, &len, 4);
        std::memcpy(outIco.data() + entryOff + 12, &offset, 4);
        std::memcpy(outIco.data() + offset, frames[i].data(), len);
        offset += len;
    }
    return true;
}

std::filesystem::path LocalAppDataOpenWsaDir() noexcept {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return {};
    }
    return std::filesystem::path(buf) / L"OpenWsa";
}

bool ReadLastSyncedAccent(COLORREF& outRgb) noexcept {
    const auto p = LocalAppDataOpenWsaDir() / L"brand_icon_accent_v86.txt";
    if (p.empty()) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    unsigned int val = 0;
    in >> std::hex >> val;
    if (!in) return false;
    outRgb = static_cast<COLORREF>(val & 0x00FFFFFFu);
    return true;
}

void WriteLastSyncedAccent(COLORREF rgb) noexcept {
    const auto dir = LocalAppDataOpenWsaDir();
    if (dir.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    char buf[16]{};
    snprintf(buf, sizeof(buf), "%06X", static_cast<unsigned int>(rgb & 0x00FFFFFFu));
    std::vector<uint8_t> bytes(buf, buf + std::strlen(buf));
    WriteBytesAtomically(dir / L"brand_icon_accent_v86.txt", bytes);
}

std::mutex g_syncMutex;
std::atomic<uint64_t> g_asyncSyncGen{ 0 };

void RefreshWindowsStartMenuTileCache() noexcept {
    const auto localAppData = LocalAppDataOpenWsaDir().parent_path();
    if (localAppData.empty()) {
        return;
    }
    const auto tempStateDir = localAppData / L"Packages" /
        L"Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy" / L"TempState";
    std::error_code ec;
    if (!std::filesystem::exists(tempStateDir, ec)) {
        return;
    }

    DWORD mySession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mySession);

    // Find StartMenuExperienceHost.exe in the current user session.
    auto findStartMenuPid = [mySession]() noexcept -> DWORD {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return 0;
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        DWORD foundPid = 0;
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, L"StartMenuExperienceHost.exe") == 0) {
                    DWORD sess = 0;
                    if (ProcessIdToSessionId(pe.th32ProcessID, &sess) && sess == mySession) {
                        foundPid = pe.th32ProcessID;
                        break;
                    }
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        return foundPid;
    };

    const DWORD startPid = findStartMenuPid();
    if (startPid != 0) {
        // Never yank Start Menu closed if the user actively has it open in the foreground.
        for (int waitIdx = 0; waitIdx < 10; ++waitIdx) {
            HWND fg = GetForegroundWindow();
            DWORD fgPid = 0;
            if (fg) GetWindowThreadProcessId(fg, &fgPid);
            if (fgPid != startPid) {
                break;
            }
            Sleep(200);
        }
        HWND fg = GetForegroundWindow();
        DWORD fgPid = 0;
        if (fg) GetWindowThreadProcessId(fg, &fgPid);
        if (fgPid == startPid) {
            return;
        }

        HANDLE hProc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, startPid);
        if (hProc) {
            TerminateProcess(hProc, 0);
            WaitForSingleObject(hProc, 800);
            CloseHandle(hProc);
        }
    }

    // Clear Start Menu's cached MSIX tile bitmaps so Windows immediately loads the freshly tinted PNGs.
    for (const auto& entry : std::filesystem::directory_iterator(tempStateDir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        const std::wstring fname = entry.path().filename().wstring();
        if (fname.rfind(L"TileCache_", 0) == 0 && fname.size() >= 4 &&
            _wcsicmp(fname.c_str() + fname.size() - 4, L".bin") == 0) {
            std::filesystem::remove(entry.path(), ec);
            ec.clear();
        }
    }
}

} // namespace

COLORREF NormalizeBrandAccent(uint8_t r, uint8_t g, uint8_t b) noexcept {
    const double lum = (0.299 * r + 0.587 * g + 0.114 * b) / 255.0;
    if (lum < 0.16) {
        // Gently brighten near-black custom accents so the square stays crisp against #161719
        const double lift = 0.24 - lum;
        auto clampByte = [](double v) -> uint8_t {
            return static_cast<uint8_t>((std::clamp)(std::lround(v), 0L, 255L));
        };
        r = clampByte(r + lift * 255.0);
        g = clampByte(g + lift * 255.0);
        b = clampByte(b + lift * 255.0);
    }
    return RGB(r, g, b);
}

COLORREF QueryWindowsAccentColor() noexcept {
    uint8_t r = 0, g = 120, b = 212;
    DWORD dwmVal = 0;
    DWORD sz = sizeof(dwmVal);
    DWORD type = 0;
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
            L"AccentColorMenu",
            RRF_RT_REG_DWORD,
            &type,
            &dwmVal,
            &sz) == ERROR_SUCCESS) {
        // Explorer\Accent\AccentColorMenu is ABGR (0xAABBGGRR) — matches Win11 UISettings::Accent!
        r = static_cast<uint8_t>(dwmVal & 0xFFu);
        g = static_cast<uint8_t>((dwmVal >> 8) & 0xFFu);
        b = static_cast<uint8_t>((dwmVal >> 16) & 0xFFu);
    } else if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\DWM",
            L"AccentColor",
            RRF_RT_REG_DWORD,
            &type,
            &dwmVal,
            &sz) == ERROR_SUCCESS) {
        // DWM\AccentColor is ABGR (0xAABBGGRR)
        r = static_cast<uint8_t>(dwmVal & 0xFFu);
        g = static_cast<uint8_t>((dwmVal >> 8) & 0xFFu);
        b = static_cast<uint8_t>((dwmVal >> 16) & 0xFFu);
    } else if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\DWM",
            L"ColorizationColor",
            RRF_RT_REG_DWORD,
            &type,
            &dwmVal,
            &sz) == ERROR_SUCCESS) {
        // DWM\ColorizationColor is ARGB (0xAARRGGBB)
        r = static_cast<uint8_t>((dwmVal >> 16) & 0xFFu);
        g = static_cast<uint8_t>((dwmVal >> 8) & 0xFFu);
        b = static_cast<uint8_t>(dwmVal & 0xFFu);
    }
    return NormalizeBrandAccent(r, g, b);
}

HICON CreateBrandHIcon(int sizePx, COLORREF accentRgb) noexcept {
    if (!EnsureGdiplus()) {
        return nullptr;
    }
    const int sz = (std::clamp)(sizePx, 16, 256);
    const int masterPx = (sz <= 128) ? 512 : sz;
    auto master = RenderMasterSquareBitmap(masterPx, accentRgb);
    if (!master) {
        return nullptr;
    }
    std::unique_ptr<Bitmap> target;
    Bitmap* src = master.get();
    if (sz != masterPx) {
        target = DownsampleBitmap(*master, sz, sz, false, false);
        if (!target) {
            return nullptr;
        }
        src = target.get();
    }
    HICON hIcon = nullptr;
    if (src->GetHICON(&hIcon) != Ok) {
        return nullptr;
    }
    return hIcon;
}

bool RenderBrandPngBytes(int sizePx, COLORREF accentRgb, std::vector<uint8_t>& outPng) noexcept {
    if (!EnsureGdiplus()) {
        return false;
    }
    const int sz = (std::clamp)(sizePx, 16, 1024);
    const int masterPx = (sz <= 256) ? 512 : sz;
    auto master = RenderMasterSquareBitmap(masterPx, accentRgb);
    if (!master) {
        return false;
    }
    if (sz != masterPx) {
        auto target = DownsampleBitmap(*master, sz, sz, false, false);
        if (!target) {
            return false;
        }
        return EncodeBitmapToPngBytes(*target, outPng);
    }
    return EncodeBitmapToPngBytes(*master, outPng);
}

bool WriteBrandIcoFile(const std::wstring& icoPath, COLORREF accentRgb) noexcept {
    if (!EnsureGdiplus() || icoPath.empty()) {
        return false;
    }
    auto master = RenderMasterSquareBitmap(512, accentRgb);
    if (!master) {
        return false;
    }
    std::vector<uint8_t> icoBytes;
    if (!BuildMultiResIcoBytes(*master, icoBytes)) {
        return false;
    }
    return WriteBytesAtomically(std::filesystem::path(icoPath), icoBytes);
}

std::wstring ResolveOpenWsaRootFromModule() noexcept {
    wchar_t exeBuf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return {};
    }
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::path(exeBuf).parent_path();
    if (std::filesystem::exists(dir / L"Images", ec) || std::filesystem::exists(dir / L"boot.vhdx", ec)) {
        return dir.wstring();
    }
    if (dir.has_parent_path()) {
        const auto parent = dir.parent_path();
        if (std::filesystem::exists(parent / L"Images", ec) || std::filesystem::exists(parent / L"boot.vhdx", ec)) {
            return parent.wstring();
        }
    }
    return dir.wstring();
}

void SyncOnDiskBrandIcons(
    const std::wstring& wsaRootDir,
    COLORREF accentRgb,
    bool notifyShell,
    bool force) noexcept {
    if (!EnsureGdiplus()) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_syncMutex);

    COLORREF lastRgb = 0;
    if (!force && ReadLastSyncedAccent(lastRgb) && (lastRgb & 0x00FFFFFFu) == (accentRgb & 0x00FFFFFFu)) {
        return;
    }

    auto master512 = RenderMasterSquareBitmap(512, accentRgb);
    if (!master512) {
        return;
    }

    std::vector<uint8_t> icoBytes;
    if (!BuildMultiResIcoBytes(*master512, icoBytes)) {
        return;
    }

    bool anyWritten = false;
    const auto localDir = LocalAppDataOpenWsaDir();
    if (!localDir.empty()) {
        if (WriteBytesAtomically(localDir / L"OpenWsaBrand.ico", icoBytes)) {
            anyWritten = true;
        }
    }

    if (!wsaRootDir.empty()) {
        std::error_code ec;
        const std::filesystem::path root(wsaRootDir);
        const auto assetsIco = root / L"OpenWsaSettings" / L"Assets" / L"AppIcon.ico";
        if (std::filesystem::exists(assetsIco.parent_path(), ec)) {
            if (WriteBytesAtomically(assetsIco, icoBytes)) {
                anyWritten = true;
            }
        }

        const auto imagesDir = root / L"Images";
        if (std::filesystem::exists(imagesDir, ec)) {
            // Render a 1240px master only if we need large tile scales
            auto master1240 = RenderMasterSquareBitmap(1240, accentRgb);
            Bitmap* hiMaster = master1240 ? master1240.get() : master512.get();

            // Cache encoded PNGs by (w, h, mode) so identical targetsize variants share bytes!
            struct Key {
                int w, h, mode;
                bool operator==(const Key& o) const noexcept { return w == o.w && h == o.h && mode == o.mode; }
            };
            std::vector<std::pair<Key, std::vector<uint8_t>>> cache;
            auto getPng = [&](int w, int h, int mode) -> const std::vector<uint8_t>* {
                const Key k{ w, h, mode };
                for (const auto& kv : cache) {
                    if (kv.first == k) return &kv.second;
                }
                Bitmap* src = ((std::max)(w, h) > 512) ? hiMaster : master512.get();
                auto bmp = DownsampleBitmap(*src, w, h, mode == 1, mode == 2);
                if (!bmp) return nullptr;
                std::vector<uint8_t> bytes;
                if (!EncodeBitmapToPngBytes(*bmp, bytes)) return nullptr;
                cache.emplace_back(k, std::move(bytes));
                return &cache.back().second;
            };

            struct TileSpec {
                const wchar_t* name;
                int w;
                int h;
                int mode; // 0=square full-bleed, 1=wide dark-bg centered, 2=splash transparent centered
            };
            static constexpr TileSpec kTiles[] = {
                { L"AppList.scale-100.png", 44, 44, 0 },
                { L"AppList.scale-125.png", 55, 55, 0 },
                { L"AppList.scale-150.png", 66, 66, 0 },
                { L"AppList.scale-200.png", 88, 88, 0 },
                { L"AppList.scale-400.png", 176, 176, 0 },
                { L"BadgeLogo.scale-100.png", 24, 24, 0 },
                { L"BadgeLogo.scale-125.png", 30, 30, 0 },
                { L"BadgeLogo.scale-150.png", 36, 36, 0 },
                { L"BadgeLogo.scale-200.png", 48, 48, 0 },
                { L"BadgeLogo.scale-400.png", 96, 96, 0 },
                { L"SmallTile.scale-100.png", 71, 71, 0 },
                { L"SmallTile.scale-125.png", 89, 89, 0 },
                { L"SmallTile.scale-150.png", 107, 107, 0 },
                { L"SmallTile.scale-200.png", 142, 142, 0 },
                { L"SmallTile.scale-400.png", 284, 284, 0 },
                { L"MedTile.scale-100.png", 150, 150, 0 },
                { L"MedTile.scale-125.png", 188, 188, 0 },
                { L"MedTile.scale-150.png", 225, 225, 0 },
                { L"MedTile.scale-200.png", 300, 300, 0 },
                { L"MedTile.scale-400.png", 600, 600, 0 },
                { L"LargeTile.scale-100.png", 310, 310, 0 },
                { L"LargeTile.scale-125.png", 388, 388, 0 },
                { L"LargeTile.scale-150.png", 465, 465, 0 },
                { L"LargeTile.scale-200.png", 620, 620, 0 },
                { L"LargeTile.scale-400.png", 1240, 1240, 0 },
                { L"Store300x300.png", 300, 300, 0 },
                { L"StoreLogo.scale-100.png", 50, 50, 0 },
                { L"StoreLogo.scale-125.png", 63, 63, 0 },
                { L"StoreLogo.scale-150.png", 75, 75, 0 },
                { L"StoreLogo.scale-200.png", 100, 100, 0 },
                { L"StoreLogo.scale-400.png", 200, 200, 0 },
                { L"WideTile.scale-100.png", 310, 150, 1 },
                { L"WideTile.scale-125.png", 388, 188, 1 },
                { L"WideTile.scale-150.png", 465, 225, 1 },
                { L"WideTile.scale-200.png", 620, 300, 1 },
                { L"WideTile.scale-400.png", 1240, 600, 1 },
                { L"SplashScreen.scale-100.png", 620, 300, 2 },
                { L"SplashScreen.scale-125.png", 775, 375, 2 },
                { L"SplashScreen.scale-150.png", 930, 450, 2 },
                { L"SplashScreen.scale-200.png", 1240, 600, 2 },
                { L"SplashScreen.scale-400.png", 2480, 1200, 2 },
            };
            for (const auto& t : kTiles) {
                const auto p = imagesDir / t.name;
                if (std::filesystem::exists(p, ec)) {
                    if (const auto* bytes = getPng(t.w, t.h, t.mode)) {
                        if (WriteBytesAtomically(p, *bytes)) {
                            anyWritten = true;
                        }
                    }
                }
            }

            static constexpr int kTargetSizes[] = { 16, 20, 24, 30, 32, 36, 40, 48, 60, 64, 72, 80, 96, 256 };
            static constexpr const wchar_t* kSuffixes[] = {
                L".png",
                L"_altform-unplated.png",
                L"_altform-lightunplated.png",
            };
            for (int sz : kTargetSizes) {
                const auto* bytes = getPng(sz, sz, 0);
                if (!bytes) continue;
                for (const wchar_t* suf : kSuffixes) {
                    const std::wstring name = L"AppList.targetsize-" + std::to_wstring(sz) + suf;
                    const auto p = imagesDir / name;
                    if (std::filesystem::exists(p, ec)) {
                        if (WriteBytesAtomically(p, *bytes)) {
                            anyWritten = true;
                        }
                    }
                }
            }
        }
    }

    if (anyWritten) {
        WriteLastSyncedAccent(accentRgb);
        if (notifyShell) {
            // Refresh ONLY Start Menu's TileCache (NEVER call SHCNE_ASSOCCHANGED which blinks the entire Windows desktop!)
            RefreshWindowsStartMenuTileCache();
        }
    }
}

void SyncOnDiskBrandIconsAsync(
    const std::wstring& wsaRootDir,
    COLORREF accentRgb,
    bool notifyShell,
    bool force) noexcept {
    const uint64_t myGen = ++g_asyncSyncGen;
    std::thread([wsaRootDir, accentRgb, notifyShell, force, myGen]() {
        // Coalesce rapid clicks in Windows Settings > Colors so disk + Start Menu refresh runs once for final color.
        Sleep(350);
        if (g_asyncSyncGen.load(std::memory_order_acquire) != myGen) {
            return;
        }
        SyncOnDiskBrandIcons(wsaRootDir, accentRgb, notifyShell, force);
    }).detach();
}

} // namespace openwsa::brand
