#include "theme.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <vector>

namespace aurora {
namespace {

thread_local ThemeMode g_activeTheme = ThemeMode::NeoBrutal;
thread_local bool g_activeDark = false;

COLORREF adjustColor(COLORREF c, int delta) {
    const int r = std::clamp<int>(GetRValue(c) + delta, 0, 255);
    const int g = std::clamp<int>(GetGValue(c) + delta, 0, 255);
    const int b = std::clamp<int>(GetBValue(c) + delta, 0, 255);
    return RGB(r, g, b);
}

COLORREF blendColor(COLORREF a, COLORREF b, double t) {
    const double u = std::clamp(t, 0.0, 1.0);
    const int r = static_cast<int>(std::lround(GetRValue(a) * (1.0 - u) + GetRValue(b) * u));
    const int g = static_cast<int>(std::lround(GetGValue(a) * (1.0 - u) + GetGValue(b) * u));
    const int bl = static_cast<int>(std::lround(GetBValue(a) * (1.0 - u) + GetBValue(b) * u));
    return RGB(r, g, bl);
}

// Small per-thread pen cache avoids kernel GDI CreatePen/DeleteObject churn on every frame
struct PenCache {
    struct Entry { int width = 0; COLORREF color = 0; HPEN pen = nullptr; };
    Entry entries[16]{};
    int nextSlot = 0;

    ~PenCache() {
        for (auto& e : entries) {
            if (e.pen) DeleteObject(e.pen);
        }
    }

    HPEN get(int width, COLORREF color) {
        const int w = (std::max)(1, width);
        for (const auto& e : entries) {
            if (e.pen && e.width == w && e.color == color) return e.pen;
        }
        if (entries[nextSlot].pen) DeleteObject(entries[nextSlot].pen);
        entries[nextSlot] = {w, color, CreatePen(PS_SOLID, w, color)};
        HPEN result = entries[nextSlot].pen;
        nextSlot = (nextSlot + 1) % 16;
        return result;
    }
};
thread_local PenCache g_penCache;

// Reusable 1x1 + 1x32 premultiplied ARGB DIBs for zero-allocation hardware AlphaBlend
struct AlphaBlendCache {
    HDC memDc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;
    uint32_t* bits = nullptr;

    HDC stripDc = nullptr;
    HBITMAP stripBmp = nullptr;
    HGDIOBJ oldStripBmp = nullptr;
    uint32_t* stripBits = nullptr;

    ~AlphaBlendCache() {
        if (memDc) {
            if (oldBmp) SelectObject(memDc, oldBmp);
            if (bmp) DeleteObject(bmp);
            DeleteDC(memDc);
        }
        if (stripDc) {
            if (oldStripBmp) SelectObject(stripDc, oldStripBmp);
            if (stripBmp) DeleteObject(stripBmp);
            DeleteDC(stripDc);
        }
    }

    void ensure(HDC refDc) {
        if (!memDc || !bits) {
            BITMAPV5HEADER bi{};
            bi.bV5Size = sizeof(BITMAPV5HEADER);
            bi.bV5Width = 1;
            bi.bV5Height = -1;
            bi.bV5Planes = 1;
            bi.bV5BitCount = 32;
            bi.bV5Compression = BI_BITFIELDS;
            bi.bV5RedMask = 0x00FF0000;
            bi.bV5GreenMask = 0x0000FF00;
            bi.bV5BlueMask = 0x000000FF;
            bi.bV5AlphaMask = 0xFF000000;
            memDc = CreateCompatibleDC(refDc);
            void* p = nullptr;
            bmp = CreateDIBSection(refDc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &p, nullptr, 0);
            bits = static_cast<uint32_t*>(p);
            if (memDc && bmp) oldBmp = SelectObject(memDc, bmp);
        }
        if (!stripDc || !stripBits) {
            BITMAPV5HEADER sbi{};
            sbi.bV5Size = sizeof(BITMAPV5HEADER);
            sbi.bV5Width = 1;
            sbi.bV5Height = -32;
            sbi.bV5Planes = 1;
            sbi.bV5BitCount = 32;
            sbi.bV5Compression = BI_BITFIELDS;
            sbi.bV5RedMask = 0x00FF0000;
            sbi.bV5GreenMask = 0x0000FF00;
            sbi.bV5BlueMask = 0x000000FF;
            sbi.bV5AlphaMask = 0xFF000000;
            stripDc = CreateCompatibleDC(refDc);
            void* sp = nullptr;
            stripBmp = CreateDIBSection(refDc, reinterpret_cast<BITMAPINFO*>(&sbi), DIB_RGB_COLORS, &sp, nullptr, 0);
            stripBits = static_cast<uint32_t*>(sp);
            if (stripDc && stripBmp) oldStripBmp = SelectObject(stripDc, stripBmp);
        }
    }

    void blendRect(HDC dstDc, const RECT& r, COLORREF rgb, int alpha) {
        if (r.right <= r.left || r.bottom <= r.top || alpha <= 0) return;
        ensure(dstDc);
        if (!memDc || !bits) return;
        const int a = std::clamp(alpha, 0, 255);
        const uint32_t pr = (static_cast<uint32_t>(GetRValue(rgb)) * a + 127) / 255;
        const uint32_t pg = (static_cast<uint32_t>(GetGValue(rgb)) * a + 127) / 255;
        const uint32_t pb = (static_cast<uint32_t>(GetBValue(rgb)) * a + 127) / 255;
        *bits = (static_cast<uint32_t>(a) << 24) | (pr << 16) | (pg << 8) | pb;
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        AlphaBlend(dstDc, r.left, r.top, r.right - r.left, r.bottom - r.top, memDc, 0, 0, 1, 1, bf);
    }

