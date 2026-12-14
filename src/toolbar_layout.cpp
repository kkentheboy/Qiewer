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
constexpr float kInspectorInlineDetailsRowHeightDip = kInspectorSliderLabelHeightDip + kInspectorRowGapDip;
constexpr float kInspectorInlineSliderDesiredWidthDip = 100.0f;
constexpr float kInspectorInlineSliderMinimumWidthDip = 84.0f;
constexpr float kInspectorInlineLabelMinimumWidthDip = 48.0f;

bool ParameterUsesInlineSlider(EditTool tool, EditorCardId cardId,
                             EditorParameterKind kind, float innerWidthDip) noexcept {
    if (tool != EditTool::ColorAdjustment || cardId != EditorCardId::BasicLighting ||
        kind < EditorParameterKind::Exposure || kind > EditorParameterKind::Shadows) {
        return false;
    }
    const float inlineSliderMaximum = std::max(0.0f,
        innerWidthDip - kInspectorValueWidthDip - kInspectorValueGapDip -
        kInspectorValueGapDip - kInspectorInlineLabelMinimumWidthDip);
    return inlineSliderMaximum >= kInspectorInlineSliderMinimumWidthDip;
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
        const InspectorCardDefinition modeTabsCard{
            EditorCardId::TransformModeTabs, L"功能模式", false, {
                ActionRow(Shape::ThreeColumns,
                    {Action::TransformTabCrop, Action::TransformTabFixedSize, Action::TransformTabExpand})}};
        const InspectorCardDefinition imageParametersCard{
            EditorCardId::TransformImageParameters, L"图像参数", false, {
                ActionRow(Shape::Full, {Action::TransformImageOriginal}),
                ActionRow(Shape::Full, {Action::TransformImageOutput})}};
        const InspectorCardDefinition unitDpiCard{
            EditorCardId::TransformUnitDpi, L"单位与分辨率", false, {
                LabeledActionRow(Shape::UnitDpi, {Action::TransformUnit, Action::TransformDpi}, {nullptr, L"DPI"})}};
        const InspectorCardDefinition cropCard{
            EditorCardId::CropModule, L"裁剪", true, {
                ActionRow(Shape::Full, {Action::CropAspect}),
                ActionRow(Shape::CropDimensions,
                    {Action::CropWidth, Action::CropAspectLock, Action::CropHeight}),
                ActionRow(Shape::TwoColumns,
                    {Action::CropFlipHorizontal, Action::CropFlipVertical}),
                ActionRow(Shape::TwoColumns,
                    {Action::CropCancel, Action::CropConfirm}),
                ActionRow(Shape::TwoColumns,
                    {Action::CropReset, Action::CropClearApplied})}};
        result[2] = {modeTabsCard, imageParametersCard, cropCard};
        result[3] = {
            modeTabsCard,
            imageParametersCard,
            unitDpiCard,
            {EditorCardId::CanvasTransformModule, L"缩放变换", true, {
                ActionRow(Shape::PresetSwap, {Action::TransformPreset, Action::TransformSwapOrientation}),
                ActionRow(Shape::CropDimensions,
                    {Action::TransformResizeWidth, Action::TransformResizeLock, Action::TransformResizeHeight}),
                ActionRow(Shape::Full, {Action::TransformApply})}}};
        result[4] = {
            modeTabsCard,
            imageParametersCard,
            unitDpiCard,
            {EditorCardId::CanvasTransformModule, L"缩放变换", true, {
                ActionRow(Shape::PresetSwap, {Action::TransformPreset, Action::TransformSwapOrientation}),
                ActionRow(Shape::CropDimensions,
                    {Action::TransformResizeWidth, Action::TransformResizeLock, Action::TransformResizeHeight}),
                ActionRow(Shape::TwoColumns, {Action::TransformFitContain, Action::TransformFitCover}),
                ActionRow(Shape::ThreeColumns,
                    {Action::TransformExpandBgTransparent, Action::TransformExpandBgWhite, Action::TransformExpandBgColor}),
                ActionRow(Shape::Full, {Action::TransformApply})}}};
        result[5] = {
            modeTabsCard,
            imageParametersCard,
            unitDpiCard,
            {EditorCardId::CanvasTransformModule, L"缩放变换", true, {
                ActionRow(Shape::PresetSwap, {Action::TransformPreset, Action::TransformSwapOrientation}),
                ActionRow(Shape::CropDimensions,
                    {Action::TransformResizeWidth, Action::TransformResizeLock, Action::TransformResizeHeight}),
                ActionRow(Shape::TwoColumns, {Action::TransformFitContain, Action::TransformFitCover}),
                ActionRow(Shape::Full, {Action::TransformApply})}}};
        result[6] = {
            modeTabsCard,
            imageParametersCard,
            {EditorCardId::CanvasTransformModule, L"扩展画布", true, {
                LabeledActionRow(Shape::CanvasMarginCross, {Action::TransformExpandTop}, {L"上"}),
                LabeledActionRow(Shape::CanvasMarginCross,
                    {Action::TransformExpandLeft, Action::TransformExpandRight}, {L"左", L"右"}),
                LabeledActionRow(Shape::CanvasMarginCross, {Action::TransformExpandBottom}, {L"下"}),
                LabeledActionRow(Shape::LabeledPair,
                    {Action::TransformExpandWidth, Action::TransformExpandHeight}, {L"宽", L"高"}),
                ActionRow(Shape::ThreeColumns,
                    {Action::TransformExpandBgTransparent, Action::TransformExpandBgWhite, Action::TransformExpandBgColor}),
                ActionRow(Shape::Full, {Action::TransformApply})}}};
        auto& mask = result[7];
        mask = {
            {EditorCardId::MaskSampling, L"取样设置", true, {
                ActionRow(Shape::TwoColumns, {Action::MaskGlobal, Action::MaskLocal}),
                ActionRow(Shape::TwoColumns, {Action::MaskAdd, Action::MaskSubtract})}},
            {EditorCardId::MaskRefinement, L"微调参数", true, {
                ActionRow(Shape::ParameterValuePair, {Action::MaskTolerance, Action::MaskToleranceValue}),
                ActionRow(Shape::ParameterValuePair, {Action::MaskConnectivity, Action::MaskConnectivityValue}),
                ActionRow(Shape::TwoColumns, {Action::MaskBackgroundTransparent, Action::MaskBackgroundColor})}}};
        return result;
    }();
    static const auto compactCropCards = [] {
        auto cards = definitions[2];
        std::swap(cards[1], cards[2]); // crop controls precede informational dimensions
        auto& rows = cards[1].rows;
        std::swap(rows[2], rows[3]); // confirm/cancel before secondary flip controls
        return cards;
    }();
    static const std::vector<InspectorCardDefinition> annotation = {
        {EditorCardId::AnnotationTool, L"绘制工具", false, {
            ActionRow(Shape::FourColumns, {Action::AnnotationBrush, Action::AnnotationRect,
                Action::AnnotationLasso, Action::AnnotationEraser})}},
        {EditorCardId::AnnotationObjectTools, L"对象操作", false, {
            ActionRow(Shape::Full, {Action::AnnotationMove})}},
        {EditorCardId::RedactionStyle, L"颜色 / 打码效果", false, {
            ActionRow(Shape::Full, {Action::AnnotationFill})}},
        {EditorCardId::BrushSize, L"画笔大小（px）", true, {
            ActionRow(Shape::ParameterValuePair,{Action::AnnotationBrushSize,Action::AnnotationEraserSizeValue})}}};
    static const std::vector<InspectorCardDefinition> annotationEraser = [] {
        auto result = annotation;
        result.erase(result.begin() + 2); // no fill setting in eraser mode
        result.back().title = L"橡皮擦大小（px）";
        result.back().rows = {ActionRow(Shape::ParameterValuePair,
            {Action::AnnotationBrushSize, Action::AnnotationEraserSizeValue})};
        return result;
    }();

    switch (tool) {
        case EditTool::ColorAdjustment: return definitions[0];
        case EditTool::AutoOptimize: return definitions[1];
        case EditTool::CropTransform:
            switch (cropTransformMode) {
                case CropTransformSubMode::Crop: return compactCrop ? compactCropCards : definitions[2];
                case CropTransformSubMode::FixedSize:
                    if (!cropTransformResizeNeedsFitChoice) return definitions[3];
                    return cropTransformResizeContain ? definitions[4] : definitions[5];
                case CropTransformSubMode::ExpandMargins:
                default:
                    return definitions[6];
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
    static const std::vector<InspectorRowDefinition> mask = {
        ActionRow(Shape::Full, {Action::MaskReset})};
    static const std::vector<InspectorRowDefinition> annotation = {
        ActionRow(Shape::Full, {Action::AnnotationDeleteLast})};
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
                             float innerWidthDip) noexcept {
    const float rowHeight = NonNegative(input.rowHeightDip);
    float expandedHeight = 0.0f;
    for (const auto& row : card.rows) {
        if (row.parameter == EditorParameterKind::None) {
            if (row.actionShape == InspectorActionRowShape::CanvasMarginCross) expandedHeight += kMarginFieldExtraHeightDip;
            continue;
        }
        const auto index = static_cast<std::size_t>(row.parameter);
        // Exposure is frequently followed immediately by another lighting control.
        // Reserve its details band even when collapsed so hit targets do not move.
        const bool reserveExposure = input.tool == EditTool::ColorAdjustment &&
            card.id == EditorCardId::BasicLighting && row.parameter == EditorParameterKind::Exposure;
        if (reserveExposure || (index < input.expandedParameters.size() && input.expandedParameters[index])) {
            expandedHeight += ParameterUsesInlineSlider(input.tool, card.id, row.parameter, innerWidthDip)
                ? kInspectorInlineDetailsRowHeightDip
                : kInspectorSliderRowHeightDip;
        }
    }
    const float rowCount = static_cast<float>(card.rows.size());
    return kInspectorCardPaddingDip * 2.0f + kInspectorHeaderHeightDip + kInspectorHeaderGapDip +
        rowCount * rowHeight + std::max(0.0f, rowCount - 1.0f) * kInspectorRowGapDip + expandedHeight;
}

float InspectorContentHeightDip(const std::vector<InspectorCardDefinition>& cards,
                                std::size_t cardStart, std::size_t cardCount,
                                const std::vector<InspectorRowDefinition>& trailing,
                                const EditorInspectorLayoutInput& input,
                                float innerWidthDip) noexcept {
    float height = kInspectorContentTopInsetDip;
    for (std::size_t i = cardStart; i < cardCount; ++i)
        height += InspectorCardHeightDip(cards[i], input, innerWidthDip) + kInspectorCardGapDip;
    const float rowHeight = NonNegative(input.rowHeightDip);
    for (std::size_t i = 0; i < trailing.size(); ++i) {
        height += rowHeight;
        if (i + 1u < trailing.size()) height += kInspectorRowGapDip;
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

    if (shape == InspectorActionRowShape::LabeledPair && count == 2u) {
        const float pairGap = std::min(Scale(8.0f, uiScale), boundedWidth * 0.2f);
        const float columnWidth = std::max(0.0f, (boundedWidth - pairGap) * 0.5f);
        const float labelWidth = std::min(Scale(18.0f, uiScale), std::max(0.0f, columnWidth * 0.4f));
        const float labelGap = std::min(Scale(2.0f, uiScale), std::max(0.0f, columnWidth - labelWidth));
        for (std::size_t i = 0; i < 2u; ++i) {
            const float colLeft = i == 0u ? innerLeft : innerLeft + columnWidth + pairGap;
            const float colRight = i == 0u ? innerLeft + columnWidth : innerLeft + boundedWidth;
            const ToolbarRectF labelBounds{colLeft, y, colLeft + labelWidth, y + rowHeight};
            const float fieldLeft = labelBounds.right + labelGap;
            const ToolbarRectF fieldBounds{fieldLeft, y, std::max(fieldLeft, colRight), y + rowHeight};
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
        const float width = std::min(Scale(kMarginFieldWidthDip, uiScale), boundedWidth / 3.0f);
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

    std::array<float, 4> widths{};
    if (shape == InspectorActionRowShape::Full || count == 1u) {
        widths[0] = boundedWidth;
    } else if (shape == InspectorActionRowShape::PresetSwap && count == 2u) {
        const float swapWidth = std::min(Scale(34.0f, uiScale), std::max(0.0f, boundedWidth - gap));
        widths[0] = std::max(0.0f, boundedWidth - swapWidth - gap);
        widths[1] = swapWidth;
    } else if (shape == InspectorActionRowShape::CropDimensions && count == 3u) {
        const float lockWidth = std::min(Scale(32.0f, uiScale),
            std::max(0.0f, boundedWidth - 2.0f * gap));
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
    const float rowHeightDip = NonNegative(input.rowHeightDip);
    const float rowHeight = Scale(rowHeightDip, uiScale);
    const float rowGap = Scale(kInspectorRowGapDip, uiScale);
    const float cardPadding = Scale(kInspectorCardPaddingDip, uiScale);
    const float headerHeight = Scale(kInspectorHeaderHeightDip, uiScale);
    const float headerGap = Scale(kInspectorHeaderGapDip, uiScale);
    const float cardGap = Scale(kInspectorCardGapDip, uiScale);
    const float contentTopInset = Scale(kInspectorContentTopInsetDip, uiScale);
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
        input.tool, input.cropTransformMode, input.cropTransformResizeNeedsFitChoice,
        input.cropTransformResizeContain, eraser,
        (viewportBottom - viewportTop) / uiScale < 520.0f);
    const std::size_t cardCount = input.tool == EditTool::Annotation &&
        ((!input.annotationBrushActive && !eraser) || input.annotationMoveMode)
        ? cards.size() - 1u : cards.size();
    const std::size_t cardStart = input.tool == EditTool::CropTransform && input.cropTransformSingleMode &&
        !cards.empty() && cards.front().id == EditorCardId::TransformModeTabs ? 1u : 0u;
    const auto& trailingRows = InspectorTrailingRows(input.tool);
    layout.contentHeightDip = InspectorContentHeightDip(cards, cardStart, cardCount, trailingRows, input, innerWidthDip);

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
    const float columnGap = Scale(kInspectorRowGapDip, uiScale);

    float cardTop = layout.content.top + contentTopInset;
    for (std::size_t cardIndex = cardStart; cardIndex < cardCount; ++cardIndex) {
        const auto& card = cards[cardIndex];
        const float cardHeightDip = InspectorCardHeightDip(card, input, innerWidthDip);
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
            if (row.parameter != EditorParameterKind::None) {
                const auto parameterIndex = static_cast<std::size_t>(row.parameter);
                const bool expanded = parameterIndex < input.expandedParameters.size() &&
                    input.expandedParameters[parameterIndex];
                const bool basicLightingParameter = input.tool == EditTool::ColorAdjustment &&
                    card.id == EditorCardId::BasicLighting &&
                    row.parameter >= EditorParameterKind::Exposure &&
                    row.parameter <= EditorParameterKind::Shadows;
                const float inlineSliderGap = Scale(kInspectorValueGapDip, uiScale);
                const float inlineLabelMinimum = Scale(kInspectorInlineLabelMinimumWidthDip, uiScale);
                const float inlineSliderMinimum = Scale(kInspectorInlineSliderMinimumWidthDip, uiScale);
                const float inlineSliderMaximum = std::max(0.0f,
                    innerWidth - valueWidth - valueGap - inlineSliderGap - inlineLabelMinimum);
                const bool sliderInline = basicLightingParameter &&
                    inlineSliderMaximum >= inlineSliderMinimum;
                const bool reserveExposure = basicLightingParameter &&
                    row.parameter == EditorParameterKind::Exposure;
                EditorInspectorParameterLayout parameter;
                parameter.cardId = card.id;
                parameter.kind = row.parameter;
                parameter.label = ToolbarRectF{innerLeft, rowY, innerLeft + parameterLabelWidth,
                    rowY + rowHeight};
                parameter.value = ToolbarRectF{
                    innerLeft + parameterLabelWidth + valueGap,
                    rowY + Scale(kInspectorValueVerticalInsetDip, uiScale),
                    innerLeft + parameterLabelWidth + valueGap + valueWidth,
                    rowY + rowHeight - Scale(kInspectorValueVerticalInsetDip, uiScale)};
                parameter.visible = parameter.label.right > parameter.label.left &&
                    FitsVertical(layout.controlClip, rowY, rowHeight);
                parameter.expanded = expanded;

                if (sliderInline) {
                    const float sliderWidth = std::min(
                        Scale(kInspectorInlineSliderDesiredWidthDip, uiScale), inlineSliderMaximum);
                    const float valueLeft = innerRight - valueWidth;
                    const float sliderRight = std::max(innerLeft, valueLeft - valueGap);
                    const float sliderLeft = std::max(innerLeft, sliderRight - sliderWidth);
                    const float labelRight = std::max(innerLeft, sliderLeft - inlineSliderGap);
                    const float sliderControlHeight = std::min(rowHeight,
                        Scale(kInspectorSliderControlHeightDip, uiScale));
                    parameter.label = ToolbarRectF{innerLeft, rowY, labelRight, rowY + rowHeight};
                    parameter.value = ToolbarRectF{
                        valueLeft,
                        rowY + Scale(kInspectorValueVerticalInsetDip, uiScale),
                        innerRight,
                        rowY + rowHeight - Scale(kInspectorValueVerticalInsetDip, uiScale)};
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

                    if (expanded) {
                        const float detailsY = rowY + rowHeight + rowGap;
                        const float detailsHeight = Scale(kInspectorSliderLabelHeightDip, uiScale);
                        const float labelWidth = std::min(Scale(kInspectorSliderLabelWidthDip, uiScale),
                            std::max(0.0f, (sliderRight - sliderLeft) * 0.5f));
                        const float collapseWidth = std::min(
                            Scale(kInspectorSliderCollapseWidthDip, uiScale), innerWidth);
                        parameter.collapse = ToolbarRectF{innerLeft, detailsY,
                            innerLeft + collapseWidth, detailsY + detailsHeight};
                        parameter.minimum = ToolbarRectF{sliderLeft, detailsY,
                            sliderLeft + labelWidth, detailsY + detailsHeight};
                        parameter.maximum = ToolbarRectF{
                            std::max(sliderLeft, sliderRight - labelWidth), detailsY,
                            sliderRight, detailsY + detailsHeight};
                        parameter.expandedDetailsVisible = parameter.visible &&
                            FitsVertical(layout.controlClip, detailsY, detailsHeight);
                    }
                    rowY += rowHeight + rowGap + ((expanded || reserveExposure)
                        ? Scale(kInspectorInlineDetailsRowHeightDip, uiScale) : 0.0f);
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
                    rowY += rowHeight + rowGap + (reserveExposure
                        ? Scale(kInspectorSliderRowHeightDip, uiScale) : 0.0f);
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
            row.fieldLabels, row.actionShape, innerLeft, innerWidth, cardTop, rowHeight,
            columnGap, uiScale, layout.controlClip);
        cardTop += rowHeight;
        if (rowIndex + 1u < trailingRows.size()) cardTop += rowGap;
    }

    // Only the shared image-parameter card owns these two read-only rows.
    const auto dimensionText = [](const RecipeDimensions& dimensions, std::uint32_t dpi) {
        if (dimensions.width == 0u || dimensions.height == 0u) return std::wstring(L"—");
        return std::to_wstring(dimensions.width) + L" × " +
            std::to_wstring(dimensions.height) + L" px · " + std::to_wstring(dpi) + L" DPI";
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
