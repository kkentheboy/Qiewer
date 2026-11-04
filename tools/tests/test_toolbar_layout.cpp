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

void TestQuickOverlayDoesNotReserveFullChrome() {
    auto input = DefaultInput();
    input.mode = fasticc::ToolbarLayoutMode::QuickOverlay;
    const auto layout = fasticc::BuildToolbarLayout(input);
    CheckPanel(layout, 0.0f, 0.0f, 0.0f, 0.0f);
    CHECK(NearlyEqual(layout.height, 0.0f));
}

bool IsInClient(const fasticc::ToolbarRectF& rect, const fasticc::ToolbarRectF& client) {
    return rect.left >= client.left - 0.001f && rect.top >= client.top - 0.001f &&
        rect.right <= client.right + 0.001f && rect.bottom <= client.bottom + 0.001f &&
        rect.right >= rect.left - 0.001f && rect.bottom >= rect.top - 0.001f;
}

void TestEditorShellGeometry() {
    fasticc::EditorShellLayoutInput input;
    input.client = fasticc::ToolbarRectF{0.0f, 0.0f, 1200.0f, 800.0f};
    input.inspectorVisible = true;
    input.historyVisible = true;
    input.inspectorContentHeightDip = 800.0f;
    input.inspectorScrollOffset = 100.0f;
    const auto layout = fasticc::BuildEditorShellLayout(input);

    CHECK(NearlyEqual(layout.rail.left, 0.0f));
    CHECK(NearlyEqual(layout.rail.top, 0.0f));
    CHECK(NearlyEqual(layout.rail.right - layout.rail.left, 56.0f));
    CHECK(NearlyEqual(layout.bottom.bottom - layout.bottom.top, 0.0f));
    CHECK(NearlyEqual(layout.inspector.right, 1200.0f));
    CHECK(NearlyEqual(layout.inspector.right - layout.inspector.left, 320.0f));
    CHECK(NearlyEqual(layout.rail.bottom, layout.bottom.top));
    CHECK(NearlyEqual(layout.inspector.bottom, layout.bottom.top));
    CHECK(NearlyEqual(layout.bottom.left, input.client.left));
    CHECK(NearlyEqual(layout.bottom.right, input.client.right));
    CHECK(NearlyEqual(layout.bottom.bottom, input.client.bottom));
    CHECK(NearlyEqual(layout.safeCanvas.left, layout.rail.right));
    CHECK(NearlyEqual(layout.safeCanvas.right, layout.inspector.left));
    CHECK(NearlyEqual(layout.safeCanvas.bottom, layout.bottom.top));
    CHECK(NearlyEqual(layout.history.left,layout.inspector.left));
    CHECK(NearlyEqual(layout.history.right,layout.inspector.right));
    CHECK(NearlyEqual(layout.inspectorViewport.bottom,layout.historyDivider.top));
    CHECK(NearlyEqual(layout.historyDivider.bottom,layout.historyHeader.top));
    CHECK(NearlyEqual(layout.historyHeader.bottom,layout.history.top));
    CHECK(layout.history.bottom <= layout.bottom.top);

    const fasticc::ToolbarRectF client = input.client;
    CHECK(IsInClient(layout.rail, client));
    CHECK(IsInClient(layout.inspector, client));
    CHECK(IsInClient(layout.history, client));
    CHECK(IsInClient(layout.safeCanvas, client));
    CHECK(IsInClient(layout.bottom, client));
    CHECK(layout.inspectorContent.left >= layout.inspector.left - 0.001f);
    CHECK(layout.inspectorContent.right <= layout.inspector.right + 0.001f);
    CHECK(layout.inspectorContent.bottom <= layout.inspector.bottom + 0.001f);
    CHECK(layout.inspectorContent.top < layout.inspector.top);
}