    void blendVerticalSheen(HDC dstDc, const RECT& r, COLORREF rgb, int topAlpha, int botAlpha) {
        if (r.right <= r.left || r.bottom <= r.top) return;
        ensure(dstDc);
        if (!stripDc || !stripBits) return;
        const uint32_t cr = GetRValue(rgb);
        const uint32_t cg = GetGValue(rgb);
        const uint32_t cb = GetBValue(rgb);
        for (int i = 0; i < 32; ++i) {
            const double t = static_cast<double>(i) / 31.0;
            const double smooth = 1.0 - (3.0 * t * t - 2.0 * t * t * t);
            const int a = std::clamp<int>(static_cast<int>(std::lround(botAlpha + (topAlpha - botAlpha) * smooth)), 0, 255);
            const uint32_t pr = (cr * a + 127) / 255;
            const uint32_t pg = (cg * a + 127) / 255;
            const uint32_t pb = (cb * a + 127) / 255;
            stripBits[i] = (static_cast<uint32_t>(a) << 24) | (pr << 16) | (pg << 8) | pb;
        }
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        AlphaBlend(dstDc, r.left, r.top, r.right - r.left, r.bottom - r.top, stripDc, 0, 0, 1, 32, bf);
    }
};
thread_local AlphaBlendCache g_alphaPixel;

void fillVerticalGradient(HDC dc, const RECT& r, COLORREF topCol, COLORREF botCol) {
    if (r.right <= r.left || r.bottom <= r.top) return;
    if (topCol == botCol) {
        fillSolidRect(dc, r, topCol);
        return;
    }
    TRIVERTEX verts[2]{};
    verts[0].x = r.left;
    verts[0].y = r.top;
    verts[0].Red = static_cast<COLOR16>(GetRValue(topCol) << 8);
    verts[0].Green = static_cast<COLOR16>(GetGValue(topCol) << 8);
    verts[0].Blue = static_cast<COLOR16>(GetBValue(topCol) << 8);
    verts[0].Alpha = 0xFF00;

    verts[1].x = r.right;
    verts[1].y = r.bottom;
    verts[1].Red = static_cast<COLOR16>(GetRValue(botCol) << 8);
    verts[1].Green = static_cast<COLOR16>(GetGValue(botCol) << 8);
    verts[1].Blue = static_cast<COLOR16>(GetBValue(botCol) << 8);
    verts[1].Alpha = 0xFF00;

    GRADIENT_RECT gRect{0, 1};
    GradientFill(dc, verts, 2, &gRect, 1, GRADIENT_FILL_RECT_V);
}

// Per-thread cached full-window backdrop bitmap so liquid caustics & metallic sheen render in ~0.05 ms/frame
struct CanvasBackdropCache {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;
    int w = 0;
    int h = 0;
    ThemeMode mode = ThemeMode::NeoBrutal;
    bool darkMode = false;

    ~CanvasBackdropCache() { release(); }

    void release() {
        if (dc) {
            if (oldBmp) SelectObject(dc, oldBmp);
            if (bmp) DeleteObject(bmp);
            DeleteDC(dc);
        }
        dc = nullptr;
        bmp = nullptr;
        oldBmp = nullptr;
        w = 0;
        h = 0;
    }

    void renderLiquidGlassBackdrop(HDC targetDc, int width, int height, const ThemePalette& pal) {
        // Low-res smooth organic caustics (max 280x180) then HALFTONE StretchBlt into native cache ONCE
        const int lw = std::clamp(width / 4, 64, 280);
        const int lh = std::clamp(height / 4, 48, 180);

        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = lw;
        bi.bmiHeader.biHeight = -lh;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;

        void* raw = nullptr;
        HDC tmpDc = CreateCompatibleDC(targetDc);
        HBITMAP tmpBmp = CreateDIBSection(targetDc, &bi, DIB_RGB_COLORS, &raw, nullptr, 0);
        if (!tmpDc || !tmpBmp || !raw) {
            if (tmpBmp) DeleteObject(tmpBmp);
            if (tmpDc) DeleteDC(tmpDc);
            fillVerticalGradient(targetDc, {0, 0, width, height}, pal.background, pal.gradientBottom);
            return;
        }
        HGDIOBJ oldTmp = SelectObject(tmpDc, tmpBmp);
        auto* px = static_cast<uint32_t*>(raw);

        const double topR = GetRValue(pal.background), topG = GetGValue(pal.background), topB = GetBValue(pal.background);
        const double botR = GetRValue(pal.gradientBottom), botG = GetGValue(pal.gradientBottom), botB = GetBValue(pal.gradientBottom);

        // Flowing iridescent liquid pools + dual overlapping caustic waves
        struct Blob { double cx, cy, rx, ry, r, g, b, str; };
        const std::array<Blob, 4> blobs = pal.darkMode
            ? std::array<Blob, 4>{{
                  {0.15, 0.22, 0.34, 0.42, 14.0, 188.0, 248.0, 0.56},
                  {0.76, 0.16, 0.36, 0.38, 86.0, 124.0, 252.0, 0.48},
                  {0.50, 0.78, 0.45, 0.36, 22.0, 218.0, 192.0, 0.48},
                  {0.88, 0.82, 0.32, 0.36, 56.0, 168.0, 255.0, 0.44}
              }}
            : std::array<Blob, 4>{{
                  {0.14, 0.20, 0.36, 0.44, 72.0, 196.0, 255.0, 0.62},
                  {0.76, 0.16, 0.38, 0.40, 134.0, 168.0, 255.0, 0.52},
                  {0.48, 0.80, 0.46, 0.38, 76.0, 232.0, 212.0, 0.56},
                  {0.88, 0.76, 0.34, 0.36, 255.0, 255.0, 255.0, 0.48}
              }};

        for (int y = 0; y < lh; ++y) {
            const double ny = static_cast<double>(y) / (std::max)(1, lh - 1);
            const double baseR = topR + (botR - topR) * ny;
            const double baseG = topG + (botG - topG) * ny;
            const double baseB = topB + (botB - topB) * ny;
            for (int x = 0; x < lw; ++x) {
                const double nx = static_cast<double>(x) / (std::max)(1, lw - 1);
                double r = baseR, g = baseG, b = baseB;

                for (const auto& bl : blobs) {
                    const double dx = (nx - bl.cx) / bl.rx;
                    const double dy = (ny - bl.cy) / bl.ry;
                    const double d2 = dx * dx + dy * dy;
                    if (d2 < 3.6) {
                        const double wt = std::exp(-d2 * 1.35) * bl.str;
                        r += (bl.r - r) * wt;
                        g += (bl.g - g) * wt;
                        b += (bl.b - b) * wt;
                    }
                }

                // Dual interfering sine caustic ribbons for deep fluid shimmer
                const double wave1 = std::sin(nx * 5.8 + ny * 3.4) * std::cos(nx * 2.7 - ny * 4.9);
                const double wave2 = std::sin(nx * 9.2 - ny * 5.5 + 1.1);
                if (wave1 > 0.0) {
                    const double cw = wave1 * (pal.darkMode ? 36.0 : 38.0);
                    r += cw * 0.48;
                    g += cw * 0.88;
                    b += cw;
                }
                if (wave2 > 0.45) {
                    const double cw2 = (wave2 - 0.45) * (pal.darkMode ? 28.0 : 26.0);
                    r += cw2 * 0.72;
                    g += cw2 * 0.96;
                    b += cw2;
                }

                const uint32_t cr = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(r), 0, 255));
                const uint32_t cg = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(g), 0, 255));
                const uint32_t cb = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(b), 0, 255));
                px[y * lw + x] = (cr << 16) | (cg << 8) | cb;
            }
        }

        const int oldMode = SetStretchBltMode(targetDc, HALFTONE);
        SetBrushOrgEx(targetDc, 0, 0, nullptr);
        StretchBlt(targetDc, 0, 0, width, height, tmpDc, 0, 0, lw, lh, SRCCOPY);
        SetStretchBltMode(targetDc, oldMode);

        SelectObject(tmpDc, oldTmp);
        DeleteObject(tmpBmp);
        DeleteDC(tmpDc);
    }

    void drawTo(HDC dstDc, const RECT& r, const ThemePalette& pal, ThemeMode m, bool dark, bool fastStretch) {
        const int rw = r.right - r.left;
        const int rh = r.bottom - r.top;
        if (rw <= 0 || rh <= 0) return;

        // Solid/fast styles don't need an offscreen backdrop cache
        if (pal.style == ThemeSurfaceStyle::NeoBrutal || pal.style == ThemeSurfaceStyle::Studio) {
            fillSolidRect(dstDc, r, pal.background);
            return;
        }

        // During live window resize drag, stretch existing cache at <0.08ms for silky 60+ FPS dragging
        if (fastStretch && dc && bmp && mode == m && darkMode == dark && w > 0 && h > 0) {
            StretchBlt(dstDc, r.left, r.top, rw, rh, dc, 0, 0, w, h, SRCCOPY);
            return;
        }

        if (!dc || w != rw || h != rh || mode != m || darkMode != dark) {
            release();
            dc = CreateCompatibleDC(dstDc);
            bmp = CreateCompatibleBitmap(dstDc, rw, rh);
            if (!dc || !bmp) {
                release();
                fillVerticalGradient(dstDc, r, pal.background, pal.gradientBottom);
                return;
            }
            oldBmp = SelectObject(dc, bmp);
            w = rw;
            h = rh;
            mode = m;
            darkMode = dark;

            if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
                renderLiquidGlassBackdrop(dc, rw, rh, pal);
            } else {
                // Restrained Skeuomorphic brushed anodized metal + subtle machined micro-sheen
                fillVerticalGradient(dc, {0, 0, rw, rh}, pal.background, pal.gradientBottom);
                const COLORREF sheen1 = adjustColor(pal.background, pal.darkMode ? 4 : 5);
                const COLORREF sheen2 = adjustColor(pal.gradientBottom, pal.darkMode ? -3 : -4);
                for (int yy = 0; yy < rh; yy += 4) {
                    fillSolidRect(dc, {0, yy, rw, yy + 1}, (yy % 8 == 0) ? sheen1 : sheen2);
                }
            }
        }

        BitBlt(dstDc, r.left, r.top, rw, rh, dc, 0, 0, SRCCOPY);
    }
};
thread_local CanvasBackdropCache g_canvasCache;

