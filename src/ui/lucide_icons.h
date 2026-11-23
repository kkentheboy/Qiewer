#pragma once

#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// Execution-only presentation adapter. Each caller owns its button geometry,
// state, DPI and lifetime; SVG data is immutable. GlyphBitmapCache is a pure,
// bounded UI-thread presentation cache (not a business or image cache).
namespace qiewer::lucide {
#include "../../third_party/lucide_icons/paths.inc"

// Keep the toolbar glyphs a touch lighter than the stock Lucide 2.0-unit
// stroke. The 4x backing surface preserves the fractional change at normal
// DPI, while the fallback path rounds through the same value. Other surfaces
// can explicitly retain the stock width through kDefaultStrokeWidth.
constexpr float kDefaultStrokeWidth = 2.0f;
constexpr float kToolbarStrokeWidth = 1.8f;

inline bool Stroke(HDC dc, const RECT& rect, Icon icon, COLORREF color,
    float strokeWidth) noexcept {
    const Path path = GetPath(icon);
    const float size = static_cast<float>(std::min(rect.right - rect.left, rect.bottom - rect.top));
    if (!dc || size <= 0 || !path.commands) return false;
    const float scale = size / 24.0f;
    const float left = (rect.left + rect.right - size) * 0.5f;
    const float top = (rect.top + rect.bottom - size) * 0.5f;
    const auto point = [&](float x, float y) {
        return POINT{static_cast<LONG>(std::lround(left + x * scale)),
            static_cast<LONG>(std::lround(top + y * scale))};
    };
    LOGBRUSH brush{BS_SOLID, color, 0};
    const LONG penWidth = std::max(1L, std::lround(strokeWidth * scale));
    HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND,
        static_cast<DWORD>(penWidth), &brush, 0, nullptr);
    if (!pen) pen = CreatePen(PS_SOLID, penWidth, color);
    if (!pen) return false;
    const int saved = SaveDC(dc);
    const HGDIOBJ oldPen = SelectObject(dc, pen);
    if (!oldPen || oldPen == HGDI_ERROR) {
        if (saved > 0) RestoreDC(dc, saved);
        DeleteObject(pen);
        return false;
    }
    POINT previous{};
    bool ok = BeginPath(dc) != FALSE;
    for (unsigned i = 0; ok && i < path.count; ++i) {
        const Command& c = path.commands[i];
        switch (c.op) {
            case Op::Move:
                previous = point(c.p[0], c.p[1]);
                ok = MoveToEx(dc, previous.x, previous.y, nullptr) != FALSE;
                break;
            case Op::Line: {
                POINT end = point(c.p[0], c.p[1]);
                // Lucide uses a 0.01-unit open stroke for round-cap dots. Keep
                // that segment nonzero after integer rounding at any DPI.
                if (end.x == previous.x && end.y == previous.y) ++end.x;
                ok = LineTo(dc, end.x, end.y) != FALSE;
                previous = end;
                break;
            }
            case Op::Cubic: {
                const POINT points[] = {point(c.p[0], c.p[1]), point(c.p[2], c.p[3]), point(c.p[4], c.p[5])};
                ok = PolyBezierTo(dc, points, 3) != FALSE;
                previous = points[2];
                break;
            }
            case Op::Close: ok = CloseFigure(dc) != FALSE; break;
        }
    }
    if (ok) ok = EndPath(dc) != FALSE;
    if (ok) ok = StrokePath(dc) != FALSE;
    if (!ok) AbortPath(dc);
    SelectObject(dc, oldPen);
    if (saved > 0) RestoreDC(dc, saved);
    DeleteObject(pen);
    return ok;
}

inline bool Stroke(HDC dc, const RECT& rect, Icon icon, COLORREF color) noexcept {
    return Stroke(dc, rect, icon, color, kToolbarStrokeWidth);
}

inline void Draw(HDC target, const RECT& rect, Icon icon, COLORREF color,
    float strokeWidth = kToolbarStrokeWidth) noexcept {
    const int w = rect.right - rect.left, h = rect.bottom - rect.top;
    if (!target || w <= 0 || h <= 0 || w > INT_MAX / 4 || h > INT_MAX / 4) return;
    // Native GDI stays independent of decoder-worker GDI+ serialization. Round
    // SVG coordinates only after scaling to this 4x surface, not at logical DPI.
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = dc ? CreateCompatibleBitmap(target, w * 4, h * 4) : nullptr;
    HGDIOBJ oldBitmap = bitmap ? SelectObject(dc, bitmap) : nullptr;
    const bool selected = oldBitmap && oldBitmap != HGDI_ERROR;
    if (selected) {
        SetStretchBltMode(dc, COLORONCOLOR);
    }
    bool painted = false;
    if (selected && StretchBlt(dc, 0, 0, w * 4, h * 4, target, rect.left, rect.top, w, h, SRCCOPY)) {
        RECT highResolution{0, 0, w * 4, h * 4};
        const bool stroked = strokeWidth == kToolbarStrokeWidth
            ? Stroke(dc, highResolution, icon, color)
            : Stroke(dc, highResolution, icon, color, strokeWidth);
        if (stroked) {
            const int oldMode = SetStretchBltMode(target, HALFTONE);
            POINT oldOrigin{};
            const BOOL hasOrigin = SetBrushOrgEx(target, 0, 0, &oldOrigin);
            painted = StretchBlt(target, rect.left, rect.top, w, h, dc, 0, 0, w * 4, h * 4, SRCCOPY) != FALSE;
            if (hasOrigin) SetBrushOrgEx(target, oldOrigin.x, oldOrigin.y, nullptr);
            if (oldMode > 0) SetStretchBltMode(target, oldMode);
        }
    }
    if (selected) SelectObject(dc, oldBitmap);
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    // Allocation/transfer failure uses exactly the same vector, with no cached
    // state or alternative icon geometry to maintain.
    if (!painted) {
        if (strokeWidth == kToolbarStrokeWidth) Stroke(target, rect, icon, color);
        else Stroke(target, rect, icon, color, strokeWidth);
    }
}

