#pragma once
#include "annotation_raster_geometry.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace fasticc::annotation_geometry {

// Original-image normalized coordinates; distance tests use original pixel aspect.
struct Bounds {
    float left, top, right, bottom;
    float Width() const noexcept { return right - left; }
    float Height() const noexcept { return bottom - top; }
};
enum Handle : unsigned { None = 0, Left = 1, Right = 2, Top = 4, Bottom = 8 };

inline bool ValidResizeDirection(unsigned handle) noexcept {
    constexpr unsigned horizontal = Left | Right, vertical = Top | Bottom;
    return handle != None && !(handle & ~(horizontal | vertical)) &&
        (handle & horizontal) != horizontal && (handle & vertical) != vertical;
}

inline bool FiniteOrderedBounds(Bounds b) noexcept {
    return std::isfinite(b.left) && std::isfinite(b.top) &&
        std::isfinite(b.right) && std::isfinite(b.bottom) &&
        b.left <= b.right && b.top <= b.bottom;
}

template<class Point>
Bounds PointBounds(const std::vector<Point>& points) noexcept {
    if (points.empty()) return {0, 0, 0, 0};
    Bounds b{points.front().u, points.front().v, points.front().u, points.front().v};
    for (const auto& p : points) {
        b.left = std::min(b.left, p.u); b.right = std::max(b.right, p.u);
        b.top = std::min(b.top, p.v); b.bottom = std::max(b.bottom, p.v);
    }
    return b;
}

inline Bounds ExpandBounds(Bounds b, float u, float v) noexcept {
    b.left = std::max(0.0f, b.left - u); b.right = std::min(1.0f, b.right + u);
    b.top = std::max(0.0f, b.top - v); b.bottom = std::min(1.0f, b.bottom + v);
    return b;
}

template<class Point>
float DistanceSquared(Point p, Point a, Point b, float width, float height) noexcept {
    const float dx = (b.u - a.u) * width, dy = (b.v - a.v) * height;
    const float x = (p.u - a.u) * width, y = (p.v - a.v) * height;
    const float len = dx * dx + dy * dy;
    const float t = len > 0.0f ? std::clamp((x * dx + y * dy) / len, 0.0f, 1.0f) : 0.0f;
    const float ex = x - t * dx, ey = y - t * dy;
    return ex * ex + ey * ey;
}

template<class Point>
bool BrushHit(const std::vector<Point>& points, Point p, float w, float h, float radius) noexcept {
    if (points.empty()) return false;
    if (DistanceSquared(p, points.front(), points.front(), w, h) <= radius * radius) return true;
    for (std::size_t i = 1; i < points.size(); ++i)
        if (DistanceSquared(p, points[i - 1], points[i], w, h) <= radius * radius) return true;
    return false;
}

template<class Point>
bool RectangleHit(const std::vector<Point>& points, Point p) noexcept {
    if (points.size() < 2) return false;
    return p.u >= std::min(points[0].u, points[1].u) && p.u <= std::max(points[0].u, points[1].u) &&
        p.v >= std::min(points[0].v, points[1].v) && p.v <= std::max(points[0].v, points[1].v);
}

template<class Point>
bool LassoHit(const std::vector<Point>& points, Point p, float w, float h, float tolerance) noexcept {
    if (points.size() < 3) return false;
    bool inside = false;
    // Match the rasterizer's even-odd fill; include the closing edge.
    for (std::size_t i = 0, j = points.size() - 1; i < points.size(); j = i++) {
        const auto a = points[j], b = points[i];
        if (DistanceSquared(p, a, b, w, h) <= tolerance * tolerance) return true;
        if ((a.v > p.v) != (b.v > p.v) &&
            p.u < a.u + (p.v - a.v) * (b.u - a.u) / (b.v - a.v)) inside = !inside;
    }
    return inside;
}

