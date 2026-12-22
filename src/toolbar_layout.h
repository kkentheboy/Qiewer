#pragma once

#include "edit_session.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace fasticc {

struct ToolbarRectF {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};

// Stateless, pixel-space projection shared by the Chroma track renderer and
// input hit test. Preserve the usable track first; only the label may shrink.
struct ParameterTrackSpan {
    int left = 0;
    int right = 0;
};

inline constexpr ParameterTrackSpan BuildParameterTrackSpan(int width, int preferredLabel,
    int leadingGap, int trailingGap, int minimumTrack) noexcept {
    if (width <= 0 || preferredLabel < 0 || leadingGap < 0 || trailingGap < 0 || minimumTrack <= 0 ||
        leadingGap > width || trailingGap > width - leadingGap) return {};
    const int available = width - leadingGap - trailingGap;
    if (available < minimumTrack) return {};
    const int maxLabel = available - minimumTrack;
    const int label = preferredLabel < maxLabel ? preferredLabel : maxLabel;
    return {leadingGap + label, width - trailingGap};
}

enum class ToolbarLayoutMode {
    Normal,
    Compare,
    PdfReading,
    PdfPageSelection,
    AdvancedPreview,
    Sequence,
    Chroma,
    Edit,
    // Raster's lightweight crop/auto quick surface. It deliberately does not
    // reserve the Full editor rail, inspector or bottom bar.
    QuickOverlay,
    QuickEdit,
    Ocr,
    Compression,
    Split,
    Collage,
    Redact,
    Crop,
};

struct ToolbarLayoutInput {
    ToolbarRectF client{};
    float uiScale = 1.0f;
    ToolbarLayoutMode mode = ToolbarLayoutMode::Normal;
    bool chromaParametersVisible = false;
    bool pdfUsesTwoRows = false;
    bool pbrToolbar = false;
    // Pixel offset already derived by the owner from its auto-hide animation.
    float autoHideOffset = 0.0f;
};

struct ToolbarLayout {
    ToolbarRectF basePanel{};
    ToolbarRectF visiblePanel{};
    float height = 0.0f;
};

// Pure geometry equivalent of ViewerApp's ToolbarPanelBaseRect/ToolbarPanelRect.
// The owner remains responsible for mode detection, DPI conversion and animation timing.
ToolbarLayout BuildToolbarLayout(const ToolbarLayoutInput& input) noexcept;

// Full editor shell geometry. All coordinates are device pixels after
// uiScale has been applied. The caller owns the document/session state and
// decides when the inspector/history are visible; this helper only computes
// rectangles. The rail/right side/footer abut the client edges and one another;
// safeCanvas is their central opening. It is a Fit/UI visibility rectangle,
// independent of the retained full-client image transform.
struct EditorShellLayoutInput {
    ToolbarRectF client{};
    float uiScale = 1.0f;
    bool inspectorVisible = false;
    bool historyVisible = false;
    float railWidthDip = 56.0f;
    float inspectorWidthDip = 320.0f;
    float minimumInspectorWidthDip = 286.0f;
    float bottomHeightDip = 0.0f;
    float historyHeightDip = 180.0f;
    bool historyCollapsed = false;
};

struct EditorShellLayout {
    ToolbarRectF rail{};
    ToolbarRectF inspector{};
    ToolbarRectF history{};
    ToolbarRectF historyHeader{};
    ToolbarRectF historyDivider{};
    ToolbarRectF inspectorViewport{};
    ToolbarRectF safeCanvas{};
    ToolbarRectF bottom{};
};

EditorShellLayout BuildEditorShellLayout(const EditorShellLayoutInput& input) noexcept;

// Stable identities shared by Inspector geometry, painting, hit testing and
// native control placement. Keep parameter values aligned with their existing
// native widget array indices.
enum class EditorParameterKind : unsigned char {
    None = 0,
    AutoStrength = 1,
    AutoLuminance = 2,
    AutoColor = 3,
    Exposure = 4,
    Contrast = 5,
    Highlights = 6,
    Shadows = 7,
    Temperature = 8,
    Tint = 9,
    Vibrance = 10,
    Saturation = 11,
    Hue = 12,
    HslSaturation = 13,
    Lightness = 14,
    Texture = 15,
    Clarity = 16,
    Dehaze = 17,
    Vignette = 18,
    Grain = 19,
    GrainSize = 20,
};

