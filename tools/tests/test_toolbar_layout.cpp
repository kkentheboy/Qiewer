#include "../../src/toolbar_layout.h"
#include "../../src/ui_theme.h"
#include "../../src/ui/numeric_scrub_edit.h"
#ifdef _WIN32
#include "../../src/ui/onboarding_tips.h"
#include "../../src/ui/onboarding_welcome_layout.h"
#endif
#include <utility>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace {

int gFailures = 0;

void Check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "CHECK failed: %s (line %d)\n", expression, line);
        ++gFailures;
    }
}

// Verify all segment roles through the same stateless projection as ViewerApp.
constexpr bool SameRgb(fasticc::UiRgb a, fasticc::UiRgb b) {
    return a.r == b.r && a.g == b.g && a.b == b.b;
}
constexpr bool SegmentRolesAreDistinct() {
    using fasticc::ResolveSegmentVisual;
    using P = fasticc::UiPalette;
    const auto normal = ResolveSegmentVisual(true, false, false, false);
    const auto hover = ResolveSegmentVisual(true, false, true, false);
    const auto press = ResolveSegmentVisual(true, false, true, true);
    const auto selected = ResolveSegmentVisual(true, true, false, false);
    const auto selectedHover = ResolveSegmentVisual(true, true, true, false);
    const auto selectedPress = ResolveSegmentVisual(true, true, true, true);
    const auto disabled = ResolveSegmentVisual(false, false, true, true);
    const auto disabledSelected = ResolveSegmentVisual(false, true, true, true);
    return !normal.drawSurface && !normal.drawBorder &&
        hover.drawSurface && SameRgb(hover.background, P::kBrandHoverFill) &&
        press.drawSurface && SameRgb(press.background, P::kBrandPressedFill) &&
        selected.drawSurface && selected.drawBorder && SameRgb(selected.background, P::kToolSelectedFill) &&
        selectedHover.drawBorder && SameRgb(selectedHover.background, P::kToolSelectedHover) &&
        selectedPress.drawBorder && SameRgb(selectedPress.background, P::kToolSelectedPress) &&
        !disabled.drawSurface && SameRgb(disabled.text, P::kTextDisabled) &&
        disabledSelected.drawSurface && disabledSelected.drawBorder &&
        SameRgb(disabledSelected.text, P::kTextDisabled) &&
        SameRgb(disabledSelected.background, P::kSurfaceCard);
}
static_assert(SegmentRolesAreDistinct(), "segment visual roles and disabled selection");

constexpr bool NativeTooltipGeometryIsBounded() {
    using fasticc::PlaceUiTooltip;
    using fasticc::UiTooltipRect;
    constexpr UiTooltipRect screen{-1200, 0, 0, 900};
    const auto above = PlaceUiTooltip({-500, 840, -420, 880}, screen, 260, 80, 8, false);
    const auto right = PlaceUiTooltip({-1190, 300, -1140, 340}, screen, 260, 80, 8, true);
    const auto flip = PlaceUiTooltip({-90, 8, -20, 40}, screen, 260, 80, 8, true);
    const auto left = PlaceUiTooltip({-130, 100, -20, 800}, screen, 260, 700, 8, true);
    const auto impossible = PlaceUiTooltip({-500, 100, -400, 140}, screen, 1201, 80, 8, false);
    const auto overlap = PlaceUiTooltip({0, 0, 100, 100}, {0, 0, 100, 100}, 80, 80, 8, false);
    return above.valid && above.avoidsAnchor && above.y + 80 <= 840 &&
        right.valid && right.avoidsAnchor && right.x >= -1140 &&
        flip.valid && flip.avoidsAnchor && flip.y >= 40 &&
        left.valid && left.avoidsAnchor && left.x + 260 <= -130 &&
        !impossible.valid && overlap.valid && !overlap.avoidsAnchor &&
        overlap.x >= 0 && overlap.y >= 0 && overlap.x + 80 <= 100 && overlap.y + 80 <= 100;
}
static_assert(NativeTooltipGeometryIsBounded(), "native tooltip screen/client placement");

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

    input = DefaultInput();
    input.mode = fasticc::ToolbarLayoutMode::Collage;
    layout = fasticc::BuildToolbarLayout(input);
    CheckPanel(layout, 340.0f, 668.0f, 860.0f, 788.0f);
    CHECK(NearlyEqual(layout.height, 120.0f));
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

    fasticc::EditorInspectorLayoutInput inspectorInput;
    inspectorInput.shell = layout;
    inspectorInput.tool = fasticc::EditTool::ColorAdjustment;
    inspectorInput.scrollOffsetPx = 100.0f;
    const auto inspector = fasticc::BuildEditorInspectorLayout(inspectorInput);
    CHECK(inspector.content.left >= inspector.viewport.left - 0.001f);
    CHECK(inspector.content.right <= inspector.viewport.right + 0.001f);
    CHECK(inspector.content.bottom <= inspector.viewport.bottom + 0.001f);
    CHECK(inspector.content.top < inspector.viewport.top);
}

void TestEditorShellSmallAndInvalidInputsStayBounded() {
    const fasticc::ToolbarRectF client{0.0f, 0.0f, 160.0f, 100.0f};
    fasticc::EditorShellLayoutInput input;
    input.client = client;
    input.uiScale = 2.0f;
    input.inspectorVisible = true;
    input.historyVisible = true;
    const auto layout = fasticc::BuildEditorShellLayout(input);

    CHECK(IsInClient(layout.rail, client));
    CHECK(IsInClient(layout.inspector, client));
    CHECK(IsInClient(layout.history, client));
    CHECK(IsInClient(layout.safeCanvas, client));
    CHECK(IsInClient(layout.bottom, client));
    fasticc::EditorInspectorLayoutInput inspectorInput;
    inspectorInput.shell = layout;
    inspectorInput.uiScale = input.uiScale;
    inspectorInput.tool = fasticc::EditTool::ColorAdjustment;
    inspectorInput.scrollOffsetPx = 10000.0f;
    const auto inspector = fasticc::BuildEditorInspectorLayout(inspectorInput);
    CHECK(inspector.scrollOffsetPx <= inspector.maximumScrollOffsetPx + 0.001f);
    CHECK(inspector.content.right >= inspector.content.left - 0.001f);
    CHECK(inspector.content.bottom >= inspector.content.top - 0.001f);
    if (inspector.viewport.right > inspector.viewport.left && inspector.viewport.bottom > inspector.viewport.top) {
        CHECK(inspector.content.left >= inspector.viewport.left - 0.001f);
        CHECK(inspector.content.right <= inspector.viewport.right + 0.001f);
        CHECK(inspector.content.bottom <= inspector.viewport.bottom + 0.001f);
    }

    input.client = fasticc::ToolbarRectF{100.0f, 80.0f, 20.0f, 10.0f};
    input.uiScale = -1.0f;
    const auto malformed = fasticc::BuildEditorShellLayout(input);
    const fasticc::ToolbarRectF normalizedClient{20.0f, 10.0f, 100.0f, 80.0f};
    CHECK(IsInClient(malformed.rail, normalizedClient));
    CHECK(IsInClient(malformed.inspector, normalizedClient));
    CHECK(IsInClient(malformed.history, normalizedClient));
    CHECK(IsInClient(malformed.safeCanvas, normalizedClient));
    CHECK(IsInClient(malformed.bottom, normalizedClient));
    inspectorInput.shell = malformed;
    inspectorInput.uiScale = input.uiScale;
    inspectorInput.scrollOffsetPx = -100.0f;
    const auto malformedInspector = fasticc::BuildEditorInspectorLayout(inspectorInput);
    CHECK(malformedInspector.scrollOffsetPx >= 0.0f);
    CHECK(malformedInspector.content.right >= malformedInspector.content.left - 0.001f);
    CHECK(malformedInspector.content.bottom >= malformedInspector.content.top - 0.001f);
}

