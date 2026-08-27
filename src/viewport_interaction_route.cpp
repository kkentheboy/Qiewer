#include "viewport_interaction_route.h"

namespace fasticc {

PointerDownRoute RoutePointerDown(const PointerDownRouteInputs& inputs) noexcept {
    if (inputs.temporaryGroupHandled) return PointerDownRoute::TemporaryGroup;
    if (inputs.toolbarContainsPoint) return PointerDownRoute::Toolbar;
    if (inputs.specialModeConsumesInput) return PointerDownRoute::Ignore;
    if (!inputs.hasBitmapAndCurrentImage) return PointerDownRoute::Ignore;
    if (inputs.compareVisualMode) {
        return inputs.comparePaneContainsPoint ? PointerDownRoute::Compare : PointerDownRoute::Ignore;
    }
    return inputs.fitMode ? PointerDownRoute::Ignore : PointerDownRoute::Pan;
}

}  // namespace fasticc