void TestEditorShellSmallAndInvalidInputsStayBounded() {
    const fasticc::ToolbarRectF client{0.0f, 0.0f, 160.0f, 100.0f};
    fasticc::EditorShellLayoutInput input;
    input.client = client;
    input.uiScale = 2.0f;
    input.inspectorVisible = true;
    input.historyVisible = true;
    input.inspectorScrollOffset = 10000.0f;
    input.inspectorContentHeightDip = 10000.0f;
    const auto layout = fasticc::BuildEditorShellLayout(input);

    CHECK(IsInClient(layout.rail, client));
    CHECK(IsInClient(layout.inspector, client));
    CHECK(IsInClient(layout.history, client));
    CHECK(IsInClient(layout.safeCanvas, client));
    CHECK(IsInClient(layout.bottom, client));
    CHECK(layout.inspectorContent.right >= layout.inspectorContent.left - 0.001f);
    CHECK(layout.inspectorContent.bottom >= layout.inspectorContent.top - 0.001f);
    if (layout.inspector.right > layout.inspector.left && layout.inspector.bottom > layout.inspector.top) {
        CHECK(layout.inspectorContent.left >= layout.inspector.left - 0.001f);
        CHECK(layout.inspectorContent.right <= layout.inspector.right + 0.001f);
        CHECK(layout.inspectorContent.bottom <= layout.inspector.bottom + 0.001f);
    }

    input.client = fasticc::ToolbarRectF{100.0f, 80.0f, 20.0f, 10.0f};
    input.uiScale = -1.0f;
    input.inspectorScrollOffset = -100.0f;
    const auto malformed = fasticc::BuildEditorShellLayout(input);
    const fasticc::ToolbarRectF normalizedClient{20.0f, 10.0f, 100.0f, 80.0f};
    CHECK(IsInClient(malformed.rail, normalizedClient));
    CHECK(IsInClient(malformed.inspector, normalizedClient));
    CHECK(IsInClient(malformed.history, normalizedClient));
    CHECK(IsInClient(malformed.safeCanvas, normalizedClient));
    CHECK(IsInClient(malformed.bottom, normalizedClient));
}

void TestEditorShellContentScrollClamp() {
    fasticc::EditorShellLayoutInput input;
    input.client = fasticc::ToolbarRectF{0.0f, 0.0f, 900.0f, 600.0f};
    input.inspectorVisible = true;
    input.inspectorContentHeightDip = 20.0f;
    input.inspectorScrollOffset = 200.0f;
    auto layout = fasticc::BuildEditorShellLayout(input);
    CHECK(layout.inspectorContent.top >= layout.inspector.top - 0.001f);

    input.inspectorContentHeightDip = 1000.0f;
    input.inspectorScrollOffset = 100000.0f;
    layout = fasticc::BuildEditorShellLayout(input);
    CHECK(layout.inspectorContent.top < layout.inspector.top);
    CHECK(NearlyEqual(layout.inspectorContent.bottom,
        layout.inspector.bottom - 14.0f));
    CHECK(layout.inspectorContent.left >= layout.inspector.left - 0.001f);
    CHECK(layout.inspectorContent.right <= layout.inspector.right + 0.001f);
}

void TestDockedEditorFrameAcrossDpiAndSizes() {
    for (float scale : {1.0f, 1.5f, 2.0f}) {
        for (float width : {640.0f, 900.0f, 1400.0f}) {
            fasticc::EditorShellLayoutInput input;
            input.client = {0.0f, 0.0f, width * scale, 600.0f * scale};
            input.uiScale = scale;
            input.inspectorVisible = true;
            const auto layout = fasticc::BuildEditorShellLayout(input);
            CHECK(NearlyEqual(layout.rail.left, input.client.left));
            CHECK(NearlyEqual(layout.inspector.right, input.client.right));
            CHECK(NearlyEqual(layout.rail.bottom, layout.bottom.top));
            CHECK(NearlyEqual(layout.inspector.bottom, layout.bottom.top));
            CHECK(NearlyEqual(layout.bottom.bottom, input.client.bottom));
            CHECK(NearlyEqual(layout.safeCanvas.left, layout.rail.right));
            CHECK(NearlyEqual(layout.safeCanvas.right, layout.inspector.left));
            CHECK(NearlyEqual(layout.safeCanvas.bottom, layout.bottom.top));
            CHECK(layout.safeCanvas.right > layout.safeCanvas.left);
        }
    }
}