inline constexpr std::size_t kEditorParameterKindCount =
    static_cast<std::size_t>(EditorParameterKind::GrainSize) + 1u;

enum class EditorCardId : unsigned char {
    None = 0,
    BasicLighting = 1,
    WhiteBalance = 2,
    Saturation = 3,
    AdvancedColor = 4,
    Effects = 5,
    AutoOptimizeToggle = 6,
    AutoOptimizeParameters = 7,
    CropAspect = 8,
    CropDimensions = 9,
    MaskSampling = 10,
    MaskRefinement = 11,
    AnnotationTool = 12,
    RedactionStyle = 13,
    BrushSize = 14,
    CropFlip = 15,
    TransformUnitDpi = 16,
    CropModule = 17,
    CanvasTransformModule = 18,
    TransformModeTabs = 19,
    AnnotationObjectTools = 20,
    TransformImageParameters = 21,
};

enum class CropTransformSubMode : unsigned char {
    Crop = 0,
    FixedSize = 1,
    ExpandMargins = 2,
};

enum class EditorInspectorActionId : unsigned char {
    None = 0,
    AutoToggle = 1,
    AutoReset = 2,
    ColorInvert = 3,
    ColorReset = 4,
    CropAspect = 5,
    CropWidth = 6,
    CropAspectLock = 7,
    CropHeight = 8,
    CropReset = 9,
    CropCancel = 10,
    CropConfirm = 11,
    MaskGlobal = 12,
    MaskLocal = 13,
    MaskAdd = 14,
    MaskSubtract = 15,
    MaskTolerance = 16,
    MaskConnectivity = 17,
    MaskBackgroundTransparent = 18,
    MaskBackgroundColor = 29,
    MaskReset = 19,
    AnnotationRect = 20,
    AnnotationLasso = 21,
    AnnotationBrush = 22,
    AnnotationMove = 23,
    AnnotationFill = 24,
    AnnotationBrushSize = 25,
    AnnotationDeleteLast = 26,
    CropFlipHorizontal = 27,
    CropFlipVertical = 28,
    TransformCurrentInfo = 30,
    TransformUnit = 31,
    TransformDpi = 32,
    TransformModeResize = 33,
    TransformModeExpand = 34,
    TransformPreset = 35,
    TransformSwapOrientation = 36,
    TransformResizeWidth = 37,
    TransformResizeLock = 38,
    TransformResizeHeight = 39,
    TransformExpandWidth = 40,
    TransformExpandHeight = 41,
    TransformExpandTop = 42,
    TransformExpandBottom = 43,
    TransformExpandLeft = 44,
    TransformExpandRight = 45,
    TransformExpandBgTransparent = 46,
    TransformExpandBgColor = 47,
    TransformOutputHint = 48,
    TransformReset = 49,
    TransformApply = 50,
    TransformTabCrop = 51,
    TransformTabFixedSize = 52,
    TransformTabExpand = 53,
    TransformFitContain = 54,
    TransformFitCover = 55,
    TransformExpandBgWhite = 56,
    MaskToleranceValue = 57,
    MaskConnectivityValue = 58,
    AnnotationEraser = 59,
    AnnotationEraserSizeValue = 60,
    TransformImageOriginal = 61,
    TransformImageOutput = 62,
    CropClearApplied = 63,
};

struct EditorInspectorLayoutInput {
    EditorShellLayout shell{};
    EditTool tool = EditTool::None;
    float uiScale = 1.0f;
    // Scroll offset is in device pixels, matching ViewerApp's persisted
    // inspector offset and the shell's already-scaled viewport.
    float scrollOffsetPx = 0.0f;
    std::array<bool, kEditorParameterKindCount> expandedParameters{};
    bool annotationBrushActive = false;
    bool annotationMoveMode = false;
    bool annotationEraserActive = false;
    CropTransformSubMode cropTransformMode = CropTransformSubMode::Crop;
    bool cropTransformSingleMode = false;
    bool cropTransformResizeNeedsFitChoice = false;
    bool cropTransformResizeContain = true;
    // Immutable projection supplied by the ViewerApp, never a document owner.
    RecipeDimensions transformOriginalDimensions{};
    RecipeDimensions transformOutputDimensions{};
    std::uint32_t transformOriginalDpi = 72u;
    std::uint32_t transformOutputDpi = 72u;
    float contentMarginDip = 14.0f;
    float rowHeightDip = 34.0f;
};

