#include "toolbar_layout.h"
#include "editor_shell_theme.h"

#include <algorithm>
#include <cmath>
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
        case ToolbarLayoutMode::Chroma: desiredWidthDip = 720.0f; break;
        case ToolbarLayoutMode::AdvancedPreview:
            desiredWidthDip = input.pbrToolbar ? 780.0f : 700.0f;
            break;
        case ToolbarLayoutMode::Normal:
        case ToolbarLayoutMode::Compare:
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
    const bool expanded = sequenceActive || input.chromaParametersVisible || input.pdfUsesTwoRows;
    const float height = std::floor(Scale(expanded ? 82.0f : 44.0f, uiScale));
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

    const float margin = Scale(NonNegative(input.marginDip), uiScale);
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

    if (HasArea(layout.inspector)) {
        const float inset = std::min(margin, (layout.inspectorViewport.right - layout.inspectorViewport.left) * 0.5f);
        const float contentLeft = layout.inspectorViewport.left + inset;
        const float contentRight = layout.inspectorViewport.right - inset;
        const float verticalInset = std::min(margin, (layout.inspectorViewport.bottom - layout.inspectorViewport.top) * 0.5f);
        const float contentTop = layout.inspectorViewport.top + verticalInset;
        const float contentBottom = layout.inspectorViewport.bottom - verticalInset;
        const float contentViewportHeight = std::max(0.0f, contentBottom - contentTop);
        const float contentHeight = Scale(NonNegative(input.inspectorContentHeightDip), uiScale);
        const float maxScroll = std::max(0.0f, contentHeight - contentViewportHeight);
        const float scroll = ClampTo(
            NonNegative(input.inspectorScrollOffset), 0.0f, maxScroll);
        if (contentRight > contentLeft && contentHeight > 0.0f) {
            const float contentOrigin = contentTop - scroll;
            layout.inspectorContent = ToolbarRectF{
                contentLeft, contentOrigin, contentRight, std::min(contentOrigin + contentHeight, contentBottom)};
        } else {
            layout.inspectorContent = EmptyRect(contentLeft, contentTop);
        }
    } else {
        layout.inspectorContent = EmptyRect(layout.inspectorViewport.left, layout.inspectorViewport.top);
    }

    return layout;
}

}  // namespace fasticc