// Zero-allocation rounded primitive renderer using DC_BRUSH / DC_PEN + cached pen table
void drawRoundedSurface(HDC dc, const RECT& r, int radius, COLORREF fillCol,
                        COLORREF borderCol, int borderPx, COLORREF meniscusCol,
                        COLORREF causticCol, COLORREF dropShadow, int shadowOffset,
                        bool withMeniscus, bool withCaustic) {
    if (r.right <= r.left || r.bottom <= r.top) return;
    const int w = r.right - r.left;
    const int h = r.bottom - r.top;
    const int rad = std::clamp(radius, 0, (std::min)(w, h) / 2);

    HGDIOBJ dcBrush = GetStockObject(DC_BRUSH);
    HGDIOBJ dcPen = GetStockObject(DC_PEN);
    HGDIOBJ nullPen = GetStockObject(NULL_PEN);
    HGDIOBJ hollowBrush = GetStockObject(HOLLOW_BRUSH);

    HGDIOBJ oldB = SelectObject(dc, dcBrush);
    HGDIOBJ oldP = SelectObject(dc, nullPen);

    if (shadowOffset > 0) {
        RECT sr{r.left + 1, r.top + shadowOffset, r.right + 1, r.bottom + shadowOffset};
        SetDCBrushColor(dc, dropShadow);
        RoundRect(dc, sr.left, sr.top, sr.right + 1, sr.bottom + 1, rad * 2, rad * 2);
    }

    // Main capsule / rounded body
    SetDCBrushColor(dc, fillCol);
    RoundRect(dc, r.left, r.top, r.right + 1, r.bottom + 1, rad * 2, rad * 2);

    // Smooth multi-band dome specular meniscus (3 soft nested arcs = zero sharp seam, zero region allocs)
    if (withMeniscus && h >= 10 && w >= 12) {
        const int insetX = (std::max)(2, borderPx + 1);
        const int insetY = (std::max)(2, borderPx);
        const int bands = 3;
        const int maxCapH = (std::max)(5, (h * 52) / 100);
        for (int b = 0; b < bands; ++b) {
            const double frac = 1.0 - static_cast<double>(b) * 0.28;
            const int capH = (std::max)(3, static_cast<int>(std::lround(maxCapH * frac)));
            const int ix = insetX + b;
            const int capW = (r.right - ix) - (r.left + ix);
            if (capW <= 4 || capH <= 2) break;
            const int capRad = std::clamp(rad - b - 1, 1, (std::min)(capW, capH) / 2);
            const double mix = (b == 0) ? 0.26 : ((b == 1) ? 0.58 : 1.0);
            SetDCBrushColor(dc, blendColor(fillCol, meniscusCol, mix));
            RoundRect(dc, r.left + ix, r.top + insetY, r.right - ix + 1,
                      r.top + insetY + capH + 1, capRad * 2, capRad * 2);
        }
    }

    // Bottom internal caustic reflection bounce (safely inset past corner arc)
    if (withCaustic && h >= 12) {
        const int safeX = (std::max)(borderPx + 2, (rad * 2) / 3);
        if (r.right - safeX > r.left + safeX + 2) {
            const int cy = r.bottom - (std::max)(2, borderPx + 1);
            fillSolidRect(dc, {r.left + safeX, cy - 2, r.right - safeX, cy}, blendColor(fillCol, causticCol, 0.55));
            fillSolidRect(dc, {r.left + safeX + 2, cy - 1, r.right - safeX - 2, cy}, causticCol);
        }
    }

    // Outer crisp rim border
    if (borderPx > 0) {
        SelectObject(dc, hollowBrush);
        if (borderPx == 1) {
            SelectObject(dc, dcPen);
            SetDCPenColor(dc, borderCol);
        } else {
            SelectObject(dc, g_penCache.get(borderPx, borderCol));
        }
        RoundRect(dc, r.left, r.top, r.right, r.bottom, rad * 2, rad * 2);
    }

    SelectObject(dc, oldP);
    SelectObject(dc, oldB);
}

// ---------- SDF Custom Cursor Engine (32-bit premultiplied ARGB DIB + 1bpp zero mask) ----------
float sdSegment(float px, float py, float ax, float ay, float bx, float by) {
    const float pax = px - ax, pay = py - ay;
    const float bax = bx - ax, bay = by - ay;
    const float denom = bax * bax + bay * bay;
    const float h = denom > 1e-6f ? std::clamp((pax * bax + pay * bay) / denom, 0.0f, 1.0f) : 0.0f;
    const float dx = pax - bax * h;
    const float dy = pay - bay * h;
    return std::sqrt(dx * dx + dy * dy);
}