struct EditorInspectorCardLayout {
    EditorCardId id = EditorCardId::None;
    const wchar_t* title = L"";
    ToolbarRectF bounds{};
    ToolbarRectF titleText{};
    // Normal headers include padding and divider gap; an inline brush-size
    // card restricts reset hit testing to its title column.
    ToolbarRectF headerHit{};
    ToolbarRectF divider{};
    bool canReset = false;
    bool inlineBrushSize = false;
};

inline ToolbarRectF EditorCardResetBounds(const EditorInspectorCardLayout& card) noexcept {
    if (!card.canReset) return {};
    auto bounds = card.titleText;
    const float width = std::max(0.0f, bounds.right - bounds.left);
    const float height = std::max(0.0f, bounds.bottom - bounds.top);
    if (card.inlineBrushSize) bounds.top += height * 0.5f;
    else bounds.left = bounds.right - std::min(width * 0.45f, height * 2.4f);
    return bounds;
}

struct EditorInspectorParameterLayout {
    EditorCardId cardId = EditorCardId::None;
    EditorParameterKind kind = EditorParameterKind::None;
    ToolbarRectF label{};
    ToolbarRectF value{};
    ToolbarRectF slider{};
    ToolbarRectF collapse{};
    ToolbarRectF minimum{};
    ToolbarRectF maximum{};
    bool visible = false;
    bool expanded = false;
    bool sliderVisible = false;
    // True when the existing native trackbar is laid out in the parameter row.
    // This is derived geometry, not persistent or Session state.
    bool sliderInline = false;
    bool expandedDetailsVisible = false;
};

struct EditorInspectorActionLayout {
    EditorCardId cardId = EditorCardId::None;
    EditorInspectorActionId id = EditorInspectorActionId::None;
    ToolbarRectF bounds{};
    bool visible = false;
    // Optional read-only text, painted in the same slot geometry as controls.
    std::wstring readOnlyLabel{};
    std::wstring readOnlyValue{};
    bool emphasizeValue = false;
};

struct EditorInspectorFieldLabelLayout {
    EditorCardId cardId = EditorCardId::None;
    ToolbarRectF bounds{};
    const wchar_t* text = L"";
    bool visible = false;
    bool sectionHeading = false;
};

struct EditorInspectorLayout {
    ToolbarRectF viewport{};
    ToolbarRectF content{};
    ToolbarRectF clip{};
    ToolbarRectF controlClip{};
    ToolbarRectF scrollbar{};
    float contentHeightDip = 0.0f;
    float maximumScrollOffsetPx = 0.0f;
    float scrollOffsetPx = 0.0f;
    float scrollPagePx = 0.0f;
    bool scrollbarVisible = false;
    std::vector<EditorInspectorCardLayout> cards;
    std::vector<EditorInspectorParameterLayout> parameters;
    // Flattened control slots in visual order. cardId is None for action rows
    // after the final card.
    std::vector<EditorInspectorActionLayout> actions;
    std::vector<EditorInspectorFieldLabelLayout> fieldLabels;
};

EditorInspectorLayout BuildEditorInspectorLayout(const EditorInspectorLayoutInput& input);
EditorCardId HitTestEditorCardHeader(
    const EditorInspectorLayout& layout, float x, float y) noexcept;

struct ToolbarButtonSpec {
    unsigned int id = 0;
    bool visible = false;
    bool enabled = true;
    bool checked = false;
};

struct ToolbarPresentationSpec {
    ToolbarLayoutMode mode = ToolbarLayoutMode::Normal;
    bool hidden = false;
    std::vector<ToolbarButtonSpec> buttons;
};

}  // namespace fasticc