// A swept eraser must not miss an object between coalesced pointer samples.
// Work in original-image pixel units, like the existing brush hit test.
template<class Point>
float SegmentDistanceSquared(Point a, Point b, Point c, Point d,
                             float width, float height) noexcept {
    const auto side = [](Point p, Point q, Point r) {
        return (static_cast<double>(q.u) - p.u) * (static_cast<double>(r.v) - p.v) -
            (static_cast<double>(q.v) - p.v) * (static_cast<double>(r.u) - p.u);
    };
    const auto opposite = [](double x, double y) {
        return (x < 0 && y > 0) || (x > 0 && y < 0);
    };
    if (opposite(side(a, b, c), side(a, b, d)) &&
        opposite(side(c, d, a), side(c, d, b))) return 0.0f;
    // Also handles collinear overlap, endpoint contact and zero-length segments.
    return std::min({DistanceSquared(a, c, d, width, height),
        DistanceSquared(b, c, d, width, height),
        DistanceSquared(c, a, b, width, height),
        DistanceSquared(d, a, b, width, height)});
}

template<class Point>
bool SweptPolylineHit(const std::vector<Point>& path, const std::vector<Point>& object,
                     float width, float height, float radius, bool closed = false) noexcept {
    if (path.empty() || object.empty() || width <= 0 || height <= 0 || radius < 0) return false;
    const Bounds a = PointBounds(path), b = PointBounds(object);
    if ((a.right - b.left) * width < -radius || (b.right - a.left) * width < -radius ||
        (a.bottom - b.top) * height < -radius || (b.bottom - a.top) * height < -radius) return false;
    const float radius2 = radius * radius;
    for (std::size_t i = 0; i < path.size(); ++i) {
        const Point p = path[i == 0 ? 0 : i - 1], q = path[i];
        for (std::size_t j = 0; j < object.size(); ++j) {
            const Point r = object[j == 0 ? (closed ? object.size() - 1 : 0) : j - 1], s = object[j];
            if (SegmentDistanceSquared(p, q, r, s, width, height) <= radius2) return true;
        }
    }
    return false;
}

template<class Point>
bool SweptPolygonHit(const std::vector<Point>& path, const std::vector<Point>& polygon,
                    float width, float height, float radius) noexcept {
    if (polygon.size() < 3 || path.empty() || width <= 0 || height <= 0 || radius < 0) return false;
    for (const Point p : path)
        if (LassoHit(polygon, p, width, height, radius)) return true;
    return SweptPolylineHit(path, polygon, width, height, radius, true);
}

template<class Point>
bool SweptRectangleHit(const std::vector<Point>& path, const std::vector<Point>& rectangle,
                      float width, float height, float radius) {
    if (rectangle.size() < 2) return false;
    const Point a = rectangle[0], b = rectangle[1];
    const std::vector<Point> corners{{a.u, a.v}, {b.u, a.v}, {b.u, b.v}, {a.u, b.v}};
    return SweptPolygonHit(path, corners, width, height, radius);
}

template<class Point>
bool DragThresholdExceeded(Point start, Point current, float threshold) noexcept {
    const double dx = static_cast<double>(current.u) - start.u;
    const double dy = static_cast<double>(current.v) - start.v;
    return dx * dx + dy * dy >= static_cast<double>(threshold) * threshold;
}

// Preserve the full stroke where possible. If the existing stroke already
// crosses an edge, permit movement inward but never force a jump on mouse-down.
inline float ClampTranslationWithRadius(float lo, float hi, float pad, float delta) noexcept {
    pad = std::max(0.0f, pad);
    const float minimum = -lo + pad, maximum = 1.0f - hi - pad;
    if (minimum > maximum) return std::clamp(delta, -lo, 1.0f - hi);
    return std::clamp(delta, std::min(0.0f, minimum), std::max(0.0f, maximum));
}

