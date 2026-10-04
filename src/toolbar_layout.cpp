#include "toolbar_layout.h"

#include <algorithm>
#include <cmath>

namespace fasticc {
namespace {

constexpr float kToolbarPanelMarginDip = 12.0f;

float Scale(float dip, float uiScale) noexcept {
    return dip * uiScale;
}

}  // namespace

ToolbarLayout BuildToolbarLayout(const ToolbarLayoutInput& input) noexcept {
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
        case ToolbarLayoutMode::Operation:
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

}  // namespace fasticc