float sdPolygon(float px, float py, const float* vx, const float* vy, int n) {
    float d2 = 1e9f;
    float s = 1.0f;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        const float ex = vx[j] - vx[i];
        const float ey = vy[j] - vy[i];
        const float wx = px - vx[i];
        const float wy = py - vy[i];
        const float e2 = ex * ex + ey * ey;
        const float t = e2 > 1e-6f ? std::clamp((wx * ex + wy * ey) / e2, 0.0f, 1.0f) : 0.0f;
        const float bx = wx - ex * t;
        const float by = wy - ey * t;
        d2 = (std::min)(d2, bx * bx + by * by);

        const bool c1 = (py >= vy[i]);
        const bool c2 = (py < vy[j]);
        const bool c3 = (ex * wy > ey * wx);
        if ((c1 && c2 && c3) || (!c1 && !c2 && !c3)) s = -s;
    }
    return s * std::sqrt(d2);
}

float sdBox(float px, float py, float cx, float cy, float hx, float hy, float r) {
    const float qx = std::abs(px - cx) - hx + r;
    const float qy = std::abs(py - cy) - hy + r;
    const float mx = (std::max)(qx, 0.0f);
    const float my = (std::max)(qy, 0.0f);
    return (std::min)((std::max)(qx, qy), 0.0f) + std::sqrt(mx * mx + my * my) - r;
}

float evalCursorSdf(float u, float v, ThemeCursorKind kind, float roundness) {
    if (kind == ThemeCursorKind::Arrow) {
        static constexpr float vx[] = {4.0f, 4.0f, 9.8f, 13.8f, 17.2f, 13.2f, 20.8f};
        static constexpr float vy[] = {3.2f, 24.4f, 19.2f, 27.8f, 26.2f, 17.8f, 17.2f};
        return sdPolygon(u, v, vx, vy, 7) - roundness;
    }
    if (kind == ThemeCursorKind::Hand) {
        // Unified capsule hand silhouette: pointing index + folded knuckles + palm + thumb
        float d = sdSegment(u, v, 11.5f, 4.2f, 11.5f, 16.0f) - (2.15f + roundness * 0.4f);
        d = (std::min)(d, sdSegment(u, v, 15.6f, 10.6f, 15.6f, 16.5f) - 1.95f);
        d = (std::min)(d, sdSegment(u, v, 19.3f, 11.6f, 19.3f, 17.0f) - 1.85f);
        d = (std::min)(d, sdSegment(u, v, 22.6f, 13.2f, 22.6f, 18.0f) - 1.70f);
        d = (std::min)(d, sdSegment(u, v, 6.4f, 14.5f, 10.5f, 19.5f) - 2.0f);
        d = (std::min)(d, sdBox(u, v, 16.8f, 20.2f, 6.9f, 5.4f, 3.0f + roundness));
        return d;
    }
    // SizeWE: horizontal double-headed splitter
    static constexpr float lvx[] = {3.2f, 10.2f, 10.2f};
    static constexpr float lvy[] = {16.0f, 10.0f, 22.0f};
    static constexpr float rvx[] = {28.8f, 21.8f, 21.8f};
    static constexpr float rvy[] = {16.0f, 10.0f, 22.0f};
    float d = sdPolygon(u, v, lvx, lvy, 3) - roundness;
    d = (std::min)(d, sdPolygon(u, v, rvx, rvy, 3) - roundness);
    d = (std::min)(d, sdBox(u, v, 16.0f, 16.0f, 6.6f, 2.3f, roundness > 0.3f ? 1.0f : 0.0f));
    return d;
}

