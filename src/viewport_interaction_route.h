#pragma once

namespace fasticc {

enum class PointerDownRoute : unsigned char {
    TemporaryGroup,
    Toolbar,
    Compare,
    Pan,
    Ignore,
};

// All values are computed by the host before calling this pure priority router.
// specialModeConsumesInput covers the existing redact/split/chroma/sequence/crop
// branches, which each perform their own action before generic
// compare or pan handling is considered.
struct PointerDownRouteInputs {
    bool temporaryGroupHandled = false;
    bool toolbarContainsPoint = false;
    bool specialModeConsumesInput = false;
    bool hasBitmapAndCurrentImage = false;
    bool compareVisualMode = false;
    bool comparePaneContainsPoint = false;
    bool fitMode = true;
};

// Mirrors the relevant HandleLeftButtonDown precedence without touching Win32,
// ViewerApp state, or rendering objects.
PointerDownRoute RoutePointerDown(const PointerDownRouteInputs& inputs) noexcept;

}  // namespace fasticc
