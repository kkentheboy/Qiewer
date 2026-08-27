#include "../../src/viewport_interaction_route.h"

#include <cstdio>

namespace {

int g_failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
            ++g_failures; \
        } \
    } while (false)

void TestTemporaryGroupAndToolbarTakePriority() {
    fasticc::PointerDownRouteInputs inputs;
    inputs.temporaryGroupHandled = true;
    inputs.toolbarContainsPoint = true;
    inputs.specialModeConsumesInput = true;
    inputs.hasBitmapAndCurrentImage = true;
    inputs.compareVisualMode = true;
    inputs.comparePaneContainsPoint = true;
    inputs.fitMode = false;
    CHECK(fasticc::RoutePointerDown(inputs) == fasticc::PointerDownRoute::TemporaryGroup);

    inputs.temporaryGroupHandled = false;
    CHECK(fasticc::RoutePointerDown(inputs) == fasticc::PointerDownRoute::Toolbar);
}

void TestModeAndComparePrecedence() {
    fasticc::PointerDownRouteInputs inputs;
    inputs.specialModeConsumesInput = true;
    inputs.hasBitmapAndCurrentImage = true;
    inputs.compareVisualMode = true;
    inputs.comparePaneContainsPoint = true;
    inputs.fitMode = false;
    CHECK(fasticc::RoutePointerDown(inputs) == fasticc::PointerDownRoute::Ignore);

    inputs.specialModeConsumesInput = false;
    CHECK(fasticc::RoutePointerDown(inputs) == fasticc::PointerDownRoute::Compare);
    inputs.comparePaneContainsPoint = false;
    CHECK(fasticc::RoutePointerDown(inputs) == fasticc::PointerDownRoute::Ignore);
}

void TestPanAndIgnoreGuards() {
    fasticc::PointerDownRouteInputs inputs;
    inputs.hasBitmapAndCurrentImage = true;
    inputs.fitMode = false;
    CHECK(fasticc::RoutePointerDown(inputs) == fasticc::PointerDownRoute::Pan);

    inputs.fitMode = true;
    CHECK(fasticc::RoutePointerDown(inputs) == fasticc::PointerDownRoute::Ignore);
    inputs.fitMode = false;
    inputs.hasBitmapAndCurrentImage = false;
    CHECK(fasticc::RoutePointerDown(inputs) == fasticc::PointerDownRoute::Ignore);
}

}  // namespace

int main() {
    TestTemporaryGroupAndToolbarTakePriority();
    TestModeAndComparePrecedence();
    TestPanAndIgnoreGuards();
    return g_failures == 0 ? 0 : 1;
}