template<class Point>
void TranslateWithRadius(const std::vector<Point>& start, std::vector<Point>& out,
                         float du, float dv, float padU, float padV) {
    if (start.empty()) { out.clear(); return; }
    const Bounds b = PointBounds(start);
    du = ClampTranslationWithRadius(b.left, b.right, padU, du);
    dv = ClampTranslationWithRadius(b.top, b.bottom, padV, dv);
    out = start;
    for (auto& p : out) {
        p.u = std::clamp(p.u + du, 0.0f, 1.0f);
        p.v = std::clamp(p.v + dv, 0.0f, 1.0f);
    }
}

// Compatibility helper for existing geometry unit tests; hit testing and
// rendering now share the same exact clipped row visitor.
template<class Point>
bool RasterBrushSweepHit(const std::vector<Point>& path,const std::vector<Point>& stroke,
    std::uint32_t width,std::uint32_t height,float normalizedRadius,float eraserRadius) {
    return fasticc::annotation_raster::SweepHit(fasticc::annotation_raster::Shape::Brush,
        stroke,path,width,height,normalizedRadius,eraserRadius);
}

inline int ParseEraserDiameter(const wchar_t* text, std::size_t length, int fallback) noexcept {
    if (!text || length==0u || length>3u) return std::clamp(fallback,1,200);
    int value=0;
    for (std::size_t i=0;i<length;++i) {
        if (text[i]<L'0' || text[i]>L'9') return std::clamp(fallback,1,200);
        value=value*10+static_cast<int>(text[i]-L'0');
    }
    return std::clamp(value,1,200);
}

// A zero-length brush is a disk: change its radius about a fixed centre.
inline float ResizeDotRadius(float u,float v,float w,float h,float shortEdge,float start,
                             unsigned handle,float du,float dv) noexcept {
    if (!ValidResizeDirection(handle) || !std::isfinite(u) || !std::isfinite(v) ||
        u<0.0f || u>1.0f || v<0.0f || v>1.0f ||
        !std::isfinite(w) || !std::isfinite(h) || !std::isfinite(shortEdge) ||
        !(w>0.0f && h>0.0f && shortEdge>0.0f) ||
        !std::isfinite(du) || !std::isfinite(dv) || (du==0.0f && dv==0.0f)) return start;
    const float normalized=std::isfinite(start)?std::clamp(start,0.0f,0.25f):0.025f;
    const float old=std::max(0.5f,normalized*shortEdge);
    double delta=0.0; unsigned axes=0u;
    if (handle&Left) {delta-=static_cast<double>(du)*w; ++axes;} else if (handle&Right) {delta+=static_cast<double>(du)*w; ++axes;}
    if (handle&Top) {delta-=static_cast<double>(dv)*h; ++axes;} else if (handle&Bottom) {delta+=static_cast<double>(dv)*h; ++axes;}
    if (!axes) return start;
    const float available=std::max(0.5f,std::min({u*w,(1.0f-u)*w,v*h,(1.0f-v)*h,0.25f*shortEdge}));
    const float upper=std::max(old,available); // already clipped disk may shrink, not expand
    const float next=static_cast<float>(std::clamp(old+delta/static_cast<double>(axes),0.5,static_cast<double>(upper)));
    return next==old?start:std::min(0.25f,next/shortEdge);
}

struct ScreenResizeHandle { unsigned direction; float x, y; };

