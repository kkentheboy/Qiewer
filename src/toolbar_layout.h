#pragma once

#include <vector>

namespace fasticc {

struct ToolbarRectF {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};

enum class ToolbarLayoutMode {
    Normal,
    Compare,
    PdfReading,
    PdfPageSelection,
    AdvancedPreview,
    Sequence,
    Chroma,
    Edit,
    QuickEdit,
    Ocr,
    Compression,
    Split,
    Redact,
    Crop,
    Operation,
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