void TestEditorShellContentScrollClamp() {
    fasticc::EditorShellLayoutInput input;
    input.client = fasticc::ToolbarRectF{0.0f, 0.0f, 900.0f, 600.0f};
    input.inspectorVisible = true;
    const auto shell = fasticc::BuildEditorShellLayout(input);
    fasticc::EditorInspectorLayoutInput inspectorInput;
    inspectorInput.shell = shell;
    auto inspector = fasticc::BuildEditorInspectorLayout(inspectorInput);
    CHECK(inspector.content.top >= inspector.viewport.top - 0.001f);

    inspectorInput.tool = fasticc::EditTool::ColorAdjustment;
    inspectorInput.scrollOffsetPx = 100000.0f;
    inspector = fasticc::BuildEditorInspectorLayout(inspectorInput);
    CHECK(inspector.content.top < inspector.viewport.top);
    CHECK(NearlyEqual(inspector.content.bottom,
        inspector.viewport.bottom - 14.0f));
    CHECK(inspector.content.left >= inspector.viewport.left - 0.001f);
    CHECK(inspector.content.right <= inspector.viewport.right + 0.001f);
    CHECK(NearlyEqual(inspector.scrollOffsetPx, inspector.maximumScrollOffsetPx));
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
        CHECK(std::fabs(before.historyHeader.bottom-before.historyHeader.top-38.0f*scale)<=scale);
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

const fasticc::EditorInspectorCardLayout* FindInspectorCard(
    const fasticc::EditorInspectorLayout& layout, fasticc::EditorCardId id) {
    const auto found = std::find_if(layout.cards.begin(), layout.cards.end(),
        [id](const fasticc::EditorInspectorCardLayout& card) { return card.id == id; });
    return found == layout.cards.end() ? nullptr : &*found;
}

const fasticc::EditorInspectorParameterLayout* FindInspectorParameter(
    const fasticc::EditorInspectorLayout& layout, fasticc::EditorParameterKind kind) {
    const auto found = std::find_if(layout.parameters.begin(), layout.parameters.end(),
        [kind](const fasticc::EditorInspectorParameterLayout& parameter) { return parameter.kind == kind; });
    return found == layout.parameters.end() ? nullptr : &*found;
}

const fasticc::EditorInspectorActionLayout* FindInspectorAction(
    const fasticc::EditorInspectorLayout& layout, fasticc::EditorInspectorActionId id) {
    const auto found = std::find_if(layout.actions.begin(), layout.actions.end(),
        [id](const fasticc::EditorInspectorActionLayout& action) { return action.id == id; });
    return found == layout.actions.end() ? nullptr : &*found;
}

void TestEditorInspectorGeometryAndStableIds() {
    fasticc::EditorShellLayoutInput shellInput;
    shellInput.client = {0.0f, 0.0f, 1400.0f, 1800.0f};
    shellInput.inspectorVisible = true;
    shellInput.historyVisible = true;
    shellInput.historyHeightDip = 220.0f;
    const auto shell = fasticc::BuildEditorShellLayout(shellInput);

    fasticc::EditorInspectorLayoutInput input;
    input.shell = shell;
    input.tool = fasticc::EditTool::ColorAdjustment;
    input.expandedParameters[static_cast<std::size_t>(fasticc::EditorParameterKind::Exposure)] = true;
    input.expandedParameters[static_cast<std::size_t>(fasticc::EditorParameterKind::Hue)] = true;
    const auto color = fasticc::BuildEditorInspectorLayout(input);
    CHECK(color.cards.size() == 5u);
    CHECK(color.parameters.size() == 17u);
    const std::array<fasticc::EditorCardId, 5> groupOrder{
        fasticc::EditorCardId::BasicLighting, fasticc::EditorCardId::WhiteBalance,
        fasticc::EditorCardId::Saturation, fasticc::EditorCardId::AdvancedColor,
        fasticc::EditorCardId::Effects};
    const std::array<std::size_t, 5> groupCounts{4u, 2u, 2u, 3u, 6u};
    std::size_t rowIndex = 0u;
    for (std::size_t group = 0; group < groupOrder.size(); ++group) {
        CHECK(color.cards[group].id == groupOrder[group]);
        CHECK(color.cards[group].canReset);
        for (std::size_t row = 0; row < groupCounts[group]; ++row)
            CHECK(color.parameters[rowIndex++].cardId == groupOrder[group]);
    }
    for (std::size_t kind = static_cast<std::size_t>(fasticc::EditorParameterKind::Exposure);
         kind <= static_cast<std::size_t>(fasticc::EditorParameterKind::GrainSize); ++kind) {
        CHECK(std::count_if(color.parameters.begin(), color.parameters.end(), [kind](const auto& row) {
            return static_cast<std::size_t>(row.kind) == kind;
        }) == 1);
    }
    CHECK(FindInspectorAction(color, fasticc::EditorInspectorActionId::ColorInvert) != nullptr);
    // Inline parameter rows must never expand a second details band or shift
    // adjacent controls regardless of expandedParameters state.
    auto collapsedInput = input;
    collapsedInput.expandedParameters[static_cast<std::size_t>(fasticc::EditorParameterKind::Exposure)] = false;
    const auto collapsedExposureLayout = fasticc::BuildEditorInspectorLayout(collapsedInput);
    const auto* collapsedContrast = FindInspectorParameter(collapsedExposureLayout, fasticc::EditorParameterKind::Contrast);
    const auto* expandedContrast = FindInspectorParameter(color, fasticc::EditorParameterKind::Contrast);
    CHECK(collapsedContrast && expandedContrast);
    CHECK(collapsedContrast->label.top == expandedContrast->label.top);
    CHECK(collapsedContrast->value.top == expandedContrast->value.top);
    CHECK(collapsedExposureLayout.maximumScrollOffsetPx == color.maximumScrollOffsetPx);
    CHECK(color.cards[0].id == fasticc::EditorCardId::BasicLighting);
    CHECK(color.cards[1].id == fasticc::EditorCardId::WhiteBalance);
    CHECK(color.cards[2].id == fasticc::EditorCardId::Saturation);
    CHECK(color.cards[3].id == fasticc::EditorCardId::AdvancedColor);
    CHECK(color.cards[4].id == fasticc::EditorCardId::Effects);
    CHECK(color.cards[0].canReset);
    CHECK(NearlyEqual(color.cards[0].titleText.left - color.cards[0].bounds.left, 10.0f));
    CHECK(NearlyEqual(color.cards[0].divider.left - color.cards[0].bounds.left, 10.0f));
    CHECK(NearlyEqual(color.cards[0].titleText.right, color.cards[0].bounds.right - 10.0f));
    CHECK(NearlyEqual(color.cards[0].divider.right, color.cards[0].bounds.right - 10.0f));
    const auto* exposure = FindInspectorParameter(color, fasticc::EditorParameterKind::Exposure);
    const auto* contrast = FindInspectorParameter(color, fasticc::EditorParameterKind::Contrast);
    const auto* highlights = FindInspectorParameter(color, fasticc::EditorParameterKind::Highlights);
    const auto* shadows = FindInspectorParameter(color, fasticc::EditorParameterKind::Shadows);
    const auto* hue = FindInspectorParameter(color, fasticc::EditorParameterKind::Hue);
    CHECK(exposure != nullptr && !exposure->expanded && exposure->visible && exposure->sliderVisible &&
        exposure->sliderInline && !exposure->expandedDetailsVisible);
    CHECK(hue != nullptr && !hue->expanded && hue->visible && hue->sliderVisible &&
        hue->sliderInline && !hue->expandedDetailsVisible);
    for (const auto& parameter : color.parameters) {
        CHECK(parameter.visible);
        CHECK(parameter.sliderInline);
        CHECK(parameter.sliderVisible);
        CHECK(!parameter.expanded);
        CHECK(!parameter.expandedDetailsVisible);
        CHECK(parameter.label.right <= parameter.slider.left);
        CHECK(parameter.slider.right <= parameter.value.left);
        CHECK(parameter.label.top <= parameter.slider.top &&
            parameter.slider.bottom <= parameter.label.bottom);
        CHECK(parameter.slider.right <= color.content.right);
        CHECK(NearlyEqual(parameter.value.right, exposure->value.right));
        CHECK(NearlyEqual(parameter.value.bottom - parameter.value.top, 28.0f));
        CHECK(NearlyEqual(parameter.slider.left, exposure->slider.left));
        CHECK(NearlyEqual(parameter.slider.right, exposure->slider.right));
        CHECK(NearlyEqual(parameter.label.bottom - parameter.label.top,
            exposure->label.bottom - exposure->label.top));
    }
    CHECK(contrast != nullptr && highlights != nullptr && shadows != nullptr);
    if (exposure && contrast && highlights && shadows) {
        CHECK(NearlyEqual(contrast->label.top - exposure->label.bottom,
            highlights->label.top - contrast->label.bottom));
        CHECK(NearlyEqual(highlights->label.top - contrast->label.bottom,
            shadows->label.top - highlights->label.bottom));
    }
    const auto* colorReset = FindInspectorAction(color, fasticc::EditorInspectorActionId::ColorReset);
    CHECK(colorReset != nullptr && colorReset->visible && colorReset->cardId == fasticc::EditorCardId::None);
    const auto* basic = FindInspectorCard(color, fasticc::EditorCardId::BasicLighting);
    CHECK(basic != nullptr);
    if (basic) {
        const float hitX = (basic->headerHit.left + basic->headerHit.right) * 0.5f;
        const float hitY = (basic->headerHit.top + basic->headerHit.bottom) * 0.5f;
        CHECK(fasticc::HitTestEditorCardHeader(color, hitX, hitY) == fasticc::EditorCardId::BasicLighting);
        CHECK(fasticc::HitTestEditorCardHeader(color, hitX, color.clip.top - 1.0f) == fasticc::EditorCardId::None);
    }

    // Maximized 1080p and 1440p windows with expanded History pane must fit all 5
    // Color Adjustment cards and trailing action row without scrolling, expanding
    // row spacing comfortably when taller viewport height is available.
    {
        fasticc::EditorShellLayoutInput maxShellInput;
        maxShellInput.client = {0.0f, 0.0f, 1920.0f, 1000.0f};
        maxShellInput.inspectorVisible = true;
        maxShellInput.historyVisible = true;
        maxShellInput.historyCollapsed = false;
        maxShellInput.historyHeightDip = 180.0f;
        fasticc::EditorInspectorLayoutInput maxColorInput;
        maxColorInput.shell = fasticc::BuildEditorShellLayout(maxShellInput);
        maxColorInput.tool = fasticc::EditTool::ColorAdjustment;
        const auto maxColor = fasticc::BuildEditorInspectorLayout(maxColorInput);
        CHECK(maxColor.maximumScrollOffsetPx == 0.0f);
        CHECK(!maxColor.scrollbarVisible);
        const auto* maxReset = FindInspectorAction(maxColor, fasticc::EditorInspectorActionId::ColorReset);
        CHECK(maxReset != nullptr && maxReset->visible);
        const auto* maxExposure = FindInspectorParameter(maxColor, fasticc::EditorParameterKind::Exposure);
        CHECK(maxExposure != nullptr && maxExposure->label.right - maxExposure->label.left >= 68.0f);

        maxShellInput.client = {0.0f, 0.0f, 2560.0f, 1360.0f};
        maxColorInput.shell = fasticc::BuildEditorShellLayout(maxShellInput);
        const auto tallColor = fasticc::BuildEditorInspectorLayout(maxColorInput);
        CHECK(tallColor.maximumScrollOffsetPx == 0.0f);
        CHECK(!tallColor.scrollbarVisible);
        const auto* tallReset = FindInspectorAction(tallColor, fasticc::EditorInspectorActionId::ColorReset);
        CHECK(tallReset != nullptr && tallReset->visible);
        const auto* tallExposure = FindInspectorParameter(tallColor, fasticc::EditorParameterKind::Exposure);
        const auto* tallContrast = FindInspectorParameter(tallColor, fasticc::EditorParameterKind::Contrast);
        const auto* tallHighlights = FindInspectorParameter(tallColor, fasticc::EditorParameterKind::Highlights);
        CHECK(tallExposure && tallContrast && tallHighlights);
        CHECK(tallExposure->label.bottom - tallExposure->label.top >= 31.0f);
        CHECK(NearlyEqual(tallContrast->label.top - tallExposure->label.bottom,
            tallHighlights->label.top - tallContrast->label.bottom));
    }

    input.tool = fasticc::EditTool::AutoOptimize;
    input.expandedParameters[static_cast<std::size_t>(fasticc::EditorParameterKind::AutoStrength)] = true;
    const auto automatic = fasticc::BuildEditorInspectorLayout(input);
    CHECK(automatic.cards.size() == 2u);
    CHECK(automatic.cards[0].id == fasticc::EditorCardId::AutoOptimizeToggle);
    CHECK(automatic.cards[1].id == fasticc::EditorCardId::AutoOptimizeParameters);
    CHECK(!automatic.cards[0].canReset && automatic.cards[1].canReset);
    const auto* autoToggle = FindInspectorAction(automatic, fasticc::EditorInspectorActionId::AutoToggle);
    const auto* autoReset = FindInspectorAction(automatic, fasticc::EditorInspectorActionId::AutoReset);
    const auto* autoStrength = FindInspectorParameter(automatic, fasticc::EditorParameterKind::AutoStrength);
    CHECK(autoToggle != nullptr && autoToggle->cardId == fasticc::EditorCardId::AutoOptimizeToggle);
    CHECK(autoReset != nullptr && autoReset->cardId == fasticc::EditorCardId::AutoOptimizeParameters);
    CHECK(autoStrength != nullptr && autoStrength->sliderInline && autoStrength->sliderVisible &&
        !autoStrength->expandedDetailsVisible);

    input.tool = fasticc::EditTool::CropTransform;
    input.cropTransformMode = fasticc::CropTransformSubMode::Crop;
    input.transformOriginalDimensions = {1050u, 1417u};
    input.transformOutputDimensions = {1174u, 1584u};
    input.transformOriginalDpi = 72u;
    input.transformOutputDpi = 72u;
    const auto crop = fasticc::BuildEditorInspectorLayout(input);
    auto compactInput = input;
    compactInput.shell.inspectorViewport.bottom = compactInput.shell.inspectorViewport.top + 400.0f;
    const auto compactCrop = fasticc::BuildEditorInspectorLayout(compactInput);
    CHECK(compactCrop.cards.size() == 1u && compactCrop.cards[0].id == fasticc::EditorCardId::CropModule);
    const auto* compactConfirm = FindInspectorAction(compactCrop, fasticc::EditorInspectorActionId::CropConfirm);
    const auto* compactFlip = FindInspectorAction(compactCrop, fasticc::EditorInspectorActionId::CropFlipHorizontal);
    CHECK(compactConfirm && compactFlip && compactConfirm->bounds.top < compactFlip->bounds.top);
    CHECK(compactConfirm && compactConfirm->visible);
    CHECK(crop.cards.size() == 1u);
    CHECK(crop.cards[0].id == fasticc::EditorCardId::CropModule);
    CHECK(std::wstring(crop.cards[0].title) == L"裁剪" && crop.cards[0].canReset);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::TransformTabCrop) != nullptr);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::TransformTabFixedSize) != nullptr);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::TransformTabExpand) != nullptr);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::TransformCurrentInfo) == nullptr);

    using CropAction = fasticc::EditorInspectorActionId;
    for (const bool compact : {false, true}) {
        auto singleModeInput = compact ? compactInput : input;
        singleModeInput.cropTransformSingleMode = true;
        const auto singleCrop = fasticc::BuildEditorInspectorLayout(singleModeInput);
        CHECK(FindInspectorAction(singleCrop, CropAction::TransformTabCrop) == nullptr);
        CHECK(FindInspectorAction(singleCrop, CropAction::TransformTabFixedSize) == nullptr);
        CHECK(FindInspectorAction(singleCrop, CropAction::TransformTabExpand) == nullptr);
        const auto* confirm = FindInspectorAction(singleCrop, CropAction::CropConfirm);
        const auto* cancel = FindInspectorAction(singleCrop, CropAction::CropCancel);
        const auto* flip = FindInspectorAction(singleCrop, CropAction::CropFlipHorizontal);
        CHECK(confirm && cancel && flip);
        if (confirm && cancel && flip) {
            CHECK(NearlyEqual(confirm->bounds.top, cancel->bounds.top));
            CHECK((confirm->bounds.top < flip->bounds.top) == compact);
        }
    }

    const auto checkImageParameters = [](const fasticc::EditorInspectorLayout& layout,
        unsigned int expectedOutputDpi) {
        using A = fasticc::EditorInspectorActionId;
        (void)expectedOutputDpi;
        const auto* original = FindInspectorAction(layout, A::TransformImageOriginal);
        const auto* output = FindInspectorAction(layout, A::TransformImageOutput);
        CHECK(original && output);
        CHECK(FindInspectorAction(layout, A::TransformCurrentInfo) == nullptr);
        CHECK(FindInspectorAction(layout, A::TransformOutputHint) == nullptr);
        if (original && output) {
            CHECK(output->cardId == original->cardId);
            CHECK(original->readOnlyLabel == L"原图" && output->readOnlyLabel == L"修改后");
            CHECK(original->readOnlyValue == L"1050 × 1417");
            CHECK(output->readOnlyValue == L"1174 × 1584");
            CHECK(!original->emphasizeValue && output->emphasizeValue);
            CHECK(NearlyEqual(original->bounds.left, output->bounds.left));
            CHECK(NearlyEqual(original->bounds.right, output->bounds.right));
            CHECK(original->bounds.bottom <= output->bounds.top);
        }
    };
    checkImageParameters(crop, 72u);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::TransformUnit) == nullptr);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::TransformDpi) == nullptr);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropAspect) != nullptr);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropWidth) != nullptr);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropAspectLock) != nullptr);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropHeight) != nullptr);
    const auto* cropFlipH = FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropFlipHorizontal);
    const auto* cropFlipV = FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropFlipVertical);
    CHECK(cropFlipH != nullptr && cropFlipH->visible && cropFlipH->cardId == fasticc::EditorCardId::CropModule);
    CHECK(cropFlipV != nullptr && cropFlipV->visible && cropFlipV->cardId == fasticc::EditorCardId::CropModule);
    if (cropFlipH && cropFlipV) {
        CHECK(NearlyEqual(cropFlipH->bounds.top, cropFlipV->bounds.top));
        CHECK(cropFlipH->bounds.right < cropFlipV->bounds.left);
    }
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropReset) != nullptr);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropClearApplied) != nullptr);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropCancel) != nullptr &&
        FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropCancel)->visible);
    CHECK(FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropConfirm) != nullptr &&
        FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropConfirm)->visible);
    const auto* cropReset = FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropReset);
    const auto* cropClear = FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropClearApplied);
    const auto* cropConfirm = FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropConfirm);
    const auto* cropCancel = FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropCancel);
    CHECK(cropReset && cropClear && cropConfirm && cropCancel);
    if (cropReset && cropClear && cropConfirm && cropCancel && cropFlipH) {
        CHECK(cropFlipH->bounds.bottom <= cropReset->bounds.top);
        CHECK(NearlyEqual(cropReset->bounds.top, cropClear->bounds.top));
        CHECK(cropReset->bounds.bottom <= cropConfirm->bounds.top);
        CHECK(NearlyEqual(cropConfirm->bounds.top, cropCancel->bounds.top));
    }
    CHECK(crop.fieldLabels.size() == 3u);
    if (crop.fieldLabels.size() == 3u) {
        CHECK(std::wstring(crop.fieldLabels[0].text) == L"图像参数" && crop.fieldLabels[0].sectionHeading);
        CHECK(std::wstring(crop.fieldLabels[1].text) == L"宽" && crop.fieldLabels[1].visible);
        CHECK(std::wstring(crop.fieldLabels[2].text) == L"高" && crop.fieldLabels[2].visible);
        const auto* cropW = FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropWidth);
        const auto* cropLock = FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropAspectLock);
        const auto* cropH = FindInspectorAction(crop, fasticc::EditorInspectorActionId::CropHeight);
        CHECK(cropW && cropLock && cropH);
        if (cropW && cropLock && cropH) {
            CHECK(crop.fieldLabels[1].bounds.right <= cropW->bounds.left + 0.01f);
            CHECK(cropW->bounds.right <= cropLock->bounds.left + 0.01f);
            CHECK(cropLock->bounds.right <= crop.fieldLabels[2].bounds.left + 0.01f);
            CHECK(crop.fieldLabels[2].bounds.right <= cropH->bounds.left + 0.01f);
        }
    }

    input.cropTransformMode = fasticc::CropTransformSubMode::FixedSize;
    input.transformOutputDpi = 300u;
    input.cropTransformResizeNeedsFitChoice = false;
    input.cropTransformResizeContain = true;
    const auto cropFixedExact = fasticc::BuildEditorInspectorLayout(input);
    CHECK(cropFixedExact.cards.size() == 1u);
    CHECK(cropFixedExact.cards[0].id == fasticc::EditorCardId::CanvasTransformModule);
    CHECK(std::wstring(cropFixedExact.cards[0].title) == L"缩放变换");
    CHECK(!cropFixedExact.fieldLabels.empty());
    checkImageParameters(cropFixedExact, 300u);
    CHECK(FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformPreset) != nullptr);
    CHECK(FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformResizeWidth) != nullptr);
    CHECK(FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformResizeLock) != nullptr);
    CHECK(FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformResizeHeight) != nullptr);
    CHECK(FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformFitContain) == nullptr);
    CHECK(FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformFitCover) == nullptr);
    CHECK(FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformExpandBgTransparent) == nullptr);
    CHECK(FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformExpandBgWhite) == nullptr);
    CHECK(FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformExpandBgColor) == nullptr);
    CHECK(FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformReset) == nullptr);
    CHECK(FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformApply) != nullptr &&
        FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformApply)->visible);
    CHECK(cropFixedExact.fieldLabels.size() == 4u);
    if (cropFixedExact.fieldLabels.size() == 4u) {
        CHECK(std::wstring(cropFixedExact.fieldLabels[0].text) == L"图像参数");
        CHECK(cropFixedExact.fieldLabels[1].cardId == fasticc::EditorCardId::CanvasTransformModule);
        CHECK(std::wstring(cropFixedExact.fieldLabels[1].text) == L"DPI");
        CHECK(cropFixedExact.fieldLabels[1].visible);
        CHECK(cropFixedExact.fieldLabels[1].bounds.right > cropFixedExact.fieldLabels[1].bounds.left);
        CHECK(std::wstring(cropFixedExact.fieldLabels[2].text) == L"宽" && cropFixedExact.fieldLabels[2].visible);
        CHECK(std::wstring(cropFixedExact.fieldLabels[3].text) == L"高" && cropFixedExact.fieldLabels[3].visible);
        const auto* resizeW = FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformResizeWidth);
        const auto* resizeLock = FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformResizeLock);
        const auto* resizeH = FindInspectorAction(cropFixedExact, fasticc::EditorInspectorActionId::TransformResizeHeight);
        CHECK(resizeW && resizeLock && resizeH);
        if (resizeW && resizeLock && resizeH) {
            CHECK(cropFixedExact.fieldLabels[2].bounds.right <= resizeW->bounds.left + 0.01f);
            CHECK(resizeW->bounds.right <= resizeLock->bounds.left + 0.01f);
            CHECK(resizeLock->bounds.right <= cropFixedExact.fieldLabels[3].bounds.left + 0.01f);
            CHECK(cropFixedExact.fieldLabels[3].bounds.right <= resizeH->bounds.left + 0.01f);
        }
    }

    input.cropTransformResizeNeedsFitChoice = true;
    input.cropTransformResizeContain = true;
    const auto cropFixedContain = fasticc::BuildEditorInspectorLayout(input);
    CHECK(cropFixedContain.cards.size() == 1u);
    checkImageParameters(cropFixedContain, 300u);
    CHECK(FindInspectorAction(cropFixedContain, fasticc::EditorInspectorActionId::TransformFitContain) != nullptr);
    CHECK(FindInspectorAction(cropFixedContain, fasticc::EditorInspectorActionId::TransformFitCover) != nullptr);
    CHECK(FindInspectorAction(cropFixedContain, fasticc::EditorInspectorActionId::TransformExpandBgTransparent) != nullptr);
    CHECK(FindInspectorAction(cropFixedContain, fasticc::EditorInspectorActionId::TransformExpandBgWhite) != nullptr);
    CHECK(FindInspectorAction(cropFixedContain, fasticc::EditorInspectorActionId::TransformExpandBgColor) != nullptr);
    CHECK(FindInspectorAction(cropFixedContain, fasticc::EditorInspectorActionId::TransformReset) == nullptr);
    CHECK(FindInspectorAction(cropFixedContain, fasticc::EditorInspectorActionId::TransformApply) != nullptr &&
        FindInspectorAction(cropFixedContain, fasticc::EditorInspectorActionId::TransformApply)->visible);

    input.cropTransformResizeContain = false;
    const auto cropFixedCover = fasticc::BuildEditorInspectorLayout(input);
    CHECK(cropFixedCover.cards.size() == 1u);
    checkImageParameters(cropFixedCover, 300u);
    CHECK(FindInspectorAction(cropFixedCover, fasticc::EditorInspectorActionId::TransformFitContain) != nullptr);
    CHECK(FindInspectorAction(cropFixedCover, fasticc::EditorInspectorActionId::TransformExpandBgWhite) == nullptr);
    CHECK(FindInspectorAction(cropFixedCover, fasticc::EditorInspectorActionId::TransformReset) == nullptr);
    CHECK(FindInspectorAction(cropFixedCover, fasticc::EditorInspectorActionId::TransformApply) != nullptr &&
        FindInspectorAction(cropFixedCover, fasticc::EditorInspectorActionId::TransformApply)->visible);

    input.cropTransformMode = fasticc::CropTransformSubMode::ExpandMargins;
    input.transformOutputDpi = 72u;
    const auto cropExpand = fasticc::BuildEditorInspectorLayout(input);
    CHECK(cropExpand.cards.size() == 1u);
    checkImageParameters(cropExpand, 72u);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformResizeWidth) == nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformExpandWidth) != nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformExpandHeight) != nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformExpandTop) != nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformExpandBottom) != nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformExpandLeft) != nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformExpandRight) != nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformExpandBgTransparent) != nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformExpandBgWhite) != nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformExpandBgColor) != nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformReset) == nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformUnit) == nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformDpi) == nullptr);
    CHECK(FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformApply) != nullptr &&
        FindInspectorAction(cropExpand, fasticc::EditorInspectorActionId::TransformApply)->visible);
    CHECK(cropExpand.fieldLabels.size() == 7u);
    if (cropExpand.fieldLabels.size() == 7u) {
        const wchar_t* expectedLabels[] = {L"图像参数", L"上", L"左", L"右", L"下", L"宽", L"高"};
        for (std::size_t i = 0u; i < 7u; ++i) {
            const auto& label = cropExpand.fieldLabels[i];
            CHECK(label.cardId == fasticc::EditorCardId::CanvasTransformModule);
            CHECK(label.text != nullptr && std::wstring(label.text) == expectedLabels[i]);
            CHECK(label.visible);
            CHECK(label.bounds.right > label.bounds.left);
            CHECK(label.bounds.bottom > label.bounds.top);
        }
    }
    // Constant right scrollbar gutter reservation: non-overflowing tools keep
    // the exact same card right boundary (viewport.right - 20 DIP) as overflowing
    // tools so scrollbars never trigger horizontal reflow.
    CHECK(NearlyEqual(crop.maximumScrollOffsetPx, 0.0f));
    CHECK(NearlyEqual(crop.content.right, crop.viewport.right - 20.0f));
    CHECK(NearlyEqual(color.content.right, color.viewport.right - 20.0f));
    CHECK(NearlyEqual(crop.content.right, color.content.right));

    input.tool = fasticc::EditTool::Mask;
    const auto mask = fasticc::BuildEditorInspectorLayout(input);
    CHECK(mask.cards.size() == 1u);
    CHECK(mask.cards[0].id == fasticc::EditorCardId::MaskSampling);
    CHECK(std::wstring(mask.cards[0].title) == L"抠像");
    CHECK(FindInspectorAction(mask, fasticc::EditorInspectorActionId::MaskGlobal) != nullptr);
    const auto* maskTolerance = FindInspectorAction(mask, fasticc::EditorInspectorActionId::MaskTolerance);
    const auto* maskToleranceValue = FindInspectorAction(mask, fasticc::EditorInspectorActionId::MaskToleranceValue);
    const auto* maskConnectivity = FindInspectorAction(mask, fasticc::EditorInspectorActionId::MaskConnectivity);
    const auto* maskConnectivityValue = FindInspectorAction(mask, fasticc::EditorInspectorActionId::MaskConnectivityValue);
    CHECK(maskTolerance != nullptr && maskTolerance->visible &&
          maskToleranceValue != nullptr && maskToleranceValue->visible &&
          maskTolerance->bounds.right < maskToleranceValue->bounds.left);
    CHECK(maskConnectivity != nullptr && maskConnectivity->visible &&
          maskConnectivityValue != nullptr && maskConnectivityValue->visible &&
          maskConnectivity->bounds.right < maskConnectivityValue->bounds.left);
    const auto* maskBgTransparent = FindInspectorAction(mask, fasticc::EditorInspectorActionId::MaskBackgroundTransparent);
    const auto* maskBgColor = FindInspectorAction(mask, fasticc::EditorInspectorActionId::MaskBackgroundColor);
    CHECK(maskBgTransparent != nullptr && maskBgTransparent->visible &&
          maskBgTransparent->cardId == fasticc::EditorCardId::MaskSampling);
    CHECK(maskBgColor != nullptr && maskBgColor->visible &&
          maskBgColor->cardId == fasticc::EditorCardId::MaskSampling);
    if (maskBgTransparent && maskBgColor) {
        CHECK(NearlyEqual(maskBgTransparent->bounds.top, maskBgColor->bounds.top));
        CHECK(maskBgTransparent->bounds.right < maskBgColor->bounds.left);
    }
    CHECK(FindInspectorAction(mask, fasticc::EditorInspectorActionId::MaskReset) != nullptr);

    input.tool = fasticc::EditTool::Annotation;
    input.annotationBrushActive = true;
    input.annotationMoveMode = false;
    const auto annotationBrush = fasticc::BuildEditorInspectorLayout(input);
    CHECK(annotationBrush.cards.size() == 1u);
    CHECK(annotationBrush.cards[0].id == fasticc::EditorCardId::AnnotationTool);
    CHECK(std::wstring(annotationBrush.cards[0].title) == L"批注打码");
    CHECK(!annotationBrush.cards[0].canReset);
    const auto* annotationBrushTool = FindInspectorAction(annotationBrush, fasticc::EditorInspectorActionId::AnnotationBrush);
    const auto* annotationRectTool = FindInspectorAction(annotationBrush, fasticc::EditorInspectorActionId::AnnotationRect);
    const auto* annotationLassoTool = FindInspectorAction(annotationBrush, fasticc::EditorInspectorActionId::AnnotationLasso);
    const auto* annotationMoveTool = FindInspectorAction(annotationBrush, fasticc::EditorInspectorActionId::AnnotationMove);
    const auto* annotationDeleteTool = FindInspectorAction(annotationBrush, fasticc::EditorInspectorActionId::AnnotationDeleteLast);
    const auto* annotationFillTool = FindInspectorAction(annotationBrush, fasticc::EditorInspectorActionId::AnnotationFill);
    CHECK(annotationBrushTool != nullptr && annotationBrushTool->visible &&
        annotationBrushTool->cardId == fasticc::EditorCardId::AnnotationTool);
    CHECK(annotationRectTool != nullptr && annotationRectTool->visible &&
        annotationRectTool->cardId == fasticc::EditorCardId::AnnotationTool);
    CHECK(annotationLassoTool != nullptr && annotationLassoTool->visible &&
        annotationLassoTool->cardId == fasticc::EditorCardId::AnnotationTool);
    CHECK(annotationMoveTool != nullptr && annotationMoveTool->visible &&
        annotationMoveTool->cardId == fasticc::EditorCardId::AnnotationTool);
    CHECK(annotationDeleteTool != nullptr && annotationDeleteTool->visible &&
        annotationDeleteTool->cardId == fasticc::EditorCardId::AnnotationTool);
    CHECK(annotationFillTool != nullptr && annotationFillTool->visible &&
        annotationFillTool->cardId == fasticc::EditorCardId::AnnotationTool);
    CHECK(annotationBrushTool && annotationRectTool && annotationLassoTool &&
        NearlyEqual(annotationBrushTool->bounds.top, annotationRectTool->bounds.top) &&
        NearlyEqual(annotationBrushTool->bounds.top, annotationLassoTool->bounds.top) &&
        annotationBrushTool->bounds.right < annotationRectTool->bounds.left &&
        annotationRectTool->bounds.right < annotationLassoTool->bounds.left);
    const auto* annotationEraserTool = FindInspectorAction(annotationBrush, fasticc::EditorInspectorActionId::AnnotationEraser);
    CHECK(annotationEraserTool && annotationLassoTool && annotationEraserTool->visible &&
        annotationEraserTool->cardId == fasticc::EditorCardId::AnnotationTool &&
        NearlyEqual(annotationLassoTool->bounds.top, annotationEraserTool->bounds.top) &&
        annotationLassoTool->bounds.right < annotationEraserTool->bounds.left);
    CHECK(annotationMoveTool &&
        annotationMoveTool->bounds.left > annotationBrush.cards[0].bounds.left &&
        annotationMoveTool->bounds.right < annotationBrush.cards[0].bounds.right &&
        annotationMoveTool->bounds.right - annotationMoveTool->bounds.left >
            annotationBrushTool->bounds.right - annotationBrushTool->bounds.left);
    CHECK(FindInspectorAction(annotationBrush, fasticc::EditorInspectorActionId::AnnotationBrushSize) != nullptr);
    CHECK(annotationBrush.fieldLabels.size() == 3u);
    if (annotationBrush.fieldLabels.size() == 3u) {
        CHECK(annotationBrush.fieldLabels[2].sectionHeading &&
            std::wstring(annotationBrush.fieldLabels[2].text) == L"画笔大小");
    }
    input.annotationBrushActive = false;
    input.annotationEraserActive = true;
    const auto annotationEraser = fasticc::BuildEditorInspectorLayout(input);
    CHECK(annotationEraser.cards.size() == 1u);
    CHECK(annotationEraser.fieldLabels.size() == 2u);
    if (annotationEraser.fieldLabels.size() == 2u) {
        CHECK(annotationEraser.fieldLabels[1].sectionHeading &&
            std::wstring(annotationEraser.fieldLabels[1].text) == L"橡皮擦大小");
    }
    CHECK(FindInspectorCard(annotationEraser, fasticc::EditorCardId::RedactionStyle) == nullptr);
    const auto* eraserSlider = FindInspectorAction(annotationEraser, fasticc::EditorInspectorActionId::AnnotationBrushSize);
    const auto* eraserValue = FindInspectorAction(annotationEraser, fasticc::EditorInspectorActionId::AnnotationEraserSizeValue);
    CHECK(eraserSlider && eraserValue && eraserSlider->visible && eraserValue->visible);
    if (eraserSlider && eraserValue) {
        // ParameterValuePair uses a full-height slider and a symmetrically inset edit.
        const auto& slider = eraserSlider->bounds;
        const auto& value = eraserValue->bounds;
        CHECK(slider.right > slider.left && value.right > value.left);
        CHECK(value.bottom > value.top);
        CHECK(NearlyEqual(value.left - slider.right, 6.0f * input.uiScale));
        CHECK(NearlyEqual(value.top - slider.top, 3.0f * input.uiScale));
        CHECK(NearlyEqual(slider.bottom - value.bottom, 3.0f * input.uiScale));
        CHECK(NearlyEqual(slider.top + slider.bottom, value.top + value.bottom));
    }
    CHECK(FindInspectorAction(annotationBrush,fasticc::EditorInspectorActionId::AnnotationEraserSizeValue)!=nullptr);
    CHECK(FindInspectorAction(annotationEraser, fasticc::EditorInspectorActionId::AnnotationEraser) != nullptr);
    input.annotationEraserActive = false;
    input.annotationBrushActive = true;
    input.annotationMoveMode = true;
    const auto annotationMove = fasticc::BuildEditorInspectorLayout(input);
    CHECK(annotationMove.cards.size() == 1u);
    CHECK(FindInspectorCard(annotationMove, fasticc::EditorCardId::AnnotationTool) != nullptr);
    CHECK(FindInspectorCard(annotationMove, fasticc::EditorCardId::BrushSize) == nullptr);
    CHECK(FindInspectorAction(annotationMove, fasticc::EditorInspectorActionId::AnnotationMove) != nullptr);
    input.annotationBrushActive = false;
    input.annotationMoveMode = false;
    const auto annotationNoBrush = fasticc::BuildEditorInspectorLayout(input);
    CHECK(annotationNoBrush.cards.size() == 1u);
    CHECK(FindInspectorCard(annotationNoBrush, fasticc::EditorCardId::BrushSize) == nullptr);
}