// Bounded UI-thread presentation cache storing 4x box-filtered premultiplied
// 32bpp alpha DIBs for crisp native GDI compositing without GDI+ lock contention.
// Owned by the presentation window; cleared on DPI/theme change and teardown.
class GlyphBitmapCache {
public:
    static constexpr std::size_t kMaxEntries = 128u;
    static constexpr int kMaxCachedExtent = 128;

    GlyphBitmapCache() = default;
    ~GlyphBitmapCache() noexcept { Clear(); }
    GlyphBitmapCache(const GlyphBitmapCache&) = delete;
    GlyphBitmapCache& operator=(const GlyphBitmapCache&) = delete;

    void Clear() noexcept {
        for (auto& entry : entries_) {
            if (entry.bitmap) {
                DeleteObject(entry.bitmap);
                entry.bitmap = nullptr;
            }
        }
        entries_.clear();
        if (scratchBitmap_) {
            DeleteObject(scratchBitmap_);
            scratchBitmap_ = nullptr;
            scratchBits_ = nullptr;
            scratchWidth_ = 0;
            scratchHeight_ = 0;
        }
        if (memDc_) {
            DeleteDC(memDc_);
            memDc_ = nullptr;
        }
        clock_ = 0u;
    }

    bool Draw(HDC target, const RECT& rect, Icon icon, COLORREF color,
        float strokeWidth = kToolbarStrokeWidth) noexcept {
        const int w = rect.right - rect.left;
        const int h = rect.bottom - rect.top;
        if (!target || w <= 0 || h <= 0 || w > kMaxCachedExtent || h > kMaxCachedExtent) {
            return false;
        }
        const int strokeTenths = static_cast<int>(std::lround(strokeWidth * 10.0f));
        const Key key{icon, w, h, color & 0x00FFFFFFu, strokeTenths};

        if (!EnsureDc(target)) return false;

        HBITMAP cached = FindLocked(key);
        if (!cached) {
            cached = RasterizeAndInsert(target, key, strokeWidth);
            if (!cached) return false;
        }

        const HGDIOBJ oldBmp = SelectObject(memDc_, cached);
        if (!oldBmp || oldBmp == HGDI_ERROR) return false;
        BLENDFUNCTION blend{};
        blend.BlendOp = AC_SRC_OVER;
        blend.BlendFlags = 0;
        blend.SourceConstantAlpha = 255;
        blend.AlphaFormat = AC_SRC_ALPHA;
        const BOOL ok = GdiAlphaBlend(
            target, rect.left, rect.top, w, h,
            memDc_, 0, 0, w, h, blend);
        SelectObject(memDc_, oldBmp);
        return ok != FALSE;
    }

    std::size_t Size() const noexcept { return entries_.size(); }

private:
    struct Key {
        Icon icon = Icon::FolderOpen;
        int width = 0;
        int height = 0;
        COLORREF color = 0;
        int strokeTenths = 0;

        bool operator==(const Key& o) const noexcept {
            return icon == o.icon && width == o.width && height == o.height &&
                color == o.color && strokeTenths == o.strokeTenths;
        }
    };

    struct Entry {
        Key key{};
        HBITMAP bitmap = nullptr;
        std::uint64_t lastUsed = 0u;
    };

    bool EnsureDc(HDC target) noexcept {
        if (memDc_) return true;
        memDc_ = CreateCompatibleDC(target);
        return memDc_ != nullptr;
    }

    bool EnsureScratch(HDC target, int sw, int sh) noexcept {
        if (scratchBitmap_ && scratchBits_ && scratchWidth_ >= sw && scratchHeight_ >= sh) {
            return true;
        }
        if (scratchBitmap_) {
            DeleteObject(scratchBitmap_);
            scratchBitmap_ = nullptr;
            scratchBits_ = nullptr;
            scratchWidth_ = 0;
            scratchHeight_ = 0;
        }
        const int allocW = std::max(sw, scratchWidth_);
        const int allocH = std::max(sh, scratchHeight_);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = allocW;
        bmi.bmiHeader.biHeight = -allocH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(target, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib || !bits) {
            if (dib) DeleteObject(dib);
            return false;
        }
        scratchBitmap_ = dib;
        scratchBits_ = static_cast<std::uint32_t*>(bits);
        scratchWidth_ = allocW;
        scratchHeight_ = allocH;
        return true;
    }

