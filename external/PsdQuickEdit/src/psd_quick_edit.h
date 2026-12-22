#pragma once

#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace psdtext { struct RgbRaster; }
#if defined(QIEWER_ENABLE_TEST_HOOKS)
struct IDropTarget;
#endif

namespace qiewer::psdedit {

inline constexpr std::uint32_t kHostPreviewMaxEdge = 1536u;

// Read-only composite execution supplied by the host's existing decoder.
// Native jobs carry this callback; the PSD session still owns result currentness.
using CompositePreviewDecoder = std::function<bool(const std::wstring&, std::uint32_t,
    psdtext::RgbRaster&, std::string&, const std::function<bool()>&)>;

// Parent notifications. wParam carries the edit-session generation supplied to Open().
constexpr UINT kMessageQuickEditClosed = WM_APP + 53;
constexpr UINT kMessageQuickEditSaved = WM_APP + 54;
// lParam owns a heap std::wstring* containing a temporary flattened image path.
constexpr UINT kMessageQuickEditRenderAsImage = WM_APP + 55;
// Structured document and layer list are ready; the exact merged preview may
// still be decoding. wParam is the session generation; lParam indicates success.
constexpr UINT kMessageQuickEditReady = WM_APP + 70;

struct OpenOptions {
    HWND parent = nullptr;
    HINSTANCE instance = nullptr;
    std::wstring path;
    std::uint64_t generation = 0;
    // Exact Qiewer viewer destination rectangle at editor entry. Reusing this
    // keeps the artwork stationary while editor chrome is added on top.
    RECT hostImageRect{};
    bool hostImageRectValid = false;
    bool animateEntry = true;
    // Transient host-viewer pixels copied synchronously by Open(). They keep the
    // artwork visually stationary while the structured editor prepares its first frame.
    // Borrowed premultiplied sRGB BGRA, copied by Open for display only.
    const std::uint8_t* hostPreviewBgra = nullptr;
    std::size_t hostPreviewBytes = 0;
    std::uint32_t hostPreviewWidth = 0;
    std::uint32_t hostPreviewHeight = 0;
    // Keep the embedded child hidden until the parsed layer index is ready.
    // The host reveals it with the retained entry pixels while the exact
    // merged preview is decoded asynchronously.
    bool deferShowUntilReady = false;
    CompositePreviewDecoder compositePreviewDecoder;
};

// Creates an in-client PSD quick-edit workspace. Only one workspace is active at
// a time; Open() closes the previous one after normal dirty-state confirmation.
HWND Open(const OpenOptions& options);

// Resizes an existing workspace to the supplied parent-client rectangle.
void Resize(HWND workspace, const RECT& parentClientRect);
// Updates the exact host-viewer artwork rectangle without changing the editor
// workspace bounds. The rectangle is in parent-client/workspace coordinates.
void SetHostImageRect(HWND workspace, const RECT& imageRect);

// Requests close. Returns false when the user cancels a dirty-state prompt.
bool RequestClose(HWND workspace, bool animate = true);

// Host shutdown path: closes without showing a dirty prompt.
void ForceClose(HWND workspace);

// Final native execution shutdown. The Viewer calls this after ForceClose()
// and before shared pool/PDFium/COM teardown; it joins the existing PSD open,
// layer-thumbnail, and exact-preview workers. The process-lifetime finalizer
// calls the same idempotent API as a last-resort fallback.
void ShutdownNativeExecution() noexcept;

// Controlled GUI self-test seam. It is inert unless the controlled test
// environment is enabled; the test pauses the exact-preview producer just
// before its final currentness check, closes the workspace, then verifies that
// the stale producer never posts to the destroyed HWND.
bool SetControlledPreviewPostPause(bool enabled) noexcept;
bool ControlledPreviewPostPaused() noexcept;
bool ConsumeControlledPreviewPostAccepted() noexcept;

bool IsWorkspace(HWND hwnd) noexcept;
// Accepted close owns presentation until the retained workspace is destroyed.
bool IsClosing(HWND workspace) noexcept;
bool IsDirty(HWND workspace) noexcept;
// Presentation-only canvas zoom factor (1.0 = Fit). Never part of history.
double CanvasZoomScale(HWND workspace) noexcept;
std::uint64_t Generation(HWND workspace) noexcept;

#if defined(QIEWER_ENABLE_TEST_HOOKS)
struct ControlledCanvasMeasurement {
    RECT canvas{}, image{};
    std::uint64_t gpuDragPaints = 0;
    bool deviceContext = false;
    bool originalViewportPrepared = false;
    std::uint64_t gpuViewportGeneration = 0;
    std::uint64_t previewGeneration = 0;
    LONGLONG endDrawStart = 0;
    LONGLONG endDrawComplete = 0;
    std::uint64_t gpuScalePaints = 0;
    std::uint64_t viewportUploads = 0;
};
bool ReadControlledCanvasMeasurement(HWND workspace, ControlledCanvasMeasurement& out) noexcept;
// Controlled tests may call the registered target on its owning UI thread.
// The caller owns one reference and must Release it before closing the workspace.
IDropTarget* AcquireControlledBatchDropTarget(HWND workspace) noexcept;
bool ReadControlledBatchDropHover(HWND workspace, std::size_t& key) noexcept;
// Overrides logical workspace DPI during controlled multi-DPI layout tests.
void SetControlledWorkspaceDpiOverride(UINT dpi) noexcept;
// Exercises target and device loss on the controlled workspace's own resources.
LRESULT RunControlledDeviceRecovery(HWND workspace);
// Exercises native render export and Save Copy for an admitted text edit.
LRESULT RunControlledTextOutput(HWND workspace);

// Controlled GUI validation seam. Production callers must not invoke this
// sequence; the implementation rechecks the controlled-test environment and
// the workspace's project-local source path before touching editor state.
LRESULT RunControlledTextEditSequence(HWND workspace);

// Controlled save/close validation seam. Production callers must not invoke
// this sequence; it rechecks the controlled-test environment and only uses
// PSD/PSB copies rooted at QIEWER_CONTROLLED_GUI_TEST_ROOT.
LRESULT RunControlledSaveSequence(HWND workspace);

// Controlled positive render-export + Save Copy validation seam. It exercises
// the user-facing native commands after a production image-scale edit, so it
// also covers documents that have no editable text layer.
LRESULT RunControlledExportFeedback(HWND workspace);
#endif // QIEWER_ENABLE_TEST_HOOKS

} // namespace qiewer::psdedit
