#include "toolbar_layout.h"
#include "editor_shell_theme.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

namespace fasticc {
namespace {

constexpr float kToolbarPanelMarginDip = 12.0f;
constexpr float kMinimumUiScale = 0.01f;

float Scale(float dip, float uiScale) noexcept {
    return dip * uiScale;
}

float FiniteOr(float value, float fallback) noexcept {
    return std::isfinite(value) ? value : fallback;
}

float NonNegative(float value) noexcept {
    return std::max(0.0f, FiniteOr(value, 0.0f));
}

float ClampTo(float value, float low, float high) noexcept {
    return std::clamp(value, low, high);
}

ToolbarRectF EmptyRect(float x, float y) noexcept {
    return ToolbarRectF{x, y, x, y};
}

bool HasArea(const ToolbarRectF& rect) noexcept {
    return rect.right > rect.left && rect.bottom > rect.top;
}

}  // namespace

ToolbarLayout BuildToolbarLayout(const ToolbarLayoutInput& input) noexcept {
    if (input.mode == ToolbarLayoutMode::QuickOverlay) {
        // Quick raster tools intentionally keep the browse camera and do not
        // reserve Full editor chrome. An all-zero result also gives callers a
        // simple, unambiguous test for the absence of a panel.
        return ToolbarLayout{};
    }

    const float uiScale = std::max(0.0f, input.uiScale);
    const float availableWidth = std::max(1.0f, input.client.right - input.client.left);
    const bool sequenceActive = input.mode == ToolbarLayoutMode::Sequence;
    const bool advancedPreview = input.mode == ToolbarLayoutMode::AdvancedPreview;

    float desiredWidthDip = 700.0f;
    switch (input.mode) {
        case ToolbarLayoutMode::Edit:
        case ToolbarLayoutMode::QuickEdit:
            desiredWidthDip = 390.0f;
            break;
        case ToolbarLayoutMode::Sequence: desiredWidthDip = 760.0f; break;
        case ToolbarLayoutMode::Collage: desiredWidthDip = 520.0f; break;
        case ToolbarLayoutMode::Compare: desiredWidthDip = 780.0f; break;
        case ToolbarLayoutMode::Chroma: desiredWidthDip = 720.0f; break;
        case ToolbarLayoutMode::AdvancedPreview:
            desiredWidthDip = input.pbrToolbar ? 780.0f : 700.0f;
            break;
        case ToolbarLayoutMode::Normal:
        case ToolbarLayoutMode::PdfReading:
        case ToolbarLayoutMode::PdfPageSelection:
        case ToolbarLayoutMode::Ocr:
        case ToolbarLayoutMode::Compression:
        case ToolbarLayoutMode::Split:
        case ToolbarLayoutMode::Redact:
        case ToolbarLayoutMode::Crop:
        default:
            break;
    }
    if (!advancedPreview && input.pbrToolbar) desiredWidthDip = 780.0f;

    const float desiredWidth = Scale(desiredWidthDip, uiScale);
    const float viewportWidth = std::max(Scale(1.0f, uiScale), availableWidth - Scale(24.0f, uiScale));
    const float width = std::floor(std::min(desiredWidth, viewportWidth));
    const bool collageThreeRows = input.mode == ToolbarLayoutMode::Collage;
    const bool expanded = sequenceActive || input.chromaParametersVisible || input.pdfUsesTwoRows;
    const float heightDip = collageThreeRows ? 120.0f : (expanded ? 82.0f : 44.0f);
    const float height = std::floor(Scale(heightDip, uiScale));
    const float left = std::floor((input.client.left + input.client.right) * 0.5f - width * 0.5f);
    const float bottom = std::floor(input.client.bottom - Scale(kToolbarPanelMarginDip, uiScale));

    ToolbarLayout layout;
    layout.basePanel = ToolbarRectF{left, bottom - height, left + width, bottom};
    layout.visiblePanel = layout.basePanel;
    layout.visiblePanel.top += input.autoHideOffset;
    layout.visiblePanel.bottom += input.autoHideOffset;
    layout.height = height;
    return layout;
}

EditorShellLayout BuildEditorShellLayout(const EditorShellLayoutInput& input) noexcept {
    const float uiScale = std::max(
        kMinimumUiScale, FiniteOr(input.uiScale, 1.0f));

    const float rawLeft = FiniteOr(input.client.left, 0.0f);
    const float rawTop = FiniteOr(input.client.top, 0.0f);
    const float rawRight = FiniteOr(input.client.right, rawLeft);
    const float rawBottom = FiniteOr(input.client.bottom, rawTop);
    const float clientLeft = std::min(rawLeft, rawRight);
    const float clientTop = std::min(rawTop, rawBottom);
    const float clientRight = std::max(rawLeft, rawRight);
    const float clientBottom = std::max(rawTop, rawBottom);

    const float railWidth = Scale(NonNegative(input.railWidthDip), uiScale);
    const float inspectorWidth = Scale(NonNegative(input.inspectorWidthDip), uiScale);
    const float minimumInspectorWidth = Scale(NonNegative(input.minimumInspectorWidthDip), uiScale);
    const float requestedBottomHeight = Scale(NonNegative(input.bottomHeightDip), uiScale);

    // Collapse an over-constrained inset to a single in-bounds coordinate.
    // This keeps every returned rectangle valid even for a tiny or malformed
    // client area and lets the owner hide controls that cannot fit completely.
    const auto insetRange = [](float low, float high, float inset) noexcept {
        const float start = ClampTo(low + inset, low, high);
        const float end = ClampTo(high - inset, low, high);
        if (start <= end) return std::pair<float, float>{start, end};
        const float middle = (low + high) * 0.5f;
        return std::pair<float, float>{middle, middle};
    };
    // The editor is one docked frame: only content has padding. The three
    // sides meet at the footer and touch the client edges around the image.
    const auto horizontal = insetRange(clientLeft, clientRight, 0.0f);
    const auto vertical = insetRange(clientTop, clientBottom, 0.0f);
    const float innerLeft = horizontal.first;
    const float innerRight = horizontal.second;
    const float innerTop = vertical.first;
    const float innerBottom = vertical.second;

    EditorShellLayout layout;
    const float bottomHeight = std::min(requestedBottomHeight, std::max(0.0f, innerBottom - innerTop));
    const float bottomTop = innerBottom - bottomHeight;
    layout.bottom = ToolbarRectF{innerLeft, bottomTop, innerRight, innerBottom};

    const float panelBottom = bottomTop;
    const float railRight = std::min(innerRight, innerLeft + railWidth);
    if (railRight > innerLeft && panelBottom > innerTop) {
        layout.rail = ToolbarRectF{innerLeft, innerTop, railRight, panelBottom};
    } else {
        layout.rail = EmptyRect(innerLeft, innerTop);
    }

    const float railGap = 0.0f;
    const float inspectorLeftLimit = std::min(innerRight, railRight + railGap);
    const float inspectorAvailableWidth = std::max(0.0f, innerRight - inspectorLeftLimit);
    if (input.inspectorVisible && inspectorAvailableWidth > 0.0f && panelBottom > innerTop) {
        const float requestedWidth = std::max(inspectorWidth, minimumInspectorWidth);
        const float actualWidth = std::min(requestedWidth, inspectorAvailableWidth);
        const float left = innerRight - actualWidth;
        layout.inspector = ToolbarRectF{left, innerTop, innerRight, panelBottom};
    } else {
        layout.inspector = EmptyRect(innerRight, innerTop);
    }

    const float canvasLeft = layout.rail.right > layout.rail.left
        ? std::min(innerRight, layout.rail.right + railGap) : innerLeft;
    const float canvasRight = layout.inspector.right > layout.inspector.left
        ? std::max(canvasLeft, layout.inspector.left - railGap) : innerRight;
    if (canvasRight > canvasLeft && panelBottom > innerTop) {
        layout.safeCanvas = ToolbarRectF{canvasLeft, innerTop, canvasRight, panelBottom};
    } else {
        layout.safeCanvas = EmptyRect(canvasLeft, innerTop);
    }

    layout.inspectorViewport = layout.inspector;
    if (input.historyVisible && HasArea(layout.inspector)) {
        const RECT panel{static_cast<LONG>(layout.inspector.left), static_cast<LONG>(layout.inspector.top),
            static_cast<LONG>(layout.inspector.right), static_cast<LONG>(layout.inspector.bottom)};
        const auto split = qiewer::editorshell::BuildInspectorSplit(panel,
            static_cast<int>(Scale(NonNegative(input.historyHeightDip), uiScale)), input.historyCollapsed, uiScale);
        const auto rect = [](const RECT& r) { return ToolbarRectF{static_cast<float>(r.left),
            static_cast<float>(r.top), static_cast<float>(r.right), static_cast<float>(r.bottom)}; };
        layout.inspectorViewport = rect(split.upper);
        layout.history = rect(split.history);
        layout.historyHeader = rect(split.header);
        layout.historyDivider = rect(split.divider);
    }

    return layout;
}

namespace {

constexpr float kInspectorContentTopInsetDip = 44.0f;
constexpr float kInspectorCardPaddingDip = 8.0f;
constexpr float kInspectorHeaderHeightDip = 20.0f;
constexpr float kInspectorHeaderGapDip = 6.0f;
constexpr float kInspectorRowGapDip = 6.0f;
constexpr float kInspectorCardGapDip = 12.0f;
constexpr float kColorInspectorContentTopInsetDip = 32.0f;
constexpr float kColorInspectorCardPaddingDip = 5.0f;
constexpr float kColorInspectorHeaderHeightDip = 18.0f;
constexpr float kColorInspectorHeaderGapDip = 4.0f;
constexpr float kColorInspectorRowHeightDip = 26.0f;
constexpr float kColorInspectorRowGapDip = 3.0f;
constexpr float kColorInspectorCardGapDip = 6.0f;
constexpr float kColorInspectorTrailingRowHeightDip = 28.0f;
constexpr float kColorInspectorValueVerticalInsetDip = 0.0f;
constexpr float kColorInspectorWrappedSliderHeightDip = 22.0f;
constexpr float kMarginFieldLabelHeightDip = 16.0f;
constexpr float kMarginFieldLabelGapDip = 2.0f;
constexpr float kMarginFieldWidthDip = 84.0f;
constexpr float kMarginFieldExtraHeightDip = kMarginFieldLabelHeightDip + kMarginFieldLabelGapDip;
constexpr float kInspectorHeaderTextInsetDip = 10.0f;
constexpr float kInspectorScrollbarReserveDip = 20.0f;
constexpr float kInspectorScrollbarWidthDip = 12.0f;
constexpr float kInspectorScrollbarRightInsetDip = 16.0f;
constexpr float kInspectorScrollbarTopInsetDip = 40.0f;
constexpr float kInspectorScrollbarBottomInsetDip = 6.0f;
constexpr float kInspectorScrollbarPageInsetDip = 46.0f;
constexpr float kInspectorSliderRowHeightDip = 46.0f;
constexpr float kInspectorValueWidthDip = 58.0f;
constexpr float kInspectorValueGapDip = 6.0f;
constexpr float kInspectorValueVerticalInsetDip = 3.0f;
constexpr float kInspectorSliderControlHeightDip = 24.0f;
constexpr float kInspectorSliderCollapseWidthDip = 20.0f;
constexpr float kInspectorSliderLabelWidthDip = 48.0f;
constexpr float kInspectorSliderLabelHeightDip = 16.0f;
constexpr float kInspectorInlineLabelWidthDip = 70.0f;
constexpr float kInspectorInlineSliderMinimumWidthDip = 72.0f;
constexpr float kInspectorInlineSliderControlHeightDip = 22.0f;
constexpr float kInspectorHeadingHeightDip = 18.0f;

struct InspectorVerticalMetrics {
    float contentTopInsetDip = kInspectorContentTopInsetDip;
    float cardPaddingDip = kInspectorCardPaddingDip;
    float headerHeightDip = kInspectorHeaderHeightDip;
    float headerGapDip = kInspectorHeaderGapDip;
    float rowHeightDip = 34.0f;
    float rowGapDip = kInspectorRowGapDip;
    float cardGapDip = kInspectorCardGapDip;
    float trailingRowHeightDip = 34.0f;
    float valueVerticalInsetDip = kInspectorValueVerticalInsetDip;
};

InspectorVerticalMetrics ResolveInspectorVerticalMetrics(
    EditTool tool, float requestedRowHeightDip, float availableContentHeightDip) noexcept {
    InspectorVerticalMetrics metrics;
    const float baseRowHeight = NonNegative(requestedRowHeightDip);
    metrics.rowHeightDip = baseRowHeight;
    metrics.trailingRowHeightDip = baseRowHeight;
    if (tool == EditTool::CropTransform) {
        // All three transform pages share the same native input/control height.
        // Preserve row order and scrolling; the four-edge labels add their own height.
        metrics.rowHeightDip = std::min(baseRowHeight, static_cast<float>(qiewer::editorshell::kInputHeight));
        metrics.trailingRowHeightDip = metrics.rowHeightDip;
    }
    if (tool == EditTool::ColorAdjustment) {
        const float t = ClampTo((availableContentHeightDip - 740.0f) / (1000.0f - 740.0f), 0.0f, 1.0f);
        const auto lerp = [t](float a, float b) noexcept { return a + (b - a) * t; };
        metrics.contentTopInsetDip = lerp(32.0f, 40.0f);
        metrics.cardPaddingDip = lerp(5.0f, 9.0f);
        metrics.headerHeightDip = lerp(18.0f, 20.0f);
        metrics.headerGapDip = lerp(4.0f, 8.0f);
        metrics.rowHeightDip = std::min(baseRowHeight, lerp(kColorInspectorRowHeightDip, 32.0f));
        metrics.rowGapDip = lerp(3.0f, 7.0f);
        metrics.cardGapDip = lerp(6.0f, 12.0f);
        metrics.trailingRowHeightDip = std::min(baseRowHeight, lerp(28.0f, 34.0f));
        // Keep the numeric field at 26–28 DIP even as taller viewports
        // increase the row spacing. Shorter caller-requested rows stay bounded.
        const float valueHeight = std::min(metrics.rowHeightDip,
            lerp(kColorInspectorRowHeightDip, static_cast<float>(qiewer::editorshell::kInputHeight)));
        metrics.valueVerticalInsetDip = (metrics.rowHeightDip - valueHeight) * 0.5f;
    }
    return metrics;
}

bool ParameterUsesInlineSlider(EditTool tool, EditorCardId cardId,
                             EditorParameterKind kind, float innerWidthDip) noexcept {
    (void)tool;
    (void)cardId;
    if (kind == EditorParameterKind::None) return false;
    const float inlineSliderAvailable = std::max(0.0f,
        innerWidthDip - kInspectorInlineLabelWidthDip - kInspectorValueWidthDip -
        kInspectorValueGapDip * 2.0f);
    return inlineSliderAvailable >= kInspectorInlineSliderMinimumWidthDip;
}

enum class InspectorActionRowShape {
    Full,
    TwoColumns,
    ThreeColumns,
    CropDimensions,
    FourColumns,
    UnitDpi,
    PresetSwap,
    LabeledPair,
    ParameterValuePair,
    CanvasMarginCross,
};

struct InspectorRowDefinition {
    EditorParameterKind parameter = EditorParameterKind::None;
    InspectorActionRowShape actionShape = InspectorActionRowShape::Full;
    std::array<EditorInspectorActionId, 4> actions{};
    std::array<const wchar_t*, 2> fieldLabels{};
    std::size_t actionCount = 0u;
    const wchar_t* heading = nullptr;
};

struct InspectorCardDefinition {
    EditorCardId id = EditorCardId::None;
    const wchar_t* title = L"";
    bool canReset = false;
    std::vector<InspectorRowDefinition> rows;
};

InspectorRowDefinition ParameterRow(EditorParameterKind parameter) {
    InspectorRowDefinition row;
    row.parameter = parameter;
    return row;
}

InspectorRowDefinition HeadingRow(const wchar_t* heading) {
    InspectorRowDefinition row;
    row.heading = heading;
    return row;
}

InspectorRowDefinition ActionRow(
    InspectorActionRowShape shape,
    std::initializer_list<EditorInspectorActionId> actions) {
    InspectorRowDefinition row;
    row.actionShape = shape;
    row.actionCount = std::min(actions.size(), row.actions.size());
    std::copy_n(actions.begin(), row.actionCount, row.actions.begin());
    return row;
}

InspectorRowDefinition LabeledActionRow(
    InspectorActionRowShape shape,
    std::initializer_list<EditorInspectorActionId> actions,
    std::initializer_list<const wchar_t*> labels) {
    InspectorRowDefinition row = ActionRow(shape, actions);
    const std::size_t labelCount = std::min(labels.size(), row.fieldLabels.size());
    std::copy_n(labels.begin(), labelCount, row.fieldLabels.begin());
    return row;
}

const std::vector<InspectorCardDefinition>& InspectorCardDefinitions(
    EditTool tool,
    CropTransformSubMode cropTransformMode,
    bool cropTransformSingleMode,
    bool cropTransformResizeNeedsFitChoice,
    bool cropTransformResizeContain,
    bool annotationEraserActive,
    bool compactCrop) {
    using Action = EditorInspectorActionId;
    using Shape = InspectorActionRowShape;

    static const auto definitions = [] {
        std::array<std::vector<InspectorCardDefinition>, 8> result;
        auto& color = result[0];
        color = {
            {EditorCardId::BasicLighting, L"基础光影", true, {
                ParameterRow(EditorParameterKind::Exposure), ParameterRow(EditorParameterKind::Contrast),
                ParameterRow(EditorParameterKind::Highlights), ParameterRow(EditorParameterKind::Shadows)}},
            {EditorCardId::WhiteBalance, L"白平衡", true, {
                ParameterRow(EditorParameterKind::Temperature), ParameterRow(EditorParameterKind::Tint)}},
            {EditorCardId::Saturation, L"饱和度", true, {
                ParameterRow(EditorParameterKind::Saturation), ParameterRow(EditorParameterKind::Vibrance)}},
            {EditorCardId::AdvancedColor, L"高级色彩 (HSL)", true, {
                ParameterRow(EditorParameterKind::Hue), ParameterRow(EditorParameterKind::HslSaturation),
                ParameterRow(EditorParameterKind::Lightness)}},
            {EditorCardId::Effects, L"效果 (Effects)", true, {
                ParameterRow(EditorParameterKind::Texture), ParameterRow(EditorParameterKind::Clarity),
                ParameterRow(EditorParameterKind::Dehaze), ParameterRow(EditorParameterKind::Vignette),
                ParameterRow(EditorParameterKind::Grain), ParameterRow(EditorParameterKind::GrainSize)}}};
        auto& automatic = result[1];
        automatic = {
            {EditorCardId::AutoOptimizeToggle, L"功能开关", false, {
                ActionRow(Shape::Full, {Action::AutoToggle})}},
            {EditorCardId::AutoOptimizeParameters, L"优化参数", true, {
                ParameterRow(EditorParameterKind::AutoStrength), ParameterRow(EditorParameterKind::AutoLuminance),
                ParameterRow(EditorParameterKind::AutoColor), ActionRow(Shape::Full, {Action::AutoReset})}}};
        const InspectorRowDefinition transformTabsRow = ActionRow(Shape::ThreeColumns,
            {Action::TransformTabCrop, Action::TransformTabFixedSize, Action::TransformTabExpand});
        const InspectorRowDefinition imageParametersHeading = HeadingRow(L"图像参数");
        const InspectorRowDefinition imageOriginalRow = ActionRow(Shape::Full, {Action::TransformImageOriginal});
        const InspectorRowDefinition imageOutputRow = ActionRow(Shape::Full, {Action::TransformImageOutput});
        const InspectorRowDefinition unitDpiRow = LabeledActionRow(
            Shape::UnitDpi, {Action::TransformUnit, Action::TransformDpi}, {nullptr, L"DPI"});
        result[2] = {
            {EditorCardId::CropModule, L"裁剪", true, {
                transformTabsRow, imageParametersHeading, imageOriginalRow, imageOutputRow,
                ActionRow(Shape::Full, {Action::CropAspect}),
                LabeledActionRow(Shape::CropDimensions,
                    {Action::CropWidth, Action::CropAspectLock, Action::CropHeight}, {L"宽", L"高"}),
                ActionRow(Shape::TwoColumns,
                    {Action::CropFlipHorizontal, Action::CropFlipVertical}),
                ActionRow(Shape::TwoColumns,
                    {Action::CropReset, Action::CropClearApplied}),
                ActionRow(Shape::TwoColumns,
                    {Action::CropCancel, Action::CropConfirm})}}};
        result[3] = {
            {EditorCardId::CanvasTransformModule, L"缩放变换", true, {
                transformTabsRow, imageParametersHeading, imageOriginalRow, imageOutputRow, unitDpiRow,
                ActionRow(Shape::PresetSwap, {Action::TransformPreset, Action::TransformSwapOrientation}),
                LabeledActionRow(Shape::CropDimensions,
                    {Action::TransformResizeWidth, Action::TransformResizeLock, Action::TransformResizeHeight}, {L"宽", L"高"}),
                ActionRow(Shape::TwoColumns, {Action::CropCancel, Action::TransformApply})}}};
        result[4] = {
            {EditorCardId::CanvasTransformModule, L"缩放变换", true, {
                transformTabsRow, imageParametersHeading, imageOriginalRow, imageOutputRow, unitDpiRow,
                ActionRow(Shape::PresetSwap, {Action::TransformPreset, Action::TransformSwapOrientation}),
                LabeledActionRow(Shape::CropDimensions,
                    {Action::TransformResizeWidth, Action::TransformResizeLock, Action::TransformResizeHeight}, {L"宽", L"高"}),
                ActionRow(Shape::TwoColumns, {Action::TransformFitContain, Action::TransformFitCover}),
                ActionRow(Shape::ThreeColumns,
                    {Action::TransformExpandBgTransparent, Action::TransformExpandBgWhite, Action::TransformExpandBgColor}),
                ActionRow(Shape::TwoColumns, {Action::CropCancel, Action::TransformApply})}}};
        result[5] = {
            {EditorCardId::CanvasTransformModule, L"缩放变换", true, {
                transformTabsRow, imageParametersHeading, imageOriginalRow, imageOutputRow, unitDpiRow,
                ActionRow(Shape::PresetSwap, {Action::TransformPreset, Action::TransformSwapOrientation}),
                LabeledActionRow(Shape::CropDimensions,
                    {Action::TransformResizeWidth, Action::TransformResizeLock, Action::TransformResizeHeight}, {L"宽", L"高"}),
                ActionRow(Shape::TwoColumns, {Action::TransformFitContain, Action::TransformFitCover}),
                ActionRow(Shape::TwoColumns, {Action::CropCancel, Action::TransformApply})}}};
        result[6] = {
            {EditorCardId::CanvasTransformModule, L"扩展画布", true, {
                transformTabsRow, imageParametersHeading, imageOriginalRow, imageOutputRow,
                LabeledActionRow(Shape::CanvasMarginCross, {Action::TransformExpandTop}, {L"上"}),
                LabeledActionRow(Shape::CanvasMarginCross,
                    {Action::TransformExpandLeft, Action::TransformExpandRight}, {L"左", L"右"}),
                LabeledActionRow(Shape::CanvasMarginCross, {Action::TransformExpandBottom}, {L"下"}),
                LabeledActionRow(Shape::LabeledPair,
                    {Action::TransformExpandWidth, Action::TransformExpandHeight}, {L"宽", L"高"}),
                ActionRow(Shape::ThreeColumns,
                    {Action::TransformExpandBgTransparent, Action::TransformExpandBgWhite, Action::TransformExpandBgColor}),
                ActionRow(Shape::TwoColumns, {Action::CropCancel, Action::TransformApply})}}};
        result[7] = {
            {EditorCardId::MaskSampling, L"抠像", true, {
                HeadingRow(L"取样设置"),
                ActionRow(Shape::TwoColumns, {Action::MaskGlobal, Action::MaskLocal}),
                ActionRow(Shape::TwoColumns, {Action::MaskAdd, Action::MaskSubtract}),
                HeadingRow(L"微调参数"),
                ActionRow(Shape::ParameterValuePair, {Action::MaskTolerance, Action::MaskToleranceValue}),
                ActionRow(Shape::ParameterValuePair, {Action::MaskConnectivity, Action::MaskConnectivityValue}),
                ActionRow(Shape::TwoColumns, {Action::MaskBackgroundTransparent, Action::MaskBackgroundColor}),
                ActionRow(Shape::Full, {Action::MaskReset})}}};
        return result;
    }();
    static const auto compactCropCards = [] {
        auto cards = definitions[2];
        auto& rows = cards[0].rows;
        std::rotate(rows.begin() + 5, rows.end() - 1, rows.end()); // confirm/cancel first on short viewports
        return cards;
    }();
    static const auto singleModeTransformCards = [] {
        auto cards = definitions;
        for (std::size_t index = 2u; index <= 6u; ++index) {
            for (auto& card : cards[index]) {
                if (!card.rows.empty() && card.rows.front().actionCount > 0u &&
                    card.rows.front().actions[0] == Action::TransformTabCrop) {
                    card.rows.erase(card.rows.begin());
                }
            }
        }
        return cards;
    }();
    static const auto singleModeCompactCropCards = [] {
        auto cards = compactCropCards;
        auto& rows = cards.front().rows;
        rows.erase(rows.begin()); // hide tabs while retaining the compact action order
        return cards;
    }();
    static const std::vector<InspectorCardDefinition> annotation = {
        {EditorCardId::AnnotationTool, L"批注打码", false, {
            HeadingRow(L"绘制工具"),
            ActionRow(Shape::FourColumns, {Action::AnnotationBrush, Action::AnnotationRect,
                Action::AnnotationLasso, Action::AnnotationEraser}),
            ActionRow(Shape::Full, {Action::AnnotationMove}),
            HeadingRow(L"颜色 / 打码效果"),
            ActionRow(Shape::Full, {Action::AnnotationFill}),
            HeadingRow(L"画笔大小"),
            ActionRow(Shape::ParameterValuePair,{Action::AnnotationBrushSize,Action::AnnotationEraserSizeValue}),
            ActionRow(Shape::Full, {Action::AnnotationDeleteLast})}}};
    static const std::vector<InspectorCardDefinition> annotationEraser = [] {
        auto result = annotation;
        auto& rows = result[0].rows;
        rows.erase(rows.begin() + 3, rows.begin() + 5); // no fill setting in eraser mode
        rows[3] = HeadingRow(L"橡皮擦大小");
        return result;
    }();

    switch (tool) {
        case EditTool::ColorAdjustment: return definitions[0];
        case EditTool::AutoOptimize: return definitions[1];
        case EditTool::CropTransform:
            switch (cropTransformMode) {
                case CropTransformSubMode::Crop:
                    if (compactCrop) {
                        return cropTransformSingleMode ? singleModeCompactCropCards : compactCropCards;
                    }
                    return cropTransformSingleMode ? singleModeTransformCards[2] : definitions[2];
                case CropTransformSubMode::FixedSize:
                    if (cropTransformSingleMode) {
                        if (!cropTransformResizeNeedsFitChoice) return singleModeTransformCards[3];
                        return cropTransformResizeContain ? singleModeTransformCards[4] : singleModeTransformCards[5];
                    }
                    if (!cropTransformResizeNeedsFitChoice) return definitions[3];
                    return cropTransformResizeContain ? definitions[4] : definitions[5];
                case CropTransformSubMode::ExpandMargins:
                default:
                    return cropTransformSingleMode ? singleModeTransformCards[6] : definitions[6];
            }
        case EditTool::Mask: return definitions[7];
        case EditTool::Annotation: return annotationEraserActive ? annotationEraser : annotation;
        case EditTool::None:
        default: {
            static const std::vector<InspectorCardDefinition> empty;
            return empty;
        }
    }
}

const std::vector<InspectorRowDefinition>& InspectorTrailingRows(EditTool tool) {
    using Action = EditorInspectorActionId;
    using Shape = InspectorActionRowShape;
    static const std::vector<InspectorRowDefinition> color = {
        ActionRow(Shape::TwoColumns, {Action::ColorInvert, Action::ColorReset})};
    static const std::vector<InspectorRowDefinition> mask;
    static const std::vector<InspectorRowDefinition> annotation;
    static const std::vector<InspectorRowDefinition> empty;
    switch (tool) {
        case EditTool::ColorAdjustment: return color;
        case EditTool::Mask: return mask;
        case EditTool::Annotation: return annotation;
        case EditTool::CropTransform:
        case EditTool::None:
        case EditTool::AutoOptimize:
        default: return empty;
    }
}

float InspectorCardHeightDip(const InspectorCardDefinition& card,
                             const EditorInspectorLayoutInput& input,
                             const InspectorVerticalMetrics& metrics,
                             float innerWidthDip) noexcept {
    const float rowHeight = metrics.rowHeightDip;
    float expandedHeight = 0.0f;
    float rowsHeight = 0.0f;
    for (const auto& row : card.rows) {
        if (row.heading) {
            rowsHeight += kInspectorHeadingHeightDip;
            continue;
        }
        rowsHeight += rowHeight;
        if (row.parameter == EditorParameterKind::None) {
            if (row.actionShape == InspectorActionRowShape::CanvasMarginCross) expandedHeight += kMarginFieldExtraHeightDip;
            continue;
        }
        if (ParameterUsesInlineSlider(input.tool, card.id, row.parameter, innerWidthDip)) {
            continue;
        }
        if (input.tool == EditTool::ColorAdjustment) {
            // At narrow widths keep the slider resident on a second line,
            // without reserving a minimum/maximum or collapse-controls row.
            expandedHeight += kColorInspectorWrappedSliderHeightDip + metrics.rowGapDip;
            continue;
        }
        const auto index = static_cast<std::size_t>(row.parameter);
        if (index < input.expandedParameters.size() && input.expandedParameters[index]) {
            expandedHeight += kInspectorSliderRowHeightDip;
        }
    }
    const float rowCount = static_cast<float>(card.rows.size());
    return metrics.cardPaddingDip * 2.0f + metrics.headerHeightDip + metrics.headerGapDip +
        rowsHeight + std::max(0.0f, rowCount - 1.0f) * metrics.rowGapDip + expandedHeight;
}

float InspectorContentHeightDip(const std::vector<InspectorCardDefinition>& cards,
                                std::size_t cardStart, std::size_t cardCount,
                                const std::vector<InspectorRowDefinition>& trailing,
                                const EditorInspectorLayoutInput& input,
                                const InspectorVerticalMetrics& metrics,
                                float innerWidthDip) noexcept {
    float height = metrics.contentTopInsetDip;
    for (std::size_t i = cardStart; i < cardCount; ++i)
        height += InspectorCardHeightDip(cards[i], input, metrics, innerWidthDip) + metrics.cardGapDip;
    const float trailingHeight = metrics.trailingRowHeightDip;
    for (std::size_t i = 0; i < trailing.size(); ++i) {
        height += trailingHeight;
        if (i + 1u < trailing.size()) height += metrics.rowGapDip;
    }
    return height;
}

std::pair<float, float> InsetRange(float low, float high, float inset) noexcept {
    const float start = ClampTo(low + inset, low, high);
    const float end = ClampTo(high - inset, low, high);
    if (start <= end) return {start, end};
    const float middle = (low + high) * 0.5f;
    return {middle, middle};
}

bool FitsVertical(const ToolbarRectF& clip, float top, float height) noexcept {
    return height > 0.0f && top >= clip.top && top + height <= clip.bottom;
}

void AppendActionSlots(EditorInspectorLayout& layout, EditorCardId cardId,
                       const std::array<EditorInspectorActionId, 4>& ids, std::size_t count,
                       const std::array<const wchar_t*, 2>& fieldLabels,
                       InspectorActionRowShape shape, float innerLeft, float innerWidth,
                       float y, float rowHeight, float columnGap, float uiScale,
                       const ToolbarRectF& controlClip) {
    if (count == 0u) return;
    const float boundedWidth = NonNegative(innerWidth);
    const float requestedGap = shape == InspectorActionRowShape::FourColumns
        ? Scale(4.0f, uiScale) : NonNegative(columnGap);
    const float gap = std::min(requestedGap,
        count > 1u ? boundedWidth / static_cast<float>(count - 1u) : 0.0f);
    const bool visibleRow = FitsVertical(controlClip, y, rowHeight);

    if (shape == InspectorActionRowShape::UnitDpi && count == 2u) {
        const float labelWidth = std::min(Scale(26.0f, uiScale), std::max(0.0f, boundedWidth * 0.25f));
        const float remaining = std::max(0.0f, boundedWidth - labelWidth - gap * 2.0f);
        const float unitWidth = remaining * 0.54f;
        const ToolbarRectF unitBounds{innerLeft, y, innerLeft + unitWidth, y + rowHeight};
        const float labelLeft = unitBounds.right + gap;
        const ToolbarRectF labelBounds{labelLeft, y, labelLeft + labelWidth, y + rowHeight};
        const float dpiLeft = labelBounds.right + gap;
        const ToolbarRectF dpiBounds{dpiLeft, y, std::max(dpiLeft, innerLeft + boundedWidth), y + rowHeight};
        layout.actions.push_back(EditorInspectorActionLayout{
            cardId, ids[0], unitBounds, unitBounds.right > unitBounds.left && visibleRow});
        if (fieldLabels[1] && *fieldLabels[1]) {
            layout.fieldLabels.push_back(EditorInspectorFieldLabelLayout{
                cardId, labelBounds, fieldLabels[1],
                labelBounds.right > labelBounds.left && visibleRow});
        }
        layout.actions.push_back(EditorInspectorActionLayout{
            cardId, ids[1], dpiBounds, dpiBounds.right > dpiBounds.left && visibleRow});
        return;
    }

    // Both the four-edge and total-size rows share the same field width.
    // On a narrow inspector, preserve room for the labels and both edits.
    const float pairGap = std::min(Scale(8.0f, uiScale), boundedWidth * 0.2f);
    const float pairColumnWidth = std::max(0.0f, (boundedWidth - pairGap) * 0.5f);
    const float pairLabelWidth = std::min(Scale(18.0f, uiScale), std::max(0.0f, pairColumnWidth * 0.4f));
    const float pairLabelGap = std::min(Scale(2.0f, uiScale), std::max(0.0f, pairColumnWidth - pairLabelWidth));
    const float marginFieldWidth = std::min({Scale(kMarginFieldWidthDip, uiScale), boundedWidth / 3.0f,
        std::max(0.0f, pairColumnWidth - pairLabelWidth - pairLabelGap)});
    if (shape == InspectorActionRowShape::LabeledPair && count == 2u) {
        for (std::size_t i = 0; i < 2u; ++i) {
            const float colLeft = i == 0u ? innerLeft : innerLeft + pairColumnWidth + pairGap;
            const float colRight = i == 0u ? innerLeft + pairColumnWidth : innerLeft + boundedWidth;
            const float groupWidth = pairLabelWidth + pairLabelGap + marginFieldWidth;
            const float groupLeft = colLeft + std::max(0.0f, (colRight - colLeft - groupWidth) * 0.5f);
            const ToolbarRectF labelBounds{groupLeft, y, groupLeft + pairLabelWidth, y + rowHeight};
            const float fieldLeft = labelBounds.right + pairLabelGap;
            const ToolbarRectF fieldBounds{fieldLeft, y, fieldLeft + marginFieldWidth, y + rowHeight};
            if (fieldLabels[i] && *fieldLabels[i]) {
                layout.fieldLabels.push_back(EditorInspectorFieldLabelLayout{
                    cardId, labelBounds, fieldLabels[i],
                    labelBounds.right > labelBounds.left && visibleRow});
            }
            layout.actions.push_back(EditorInspectorActionLayout{
                cardId, ids[i], fieldBounds, fieldBounds.right > fieldBounds.left && visibleRow});
        }
        return;
    }

    if (shape == InspectorActionRowShape::CanvasMarginCross && (count == 1u || count == 2u)) {
        const float labelHeight = std::min(rowHeight, Scale(kMarginFieldLabelHeightDip, uiScale));
        const float labelGap = std::min(std::max(0.0f, rowHeight - labelHeight), Scale(kMarginFieldLabelGapDip, uiScale));
        const float width = marginFieldWidth;
        for (std::size_t i = 0u; i < count; ++i) {
            const float left = count == 1u ? innerLeft + (boundedWidth - width) * 0.5f
                : (i == 0u ? innerLeft : innerLeft + boundedWidth - width);
            const ToolbarRectF labelBounds{left, y, left + width, y + labelHeight};
            const ToolbarRectF fieldBounds{left, y + labelHeight + labelGap, left + width, y + rowHeight};
            if (fieldLabels[i] && *fieldLabels[i]) {
                layout.fieldLabels.push_back(EditorInspectorFieldLabelLayout{
                    cardId, labelBounds, fieldLabels[i], width > 0.0f && labelHeight > 0.0f && visibleRow});
            }
            layout.actions.push_back(EditorInspectorActionLayout{
                cardId, ids[i], fieldBounds, width > 0.0f && fieldBounds.bottom > fieldBounds.top && visibleRow});
        }
        return;
    }

    if (shape == InspectorActionRowShape::ParameterValuePair && count == 2u) {
        const float valueWidth = std::min(Scale(kInspectorValueWidthDip, uiScale), boundedWidth);
        const float valueGap = std::min(Scale(kInspectorValueGapDip, uiScale),
            std::max(0.0f, boundedWidth - valueWidth));
        const float labelWidth = std::max(0.0f, boundedWidth - valueWidth - valueGap);
        const ToolbarRectF labelBounds{innerLeft, y, innerLeft + labelWidth, y + rowHeight};
        const float valueLeft = innerLeft + labelWidth + valueGap;
        const ToolbarRectF valueBounds{
            valueLeft,
            y + Scale(kInspectorValueVerticalInsetDip, uiScale),
            valueLeft + valueWidth,
            y + rowHeight - Scale(kInspectorValueVerticalInsetDip, uiScale)};
        layout.actions.push_back(EditorInspectorActionLayout{
            cardId, ids[0], labelBounds, labelBounds.right > labelBounds.left && visibleRow});
        layout.actions.push_back(EditorInspectorActionLayout{
            cardId, ids[1], valueBounds, valueBounds.right > valueBounds.left && visibleRow});
        return;
    }

    if (shape == InspectorActionRowShape::CropDimensions && count == 3u &&
        ((fieldLabels[0] && *fieldLabels[0]) || (fieldLabels[1] && *fieldLabels[1]))) {
        const float labelWidth = std::min(Scale(16.0f, uiScale), std::max(0.0f, boundedWidth * 0.12f));
        const float labelGap = std::min(Scale(2.0f, uiScale), std::max(0.0f, boundedWidth * 0.02f));
        const float innerGap = std::min(gap, Scale(4.0f, uiScale));
        const float lockWidth = std::min(Scale(26.0f, uiScale),
            std::max(0.0f, (boundedWidth - 2.0f * (labelWidth + labelGap + innerGap)) * 0.25f));
        const float editWidth = std::max(0.0f,
            (boundedWidth - 2.0f * (labelWidth + labelGap) - lockWidth - 2.0f * innerGap) * 0.5f);
        float x = innerLeft;
        const ToolbarRectF leftLabelBounds{x, y, x + labelWidth, y + rowHeight};
        if (fieldLabels[0] && *fieldLabels[0]) {
            layout.fieldLabels.push_back(EditorInspectorFieldLabelLayout{
                cardId, leftLabelBounds, fieldLabels[0],
                leftLabelBounds.right > leftLabelBounds.left && visibleRow});
        }
        x = leftLabelBounds.right + labelGap;
        const ToolbarRectF widthBounds{x, y, x + editWidth, y + rowHeight};
        layout.actions.push_back(EditorInspectorActionLayout{
            cardId, ids[0], widthBounds, widthBounds.right > widthBounds.left && visibleRow});
        x = widthBounds.right + innerGap;
        const ToolbarRectF lockBounds{x, y, x + lockWidth, y + rowHeight};
        layout.actions.push_back(EditorInspectorActionLayout{
            cardId, ids[1], lockBounds, lockBounds.right > lockBounds.left && visibleRow});
        x = lockBounds.right + innerGap;
        const ToolbarRectF rightLabelBounds{x, y, x + labelWidth, y + rowHeight};
        if (fieldLabels[1] && *fieldLabels[1]) {
            layout.fieldLabels.push_back(EditorInspectorFieldLabelLayout{
                cardId, rightLabelBounds, fieldLabels[1],
                rightLabelBounds.right > rightLabelBounds.left && visibleRow});
        }
        x = rightLabelBounds.right + labelGap;
        const ToolbarRectF heightBounds{x, y, std::max(x, innerLeft + boundedWidth), y + rowHeight};
        layout.actions.push_back(EditorInspectorActionLayout{
            cardId, ids[2], heightBounds, heightBounds.right > heightBounds.left && visibleRow});
        return;
    }

    std::array<float, 4> widths{};
    if (shape == InspectorActionRowShape::Full || count == 1u) {
        widths[0] = boundedWidth;
    } else if (shape == InspectorActionRowShape::PresetSwap && count == 2u) {
        const float swapWidth = std::min(Scale(34.0f, uiScale), std::max(0.0f, boundedWidth - gap));
        widths[0] = std::max(0.0f, boundedWidth - swapWidth - gap);
        widths[1] = swapWidth;
    } else if (shape == InspectorActionRowShape::CropDimensions && count == 3u) {
        const float lockWidth = std::min(Scale(28.0f, uiScale),
            std::max(0.0f, boundedWidth - 2.0f * gap) * 0.25f);
        const float editWidth = std::max(0.0f, (boundedWidth - lockWidth - 2.0f * gap) * 0.5f);
        widths[0] = editWidth;
        widths[1] = lockWidth;
        widths[2] = std::max(0.0f, boundedWidth - editWidth - lockWidth - 2.0f * gap);
    } else {
        const float available = std::max(0.0f,
            boundedWidth - gap * static_cast<float>(count - 1u));
        const float width = available / static_cast<float>(count);
        for (std::size_t i = 0; i < count; ++i) widths[i] = width;
    }

    float x = innerLeft;
    for (std::size_t i = 0; i < count; ++i) {
        const float right = i + 1u == count ? innerLeft + boundedWidth : x + widths[i];
        const ToolbarRectF bounds{x, y, std::max(x, right), y + rowHeight};
        const bool visible = bounds.right > bounds.left && visibleRow;
        layout.actions.push_back(EditorInspectorActionLayout{
            cardId, ids[i], bounds, visible});
        x = right + (i + 1u < count ? gap : 0.0f);
    }
}

}  // namespace

EditorInspectorLayout BuildEditorInspectorLayout(const EditorInspectorLayoutInput& input) {
    EditorInspectorLayout layout;
    const float uiScale = std::max(kMinimumUiScale, FiniteOr(input.uiScale, 1.0f));
    const float margin = Scale(NonNegative(input.contentMarginDip), uiScale);

    const auto& rawViewport = input.shell.inspectorViewport;
    const float rawLeft = FiniteOr(rawViewport.left, 0.0f);
    const float rawTop = FiniteOr(rawViewport.top, 0.0f);
    const float rawRight = FiniteOr(rawViewport.right, rawLeft);
    const float rawBottom = FiniteOr(rawViewport.bottom, rawTop);
    const float viewportLeft = std::min(rawLeft, rawRight);
    const float viewportTop = std::min(rawTop, rawBottom);
    const float viewportRight = std::max(rawLeft, rawRight);
    const float viewportBottom = std::max(rawTop, rawBottom);
    layout.viewport = ToolbarRectF{viewportLeft, viewportTop, viewportRight, viewportBottom};

    const auto horizontal = InsetRange(viewportLeft, viewportRight, margin);
    const auto vertical = InsetRange(viewportTop, viewportBottom, margin);
    const float availableContentHeightDip = std::max(0.0f, vertical.second - vertical.first) / uiScale;
    const InspectorVerticalMetrics metrics = ResolveInspectorVerticalMetrics(
        input.tool, input.rowHeightDip, availableContentHeightDip);
    const float rowHeight = Scale(metrics.rowHeightDip, uiScale);
    const float trailingRowHeight = Scale(metrics.trailingRowHeightDip, uiScale);
    const float rowGap = Scale(metrics.rowGapDip, uiScale);
    const float cardPadding = Scale(metrics.cardPaddingDip, uiScale);
    const float headerHeight = Scale(metrics.headerHeightDip, uiScale);
    const float headerGap = Scale(metrics.headerGapDip, uiScale);
    const float cardGap = Scale(metrics.cardGapDip, uiScale);
    const float contentTopInset = Scale(metrics.contentTopInsetDip, uiScale);
    const float valueVerticalInset = Scale(metrics.valueVerticalInsetDip, uiScale);
    // Always reserve the 20-DIP right scrollbar slot from initial layout so
    // cards stay anchored at [viewportLeft + 14, viewportRight - 20] and never
    // reflow horizontally when a scrollbar appears in [right - 16, right - 4].
    const float contentRight = std::max(
        horizontal.first, viewportRight - Scale(kInspectorScrollbarReserveDip, uiScale));
    const float contentWidth = std::max(0.0f, contentRight - horizontal.first);
    const float horizontalPadding = std::min(Scale(8.0f, uiScale), contentWidth * 0.5f);
    const float innerLeft = horizontal.first + horizontalPadding;
    const float innerRight = std::max(innerLeft, contentRight - horizontalPadding);
    const float innerWidth = innerRight - innerLeft;
    const float innerWidthDip = innerWidth / uiScale;

    const bool eraser = input.annotationEraserActive && !input.annotationMoveMode;
    const auto& cards = InspectorCardDefinitions(
        input.tool, input.cropTransformMode, input.cropTransformSingleMode,
        input.cropTransformResizeNeedsFitChoice,
        input.cropTransformResizeContain, eraser,
        (viewportBottom - viewportTop) / uiScale < 520.0f);
    const std::size_t cardCount = cards.size();
    const std::size_t cardStart = 0u;
    const auto& trailingRows = InspectorTrailingRows(input.tool);
    layout.contentHeightDip = InspectorContentHeightDip(
        cards, cardStart, cardCount, trailingRows, input, metrics, innerWidthDip);

    std::size_t parameterCount = 0u;
    std::size_t actionCount = 0u;
    for (std::size_t cardIndex = cardStart; cardIndex < cardCount; ++cardIndex) {
        const auto& card = cards[cardIndex];
        for (const auto& row : card.rows) {
            if (row.parameter == EditorParameterKind::None) actionCount += row.actionCount;
            else ++parameterCount;
        }
    }
    for (const auto& row : trailingRows) actionCount += row.actionCount;
    layout.cards.reserve(cards.size());
    layout.parameters.reserve(parameterCount);
    layout.actions.reserve(actionCount);

    const float contentHeight = Scale(NonNegative(layout.contentHeightDip), uiScale);
    const float contentViewportHeight = std::max(0.0f, vertical.second - vertical.first);
    layout.maximumScrollOffsetPx = std::max(0.0f, contentHeight - contentViewportHeight);
    layout.scrollOffsetPx = ClampTo(NonNegative(input.scrollOffsetPx), 0.0f,
        layout.maximumScrollOffsetPx);
    layout.scrollPagePx = std::max(Scale(30.0f, uiScale),
        std::max(0.0f, viewportBottom - viewportTop - Scale(kInspectorScrollbarPageInsetDip, uiScale)));
    const float scrollbarTop = std::clamp(viewportTop + Scale(kInspectorScrollbarTopInsetDip, uiScale),
        viewportTop, viewportBottom);
    const float scrollbarBottom = std::clamp(viewportBottom - Scale(kInspectorScrollbarBottomInsetDip, uiScale),
        viewportTop, viewportBottom);
    layout.scrollbarVisible = layout.maximumScrollOffsetPx > 0.0f &&
        scrollbarBottom - scrollbarTop >= Scale(24.0f, uiScale);
    if (layout.scrollbarVisible) {
        const float scrollbarWidth = Scale(kInspectorScrollbarWidthDip, uiScale);
        const float scrollbarRight = std::min(viewportRight,
            std::max(viewportLeft, viewportRight - Scale(kInspectorScrollbarRightInsetDip, uiScale)) + scrollbarWidth);
        const float scrollbarLeft = std::max(viewportLeft,
            scrollbarRight - scrollbarWidth);
        layout.scrollbar = ToolbarRectF{scrollbarLeft, scrollbarTop, scrollbarRight, scrollbarBottom};
    }

    layout.content = ToolbarRectF{
        horizontal.first,
        vertical.first - layout.scrollOffsetPx,
        contentRight,
        std::min(vertical.first - layout.scrollOffsetPx + contentHeight, vertical.second)};

    const auto verticalClip = [&](float topInsetDip, float bottomInsetDip) {
        float top = std::clamp(viewportTop + Scale(topInsetDip, uiScale), viewportTop, viewportBottom);
        float bottom = std::clamp(viewportBottom - Scale(bottomInsetDip, uiScale), viewportTop, viewportBottom);
        if (top > bottom) top = bottom = (viewportTop + viewportBottom) * 0.5f;
        return ToolbarRectF{viewportLeft, top, viewportRight, bottom};
    };
    layout.clip = verticalClip(kInspectorScrollbarTopInsetDip, 2.0f);
    layout.controlClip = verticalClip(kInspectorScrollbarTopInsetDip, kInspectorScrollbarBottomInsetDip);

    const float valueWidth = std::min(Scale(kInspectorValueWidthDip, uiScale), innerWidth);
    const float valueGap = std::min(Scale(kInspectorValueGapDip, uiScale),
        std::max(0.0f, innerWidth - valueWidth));
    const float parameterLabelWidth = std::max(0.0f, innerWidth - valueWidth - valueGap);
    const float columnGap = rowGap;

    float cardTop = layout.content.top + contentTopInset;
    for (std::size_t cardIndex = cardStart; cardIndex < cardCount; ++cardIndex) {
        const auto& card = cards[cardIndex];
        const float cardHeightDip = InspectorCardHeightDip(card, input, metrics, innerWidthDip);
        const float cardHeight = Scale(cardHeightDip, uiScale);
        const float cardWidth = std::max(0.0f, layout.content.right - layout.content.left);
        const float titleInset = std::min(Scale(kInspectorHeaderTextInsetDip, uiScale), cardWidth * 0.5f);
        const float headerBottom = cardTop + cardPadding + headerHeight + headerGap;
        const float dividerY = cardTop + cardPadding + headerHeight + headerGap * 0.5f;
        layout.cards.push_back(EditorInspectorCardLayout{
            card.id,
            card.title,
            ToolbarRectF{layout.content.left, cardTop, layout.content.right, cardTop + cardHeight},
            ToolbarRectF{layout.content.left + titleInset, cardTop + cardPadding,
                std::max(layout.content.left + titleInset, layout.content.right - titleInset),
                cardTop + cardPadding + headerHeight},
            ToolbarRectF{layout.content.left, cardTop, layout.content.right, headerBottom},
            ToolbarRectF{layout.content.left + titleInset, dividerY,
                std::max(layout.content.left + titleInset, layout.content.right - titleInset),
                dividerY + Scale(1.0f, uiScale)},
            card.canReset});

        float rowY = headerBottom;
        for (const auto& row : card.rows) {
            if (row.heading) {
                const float headingHeight = Scale(kInspectorHeadingHeightDip, uiScale);
                layout.fieldLabels.push_back(EditorInspectorFieldLabelLayout{
                    card.id,
                    ToolbarRectF{innerLeft, rowY, innerRight, rowY + headingHeight},
                    row.heading,
                    FitsVertical(layout.controlClip, rowY, headingHeight),
                    true});
                rowY += headingHeight + rowGap;
                continue;
            }
            if (row.parameter != EditorParameterKind::None) {
                const auto parameterIndex = static_cast<std::size_t>(row.parameter);
                const bool sliderInline = ParameterUsesInlineSlider(
                    input.tool, card.id, row.parameter, innerWidthDip);
                const bool colorWrapped = !sliderInline && input.tool == EditTool::ColorAdjustment;
                const bool expanded = !sliderInline && !colorWrapped &&
                    parameterIndex < input.expandedParameters.size() &&
                    input.expandedParameters[parameterIndex];
                const float inlineSliderGap = Scale(kInspectorValueGapDip, uiScale);
                EditorInspectorParameterLayout parameter;
                parameter.cardId = card.id;
                parameter.kind = row.parameter;
                parameter.label = ToolbarRectF{innerLeft, rowY, innerLeft + parameterLabelWidth,
                    rowY + rowHeight};
                parameter.value = ToolbarRectF{
                    innerLeft + parameterLabelWidth + valueGap,
                    rowY + valueVerticalInset,
                    innerLeft + parameterLabelWidth + valueGap + valueWidth,
                    rowY + rowHeight - valueVerticalInset};
                parameter.visible = parameter.label.right > parameter.label.left &&
                    FitsVertical(layout.controlClip, rowY, rowHeight);
                parameter.expanded = expanded;

                if (sliderInline) {
                    const float labelWidth = std::min(
                        Scale(kInspectorInlineLabelWidthDip, uiScale),
                        std::max(0.0f, innerWidth - valueWidth - valueGap - inlineSliderGap));
                    const float valueLeft = innerRight - valueWidth;
                    const float labelRight = innerLeft + labelWidth;
                    const float sliderLeft = std::min(valueLeft, labelRight + inlineSliderGap);
                    const float sliderRight = std::max(sliderLeft, valueLeft - valueGap);
                    const float sliderControlHeight = std::min(rowHeight,
                        Scale(kInspectorInlineSliderControlHeightDip, uiScale));
                    parameter.label = ToolbarRectF{innerLeft, rowY, labelRight, rowY + rowHeight};
                    parameter.value = ToolbarRectF{
                        valueLeft,
                        rowY + valueVerticalInset,
                        innerRight,
                        rowY + rowHeight - valueVerticalInset};
                    parameter.slider = ToolbarRectF{
                        sliderLeft,
                        rowY + (rowHeight - sliderControlHeight) * 0.5f,
                        sliderRight,
                        rowY + (rowHeight + sliderControlHeight) * 0.5f};
                    parameter.sliderInline = true;
                    parameter.visible = parameter.label.right > parameter.label.left &&
                        FitsVertical(layout.controlClip, rowY, rowHeight);
                    parameter.sliderVisible = parameter.visible &&
                        parameter.slider.right > parameter.slider.left;
                    rowY += rowHeight + rowGap;
                } else if (colorWrapped) {
                    const float sliderY = rowY + rowHeight + rowGap;
                    const float sliderHeight = Scale(kColorInspectorWrappedSliderHeightDip, uiScale);
                    // Geometry only: the same native trackbar remains usable.
                    // No extra range labels, collapse button or persisted state.
                    parameter.slider = ToolbarRectF{innerLeft, sliderY, innerRight, sliderY + sliderHeight};
                    parameter.sliderVisible = innerWidth > 0.0f &&
                        FitsVertical(layout.controlClip, sliderY, sliderHeight);
                    rowY += rowHeight + rowGap + sliderHeight + rowGap;
                } else if (expanded) {
                    const float sliderY = rowY + rowHeight + rowGap;
                    const float collapseWidth = std::min(Scale(kInspectorSliderCollapseWidthDip, uiScale), innerWidth);
                    const float sliderGap = std::min(valueGap, std::max(0.0f, innerWidth - collapseWidth));
                    const float sliderLeft = innerLeft + collapseWidth + sliderGap;
                    const float sliderWidth = std::max(0.0f, innerWidth - collapseWidth - sliderGap);
                    const float sliderControlHeight = Scale(kInspectorSliderControlHeightDip, uiScale);
                    const float labelsTop = sliderY + sliderControlHeight;
                    const float sliderGroupHeight = std::max(0.0f,
                        Scale(kInspectorSliderRowHeightDip, uiScale) - rowGap);
                    parameter.collapse = ToolbarRectF{innerLeft, sliderY,
                        innerLeft + collapseWidth, sliderY + sliderControlHeight};
                    parameter.slider = ToolbarRectF{sliderLeft, sliderY,
                        sliderLeft + sliderWidth, sliderY + sliderControlHeight};
                    const float labelWidth = std::min(Scale(kInspectorSliderLabelWidthDip, uiScale), sliderWidth);
                    parameter.minimum = ToolbarRectF{sliderLeft, labelsTop,
                        sliderLeft + labelWidth, labelsTop + Scale(kInspectorSliderLabelHeightDip, uiScale)};
                    parameter.maximum = ToolbarRectF{
                        std::max(sliderLeft, sliderLeft + sliderWidth - labelWidth), labelsTop,
                        sliderLeft + sliderWidth, labelsTop + Scale(kInspectorSliderLabelHeightDip, uiScale)};
                    parameter.sliderVisible = sliderWidth > 0.0f &&
                        FitsVertical(layout.controlClip, sliderY, sliderGroupHeight);
                    parameter.expandedDetailsVisible = parameter.sliderVisible;
                    rowY += rowHeight + rowGap + Scale(kInspectorSliderRowHeightDip, uiScale);
                } else {
                    rowY += rowHeight + rowGap;
                }
                layout.parameters.push_back(parameter);
            } else {
                const float actionHeight = rowHeight + (row.actionShape == InspectorActionRowShape::CanvasMarginCross
                    ? Scale(kMarginFieldExtraHeightDip, uiScale) : 0.0f);
                AppendActionSlots(layout, card.id, row.actions, row.actionCount,
                    row.fieldLabels, row.actionShape, innerLeft, innerWidth, rowY, actionHeight,
                    columnGap, uiScale, layout.controlClip);
                rowY += actionHeight + rowGap;
            }
        }
        cardTop += cardHeight + cardGap;
    }

    for (std::size_t rowIndex = 0; rowIndex < trailingRows.size(); ++rowIndex) {
        const auto& row = trailingRows[rowIndex];
        AppendActionSlots(layout, EditorCardId::None, row.actions, row.actionCount,
            row.fieldLabels, row.actionShape, innerLeft, innerWidth, cardTop, trailingRowHeight,
            columnGap, uiScale, layout.controlClip);
        cardTop += trailingRowHeight;
        if (rowIndex + 1u < trailingRows.size()) cardTop += rowGap;
    }

    // Only the shared image-parameter card owns these two read-only rows.
    const auto dimensionText = [](const RecipeDimensions& dimensions, std::uint32_t dpi) {
        (void)dpi;
        if (dimensions.width == 0u || dimensions.height == 0u) return std::wstring(L"—");
        return std::to_wstring(dimensions.width) + L" × " +
            std::to_wstring(dimensions.height);
    };
    for (auto& action : layout.actions) {
        if (action.id == EditorInspectorActionId::TransformImageOriginal) {
            action.readOnlyLabel = L"原图";
            action.readOnlyValue = dimensionText(input.transformOriginalDimensions, input.transformOriginalDpi);
        } else if (action.id == EditorInspectorActionId::TransformImageOutput) {
            action.readOnlyLabel = L"修改后";
            action.readOnlyValue = dimensionText(input.transformOutputDimensions, input.transformOutputDpi);
            action.emphasizeValue = true;
        }
    }
    return layout;
}

EditorCardId HitTestEditorCardHeader(
    const EditorInspectorLayout& layout, float x, float y) noexcept {
    if (x < layout.clip.left || x > layout.clip.right ||
        y < layout.clip.top || y > layout.clip.bottom) return EditorCardId::None;
    for (const auto& card : layout.cards) {
        if (x >= card.headerHit.left && x <= card.headerHit.right &&
            y >= card.headerHit.top && y <= card.headerHit.bottom)
            return card.id;
    }
    return EditorCardId::None;
}

}  // namespace fasticc