// Uniformly enlarge an oriented control frame, preserving the handle's
// original-coordinate identity. Never overlap or cross the usable canvas.
inline std::vector<ScreenResizeHandle> SeparateResizeHandles(
    std::vector<ScreenResizeHandle> handles, Bounds visible, float gap) {
    if (handles.size()<2u || !std::isfinite(gap) || !(gap>0.0f) ||
        !FiniteOrderedBounds(visible)) return {};
    double cx=0.0,cy=0.0,minDistance=gap;
    unsigned seen=0u;
    for (std::size_t i=0;i<handles.size();++i) {
        const auto& h=handles[i];
        if (!ValidResizeDirection(h.direction) || !std::isfinite(h.x) || !std::isfinite(h.y) ||
            h.x<visible.left || h.x>visible.right || h.y<visible.top || h.y>visible.bottom ||
            (seen & (1u << h.direction))) return {};
        seen |= 1u << h.direction;
        cx+=h.x; cy+=h.y;
        for (std::size_t j=0;j<i;++j)
            minDistance=std::min(minDistance,std::hypot(static_cast<double>(h.x)-handles[j].x,
                static_cast<double>(h.y)-handles[j].y));
    }
    if (!(minDistance>0.0)) return {};
    if (minDistance>=gap) return handles;
    cx/=static_cast<double>(handles.size());cy/=static_cast<double>(handles.size());
    const double scale=gap/minDistance;
    for (auto& h:handles) {
        const double x=cx+(h.x-cx)*scale,y=cy+(h.y-cy)*scale;
        if (x<visible.left || x>visible.right || y<visible.top || y>visible.bottom) return {};
        h.x=static_cast<float>(x);h.y=static_cast<float>(y);
    }
    // Screen coordinates are floats; rounding must not collapse two targets.
    for (std::size_t i=0;i<handles.size();++i)
        for (std::size_t j=0;j<i;++j)
            if (std::hypot(static_cast<double>(handles[i].x)-handles[j].x,
                static_cast<double>(handles[i].y)-handles[j].y) < gap*(1.0-1e-5)) return {};
    return handles;
}

// Fit a control frame in the visible canvas. Small objects get a larger
// frame, never overlapping hit targets. The actual geometry is unchanged.
inline std::vector<ScreenResizeHandle> LayoutResizeHandles(
    Bounds box, Bounds visible, float gap, bool horizontal = true, bool vertical = true) {
    if (!(gap > 0.0f) || !std::isfinite(gap) || (!horizontal && !vertical) ||
        !FiniteOrderedBounds(box) || !FiniteOrderedBounds(visible) ||
        visible.Width() <= 0.0f || visible.Height() <= 0.0f ||
        (horizontal && static_cast<double>(visible.right)-visible.left < 2.0*gap) ||
        (vertical && static_cast<double>(visible.bottom)-visible.top < 2.0*gap) ||
        box.left < visible.left || box.right > visible.right ||
        box.top < visible.top || box.bottom > visible.bottom) return {};
    const auto fit = [gap](double lo, double hi, double min, double max) {
        const double span = std::min(max - min, std::max(hi - lo, 2.0 * gap));
        const double start = std::clamp((lo + hi - span) * 0.5, min, max - span);
        return Bounds{static_cast<float>(start), 0.0f, static_cast<float>(start + span), 0.0f};
    };
    const auto x = fit(box.left, box.right, visible.left, visible.right);
    const auto y = fit(box.top, box.bottom, visible.top, visible.bottom);
    const float l = x.left, r = x.right, t = y.left, b = y.right;
    const float cx = static_cast<float>((static_cast<double>(l) + r) * 0.5),
        cy = static_cast<float>((static_cast<double>(t) + b) * 0.5);
    if (!horizontal) return {{Top,cx,t},{Bottom,cx,b}};
    if (!vertical) return {{Left,l,cy},{Right,r,cy}};
    return {{Left|Top,l,t},{Top,cx,t},{Right|Top,r,t},{Right,r,cy},
        {Right|Bottom,r,b},{Bottom,cx,b},{Left|Bottom,l,b},{Left,l,cy}};
}

inline unsigned HitResizeHandle(const std::vector<ScreenResizeHandle>& handles,
                                float x, float y, float radius) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(radius) || radius < 0.0f) return None;
    unsigned result = None;
    double best = static_cast<double>(radius) * radius;
    for (const auto& handle : handles) {
        if (!ValidResizeDirection(handle.direction) || !std::isfinite(handle.x) || !std::isfinite(handle.y)) continue;
        const double dx = static_cast<double>(x) - handle.x, dy = static_cast<double>(y) - handle.y;
        const double distance = dx * dx + dy * dy;
        if (distance <= best && (result == None || distance < best)) {
            result = handle.direction; best = distance;
        }
    }
    return result;
}