void TestTransformInspectorAcrossDpiAndWidths() {
    using Action = fasticc::EditorInspectorActionId;
    using Mode = fasticc::CropTransformSubMode;
    constexpr float scales[] = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f};
    constexpr float widths[] = {360.0f, 640.0f, 960.0f};
    for (const float scale : scales) {
        for (const float width : widths) {
            fasticc::EditorShellLayoutInput shellInput;
            shellInput.client = {0.0f, 0.0f, width * scale, 760.0f * scale};
            shellInput.uiScale = scale;
            shellInput.inspectorVisible = true;
            const auto shell = fasticc::BuildEditorShellLayout(shellInput);
            for (const auto mode : {Mode::Crop, Mode::FixedSize, Mode::ExpandMargins}) {
                fasticc::EditorInspectorLayoutInput input;
                input.shell = shell;
                input.tool = fasticc::EditTool::CropTransform;
                input.cropTransformMode = mode;
                input.uiScale = scale;
                input.transformOriginalDimensions = {1050u, 1417u};
                input.transformOutputDimensions = {1210u, 1537u};
                input.transformOriginalDpi = 96u;
                input.transformOutputDpi = 300u;
                input.cropTransformResizeNeedsFitChoice = true;
                const auto layout = fasticc::BuildEditorInspectorLayout(input);
                CHECK(!layout.cards.empty());
                CHECK(FindInspectorAction(layout, Action::TransformTabCrop) != nullptr);
                CHECK(FindInspectorAction(layout, Action::TransformImageOriginal) != nullptr);
                if (mode == Mode::FixedSize) {
                    input.cropTransformSingleMode = true;
                    const auto quick = fasticc::BuildEditorInspectorLayout(input);
                    CHECK(FindInspectorCard(quick, fasticc::EditorCardId::TransformModeTabs) == nullptr);
                    CHECK(FindInspectorAction(quick, Action::TransformTabCrop) == nullptr);
                    CHECK(FindInspectorAction(quick, Action::TransformTabFixedSize) == nullptr);
                    CHECK(FindInspectorAction(quick, Action::TransformApply) != nullptr);
                    CHECK(FindInspectorAction(quick, Action::TransformImageOriginal) != nullptr);
                    CHECK(quick.contentHeightDip < layout.contentHeightDip);
                    input.cropTransformSingleMode = false;
                }
                if (mode == Mode::Crop || mode == Mode::FixedSize) {
                    const bool crop = mode == Mode::Crop;
                    const auto* w = FindInspectorAction(layout, crop ? Action::CropWidth : Action::TransformResizeWidth);
                    const auto* h = FindInspectorAction(layout, crop ? Action::CropHeight : Action::TransformResizeHeight);
                    const auto* lock = FindInspectorAction(layout, crop ? Action::CropAspectLock : Action::TransformResizeLock);
                    CHECK(w && h && lock);
                    if (w && h && lock) {
                        CHECK(NearlyEqual(w->bounds.right - w->bounds.left, h->bounds.right - h->bounds.left));
                        CHECK(NearlyEqual(w->bounds.bottom - w->bounds.top, 28.0f * scale));
                        CHECK(NearlyEqual(h->bounds.bottom - h->bounds.top, 28.0f * scale));
                        CHECK(lock->bounds.right - lock->bounds.left <= 28.0f * scale + 0.001f);
                        CHECK(w->bounds.right <= lock->bounds.left && lock->bounds.right <= h->bounds.left);
                    }
                }
                const auto* transformApply = FindInspectorAction(layout, Action::TransformApply);
                CHECK((transformApply != nullptr) == (mode != Mode::Crop));
                CHECK(FindInspectorAction(layout, Action::TransformReset) == nullptr);
                const auto* originalParameters = FindInspectorAction(layout, Action::TransformImageOriginal);
                const auto* outputParameters = FindInspectorAction(layout, Action::TransformImageOutput);
                CHECK(originalParameters && outputParameters);
                if (originalParameters && outputParameters) {
                    CHECK(originalParameters->bounds.bottom <= outputParameters->bounds.top);
                }
                if (mode != Mode::Crop && transformApply) {
                    const auto* module = FindInspectorCard(layout, fasticc::EditorCardId::CanvasTransformModule);
                    CHECK(module != nullptr && transformApply->bounds.bottom <= module->bounds.bottom + 0.5f);
                    float previousActionBottom = 0.0f;
                    for (const auto& action : layout.actions) {
                        if (!action.visible || action.cardId != fasticc::EditorCardId::CanvasTransformModule ||
                            action.id == Action::TransformApply) continue;
                        previousActionBottom = std::max(previousActionBottom, action.bounds.bottom);
                    }
                    CHECK(transformApply->bounds.bottom >= previousActionBottom);
                }
                for (std::size_t a = 0u; a < layout.actions.size(); ++a) {
                    const auto& first = layout.actions[a];
                    if (!first.visible) continue;
                    for (std::size_t b = a + 1u; b < layout.actions.size(); ++b) {
                        const auto& second = layout.actions[b];
                        if (!second.visible || first.cardId != second.cardId) continue;
                        const float overlapWidth = std::min(first.bounds.right, second.bounds.right) -
                            std::max(first.bounds.left, second.bounds.left);
                        const float overlapHeight = std::min(first.bounds.bottom, second.bounds.bottom) -
                            std::max(first.bounds.top, second.bounds.top);
                        CHECK(overlapWidth <= 0.5f || overlapHeight <= 0.5f);
                    }
                }
                CHECK(FindInspectorAction(layout, Action::TransformReset) == nullptr);
                CHECK((FindInspectorAction(layout, Action::TransformUnit) != nullptr) ==
                    (mode == Mode::FixedSize));
                CHECK((FindInspectorAction(layout, Action::TransformDpi) != nullptr) ==
                    (mode == Mode::FixedSize));
                if (mode == Mode::Crop) {
                    CHECK(FindInspectorAction(layout, Action::CropConfirm) != nullptr);
                    CHECK(FindInspectorAction(layout, Action::CropCancel) != nullptr);
                    CHECK(FindInspectorAction(layout, Action::TransformUnit) == nullptr);
                }
                for (const auto& action : layout.actions) {
                    if (!action.visible) continue;
                    CHECK(action.bounds.right >= action.bounds.left);
                    CHECK(action.bounds.bottom >= action.bounds.top);
                    CHECK(action.bounds.left >= layout.content.left - 0.5f);
                    CHECK(action.bounds.right <= layout.content.right + 0.5f);
                }
            }
        }
    }
}

