#pragma once

#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace qiewer::aiedit {

// Parent notifications. wParam carries the session generation supplied to Open().
constexpr UINT kMessageAiEditClosed = WM_APP + 57;
// lParam owns a heap PhotoshopSendRequest*. The host must delete it.
constexpr UINT kMessageAiSendToPhotoshop = WM_APP + 58;

struct PhotoshopSendRequest {
    std::uint64_t generation = 0;
    std::wstring sourcePath;
    std::wstring tempDirectory;
    std::vector<std::wstring> paths;
};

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
};

// Creates the in-client AI element workspace. The source .ai is immutable:
// visibility/adjustments live only in this session until explicitly exported.
HWND Open(const OpenOptions& options);
void Resize(HWND workspace, const RECT& parentClientRect);
// Updates the exact host-viewer artwork rectangle without changing the editor
// workspace bounds. The rectangle is in parent-client/workspace coordinates.
void SetHostImageRect(HWND workspace, const RECT& imageRect);
bool RequestClose(HWND workspace, bool animate = true);
void ForceClose(HWND workspace);

// Final native execution shutdown. The Viewer calls this after ForceClose()
// for all AI workspaces and before shared worker/PDFium/COM teardown; it joins
// tracked native producers, then closes/drains their export transports.
void ShutdownNativeExecution() noexcept;

bool IsWorkspace(HWND hwnd) noexcept;
std::uint64_t Generation(HWND workspace) noexcept;

} // namespace qiewer::aiedit
