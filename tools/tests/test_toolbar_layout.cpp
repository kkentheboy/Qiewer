#include "../../src/toolbar_layout.h"

#include <cmath>
#include <cstdio>

namespace {

int gFailures = 0;

void Check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "CHECK failed: %s (line %d)\n", expression, line);
        ++gFailures;
    }
}

bool NearlyEqual(float left, float right) {
    return std::fabs(left - right) < 0.001f;
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

fasticc::ToolbarLayoutInput DefaultInput() {
    fasticc::ToolbarLayoutInput input;
    input.client = fasticc::ToolbarRectF{0.0f, 0.0f, 1200.0f, 800.0f};
    return input;
}

void CheckPanel(const fasticc::ToolbarLayout& layout, float left, float top, float right, float bottom) {
    CHECK(NearlyEqual(layout.basePanel.left, left));
    CHECK(NearlyEqual(layout.basePanel.top, top));
    CHECK(NearlyEqual(layout.basePanel.right, right));
    CHECK(NearlyEqual(layout.basePanel.bottom, bottom));
}

void TestProfiles() {
    auto input = DefaultInput();
    auto layout = fasticc::BuildToolbarLayout(input);
    CheckPanel(layout, 250.0f, 744.0f, 950.0f, 788.0f);
    CHECK(NearlyEqual(layout.height, 44.0f));

    input.mode = fasticc::ToolbarLayoutMode::Sequence;
    layout = fasticc::BuildToolbarLayout(input);
    CheckPanel(layout, 220.0f, 706.0f, 980.0f, 788.0f);
    CHECK(NearlyEqual(layout.height, 82.0f));

    input = DefaultInput();
    input.mode = fasticc::ToolbarLayoutMode::Edit;
    layout = fasticc::BuildToolbarLayout(input);
    CheckPanel(layout, 405.0f, 744.0f, 795.0f, 788.0f);

    input = DefaultInput();
    input.mode = fasticc::ToolbarLayoutMode::Chroma;
    layout = fasticc::BuildToolbarLayout(input);
    CheckPanel(layout, 240.0f, 744.0f, 960.0f, 788.0f);
    input.chromaParametersVisible = true;
    layout = fasticc::BuildToolbarLayout(input);
    CheckPanel(layout, 240.0f, 706.0f, 960.0f, 788.0f);

    input = DefaultInput();
    input.pdfUsesTwoRows = true;
    layout = fasticc::BuildToolbarLayout(input);
    CheckPanel(layout, 250.0f, 706.0f, 950.0f, 788.0f);

    input = DefaultInput();
    input.pbrToolbar = true;
    layout = fasticc::BuildToolbarLayout(input);
    CheckPanel(layout, 210.0f, 744.0f, 990.0f, 788.0f);
}


void TestMinimumWindowAcrossDpiProfiles() {
    constexpr float scales[] = {1.0f, 1.25f, 1.5f, 2.0f};
    constexpr fasticc::ToolbarLayoutMode modes[] = {
        fasticc::ToolbarLayoutMode::Normal,
        fasticc::ToolbarLayoutMode::Compare,
        fasticc::ToolbarLayoutMode::PdfReading,
        fasticc::ToolbarLayoutMode::PdfPageSelection,
        fasticc::ToolbarLayoutMode::Edit,
        fasticc::ToolbarLayoutMode::Sequence,
        fasticc::ToolbarLayoutMode::Chroma,
        fasticc::ToolbarLayoutMode::AdvancedPreview,
        fasticc::ToolbarLayoutMode::Operation,
    };
    for (float scale : scales) {
        for (auto mode : modes) {
            fasticc::ToolbarLayoutInput input;
            input.client = fasticc::ToolbarRectF{0.0f, 0.0f, 640.0f * scale, 480.0f * scale};
            input.uiScale = scale;
            input.mode = mode;
            input.chromaParametersVisible = mode == fasticc::ToolbarLayoutMode::Chroma;
            input.pdfUsesTwoRows = mode == fasticc::ToolbarLayoutMode::PdfPageSelection;
            input.pbrToolbar = mode == fasticc::ToolbarLayoutMode::AdvancedPreview;
            const auto layout = fasticc::BuildToolbarLayout(input);
            CHECK(layout.basePanel.left >= -0.001f);
            CHECK(layout.basePanel.top >= -0.001f);
            CHECK(layout.basePanel.right <= input.client.right + 0.001f);
            CHECK(layout.basePanel.bottom <= input.client.bottom + 0.001f);
            CHECK(layout.basePanel.right > layout.basePanel.left);
            CHECK(layout.basePanel.bottom > layout.basePanel.top);
        }
    }
}

void TestScaleAndAutoHideTranslation() {
    auto input = DefaultInput();
    input.uiScale = 1.5f;
    input.autoHideOffset = 75.0f;
    const auto layout = fasticc::BuildToolbarLayout(input);
    CHECK(NearlyEqual(layout.basePanel.left, 75.0f));
    CHECK(NearlyEqual(layout.basePanel.right, 1125.0f));
    CHECK(NearlyEqual(layout.basePanel.top, 716.0f));
    CHECK(NearlyEqual(layout.basePanel.bottom, 782.0f));
    CHECK(NearlyEqual(layout.height, 66.0f));
    CHECK(NearlyEqual(layout.visiblePanel.left, layout.basePanel.left));
    CHECK(NearlyEqual(layout.visiblePanel.right, layout.basePanel.right));
    CHECK(NearlyEqual(layout.visiblePanel.top, layout.basePanel.top + 75.0f));
    CHECK(NearlyEqual(layout.visiblePanel.bottom, layout.basePanel.bottom + 75.0f));
    CHECK(NearlyEqual(layout.visiblePanel.bottom - layout.visiblePanel.top, layout.height));
}

void TestToolbarPresentationSpec() {
    fasticc::ToolbarPresentationSpec spec;
    spec.mode = fasticc::ToolbarLayoutMode::Compare;
    spec.hidden = false;
    spec.buttons.push_back({1001, true, true, false});
    spec.buttons.push_back({1002, true, false, true});
    CHECK(spec.mode == fasticc::ToolbarLayoutMode::Compare);
    CHECK(!spec.hidden);
    CHECK(spec.buttons.size() == 2u);
    CHECK(spec.buttons[0].id == 1001);
    CHECK(spec.buttons[0].visible);
    CHECK(spec.buttons[0].enabled);
    CHECK(!spec.buttons[0].checked);
    CHECK(spec.buttons[1].id == 1002);
    CHECK(spec.buttons[1].checked);
}

}  // namespace

int main() {
    TestProfiles();
    TestScaleAndAutoHideTranslation();
    TestMinimumWindowAcrossDpiProfiles();
    TestToolbarPresentationSpec();
    return gFailures == 0 ? 0 : 1;
}