void TestEditorInspectorScrollHistoryDpiAndNarrowWindow() {
    for (const float scale : {1.0f, 1.5f, 2.0f}) {
        fasticc::EditorShellLayoutInput shellInput;
        shellInput.client = {0.0f, 0.0f, 640.0f * scale, 480.0f * scale};
        shellInput.uiScale = scale;
        shellInput.inspectorVisible = true;
        shellInput.historyVisible = true;
        shellInput.historyHeightDip = 180.0f;
        const auto historyExpanded = fasticc::BuildEditorShellLayout(shellInput);
        fasticc::EditorInspectorLayoutInput inspectorInput;
        inspectorInput.shell = historyExpanded;
        inspectorInput.uiScale = scale;
        inspectorInput.tool = fasticc::EditTool::ColorAdjustment;
        inspectorInput.rowHeightDip = 34.0f;
        inspectorInput.contentMarginDip = 14.0f;
        inspectorInput.expandedParameters[static_cast<std::size_t>(fasticc::EditorParameterKind::Exposure)] = true;
        inspectorInput.expandedParameters[static_cast<std::size_t>(fasticc::EditorParameterKind::GrainSize)] = true;
        inspectorInput.scrollOffsetPx = 0.0f;
        const auto atTop = fasticc::BuildEditorInspectorLayout(inspectorInput);
        const auto* topExposure = FindInspectorParameter(atTop, fasticc::EditorParameterKind::Exposure);
        CHECK(topExposure != nullptr && topExposure->sliderInline && topExposure->sliderVisible);
        if (topExposure) {
            CHECK(NearlyEqual(topExposure->value.right - topExposure->value.left, 58.0f * scale));
            CHECK(topExposure->label.right <= topExposure->slider.left);
            CHECK(topExposure->slider.right <= topExposure->value.left);
        }
        inspectorInput.scrollOffsetPx = 1000000.0f;
        const auto scrolled = fasticc::BuildEditorInspectorLayout(inspectorInput);
        CHECK(scrolled.scrollbarVisible);
        CHECK(NearlyEqual(scrolled.scrollOffsetPx, scrolled.maximumScrollOffsetPx));
        CHECK(IsInClient(scrolled.scrollbar, shellInput.client));
        CHECK(scrolled.scrollbar.right - scrolled.scrollbar.left <= 12.0f * scale + 0.001f);
        CHECK(scrolled.content.bottom <= scrolled.viewport.bottom + 0.001f);
        const auto* finalColorReset = FindInspectorAction(scrolled, fasticc::EditorInspectorActionId::ColorReset);
        CHECK(finalColorReset != nullptr && finalColorReset->visible);
        CHECK(NearlyEqual(scrolled.scrollPagePx,
            std::max(30.0f * scale, scrolled.viewport.bottom - scrolled.viewport.top - 46.0f * scale)));

        shellInput.historyCollapsed = true;
        inspectorInput.shell = fasticc::BuildEditorShellLayout(shellInput);
        inspectorInput.scrollOffsetPx = 0.0f;
        const auto historyCollapsed = fasticc::BuildEditorInspectorLayout(inspectorInput);
        CHECK(historyCollapsed.viewport.bottom >= historyExpanded.inspectorViewport.bottom);
        CHECK(historyCollapsed.maximumScrollOffsetPx <= scrolled.maximumScrollOffsetPx + 0.001f);
    }

    fasticc::EditorShellLayoutInput narrowShellInput;
    narrowShellInput.client = {0.0f, 0.0f, 300.0f, 700.0f};
    narrowShellInput.inspectorVisible = true;
    const auto narrowShell = fasticc::BuildEditorShellLayout(narrowShellInput);
    fasticc::EditorInspectorLayoutInput narrowInput;
    narrowInput.shell = narrowShell;
    narrowInput.tool = fasticc::EditTool::ColorAdjustment;
    const auto narrow = fasticc::BuildEditorInspectorLayout(narrowInput);
    const auto* narrowExposure = FindInspectorParameter(narrow, fasticc::EditorParameterKind::Exposure);
    CHECK(narrowExposure != nullptr && !narrowExposure->sliderInline);
    if (narrowExposure) {
        CHECK(narrowExposure->label.right <= narrowExposure->value.left);
        CHECK(narrowExposure->sliderVisible);
        CHECK(!narrowExposure->expanded && !narrowExposure->expandedDetailsVisible);
        CHECK(narrowExposure->slider.top >= narrowExposure->label.bottom);
    }
    // All 17 sliders remain resident and scrollable at narrow widths, without
    // the obsolete detail range row. Geometry is DPI-scaled only once.
    for (const float scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
        for (const float widthDip : {300.0f, 640.0f}) {
            fasticc::EditorInspectorLayoutInput colorInput;
            fasticc::EditorShellLayoutInput colorShellInput;
            colorShellInput.client = {0.0f, 0.0f, widthDip * scale, 700.0f * scale};
            colorShellInput.uiScale = scale;
            colorShellInput.inspectorVisible = true;
            colorInput.shell = fasticc::BuildEditorShellLayout(colorShellInput);
            colorInput.uiScale = scale;
            colorInput.tool = fasticc::EditTool::ColorAdjustment;
            const auto first = fasticc::BuildEditorInspectorLayout(colorInput);
            CHECK(first.parameters.size() == 17u);
            for (const auto& row : first.parameters) {
                CHECK(!row.expanded && !row.expandedDetailsVisible);
                CHECK(row.slider.right > row.slider.left);
                CHECK(row.slider.left >= first.content.left - 0.001f);
                CHECK(row.slider.right <= first.content.right + 0.001f);
                CHECK(row.minimum.right == row.minimum.left && row.maximum.right == row.maximum.left);
                CHECK(row.collapse.right == row.collapse.left);
                CHECK(NearlyEqual(row.value.bottom - row.value.top, 26.0f * scale));
                CHECK(row.label.right <= row.value.left);
                if (row.sliderInline) {
                    CHECK(row.label.right <= row.slider.left);
                    CHECK(row.slider.right <= row.value.left);
                } else {
                    CHECK(row.slider.top >= row.label.bottom);
                }
            }
            colorInput.expandedParameters.fill(true);
            const auto expanded = fasticc::BuildEditorInspectorLayout(colorInput);
            CHECK(NearlyEqual(first.contentHeightDip, expanded.contentHeightDip));
            CHECK(NearlyEqual(first.maximumScrollOffsetPx, expanded.maximumScrollOffsetPx));
            colorInput.scrollOffsetPx = 1000000.0f;
            const auto bottom = fasticc::BuildEditorInspectorLayout(colorInput);
            const auto* grainSize = FindInspectorParameter(bottom, fasticc::EditorParameterKind::GrainSize);
            CHECK(grainSize && grainSize->visible && grainSize->sliderVisible);
            const auto* reset = FindInspectorAction(bottom, fasticc::EditorInspectorActionId::ColorReset);
            CHECK(reset && reset->visible);
        }
    }
    for (const auto& action : narrow.actions) {
        CHECK(action.bounds.left >= narrow.content.left - 0.001f);
        CHECK(action.bounds.right <= narrow.content.right + 0.001f);
        CHECK(action.bounds.right >= action.bounds.left);
    }

    // The consolidated annotation card must keep the brush-size slider and
    // numeric value visible and bounded at every supported DPI and width.
    for (const float scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
        for (const float width : {286.0f, 320.0f, 400.0f}) {
            for (const bool erasing : {false, true}) {
                fasticc::EditorInspectorLayoutInput sizeInput;
                sizeInput.shell.inspectorViewport = {0.0f, 0.0f, width * scale, 1000.0f * scale};
                sizeInput.uiScale = scale;
                sizeInput.tool = fasticc::EditTool::Annotation;
                sizeInput.annotationBrushActive = !erasing;
                sizeInput.annotationEraserActive = erasing;
                const auto sizes = fasticc::BuildEditorInspectorLayout(sizeInput);
                const auto* card = FindInspectorCard(sizes, fasticc::EditorCardId::AnnotationTool);
                const auto* track = FindInspectorAction(sizes, fasticc::EditorInspectorActionId::AnnotationBrushSize);
                const auto* value = FindInspectorAction(sizes, fasticc::EditorInspectorActionId::AnnotationEraserSizeValue);
                CHECK(card && track && value);
                if (!card || !track || !value) continue;
                CHECK(!card->canReset && !card->inlineBrushSize);
                CHECK(track->visible && value->visible);
                CHECK(track->bounds.right - track->bounds.left >= 84.0f * scale - 0.001f);
                CHECK(NearlyEqual(track->bounds.top + track->bounds.bottom,
                    value->bounds.top + value->bounds.bottom));
                CHECK(track->bounds.right < value->bounds.left);
                CHECK(value->bounds.right <= card->bounds.right);
                CHECK(track->bounds.top >= card->titleText.bottom);
                const auto center = [](float lo, float hi) { return (lo + hi) * 0.5f; };
                CHECK(fasticc::HitTestEditorCardHeader(sizes,
                    center(card->titleText.left, card->titleText.right),
                    center(card->titleText.top, card->titleText.bottom)) == fasticc::EditorCardId::AnnotationTool);
                CHECK(fasticc::HitTestEditorCardHeader(sizes,
                    center(track->bounds.left, track->bounds.right),
                    center(track->bounds.top, track->bounds.bottom)) == fasticc::EditorCardId::None);
                CHECK(fasticc::HitTestEditorCardHeader(sizes,
                    center(value->bounds.left, value->bounds.right),
                    center(value->bounds.top, value->bounds.bottom)) == fasticc::EditorCardId::None);
            }
        }
    }

    // Annotation has its own drawing/object-operation card composition.
    // Exercise it at all five DPI scales and compact 300/360/640-DIP widths.
    for (const float scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
        for (const float widthDip : {300.0f, 360.0f, 640.0f}) {
            fasticc::EditorShellLayoutInput annotationShellInput;
            annotationShellInput.client = {0.0f, 0.0f, widthDip * scale, 700.0f * scale};
            annotationShellInput.uiScale = scale;
            annotationShellInput.inspectorVisible = true;
            annotationShellInput.historyVisible = true;
            fasticc::EditorInspectorLayoutInput annotationInput;
            annotationInput.shell = fasticc::BuildEditorShellLayout(annotationShellInput);
            annotationInput.uiScale = scale;
            annotationInput.tool = fasticc::EditTool::Annotation;
            annotationInput.annotationBrushActive = true;
            annotationInput.annotationMoveMode = false;
            const auto annotationDraw = fasticc::BuildEditorInspectorLayout(annotationInput);
            CHECK(annotationDraw.cards.size() == 1u);
            CHECK(FindInspectorCard(annotationDraw, fasticc::EditorCardId::AnnotationTool) != nullptr);
            CHECK(FindInspectorAction(annotationDraw, fasticc::EditorInspectorActionId::AnnotationMove) != nullptr);
            CHECK(FindInspectorAction(annotationDraw, fasticc::EditorInspectorActionId::AnnotationFill) != nullptr);
            CHECK(FindInspectorAction(annotationDraw, fasticc::EditorInspectorActionId::AnnotationBrushSize) != nullptr);
            const auto* brush = FindInspectorAction(annotationDraw, fasticc::EditorInspectorActionId::AnnotationBrush);
            const auto* rect = FindInspectorAction(annotationDraw, fasticc::EditorInspectorActionId::AnnotationRect);
            const auto* lasso = FindInspectorAction(annotationDraw, fasticc::EditorInspectorActionId::AnnotationLasso);
            const auto* eraser = FindInspectorAction(annotationDraw, fasticc::EditorInspectorActionId::AnnotationEraser);
            CHECK(brush && rect && lasso && eraser && brush->bounds.right < rect->bounds.left &&
                rect->bounds.right < lasso->bounds.left && lasso->bounds.right < eraser->bounds.left &&
                NearlyEqual(brush->bounds.top, eraser->bounds.top));
            for (const auto& action : annotationDraw.actions) {
                if (!action.visible) continue;
                CHECK(action.bounds.left >= annotationDraw.viewport.left - 0.001f);
                CHECK(action.bounds.right <= annotationDraw.viewport.right + 0.001f);
                CHECK(action.bounds.bottom <= annotationDraw.viewport.bottom + 0.001f);
            }

            annotationInput.annotationBrushActive = false;
            annotationInput.annotationEraserActive = true;
            const auto annotationErase = fasticc::BuildEditorInspectorLayout(annotationInput);
            const auto* sliderAction = FindInspectorAction(annotationErase, fasticc::EditorInspectorActionId::AnnotationBrushSize);
            const auto* valueAction = FindInspectorAction(annotationErase, fasticc::EditorInspectorActionId::AnnotationEraserSizeValue);
            CHECK(sliderAction && valueAction);
            if (sliderAction && valueAction) {
                const auto& slider = sliderAction->bounds;
                const auto& value = valueAction->bounds;
                CHECK(sliderAction->visible == valueAction->visible);
                CHECK(slider.right > slider.left && value.right > value.left);
                CHECK(value.bottom > value.top);
                CHECK(NearlyEqual(value.left - slider.right, 6.0f * scale));
                CHECK(NearlyEqual(value.top - slider.top, 3.0f * scale));
                CHECK(NearlyEqual(slider.bottom - value.bottom, 3.0f * scale));
                CHECK(NearlyEqual(slider.top + slider.bottom, value.top + value.bottom));
                CHECK(slider.left >= annotationErase.content.left - 0.001f);
                CHECK(value.right <= annotationErase.content.right + 0.001f);
            }
            annotationInput.annotationEraserActive = false;
            annotationInput.annotationMoveMode = true;
            const auto annotationMove = fasticc::BuildEditorInspectorLayout(annotationInput);
            CHECK(annotationMove.cards.size() == 1u);
            CHECK(FindInspectorCard(annotationMove, fasticc::EditorCardId::BrushSize) == nullptr);
            CHECK(FindInspectorAction(annotationMove, fasticc::EditorInspectorActionId::AnnotationMove) != nullptr);
            for (const auto& action : annotationMove.actions) {
                if (!action.visible) continue;
                CHECK(action.bounds.left >= annotationMove.viewport.left - 0.001f);
                CHECK(action.bounds.right <= annotationMove.viewport.right + 0.001f);
                CHECK(action.bounds.bottom <= annotationMove.viewport.bottom + 0.001f);
            }
        }
    }
}