HCURSOR buildThemeCursor(ThemeMode mode, bool darkMode, int sizePx, ThemeCursorKind kind) {
    const int sz = std::clamp(sizePx, 24, 64);
    const ThemePalette& pal = getThemePalette(mode, darkMode);

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = sz;
    bi.bV5Height = -sz;  // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    HDC screen = GetDC(nullptr);
    void* rawBits = nullptr;
    HBITMAP colorBmp = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &rawBits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!colorBmp || !rawBits) {
        if (colorBmp) DeleteObject(colorBmp);
        return LoadCursorW(nullptr, IDC_ARROW);
    }

    auto* px = static_cast<uint32_t*>(rawBits);
    const float roundness = (pal.style == ThemeSurfaceStyle::LiquidGlass) ? 0.95f
        : ((pal.style == ThemeSurfaceStyle::Skeuomorphic) ? 0.35f
        : ((pal.style == ThemeSurfaceStyle::Studio) ? 0.15f : 0.0f));
    const float borderT = (pal.style == ThemeSurfaceStyle::NeoBrutal) ? 1.55f
        : ((pal.style == ThemeSurfaceStyle::LiquidGlass) ? 1.25f : 1.15f);
    const float shDx = (pal.style == ThemeSurfaceStyle::NeoBrutal) ? 2.0f : 1.1f;
    const float shDy = (pal.style == ThemeSurfaceStyle::NeoBrutal) ? 2.0f : 1.5f;

    COLORREF fillTop = pal.panel;
    COLORREF fillBot = pal.panel;
    COLORREF rimCol = pal.border;
    COLORREF shCol = RGB(0, 0, 0);
    float baseAlpha = 1.0f;
    float shAlpha = 0.42f;

    if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
        fillTop = (kind == ThemeCursorKind::Hand) ? pal.lime : pal.accentDeep;
        fillBot = fillTop;
        rimCol = RGB(0, 0, 0);
        shCol = RGB(0, 0, 0);
        shAlpha = 0.96f;
    } else if (pal.style == ThemeSurfaceStyle::Skeuomorphic) {
        fillTop = darkMode ? RGB(108, 118, 136) : RGB(255, 255, 255);
        fillBot = darkMode ? RGB(42, 48, 58) : RGB(192, 200, 212);
        rimCol = darkMode ? RGB(14, 16, 22) : RGB(78, 86, 98);
        if (kind == ThemeCursorKind::Hand) fillTop = blendColor(fillTop, pal.accent, 0.25);
        shCol = RGB(8, 10, 14);
        shAlpha = 0.42f;
    } else if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
        // Restrained iOS 26 optical frosted crystal pointer with subtle neutral depth shadow
        fillTop = darkMode ? RGB(230, 236, 246) : RGB(255, 255, 255);
        fillBot = darkMode ? RGB(148, 162, 184) : RGB(214, 224, 238);
        rimCol = darkMode ? RGB(255, 255, 255) : RGB(158, 174, 198);
        shCol = darkMode ? RGB(0, 0, 0) : RGB(28, 42, 66);
        baseAlpha = 0.78f;
        shAlpha = 0.36f;
    } else {
        // Minimal Studio
        fillTop = darkMode ? RGB(242, 245, 252) : RGB(20, 24, 34);
        fillBot = fillTop;
        rimCol = darkMode ? RGB(12, 14, 18) : RGB(255, 255, 255);
        if (kind == ThemeCursorKind::Hand) fillBot = pal.accent;
        shCol = RGB(0, 0, 0);
        shAlpha = 0.30f;
    }

    const float scale = 32.0f / static_cast<float>(sz);
    const float aa = 0.85f * scale + 0.35f;

    for (int y = 0; y < sz; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) * scale;
        for (int x = 0; x < sz; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) * scale;

            const float dMain = evalCursorSdf(u, v, kind, roundness);
            const float dSh = evalCursorSdf(u - shDx, v - shDy, kind, roundness);

            // Soft or hard drop shadow contribution underneath cursor
            float sa = 0.0f;
            if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
                sa = std::clamp(1.0f - (dSh - borderT + aa) / (1.4f * aa), 0.0f, 1.0f) * shAlpha;
            } else {
                const float blur = 1.9f;
                sa = std::clamp(1.0f - (dSh - borderT * 0.6f + blur) / (blur * 2.0f), 0.0f, 1.0f);
                sa = sa * sa * shAlpha;
            }

            float outR = GetRValue(shCol) * sa;
            float outG = GetGValue(shCol) * sa;
            float outB = GetBValue(shCol) * sa;
            float outA = sa;

            // Main cursor alpha (fill + border stroke)
            const float totalEdge = borderT;
            const float cov = std::clamp((totalEdge + aa - dMain) / (2.0f * aa), 0.0f, 1.0f);
            if (cov > 0.0f) {
                const float gradT = std::clamp((v - 3.0f) / 25.0f, 0.0f, 1.0f);
                COLORREF body = blendColor(fillTop, fillBot, gradT);

                // Liquid Glass specular meniscus inside top-left facet
                if (pal.style == ThemeSurfaceStyle::LiquidGlass && dMain < -0.6f && v < 16.5f) {
                    const float gloss = (1.0f - std::clamp((v - 4.0f) / 11.0f, 0.0f, 1.0f)) * 0.62f;
                    body = blendColor(body, RGB(255, 255, 255), gloss);
                }

                // Smooth rim vs fill mix
                const float fillWeight = std::clamp((-aa - dMain) / (2.0f * aa), 0.0f, 1.0f);
                const float rimMix = 1.0f - fillWeight;
                const float fgA = cov * (fillWeight * baseAlpha + rimMix * 0.98f);
                const float fgR = GetRValue(body) * fillWeight + GetRValue(rimCol) * rimMix;
                const float fgG = GetGValue(body) * fillWeight + GetGValue(rimCol) * rimMix;
                const float fgB = GetBValue(body) * fillWeight + GetBValue(rimCol) * rimMix;

                // Porter-Duff OVER onto shadow
                outR = fgR * fgA + outR * (1.0f - fgA);
                outG = fgG * fgA + outG * (1.0f - fgA);
                outB = fgB * fgA + outB * (1.0f - fgA);
                outA = fgA + outA * (1.0f - fgA);
            }

            const uint32_t a8 = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(std::lround(outA * 255.0f)), 0, 255));
            const uint32_t r8 = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(std::lround(outR)), 0, 255));
            const uint32_t g8 = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(std::lround(outG)), 0, 255));
            const uint32_t b8 = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(std::lround(outB)), 0, 255));
            // Clamp premultiplied channels to a8
            const uint32_t pr = (std::min)(r8, a8);
            const uint32_t pg = (std::min)(g8, a8);
            const uint32_t pb = (std::min)(b8, a8);
            px[y * sz + x] = (a8 << 24) | (pr << 16) | (pg << 8) | pb;
        }
    }

    // All-zero 1bpp AND mask enables 32bpp per-pixel alpha cursor compositing in Win32/DWM
    const int maskStride = ((sz + 31) / 32) * 4;
    std::vector<uint8_t> maskBits(static_cast<size_t>(maskStride) * sz, 0);
    HBITMAP maskBmp = CreateBitmap(sz, sz, 1, 1, maskBits.data());

    auto scaleHot = [sz](float norm) -> DWORD {
        return static_cast<DWORD>(std::clamp<int>(static_cast<int>(std::lround(norm * static_cast<float>(sz) / 32.0f)), 0, sz - 1));
    };
    ICONINFO ii{};
    ii.fIcon = FALSE;
    if (kind == ThemeCursorKind::Hand) {
        ii.xHotspot = scaleHot(11.5f);
        ii.yHotspot = scaleHot(4.2f);
    } else if (kind == ThemeCursorKind::SizeWE) {
        ii.xHotspot = static_cast<DWORD>(sz / 2);
        ii.yHotspot = static_cast<DWORD>(sz / 2);
    } else {
        ii.xHotspot = scaleHot(4.0f);
        ii.yHotspot = scaleHot(3.2f);
    }
    ii.hbmMask = maskBmp;
    ii.hbmColor = colorBmp;

    HCURSOR cursor = static_cast<HCURSOR>(CreateIconIndirect(&ii));
    DeleteObject(colorBmp);
    if (maskBmp) DeleteObject(maskBmp);
    return cursor ? cursor : LoadCursorW(nullptr, IDC_ARROW);
}

struct CursorCache {
    struct Item {
        ThemeMode mode{};
        bool darkMode = false;
        int sizePx = 32;
        ThemeCursorKind kind{};
        HCURSOR cursor = nullptr;
    };
    std::mutex mutex;
    std::vector<Item> items;

    ~CursorCache() {
        for (const auto& it : items) {
            if (it.cursor) DestroyCursor(it.cursor);
        }
    }

    HCURSOR get(ThemeMode mode, bool darkMode, int sizePx, ThemeCursorKind kind) {
        std::lock_guard lock(mutex);
        for (const auto& it : items) {
            if (it.mode == mode && it.darkMode == darkMode && it.sizePx == sizePx && it.kind == kind) {
                return it.cursor;
            }
        }
        HCURSOR cur = buildThemeCursor(mode, darkMode, sizePx, kind);
        items.push_back({mode, darkMode, sizePx, kind, cur});
        return cur;
    }
};
CursorCache g_cursorCache;

}  // namespace

void setActiveRenderTheme(ThemeMode mode, bool darkMode) {
    g_activeTheme = mode;
    g_activeDark = darkMode;
}
ThemeMode getActiveRenderTheme() { return g_activeTheme; }
bool getActiveRenderDarkMode() { return g_activeDark; }

