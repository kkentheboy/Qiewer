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
    // Raster's lightweight crop/auto quick surface. It deliberately does not
    // reserve the Full editor rail, inspector or bottom bar.
    QuickOverlay,
    QuickEdit,
    Ocr,
    Compression,
    Split,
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
    float inspectorScrollOffset = 0.0f;
    float inspectorContentHeightDip = 0.0f;
    float railWidthDip = 56.0f;
    float inspectorWidthDip = 320.0f;
    float minimumInspectorWidthDip = 286.0f;
    float bottomHeightDip = 0.0f;
    float historyHeightDip = 180.0f;
    bool historyCollapsed = false;
    // Internal inspector content padding; docked surfaces have no outer gap.
    float marginDip = 14.0f;
};

struct EditorShellLayout {
    ToolbarRectF rail{};
    ToolbarRectF inspector{};
    ToolbarRectF history{};
    ToolbarRectF historyHeader{};
    ToolbarRectF historyDivider{};
    ToolbarRectF inspectorViewport{};
    ToolbarRectF safeCanvas{};
    // The full scrollable inspector content origin. Its top may be above the
    // inspector viewport while scrolled; horizontal bounds and the trailing
    // edge remain clipped to the inspector content viewport.
    ToolbarRectF inspectorContent{};
    ToolbarRectF bottom{};
};

EditorShellLayout BuildEditorShellLayout(const EditorShellLayoutInput& input) noexcept;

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