void TestCanvasExpandCrossGeometry() {
    using Action = fasticc::EditorInspectorActionId;
    for (const float scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
        for (const float widthDip : {220.0f, 320.0f, 640.0f}) {
            fasticc::EditorInspectorLayoutInput input;
            input.shell.inspectorViewport = {0.0f, 0.0f, widthDip * scale, 1000.0f * scale};
            input.uiScale = scale;
            input.tool = fasticc::EditTool::CropTransform;
            input.cropTransformMode = fasticc::CropTransformSubMode::ExpandMargins;
            const auto layout = fasticc::BuildEditorInspectorLayout(input);
            const auto* top = FindInspectorAction(layout, Action::TransformExpandTop);
            const auto* left = FindInspectorAction(layout, Action::TransformExpandLeft);
            const auto* right = FindInspectorAction(layout, Action::TransformExpandRight);
            const auto* bottom = FindInspectorAction(layout, Action::TransformExpandBottom);
            const auto* width = FindInspectorAction(layout, Action::TransformExpandWidth);
            const auto* height = FindInspectorAction(layout, Action::TransformExpandHeight);
            const auto* background = FindInspectorAction(layout, Action::TransformExpandBgColor);
            CHECK(top && left && right && bottom && width && height && background);
            if (!(top && left && right && bottom && width && height && background)) continue;
            CHECK(top->visible && left->visible && right->visible && bottom->visible);
            CHECK(width->visible && height->visible && background->visible);
            CHECK(NearlyEqual(width->bounds.right - width->bounds.left, top->bounds.right - top->bounds.left));
            CHECK(NearlyEqual(height->bounds.right - height->bounds.left, top->bounds.right - top->bounds.left));
            CHECK(NearlyEqual(width->bounds.bottom - width->bounds.top, 28.0f * scale));
            CHECK(NearlyEqual(height->bounds.bottom - height->bounds.top, 28.0f * scale));
            const auto& a = top->bounds;
            const auto& b = left->bounds;
            const auto& c = right->bounds;
            const auto& d = bottom->bounds;
            CHECK(NearlyEqual(a.left, d.left) && NearlyEqual(a.right, d.right));
            CHECK(NearlyEqual(a.left + a.right, b.left + c.right));
            CHECK(NearlyEqual(b.top, c.top));
            CHECK(a.bottom < b.top && c.bottom < d.top);
            CHECK(b.right <= a.left + 0.001f && a.right <= c.left + 0.001f);
            CHECK(d.bottom < width->bounds.top && d.bottom < height->bounds.top);
            CHECK(width->bounds.bottom < background->bounds.top);
            const fasticc::EditorInspectorActionLayout* fields[] = {top, left, right, bottom};
            const wchar_t* labels[] = {L"上", L"左", L"右", L"下"};
            for (std::size_t i = 0; i < 4; ++i) {
                const auto& bounds = fields[i]->bounds;
                CHECK(bounds.right > bounds.left);
                CHECK(NearlyEqual(bounds.right - bounds.left, a.right - a.left));
                CHECK(NearlyEqual(bounds.bottom - bounds.top, 28.0f * scale));
                CHECK(bounds.left >= layout.content.left - 0.001f);
                CHECK(bounds.right <= layout.content.right + 0.001f);
                const auto label = std::find_if(layout.fieldLabels.begin(), layout.fieldLabels.end(),
                    [&](const auto& field) { return std::wstring(field.text) == labels[i]; });
                CHECK(label != layout.fieldLabels.end());
                if (label != layout.fieldLabels.end()) {
                    CHECK(label->visible && label->bounds.bottom < bounds.top);
                    CHECK(NearlyEqual(label->bounds.left, bounds.left));
                    CHECK(NearlyEqual(label->bounds.right, bounds.right));
                }
            }
            // The middle column has no control or label on the left/right row.
            for (const auto& action : layout.actions) {
                if (action.id == Action::TransformExpandLeft || action.id == Action::TransformExpandRight) continue;
                CHECK(action.bounds.bottom <= b.top || action.bounds.top >= b.bottom);
            }
            for (const auto& label : layout.fieldLabels) {
                if (label.bounds.bottom <= b.top || label.bounds.top >= b.bottom) continue;
                CHECK(label.bounds.right <= b.right || label.bounds.left >= c.left);
            }
        }
    }
}