const wchar_t* themeDisplayName(ThemeMode mode) {
    switch (mode) {
    case ThemeMode::NeoBrutal: return L"Neo-Brutalist (Default)";
    case ThemeMode::Skeuomorphic: return L"Restrained Skeuomorphic";
    case ThemeMode::LiquidGlass: return L"Liquid Glass";
    case ThemeMode::Studio: return L"Minimal Studio";
    }
    return L"Neo-Brutalist (Default)";
}

std::array<ThemeMode, 4> allThemeModes() {
    return {
        ThemeMode::NeoBrutal,
        ThemeMode::Skeuomorphic,
        ThemeMode::LiquidGlass,
        ThemeMode::Studio
    };
}

const ThemePalette& getThemePalette(ThemeMode mode, bool darkMode) {
    static const ThemePalette neoBrutalLight{
        RGB(242, 239, 233),  // #F2EFE9 concrete canvas
        RGB(242, 239, 233),
        RGB(255, 255, 255),  // sidebar
        RGB(0, 0, 0),        // pitch-black video stage
        RGB(255, 255, 255),  // button/card fill
        RGB(255, 210, 63),   // hover
        RGB(0, 0, 0),        // 3px border
        RGB(0, 0, 0),        // offset shadow
        RGB(255, 255, 255),
        RGB(0, 0, 0),
        RGB(0, 0, 0),
        RGB(64, 62, 58),
        RGB(0, 0, 0),
        RGB(59, 91, 255),    // #3B5BFF electric blue
        RGB(255, 210, 63),   // #FFD23F safety yellow
        RGB(198, 249, 31),   // #C6F91F acid lime
        RGB(255, 77, 77),    // #FF4D4D vermilion
        ThemeSurfaceStyle::NeoBrutal, false, 0, 3, 6
    };
    static const ThemePalette neoBrutalDark{
        RGB(24, 24, 28),     // dark concrete
        RGB(24, 24, 28),
        RGB(34, 34, 40),     // drawer
        RGB(0, 0, 0),
        RGB(44, 44, 52),     // cards
        RGB(255, 210, 63),
        RGB(0, 0, 0),
        RGB(0, 0, 0),
        RGB(72, 72, 82),
        RGB(0, 0, 0),
        RGB(242, 239, 233),  // off-white text
        RGB(178, 174, 168),
        RGB(0, 0, 0),
        RGB(59, 91, 255),
        RGB(255, 210, 63),
        RGB(198, 249, 31),
        RGB(255, 77, 77),
        ThemeSurfaceStyle::NeoBrutal, true, 0, 3, 6
    };
    static const ThemePalette skeuomorphicLight{
        RGB(224, 228, 234),  // brushed anodized aluminum top
        RGB(198, 204, 214),  // brushed aluminum bottom
        RGB(234, 238, 243),  // drawer tray
        RGB(12, 14, 18),     // recessed slate stage
        RGB(242, 245, 249),  // pewter hardware keycap
        RGB(252, 253, 255),  // lit specular hover
        RGB(134, 142, 154),  // machined hairline border
        RGB(170, 176, 186),  // soft drop shadow lip
        RGB(255, 255, 255),  // crisp top metallic catchlight
        RGB(194, 200, 210),  // lower inner bevel
        RGB(26, 31, 39),     // crisp charcoal ink
        RGB(90, 98, 110),    // muted steel ink
        RGB(18, 22, 28),
        RGB(44, 108, 224),   // restrained cobalt accent
        RGB(224, 150, 34),   // warm amber indicator
        RGB(72, 170, 96),    // brushed emerald play key
        RGB(208, 66, 62),    // ruby stop/close
        ThemeSurfaceStyle::Skeuomorphic, false, 5, 1, 2
    };
    static const ThemePalette skeuomorphicDark{
        RGB(38, 42, 51),     // brushed gunmetal titanium top
        RGB(24, 27, 34),     // gunmetal titanium bottom
        RGB(44, 49, 59),     // machined dark tray
        RGB(8, 10, 13),      // deep recessed stage
        RGB(56, 62, 74),     // tactile dark pewter keycap
        RGB(68, 75, 89),     // top-lit gunmetal hover
        RGB(16, 18, 24),     // dark machined seam
        RGB(10, 12, 16),     // drop groove shadow
        RGB(84, 92, 108),    // crisp silver edge catchlight
        RGB(26, 30, 38),     // bottom inner bevel
        RGB(234, 238, 246),  // crisp brushed silver text
        RGB(152, 160, 176),  // muted steel ink
        RGB(16, 19, 24),     // high-contrast ink on bright amber/emerald keys
        RGB(74, 138, 242),   // luminous cobalt accent
        RGB(236, 164, 48),   // warm amber LED accent
        RGB(68, 192, 118),   // emerald play accent
        RGB(224, 76, 72),    // muted crimson
        ThemeSurfaceStyle::Skeuomorphic, true, 5, 1, 2
    };
    static const ThemePalette liquidGlassLight{
        RGB(230, 234, 241),  // neutral alabaster glass backdrop top
        RGB(211, 218, 229),  // cool stone mist bottom
        RGB(244, 247, 252),  // translucent pearl glass tint
        RGB(10, 12, 16),     // neutral deep stage
        RGB(248, 250, 253),  // crystal glass panel
        RGB(255, 255, 255),  // frosted specular hover
        RGB(190, 200, 214),  // delicate neutral rim
        RGB(184, 194, 208),  // soft ambient depth shadow
        RGB(255, 255, 255),  // top-left white catchlight
        RGB(172, 184, 202),  // opposite glass edge thickness
        RGB(20, 24, 34),     // crisp deep ink
        RGB(94, 104, 122),   // muted secondary ink
        RGB(18, 22, 30),     // active glass ink
        RGB(54, 104, 196),   // restrained sapphire progress/primary
        RGB(255, 255, 255),  // frosted elevated selection
        RGB(64, 118, 212),   // subtle active play tint
        RGB(216, 68, 68),    // restrained coral red
        ThemeSurfaceStyle::LiquidGlass, false, 12, 1, 4
    };
    static const ThemePalette liquidGlassDark{
        RGB(11, 13, 18),     // deep dark neutral architectural glass canvas top
        RGB(17, 20, 27),     // subtle charcoal-slate gradient bottom
        RGB(22, 25, 34),     // secondary dark glass
        RGB(6, 8, 12),       // pitch neutral video stage
        RGB(28, 32, 42),     // primary dark glass
        RGB(48, 54, 68),     // frosted hover highlight
        RGB(64, 72, 88),     // delicate neutral translucent outline
        RGB(4, 6, 10),       // soft ambient shadow
        RGB(124, 134, 152),  // top-left neutral glass catchlight
        RGB(10, 12, 16),     // bottom-right edge thickness
        RGB(244, 247, 252),  // crisp near-white text
        RGB(162, 170, 186),  // subtle secondary text
        RGB(250, 252, 255),  // luminous active white glass text
        RGB(154, 196, 255),  // restrained frosted ice-blue progress
        RGB(76, 84, 104),    // elevated frosted active pill
        RGB(176, 208, 255),  // restrained luminous active glass
        RGB(232, 92, 92),    // muted coral close/boost
        ThemeSurfaceStyle::LiquidGlass, true, 12, 1, 4
    };
    static const ThemePalette studioLight{
        RGB(235, 237, 242),  // neutral daylight studio canvas
        RGB(235, 237, 242),
        RGB(248, 249, 252),  // crisp tray
        RGB(12, 14, 18),     // pitch stage
        RGB(255, 255, 255),  // clean flat card
        RGB(228, 234, 244),  // subtle hover
        RGB(202, 209, 222),  // precision 1px hairline
        RGB(210, 216, 226),  // minimal shadow
        RGB(255, 255, 255),
        RGB(240, 242, 246),
        RGB(20, 24, 34),     // high-contrast ink
        RGB(96, 106, 124),   // muted neutral ink
        RGB(16, 20, 28),     // dark ink on calibrated amber/emerald active pills
        RGB(37, 99, 235),    // calibrated studio cobalt
        RGB(245, 158, 11),   // calibrated amber
        RGB(16, 185, 129),   // calibrated emerald
        RGB(220, 38, 38),    // studio crimson
        ThemeSurfaceStyle::Studio, false, 4, 1, 0
    };
    static const ThemePalette studioDark{
        RGB(13, 14, 18),     // Midnight Studio obsidian canvas
        RGB(13, 14, 18),
        RGB(21, 23, 30),     // drawer surface
        RGB(0, 0, 0),        // pitch-black video stage
        RGB(28, 31, 40),     // slate control surface
        RGB(44, 49, 64),     // subtle highlight
        RGB(52, 58, 74),     // thin 1px studio hairline
        RGB(8, 9, 12),
        RGB(68, 74, 92),
        RGB(16, 18, 24),
        RGB(236, 240, 248),  // crisp cool white text
        RGB(140, 148, 166),
        RGB(12, 14, 18),
        RGB(94, 139, 255),   // studio electric blue
        RGB(245, 158, 11),   // calibrated amber
        RGB(52, 211, 153),   // emerald play accent
        RGB(239, 68, 68),
        ThemeSurfaceStyle::Studio, true, 4, 1, 0
    };

    switch (mode) {
    case ThemeMode::Skeuomorphic: return darkMode ? skeuomorphicDark : skeuomorphicLight;
    case ThemeMode::LiquidGlass: return darkMode ? liquidGlassDark : liquidGlassLight;
    case ThemeMode::Studio: return darkMode ? studioDark : studioLight;
    case ThemeMode::NeoBrutal:
    default: return darkMode ? neoBrutalDark : neoBrutalLight;
    }
}