void TestFixedInspectorHistoryResizeAndCollapse() {
    for (float scale : {1.0f,1.5f,2.0f}) {
        fasticc::EditorShellLayoutInput input;
        input.client={0,0,900*scale,600*scale};input.uiScale=scale;
        input.inspectorVisible=true;input.historyVisible=true;
        auto before=fasticc::BuildEditorShellLayout(input);
        CHECK(std::fabs(before.historyHeader.bottom-before.historyHeader.top-32.0f*1.6f*scale)<=scale);
        input.historyHeightDip=260;auto resized=fasticc::BuildEditorShellLayout(input);
        CHECK(resized.history.top<before.history.top);
        CHECK(NearlyEqual(resized.safeCanvas.bottom,input.client.bottom));
        CHECK(NearlyEqual(resized.safeCanvas.right,before.safeCanvas.right));
        input.historyCollapsed=true;auto collapsed=fasticc::BuildEditorShellLayout(input);
        CHECK(NearlyEqual(collapsed.history.top,collapsed.history.bottom));
        CHECK(collapsed.historyHeader.bottom>collapsed.historyHeader.top);
        CHECK(collapsed.inspectorViewport.bottom>resized.inspectorViewport.bottom);
        input.historyCollapsed=false;input.historyHeightDip=10000;
        auto clamped=fasticc::BuildEditorShellLayout(input);
        CHECK(clamped.inspectorViewport.bottom-clamped.inspectorViewport.top>=100*scale-1);
        CHECK(IsInClient(clamped.history,input.client));
    }
}


void TestMinimumWindowAcrossDpiProfiles() {
    constexpr float scales[] = {1.0f, 1.25f, 1.5f, 2.0f};
    constexpr fasticc::ToolbarLayoutMode modes[] = {
        fasticc::ToolbarLayoutMode::Normal,
        fasticc::ToolbarLayoutMode::Compare,
        fasticc::ToolbarLayoutMode::PdfReading,
        fasticc::ToolbarLayoutMode::PdfPageSelection,
        fasticc::ToolbarLayoutMode::Edit,
        fasticc::ToolbarLayoutMode::QuickOverlay,
        fasticc::ToolbarLayoutMode::Sequence,
        fasticc::ToolbarLayoutMode::Chroma,
        fasticc::ToolbarLayoutMode::AdvancedPreview,
        fasticc::ToolbarLayoutMode::Split,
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
            if (mode == fasticc::ToolbarLayoutMode::QuickOverlay) {
                CHECK(NearlyEqual(layout.basePanel.left, 0.0f));
                CHECK(NearlyEqual(layout.basePanel.top, 0.0f));
                CHECK(NearlyEqual(layout.basePanel.right, 0.0f));
                CHECK(NearlyEqual(layout.basePanel.bottom, 0.0f));
                CHECK(NearlyEqual(layout.height, 0.0f));
                continue;
            }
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
    TestQuickOverlayDoesNotReserveFullChrome();
    TestEditorShellGeometry();
    TestEditorShellSmallAndInvalidInputsStayBounded();
    TestEditorShellContentScrollClamp();
    TestDockedEditorFrameAcrossDpiAndSizes();
    TestFixedInspectorHistoryResizeAndCollapse();
    TestScaleAndAutoHideTranslation();
    TestMinimumWindowAcrossDpiProfiles();
    TestToolbarPresentationSpec();
    return gFailures == 0 ? 0 : 1;
}