    HBITMAP FindLocked(const Key& key) noexcept {
        for (auto& entry : entries_) {
            if (entry.key == key && entry.bitmap) {
                entry.lastUsed = ++clock_;
                return entry.bitmap;
            }
        }
        return nullptr;
    }

    HBITMAP RasterizeAndInsert(HDC target, const Key& key, float strokeWidth) noexcept {
        const int sw = key.width * 4;
        const int sh = key.height * 4;
        if (!EnsureScratch(target, sw, sh)) return nullptr;

        // Clear only the used 4x region to black (0 coverage).
        for (int row = 0; row < sh; ++row) {
            std::memset(
                scratchBits_ + static_cast<std::size_t>(row) * static_cast<std::size_t>(scratchWidth_),
                0,
                static_cast<std::size_t>(sw) * sizeof(std::uint32_t));
        }

        const HGDIOBJ oldBmp = SelectObject(memDc_, scratchBitmap_);
        if (!oldBmp || oldBmp == HGDI_ERROR) return nullptr;
        const RECT highRes{0, 0, sw, sh};
        const bool stroked = Stroke(memDc_, highRes, key.icon, RGB(255, 255, 255), strokeWidth);
        GdiFlush();
        SelectObject(memDc_, oldBmp);
        if (!stroked) return nullptr;

        BITMAPINFO dstBmi{};
        dstBmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        dstBmi.bmiHeader.biWidth = key.width;
        dstBmi.bmiHeader.biHeight = -key.height;
        dstBmi.bmiHeader.biPlanes = 1;
        dstBmi.bmiHeader.biBitCount = 32;
        dstBmi.bmiHeader.biCompression = BI_RGB;
        void* dstRaw = nullptr;
        HBITMAP dstBmp = CreateDIBSection(target, &dstBmi, DIB_RGB_COLORS, &dstRaw, nullptr, 0);
        if (!dstBmp || !dstRaw) {
            if (dstBmp) DeleteObject(dstBmp);
            return nullptr;
        }

        const std::uint32_t cr = GetRValue(key.color);
        const std::uint32_t cg = GetGValue(key.color);
        const std::uint32_t cb = GetBValue(key.color);
        auto* dstPixels = static_cast<std::uint32_t*>(dstRaw);
        const std::size_t srcStride = static_cast<std::size_t>(scratchWidth_);

        for (int y = 0; y < key.height; ++y) {
            std::uint32_t* dstRow = dstPixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(key.width);
            const std::size_t syBase = static_cast<std::size_t>(y) * 4u;
            for (int x = 0; x < key.width; ++x) {
                const std::size_t sxBase = static_cast<std::size_t>(x) * 4u;
                std::uint32_t sum = 0u;
                for (std::size_t dy = 0u; dy < 4u; ++dy) {
                    const std::uint32_t* srcRow = scratchBits_ + (syBase + dy) * srcStride + sxBase;
                    sum += (srcRow[0] & 0xFFu) + (srcRow[1] & 0xFFu) +
                           (srcRow[2] & 0xFFu) + (srcRow[3] & 0xFFu);
                }
                const std::uint32_t alpha = (sum + 8u) >> 4u;
                if (alpha == 0u) {
                    dstRow[x] = 0u;
                } else if (alpha >= 255u) {
                    dstRow[x] = 0xFF000000u | (cr << 16u) | (cg << 8u) | cb;
                } else {
                    const std::uint32_t pr = (cr * alpha + 127u) / 255u;
                    const std::uint32_t pg = (cg * alpha + 127u) / 255u;
                    const std::uint32_t pb = (cb * alpha + 127u) / 255u;
                    dstRow[x] = (alpha << 24u) | (pr << 16u) | (pg << 8u) | pb;
                }
            }
        }

        if (entries_.size() >= kMaxEntries) {
            auto victim = std::min_element(entries_.begin(), entries_.end(),
                [](const Entry& a, const Entry& b) { return a.lastUsed < b.lastUsed; });
            if (victim != entries_.end()) {
                if (victim->bitmap) DeleteObject(victim->bitmap);
                victim->key = key;
                victim->bitmap = dstBmp;
                victim->lastUsed = ++clock_;
                return dstBmp;
            }
        }
        entries_.push_back(Entry{key, dstBmp, ++clock_});
        return dstBmp;
    }

    HDC memDc_ = nullptr;
    HBITMAP scratchBitmap_ = nullptr;
    std::uint32_t* scratchBits_ = nullptr;
    int scratchWidth_ = 0;
    int scratchHeight_ = 0;
    std::uint64_t clock_ = 0u;
    std::vector<Entry> entries_;
};
}