void fillSolidRect(HDC dc, const RECT& r, COLORREF color) {
    if (r.right <= r.left || r.bottom <= r.top) return;
    HGDIOBJ dcBrush = GetStockObject(DC_BRUSH);
    SetDCBrushColor(dc, color);
    FillRect(dc, &r, static_cast<HBRUSH>(dcBrush));
}

void drawThemeCanvas(HDC dc, const RECT& r, const ThemePalette& pal, bool fastStretch) {
    const ThemeMode mode = (pal.style == ThemeSurfaceStyle::Skeuomorphic) ? ThemeMode::Skeuomorphic
        : ((pal.style == ThemeSurfaceStyle::LiquidGlass) ? ThemeMode::LiquidGlass
        : ((pal.style == ThemeSurfaceStyle::Studio) ? ThemeMode::Studio : ThemeMode::NeoBrutal));
    g_canvasCache.drawTo(dc, r, pal, mode, pal.darkMode, fastStretch);
}

void drawTranslucentPane(HDC dc, const RECT& r, COLORREF tint, int alpha0to255, COLORREF border,
                         int borderPx, COLORREF shadow, int shadowOffset) {
    if (r.right <= r.left || r.bottom <= r.top) return;
    const ThemePalette& pal = getThemePalette(g_activeTheme, g_activeDark);
    if (pal.style != ThemeSurfaceStyle::LiquidGlass) {
        drawBrutalBox(dc, r, tint, border, borderPx, shadow, shadowOffset);
        return;
    }

    const int w = r.right - r.left;
    const int h = r.bottom - r.top;
    const int rad = std::clamp(pal.cornerRadius, 0, (std::min)(w, h) / 2);
    const int effBorder = borderPx > 0 ? pal.borderWidth : 0;
    const int effShadow = shadowOffset > 0 ? pal.shadowSize : 0;

    if (effShadow > 0) {
        HGDIOBJ oldB = SelectObject(dc, GetStockObject(DC_BRUSH));
        HGDIOBJ oldP = SelectObject(dc, GetStockObject(NULL_PEN));
        SetDCBrushColor(dc, pal.shadow);
        RoundRect(dc, r.left + 1, r.top + effShadow, r.right + 2, r.bottom + effShadow + 1, rad * 2, rad * 2);
        SelectObject(dc, oldP);
        SelectObject(dc, oldB);
    }

    // Clip to rounded silhouette ONLY for top-level panes (~3 per frame) so liquid caustics shine right through glass!
    HRGN clip = (rad > 0) ? CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, rad * 2, rad * 2) : nullptr;
    const int saved = SaveDC(dc);
    if (clip) SelectClipRgn(dc, clip);
    g_alphaPixel.blendRect(dc, r, tint, alpha0to255);
    // Silky top-to-middle specular glass reflection + inner rim catchlight + bottom caustic bounce
    const int glossH = (std::max)(10, (std::min)(44, h / 3));
    g_alphaPixel.blendVerticalSheen(dc, {r.left, r.top, r.right, r.top + glossH}, RGB(255, 255, 255),
                                  pal.darkMode ? 48 : 112, 0);
    g_alphaPixel.blendRect(dc, {r.left, r.top + 1, r.right, r.top + 2}, RGB(255, 255, 255), pal.darkMode ? 88 : 155);
    g_alphaPixel.blendRect(dc, {r.left, r.bottom - 3, r.right, r.bottom}, pal.bevelDark, pal.darkMode ? 85 : 96);
    RestoreDC(dc, saved);
    if (clip) DeleteObject(clip);

    if (effBorder > 0) {
        HGDIOBJ oldB = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        HGDIOBJ oldP = SelectObject(dc, GetStockObject(DC_PEN));
        SetDCPenColor(dc, pal.border);
        RoundRect(dc, r.left, r.top, r.right, r.bottom, rad * 2, rad * 2);
        SelectObject(dc, oldP);
        SelectObject(dc, oldB);
    }
}

