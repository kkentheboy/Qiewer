#include "../../src/ui/overlay_placement.h"
#include <cassert>

struct Rect { float left, top, right, bottom; };
static bool overlap(Rect a, Rect b) {
    return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}
int main() {
    const Rect bounds{0,0,600,400}, preferred{420,340,590,390};
    const std::array<Rect,4> obstacles{{{60,350,540,400},{50,270,550,340},{200,0,400,100},{}}};
    const auto placed = fasticc::PlaceOverlay(preferred, bounds, obstacles, 7);
    assert(placed.right <= bounds.right && placed.bottom <= bounds.bottom);
    for (const auto& o : obstacles) if (o.right > o.left) assert(!overlap(placed,o));
    assert(placed.right - placed.left == 170 && placed.bottom - placed.top == 50);
    const std::array<Rect,1> narrow{{{100,0,200,400}}};
    const auto lateral = fasticc::PlaceOverlay(Rect{120,100,180,140},bounds,narrow,5);
    assert(!overlap(lateral,narrow[0]));
    const std::array<Rect,0> none{};
    const auto stable = fasticc::PlaceOverlay(preferred,bounds,none,5);
    assert(stable.left == preferred.left && stable.top == preferred.top);
    const auto clamped = fasticc::PlaceOverlay(Rect{-50,-40,30,20},bounds,none,0);
    assert(clamped.left == 0 && clamped.top == 0);
    const Rect oversized{-20,-10,900,800};
    const auto bounded = fasticc::PlaceOverlay(oversized,bounds,none,0);
    assert(bounded.left == 0 && bounded.top == 0 && bounded.right == 600 && bounded.bottom == 400);
    assert(!fasticc::SameOverlayExtent(oversized,bounded));
    assert(fasticc::SameOverlayExtent(preferred,stable));
    const auto empty = fasticc::PlaceOverlay(preferred,Rect{20,20,20,20},none,0);
    assert(empty.right == empty.left && empty.bottom == empty.top);
    assert(!fasticc::SameOverlayExtent(preferred,empty));
    const auto wide = fasticc::PlaceOverlay(Rect{-20,80,700,110},bounds,none,0);
    assert(wide.left == 0 && wide.right == 600 && wide.bottom - wide.top == 30);
    const auto tall = fasticc::PlaceOverlay(Rect{20,-20,50,700},bounds,none,0);
    assert(tall.top == 0 && tall.bottom == 400 && tall.right - tall.left == 30);
    const std::array<Rect,1> all{{bounds}};
    const auto cramped = fasticc::PlaceOverlay(preferred,bounds,all,0);
    assert(cramped.left == preferred.left && cramped.top == preferred.top);
    // Animation seams must never spill outside a subpixel reveal slot.
    for (float dpi : {96.0f,120.0f,144.0f,168.0f,192.0f}) {
        const float stroke = 2.0f * dpi / 96.0f;
        assert(fasticc::BoundedOverlayStroke(Rect{0,0,0.5f,30},stroke) == 0.5f);
        assert(fasticc::BoundedOverlayStroke(Rect{0,0,30,0.25f},stroke) == 0.25f);
        assert(fasticc::BoundedOverlayStroke(Rect{0,0,30,30},stroke) == stroke);
        assert(fasticc::BoundedOverlayStroke(Rect{0,0,0,30},stroke) == 0.0f);
        const float ghostSize = 64.0f * dpi / 96.0f;
        const Rect ghost{0,0,ghostSize,ghostSize};
        const auto portrait = fasticc::FitCenteredOverlay(ghost,100.0f,200.0f);
        const auto landscape = fasticc::FitCenteredOverlay(ghost,200.0f,100.0f);
        assert(portrait.left == ghostSize * 0.25f && portrait.right == ghostSize * 0.75f);
        assert(portrait.top == 0.0f && portrait.bottom == ghostSize);
        assert(landscape.top == ghostSize * 0.25f && landscape.bottom == ghostSize * 0.75f);
        assert(landscape.left == 0.0f && landscape.right == ghostSize);
    }
    // A task card, persistent basket and running panel occupy distinct lanes.
    const Rect combinedBounds{0,0,480,400};
    const std::array<Rect,4> combined{{{100,0,380,75},{80,275,400,335},
        {140,140,340,200},{90,350,390,400}}};
    const auto toast = fasticc::PlaceOverlay(Rect{150,320,330,355},combinedBounds,combined,7);
    assert(toast.left >= 0 && toast.top >= 0 && toast.right <= 480 && toast.bottom <= 400);
    for (const auto& o : combined) assert(!overlap(toast,o));
}
