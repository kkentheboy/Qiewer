#pragma once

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