void drawBrutalBox(HDC dc, const RECT& r, COLORREF fill, COLORREF border, int borderPx, COLORREF shadow, int shadowOffset) {
    if (r.right <= r.left || r.bottom <= r.top) return;
    const ThemePalette& pal = getThemePalette(g_activeTheme, g_activeDark);
    if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
        if (shadowOffset > 0) {
            RECT sr{r.left + shadowOffset, r.top + shadowOffset, r.right + shadowOffset, r.bottom + shadowOffset};
            fillSolidRect(dc, sr, shadow);
        }
        fillSolidRect(dc, r, fill);
        if (borderPx > 0) {
            HGDIOBJ dcBrush = GetStockObject(DC_BRUSH);
            SetDCBrushColor(dc, border);
            auto b = static_cast<HBRUSH>(dcBrush);
            RECT top{r.left, r.top, r.right, r.top + borderPx};
            RECT bottom{r.left, r.bottom - borderPx, r.right, r.bottom};
            RECT left{r.left, r.top, r.left + borderPx, r.bottom};
            RECT right{r.right - borderPx, r.top, r.right, r.bottom};
            FillRect(dc, &top, b);
            FillRect(dc, &bottom, b);
            FillRect(dc, &left, b);
            FillRect(dc, &right, b);
        }
        return;
    }

    const int effBorder = borderPx > 0 ? pal.borderWidth : 0;
    const int effShadow = shadowOffset > 0 ? pal.shadowSize : 0;
    if (pal.style == ThemeSurfaceStyle::Skeuomorphic) {
        const COLORREF topHilite = blendColor(fill, pal.bevelLight, pal.darkMode ? 0.18 : 0.42);
        const COLORREF rimCol = (fill == pal.surface) ? adjustColor(pal.border, pal.darkMode ? -6 : -14) : pal.border;
        drawRoundedSurface(dc, r, pal.cornerRadius, fill, rimCol, effBorder, topHilite, pal.bevelDark,
                           pal.shadow, effShadow, fill != pal.surface, fill != pal.surface);
    } else if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
        const bool isDarkStage = (fill == pal.surface || fill == RGB(0, 0, 0));
        const COLORREF meniscusCol = isDarkStage
            ? adjustColor(fill, 8)
            : blendColor(fill, RGB(255, 255, 255), pal.darkMode ? 0.30 : 0.62);
        const COLORREF causticCol = isDarkStage
            ? pal.border
            : blendColor(fill, pal.bevelDark, pal.darkMode ? 0.55 : 0.45);
        drawRoundedSurface(dc, r, pal.cornerRadius, fill, pal.border, effBorder, meniscusCol, causticCol,
                           pal.shadow, effShadow, !isDarkStage, !isDarkStage);
    } else {
        drawRoundedSurface(dc, r, pal.cornerRadius, fill, pal.border, effBorder, fill, fill,
                           pal.shadow, 0, false, false);
    }
}

void drawBrutalButton(HDC dc, const RECT& r, const wchar_t* text, HFONT font,
                      COLORREF fill, COLORREF textColor, COLORREF border,
                      int borderPx, int shadowOffset, bool pressed, bool hovered) {
    const ThemePalette& pal = getThemePalette(g_activeTheme, g_activeDark);
    if (pal.style == ThemeSurfaceStyle::NeoBrutal) {
        const int shift = pressed ? (shadowOffset > 0 ? shadowOffset - 1 : 2) : 0;
        const int activeShadow = pressed ? 1 : shadowOffset;
        RECT btnRect{r.left + shift, r.top + shift, r.right + shift, r.bottom + shift};
        COLORREF actualFill = fill;
        COLORREF actualText = textColor;
        const bool isNeutralPanel = (fill == pal.panel) || (fill == pal.background);
        if (hovered && !pressed && isNeutralPanel) {
            actualFill = pal.panelHover;
            actualText = pal.activeText;
        }
        drawBrutalBox(dc, btnRect, actualFill, border, borderPx, border, activeShadow);
        if (text && *text) {
            HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, actualText);
            RECT tr = btnRect;
            DrawTextW(dc, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (oldFont) SelectObject(dc, oldFont);
        }
        return;
    }

    RECT btnRect = r;
    if (pressed) {
        btnRect.top += 1;
        btnRect.bottom += 1;
    }

    COLORREF actualFill = fill;
    COLORREF actualText = textColor;
    if (hovered && !pressed) {
        if (fill == pal.panel || fill == pal.background) {
            actualFill = pal.panelHover;
            actualText = pal.text;
        } else {
            actualFill = adjustColor(fill, 14);
        }
    } else if (pressed) {
        actualFill = adjustColor(actualFill, pal.darkMode ? -10 : -14);
    }

    if (pal.style == ThemeSurfaceStyle::Skeuomorphic) {
        const COLORREF topCol = pressed ? pal.bevelDark : blendColor(actualFill, pal.bevelLight, pal.darkMode ? 0.24 : 0.56);
        const COLORREF botCol = pressed ? pal.bevelLight : pal.bevelDark;
        drawRoundedSurface(dc, btnRect, pal.cornerRadius, actualFill, pal.border, pal.borderWidth,
                           topCol, botCol, pal.shadow, pressed ? 0 : (shadowOffset > 0 ? 1 : 0), true, true);
    } else if (pal.style == ThemeSurfaceStyle::LiquidGlass) {
        const COLORREF meniscusCol = pressed
            ? blendColor(actualFill, pal.border, 0.20)
            : blendColor(actualFill, RGB(255, 255, 255), pal.darkMode ? (hovered ? 0.42 : 0.28) : (hovered ? 0.78 : 0.65));
        const COLORREF causticCol = blendColor(actualFill, pal.bevelDark, 0.45);
        const COLORREF rimCol = hovered ? blendColor(pal.border, RGB(255, 255, 255), 0.45) : pal.border;
        drawRoundedSurface(dc, btnRect, pal.cornerRadius, actualFill, rimCol, pal.borderWidth,
                           meniscusCol, causticCol, pal.shadow, pressed ? 0 : (shadowOffset > 0 ? 2 : 0), true, true);
    } else {
        // Minimal Studio crisp pill/button
        drawRoundedSurface(dc, btnRect, pal.cornerRadius, actualFill, pal.border, pal.borderWidth,
                           actualFill, actualFill, pal.shadow, 0, false, false);
    }

    if (text && *text) {
        HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, actualText);
        RECT tr = btnRect;
        DrawTextW(dc, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (oldFont) SelectObject(dc, oldFont);
    }
}

HCURSOR getThemeCursor(ThemeMode mode, bool darkMode, UINT dpi, ThemeCursorKind kind) {
    const int px = MulDiv(32, static_cast<int>(dpi > 0 ? dpi : 96), 96);
    return g_cursorCache.get(mode, darkMode, px, kind);
}

}  // namespace aurora