// Keep the stationary edge fixed. An already clipped stroke may move inward
// but must not jump at mouse-down or become more clipped through resizing.
inline Bounds ResizeBoundsWithPadding(Bounds b, unsigned handle, float du, float dv,
                                     float padU, float padV, float minU, float minV) noexcept {
    if (!ValidResizeDirection(handle) || !FiniteOrderedBounds(b) ||
        b.left<0.0f || b.top<0.0f || b.right>1.0f || b.bottom>1.0f ||
        !std::isfinite(du) || !std::isfinite(dv) ||
        !std::isfinite(padU) || !std::isfinite(padV) ||
        !std::isfinite(minU) || !std::isfinite(minV)) return b;
    const float minW = std::min(b.Width(), std::max(0.0f, minU));
    const float minH = std::min(b.Height(), std::max(0.0f, minV));
    const float left = std::min(b.left, std::clamp(padU, 0.0f, 1.0f));
    const float right = std::max(b.right, 1.0f - std::clamp(padU, 0.0f, 1.0f));
    const float top = std::min(b.top, std::clamp(padV, 0.0f, 1.0f));
    const float bottom = std::max(b.bottom, 1.0f - std::clamp(padV, 0.0f, 1.0f));
    if (b.Width() > 0.0f) {
        if (handle & Left) b.left = std::clamp(b.left + du, left, b.right - minW);
        if (handle & Right) b.right = std::clamp(b.right + du, b.left + minW, right);
    }
    if (b.Height() > 0.0f) {
        if (handle & Top) b.top = std::clamp(b.top + dv, top, b.bottom - minH);
        if (handle & Bottom) b.bottom = std::clamp(b.bottom + dv, b.top + minH, bottom);
    }
    return b;
}

template<class Point>
void Translate(const std::vector<Point>& start, std::vector<Point>& out, float du, float dv) {
    if (start.empty()) { out.clear(); return; }
    const Bounds b = PointBounds(start);
    // Clamp a single translation, not every vertex independently.
    du = std::clamp(du, -b.left, 1.0f - b.right);
    dv = std::clamp(dv, -b.top, 1.0f - b.bottom);
    out = start;
    for (auto& p : out) {
        p.u = std::clamp(p.u + du, 0.0f, 1.0f);
        p.v = std::clamp(p.v + dv, 0.0f, 1.0f);
    }
}

inline Bounds ResizeBounds(Bounds b, unsigned handle, float du, float dv) noexcept {
    const float minW = std::min(b.Width(), 0.002f), minH = std::min(b.Height(), 0.002f);
    if (handle & Left) b.left = std::clamp(b.left + du, 0.0f, b.right - minW);
    if (handle & Right) b.right = std::clamp(b.right + du, b.left + minW, 1.0f);
    if (handle & Top) b.top = std::clamp(b.top + dv, 0.0f, b.bottom - minH);
    if (handle & Bottom) b.bottom = std::clamp(b.bottom + dv, b.top + minH, 1.0f);
    return b;
}

template<class Point>
void Resize(const std::vector<Point>& start, std::vector<Point>& out, Bounds from, Bounds to) {
    const float sx = from.Width() > 0.0f ? to.Width() / from.Width() : 1.0f;
    const float sy = from.Height() > 0.0f ? to.Height() / from.Height() : 1.0f;
    out = start;
    for (auto& p : out) {
        p.u = std::clamp(to.left + (p.u - from.left) * sx, 0.0f, 1.0f);
        p.v = std::clamp(to.top + (p.v - from.top) * sy, 0.0f, 1.0f);
    }
}

} // namespace fasticc::annotation_geometry
