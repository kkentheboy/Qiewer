#pragma once

#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace psdtext { struct RgbRaster; }

namespace qiewer::psdedit {

// Read-only composite execution supplied by the host's existing decoder.
// Native jobs carry this callback; the PSD session still owns result currentness.
using CompositePreviewDecoder = std::function<bool(const std::wstring&, std::uint32_t,
    psdtext::RgbRaster&, std::string&, const std::function<bool()>&)>;

// Parent notifications. wParam carries the edit-session generation supplied to Open().
constexpr UINT kMessageQuickEditClosed = WM_APP + 53;
constexpr UINT kMessageQuickEditSaved = WM_APP + 54;
// lParam owns a heap std::wstring* containing a temporary flattened image path.
constexpr UINT kMessageQuickEditRenderAsImage = WM_APP + 55;
// Initial structured document + first editor preview are ready. wParam is the
// session generation; lParam is nonzero for success and zero for open failure.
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
    const std::uint8_t* hostPreviewBgra = nullptr;
    std::size_t hostPreviewBytes = 0;
    std::uint32_t hostPreviewWidth = 0;
    std::uint32_t hostPreviewHeight = 0;
    // Keep the embedded child hidden while PSD parsing + first preview are prepared.
    // The host reveals it after kMessageQuickEditReady, allowing the Viewer to keep
    // its current frame and loading feedback instead of exposing a half-built editor.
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
std::uint64_t Generation(HWND workspace) noexcept;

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

} // namespace qiewer::psdedit