void TestMinimumWindowAcrossDpiProfiles() {
    constexpr float scales[] = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f};
    constexpr float widthsDip[] = {360.0f, 480.0f, 640.0f, 1280.0f};
    constexpr fasticc::ToolbarLayoutMode modes[] = {
        fasticc::ToolbarLayoutMode::Normal,
        fasticc::ToolbarLayoutMode::Compare,
        fasticc::ToolbarLayoutMode::PdfReading,
        fasticc::ToolbarLayoutMode::PdfPageSelection,
        fasticc::ToolbarLayoutMode::AdvancedPreview,
        fasticc::ToolbarLayoutMode::Sequence,
        fasticc::ToolbarLayoutMode::Chroma,
        fasticc::ToolbarLayoutMode::Edit,
        fasticc::ToolbarLayoutMode::QuickOverlay,
        fasticc::ToolbarLayoutMode::QuickEdit,
        fasticc::ToolbarLayoutMode::Ocr,
        fasticc::ToolbarLayoutMode::Compression,
        fasticc::ToolbarLayoutMode::Split,
        fasticc::ToolbarLayoutMode::Collage,
        fasticc::ToolbarLayoutMode::Redact,
        fasticc::ToolbarLayoutMode::Crop,
    };
    for (float scale : scales) {
        for (float widthDip : widthsDip) {
            for (auto mode : modes) {
                fasticc::ToolbarLayoutInput input;
                input.client = fasticc::ToolbarRectF{0.0f, 0.0f, widthDip * scale, 480.0f * scale};
                input.uiScale = scale;
                input.mode = mode;
                input.chromaParametersVisible = mode == fasticc::ToolbarLayoutMode::Chroma;
                input.pdfUsesTwoRows = mode == fasticc::ToolbarLayoutMode::PdfReading && widthDip < 640.0f;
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
}

void TestToolbarModeHeightAndWidthProfiles() {
    struct Profile {
        fasticc::ToolbarLayoutMode mode;
        float expectedHeightDip;
        float expectedWidthDip;
        bool chromaExpanded;
        bool pdfExpanded;
        bool pbr;
    };
    constexpr Profile profiles[] = {
        {fasticc::ToolbarLayoutMode::Normal, 44.0f, 700.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::Compare, 44.0f, 780.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::PdfReading, 44.0f, 700.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::PdfReading, 82.0f, 700.0f, false, true, false},
        {fasticc::ToolbarLayoutMode::PdfPageSelection, 44.0f, 700.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::AdvancedPreview, 44.0f, 780.0f, false, false, true},
        {fasticc::ToolbarLayoutMode::Sequence, 82.0f, 760.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::Chroma, 82.0f, 720.0f, true, false, false},
        {fasticc::ToolbarLayoutMode::Edit, 44.0f, 390.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::QuickOverlay, 0.0f, 0.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::QuickEdit, 44.0f, 390.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::Ocr, 44.0f, 700.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::Compression, 44.0f, 700.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::Split, 44.0f, 700.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::Collage, 120.0f, 520.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::Redact, 44.0f, 700.0f, false, false, false},
        {fasticc::ToolbarLayoutMode::Crop, 44.0f, 700.0f, false, false, false},
    };
    // The public layout result is expressed in whole device pixels. At 175%
    // an 82-DIP panel is 143px (not 143.5px), and 390 DIP is 682px.
    // Assert the original DIP profiles at all five scales after the existing
    // single floor conversion, plus exact integer edges and panel height.
    for (const float scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
        for (const auto& profile : profiles) {
            fasticc::ToolbarLayoutInput input;
            input.client = fasticc::ToolbarRectF{0.0f, 0.0f, 1280.0f * scale, 800.0f * scale};
            input.uiScale = scale;
            input.mode = profile.mode;
            input.chromaParametersVisible = profile.chromaExpanded;
            input.pdfUsesTwoRows = profile.pdfExpanded;
            input.pbrToolbar = profile.pbr;
            const auto layout = fasticc::BuildToolbarLayout(input);
            CHECK(NearlyEqual(layout.height, std::floor(profile.expectedHeightDip * scale)));
            CHECK(NearlyEqual(layout.basePanel.right - layout.basePanel.left,
                std::floor(profile.expectedWidthDip * scale)));
            CHECK(NearlyEqual(layout.basePanel.bottom - layout.basePanel.top, layout.height));
            for (const float edge : {layout.basePanel.left, layout.basePanel.top,
                    layout.basePanel.right, layout.basePanel.bottom}) {
                CHECK(NearlyEqual(edge, std::floor(edge)));
            }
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

void TestSharedParameterTrackSpan() {
    for (const float scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
        const auto px = [scale](int dip) { return static_cast<int>(std::lround(dip * scale)); };
        for (const int labelDip : {46, 70}) {
            for (const int widthDip : {45, 60, 90, 115, 180, 260}) {
                const int width = px(widthDip);
                const int lead = px(6), tail = px(7), minimum = px(28);
                const auto track = fasticc::BuildParameterTrackSpan(width, px(labelDip), lead, tail, minimum);
                CHECK(track.left >= lead);
                CHECK(track.right == width - tail);
                CHECK(track.right - track.left >= minimum);
                CHECK(track.left - lead <= px(labelDip));
                if (width >= px(labelDip) + lead + tail + minimum)
                    CHECK(track.left == px(labelDip) + lead);
            }
        }
        const auto tooSmall = fasticc::BuildParameterTrackSpan(px(30), px(70), px(6), px(7), px(28));
        CHECK(tooSmall.right == tooSmall.left);
        const auto brush = fasticc::BuildParameterTrackSpan(px(120), 0, px(10), px(10), px(10));
        CHECK(brush.left == px(10) && brush.right == px(120) - px(10));
        const auto noBrushTrack = fasticc::BuildParameterTrackSpan(px(15), 0, px(10), px(10), px(10));
        CHECK(noBrushTrack.right == noBrushTrack.left);
    }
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

// Message-level lifecycle regression; intentionally seed gesture state without
// pretending to exercise physical capture. Viewer input tests retain real capture.
void TestNumericScrubMessageLifecycle() {
#ifdef _WIN32
    using namespace fasticc::numeric_scrub;
    INITCOMMONCONTROLSEX common{sizeof(INITCOMMONCONTROLSEX), ICC_STANDARD_CLASSES};
    const bool initialized = InitCommonControlsEx(&common) != FALSE;
    CHECK(initialized);
    if (!initialized) return;
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    HWND host = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"STATIC", L"Qiewer numeric scrub regression", WS_POPUP | WS_VISIBLE,
        0, 0, 180, 100, nullptr, nullptr, instance, nullptr);
    CHECK(host != nullptr);
    if (!host) return;
    ShowWindow(host, SW_SHOWNOACTIVATE);
    CHECK(IsWindowVisible(host));
    if (!IsWindowVisible(host)) { DestroyWindow(host); return; }
    enum class Action { Cancel, Hide, Disable, Destroy, Commit, DestroyInValue, DestroyInGate,
                        RejectInGate, DisableInGate };
    for (const auto action : {Action::Cancel, Action::Hide, Action::Disable, Action::Destroy,
                              Action::Commit, Action::DestroyInValue, Action::DestroyInGate,
                              Action::RejectInGate, Action::DisableInGate}) {
        HWND field = CreateWindowExW(0, L"EDIT", L"10", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            0, 0, 120, 28, host, nullptr, instance, nullptr);
        CHECK(field != nullptr);
        if (!field) continue;
        CHECK(IsWindowVisible(field) && IsWindowEnabled(field));
        int ended = 0, committed = 0, values = 0;
        bool armed = false;
        NumericScrubCallbacks cb{};
        cb.canInteract = [&] {
            if (armed && action == Action::DestroyInGate) {
                DestroyWindow(field);
                return false;
            }
            if (armed && action == Action::RejectInGate) return false;
            if (armed && action == Action::DisableInGate) {
                armed = false;
                EnableWindow(field, FALSE);
                return true; // live window/gesture checks must still cancel
            }
            return true;
        };
        cb.onEndScrub = [&](bool commit, bool changed, double startValue) {
            ++ended;
            if (commit) ++committed;
            CHECK(changed);
            CHECK(startValue == 10.0);
        };
        cb.onScrubValue = [&](double, ScrubModifier) {
            ++values;
            if (action == Action::DestroyInValue) DestroyWindow(field);
        };
        const bool attached = AttachNumericScrubEdit(field, std::move(cb));
        CHECK(attached);
        DWORD_PTR raw = 0;
        const bool found = attached && GetWindowSubclass(field, detail::NumericScrubEditSubclassProc,
            kNumericScrubEditSubclassId, &raw) != FALSE && raw != 0;
        CHECK(found);
        if (!found) {
            DestroyWindow(field);
            continue;
        }
        auto* state = reinterpret_cast<detail::NumericScrubEditState*>(raw);
        state->pointerDown = state->dragging = state->scrubChanged = true;
        state->startValue = 10.0;
        state->accumulator.Reset(10.0);
        state->lastX = 0;
        armed = true;
        switch (action) {
            case Action::Cancel: SendMessageW(field, WM_CANCELMODE, 0, 0); break;
            case Action::Hide: ShowWindow(field, SW_HIDE); break;
            case Action::Disable: EnableWindow(field, FALSE); break;
            case Action::Destroy: DestroyWindow(field); break;
            case Action::Commit:
            case Action::RejectInGate:
            case Action::DisableInGate:
            case Action::DestroyInGate: SendMessageW(field, WM_LBUTTONUP, 0, 0); break;
            case Action::DestroyInValue:
                SendMessageW(field, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(1000, 0));
                break;
        }
        CHECK(ended == 1);
        CHECK(committed == (action == Action::Commit ? 1 : 0));
        if (action == Action::DestroyInValue) CHECK(values == 1);
        if (action == Action::Destroy || action == Action::DestroyInValue ||
            action == Action::DestroyInGate) CHECK(!IsWindow(field));
        if (IsWindow(field)) {
            CHECK(!IsNumericScrubDragging(field));
            SendMessageW(field, WM_CANCELMODE, 0, 0);
            SendMessageW(field, WM_LBUTTONUP, 0, 0);
            DestroyWindow(field);
        }
        CHECK(ended == 1);
    }
    // Native enable/show-window notification must pass through the scrub
    // subclass after it cancels the captured drag. Use explicit messages while
    // the synthetic gesture state is seeded so this checks the dispatch path,
    // not just the window manager's cached style bits.
    for (const UINT lifecycleMessage : {static_cast<UINT>(WM_ENABLE),
                                        static_cast<UINT>(WM_SHOWWINDOW)}) {
        HWND field = CreateWindowExW(0, L"EDIT", L"10", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            0, 0, 120, 28, host, nullptr, instance, nullptr);
        CHECK(field != nullptr);
        if (!field) continue;
        int forwarded = 0;
        // Keep the probe independent of the outer loop variable by checking
        // the same negative notification flags directly.
        const auto probeFn = [](HWND probeHwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                UINT_PTR, DWORD_PTR data) -> LRESULT {
            if (!wParam && (msg == WM_ENABLE || msg == WM_SHOWWINDOW))
                ++*reinterpret_cast<int*>(data);
            return DefSubclassProc(probeHwnd, msg, wParam, lParam);
        };
        CHECK(SetWindowSubclass(field, probeFn, 777,
            reinterpret_cast<DWORD_PTR>(&forwarded)) != FALSE);
        int ended = 0;
        NumericScrubCallbacks cb{};
        cb.onEndScrub = [&](bool commit, bool, double) {
            ++ended;
            CHECK(!commit);
        };
        CHECK(AttachNumericScrubEdit(field, std::move(cb)));
        DWORD_PTR raw = 0;
        if (!GetWindowSubclass(field, detail::NumericScrubEditSubclassProc,
                kNumericScrubEditSubclassId, &raw) || !raw) {
            CHECK(false);
            DestroyWindow(field);
            continue;
        }
        auto* state = reinterpret_cast<detail::NumericScrubEditState*>(raw);
        state->pointerDown = state->dragging = state->scrubChanged = true;
        state->startValue = 10.0;
        state->accumulator.Reset(10.0);
        SendMessageW(field, lifecycleMessage, FALSE, 0);
        CHECK(ended == 1);
        CHECK(forwarded == 1);
        DestroyWindow(field);
    }
    {
        HWND field = CreateWindowExW(0, L"EDIT", L"12.5", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            0, 0, 120, 28, host, nullptr, instance, nullptr);
        CHECK(field != nullptr);
        if (field) {
            int commitRequests = 0, resets = 0;
            NumericScrubCallbacks cb{};
            cb.onCommitRequested = [&] { ++commitRequests; };
            cb.onReset = [&] { ++resets; SetWindowTextW(field, L"0"); };
            cb.unfocusTarget = host;
            CHECK(AttachNumericScrubEdit(field, std::move(cb)));
            SetFocus(field);
            CHECK(GetFocus() == field);
            SendMessageW(field, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(5, 5));
            SendMessageW(field, WM_LBUTTONUP, 0, MAKELPARAM(5, 5));
            DWORD start = 0, end = 0;
            SendMessageW(field, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end));
            CHECK(start == 0 && end == 4 && resets == 0);
            SetWindowTextW(field, L"8");
            SendMessageW(field, WM_KEYDOWN, VK_ESCAPE, 0);
            CHECK(GetFocus() == host && GetWindowTextLengthW(field) == 4 && commitRequests == 0);
            SetFocus(field);
            SendMessageW(field, WM_KEYDOWN, VK_RETURN, 0);
            CHECK(commitRequests == 1 && GetFocus() == host);
            SetFocus(field);
            BlurNumericScrubOnOutsideClick(host);
            CHECK(GetFocus() == host && resets == 0);
            DestroyWindow(field);
        }
    }
    DestroyWindow(host);
#endif
}

void TestNumericScrubMathAcrossDpi() {
    using namespace fasticc::numeric_scrub;
    NumericScrubStepSpec spec{};
    spec.minValue = -100.0;
    spec.maxValue = 100.0;
    spec.normalPixelsPerStepDip = 4.0;
    spec.ctrlPixelsPerStepDip = 8.0;
    for (const double scale : {1.0, 1.25, 1.5, 1.75, 2.0}) {
        NumericScrubAccumulator value{};
        value.Reset(0.0);
        double next = 0.0;
        CHECK(value.Advance(static_cast<int>(4.0 * scale), scale, ScrubModifier::Normal, spec, &next));
        CHECK(next == 1.0);
        CHECK(value.Advance(-static_cast<int>(4.0 * scale), scale, ScrubModifier::Normal, spec, &next));
        CHECK(next == 0.0);
        CHECK(value.Advance(static_cast<int>(8.0 * scale), scale, ScrubModifier::CtrlFine, spec, &next));
        CHECK(next == 1.0);
        CHECK(value.Advance(100000, scale, ScrubModifier::Normal, spec, &next));
        CHECK(next == 100.0);
        CHECK(value.Advance(-static_cast<int>(4.0 * scale), scale, ScrubModifier::Normal, spec, &next));
        CHECK(next == 99.0);
    }
}

void TestUiToastTiming() {
    CHECK(fasticc::UiToastStyle::actionSuccessDurationMs == 1200u);
    CHECK(fasticc::UiToastStyle::statusDurationMs == 1000u);
    CHECK(fasticc::UiToastStyle::undoableDurationMs == 2000u);
    CHECK(fasticc::UiToastStyle::warningDurationMs == 3000u);
    CHECK(fasticc::UiToastStyle::shellSelectionErrorDurationMs == 1000u);
    CHECK(NearlyEqual(fasticc::ToastFrame(500u,
        fasticc::UiToastStyle::shellSelectionErrorDurationMs, true).opacity, 1.0f));
    CHECK(NearlyEqual(fasticc::ToastFrame(1000u,
        fasticc::UiToastStyle::shellSelectionErrorDurationMs, true).opacity, 0.0f));
    CHECK(fasticc::UiToastStyle::fadeInDurationMs == 80u);
    CHECK(fasticc::UiToastStyle::fadeOutDurationMs == 80u);
    CHECK(fasticc::ToastDurationMs(fasticc::UiToastKind::ActionSuccess) == 1200u);
    CHECK(fasticc::ToastDurationMs(fasticc::UiToastKind::Status) == 1000u);
    CHECK(fasticc::ToastDurationMs(fasticc::UiToastKind::Undoable) == 2000u);
    CHECK(fasticc::ToastDurationMs(fasticc::UiToastKind::WarningOrError) == 3000u);

    const unsigned duration = fasticc::ToastDurationMs(fasticc::UiToastKind::ActionSuccess);
    const auto start = fasticc::ToastFrame(0u, duration, true);
    CHECK(NearlyEqual(start.opacity, 0.0f));
    CHECK(NearlyEqual(start.slideDip, 4.0f));

    const auto midFadeIn = fasticc::ToastFrame(40u, duration, true);
    CHECK(midFadeIn.opacity > 0.0f && midFadeIn.opacity < 1.0f);
    CHECK(midFadeIn.slideDip > 0.0f && midFadeIn.slideDip < 4.0f);

    const auto afterFadeIn = fasticc::ToastFrame(80u, duration, true);
    CHECK(NearlyEqual(afterFadeIn.opacity, 1.0f));
    CHECK(NearlyEqual(afterFadeIn.slideDip, 0.0f));

    const auto beforeFadeOut = fasticc::ToastFrame(duration - 80u, duration, true);
    CHECK(NearlyEqual(beforeFadeOut.opacity, 1.0f));
    CHECK(NearlyEqual(beforeFadeOut.slideDip, 0.0f));

    const auto midFadeOut = fasticc::ToastFrame(duration - 40u, duration, true);
    CHECK(NearlyEqual(midFadeOut.opacity, 0.5f));
    CHECK(NearlyEqual(midFadeOut.slideDip, 0.0f));

    const auto expired = fasticc::ToastFrame(duration, duration, true);
    CHECK(NearlyEqual(expired.opacity, 0.0f));
    CHECK(NearlyEqual(expired.slideDip, 0.0f));

    const auto noAnimStart = fasticc::ToastFrame(0u, duration, false);
    const auto noAnimLate = fasticc::ToastFrame(duration - 1u, duration, false);
    const auto noAnimExpired = fasticc::ToastFrame(duration, duration, false);
    CHECK(NearlyEqual(noAnimStart.opacity, 1.0f));
    CHECK(NearlyEqual(noAnimStart.slideDip, 0.0f));
    CHECK(NearlyEqual(noAnimLate.opacity, 1.0f));
    CHECK(NearlyEqual(noAnimLate.slideDip, 0.0f));
    CHECK(NearlyEqual(noAnimExpired.opacity, 0.0f));
    CHECK(NearlyEqual(noAnimExpired.slideDip, 0.0f));
}

}  // namespace

#ifdef _WIN32
void TestOnboardingWelcomeGeometry() {
    using namespace fasticc;
    const auto inside = [](const RECT& r, int width, int height) {
        return r.left >= 0 && r.top >= 0 && r.right <= width && r.bottom <= height &&
            r.right > r.left && r.bottom > r.top;
    };
    const auto separate = [](const RECT& a, const RECT& b) {
        return a.right <= b.left || b.right <= a.left || a.bottom <= b.top || b.bottom <= a.top;
    };
    for (UINT dpi : {96u, 120u, 144u, 168u, 192u, 288u, 336u}) {
        const auto scale = [dpi](int dip) { return OnboardingWelcomeScale(dip, dpi); };
        for (const POINT work : {POINT{1366, 728}, POINT{1024, 560}, POINT{640, 360},
                                 POINT{320, 240}, POINT{320, 180}}) {
            const int width = std::max(1, std::min(scale(848), static_cast<int>(work.x) - scale(24)));
            const int height = std::max(1, std::min(scale(520), static_cast<int>(work.y) - scale(24)));
            const UINT fitted = OnboardingWelcomeLayoutDpi(dpi, width, height);
            for (int lines : {1, 3, 8}) {
                const int textHeight = OnboardingWelcomeScale(16, fitted) * lines;
                const auto layout = BuildOnboardingWelcomeContentLayout(width, height, fitted, textHeight);
                CHECK(inside(layout.heading, width, height));
                CHECK(inside(layout.body, width, height));
                CHECK(inside(layout.primary, width, height));
                CHECK(inside(layout.back, width, height));
                CHECK(inside(layout.close, width, height));
                CHECK(separate(layout.stage, layout.body));
                CHECK(separate(layout.stage, layout.primary));
                CHECK(separate(layout.stage, layout.back));
                CHECK(separate(layout.body, layout.primary));
                CHECK(separate(layout.body, layout.back));
                CHECK(separate(layout.heading, layout.close));
                CHECK(separate(layout.primary, layout.back));
                if (textHeight > layout.body.bottom - layout.body.top)
                    CHECK(inside(layout.scrollTrack, width, height));
            }
        }
    }
    const auto reported = BuildOnboardingWelcomeContentLayout(1324, 686, 168u,
        OnboardingWelcomeScale(32, 168u));
    CHECK(reported.body.bottom > reported.body.top);
    CHECK(separate(reported.stage, reported.primary));
    CHECK(separate(reported.stage, reported.back));
}

void TestOnboardingShortcutGuidance() {
    using namespace fasticc;
    AppSettings settings{};
    auto tip = BuildOnboardingTipContent(OnboardingTipBit::NormalToolbar, settings);
    CHECK(tip.steps.back().description.find(L"C：裁剪图片") != std::wstring::npos);

    settings.shortcutQuickCrop = MakeShortcutBinding('X', kShortcutModifierCtrl);
    tip = BuildOnboardingTipContent(OnboardingTipBit::NormalToolbar, settings);
    CHECK(tip.steps.back().description.find(L"Ctrl+X：裁剪图片") != std::wstring::npos);
    settings.shortcutQuickCrop = 0u;
    tip = BuildOnboardingTipContent(OnboardingTipBit::NormalToolbar, settings);
    CHECK(tip.steps.back().description.find(L"C：裁剪图片") == std::wstring::npos);
    CHECK(tip.steps.back().description.find(L"裁剪图片（快捷键未绑定）") != std::wstring::npos);

    // The sampler has a fixed fallback while its default key remains free.
    settings.shortcutColorSampler = 0u;
    CHECK(OnboardingKeyLabel(settings, ShortcutAction::ColorSampler) == L"I");
    settings.shortcutQuickCrop = MakeShortcutBinding('I');
    CHECK(OnboardingKeyLabel(settings, ShortcutAction::ColorSampler).empty());
    settings.shortcutQuickCrop = settings.shortcutQuickResize;
    CHECK(OnboardingKeyLabel(settings, ShortcutAction::QuickCrop).empty());

    settings.shortcutModeHelp = 0u;
    settings.shortcutPdfSearch = 0u;
    settings.shortcutDifferencePreview = 0u;
    const auto pdf = BuildOnboardingTipContent(OnboardingTipBit::PdfDocument, settings);
    const auto compare = BuildOnboardingTipContent(OnboardingTipBit::CompareMode, settings);
    CHECK(pdf.footerHint.find(L"快捷键未绑定") != std::wstring::npos);
    CHECK(pdf.steps[1].description.find(L"Ctrl+F") == std::wstring::npos);
    CHECK(compare.steps.back().title.find(L"快捷键未绑定") != std::wstring::npos);
}
#endif

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--numeric-scrub-hwnd") {
        TestNumericScrubMessageLifecycle();
        return gFailures == 0 ? 0 : 1;
    }
    if (argc != 1) return 2;
    TestProfiles();
    TestQuickOverlayDoesNotReserveFullChrome();
    TestEditorShellGeometry();
    TestEditorShellSmallAndInvalidInputsStayBounded();
    TestEditorShellContentScrollClamp();
    TestDockedEditorFrameAcrossDpiAndSizes();
    TestFixedInspectorHistoryResizeAndCollapse();
    TestEditorInspectorGeometryAndStableIds();
    TestTransformInspectorAcrossDpiAndWidths();
    TestEditorInspectorScrollHistoryDpiAndNarrowWindow();
    TestScaleAndAutoHideTranslation();
    TestCanvasExpandCrossGeometry();
    TestMinimumWindowAcrossDpiProfiles();
    TestToolbarModeHeightAndWidthProfiles();
    TestToolbarPresentationSpec();
    TestSharedParameterTrackSpan();
    TestUiToastTiming();
    TestNumericScrubMathAcrossDpi();
#ifdef _WIN32
    TestOnboardingWelcomeGeometry();
    TestOnboardingShortcutGuidance();
#endif
    return gFailures == 0 ? 0 : 1;
}
