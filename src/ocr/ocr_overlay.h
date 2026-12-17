#pragma once

#include <windows.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fasticc::ocr {

class OcrOverlay final {
public:
    // Posted to the owner only after CF_UNICODETEXT is successfully committed.
    static constexpr UINT kMessageCopySucceeded = WM_APP + 768;
    // Close and Escape are routed through the owner so an in-flight OCR request
    // is cancelled before the split workspace is dismissed.
    static constexpr UINT kMessageCloseRequested = WM_APP + 769;
    // Page sync message posted to owner when right-side document view scrolls to a new page
    // or a search result on another page is selected.
    static constexpr UINT kMessageSyncPage = WM_APP + 770;

    OcrOverlay() = default;
    ~OcrOverlay();

    OcrOverlay(const OcrOverlay&) = delete;
    OcrOverlay& operator=(const OcrOverlay&) = delete;

    bool Show(HWND owner, HINSTANCE instance, const std::wstring& text,
        const RECT& ownerClientRect, const std::wstring& title = L"OCR 识别结果");
    bool ShowDocument(HWND owner, HINSTANCE instance,
        const std::vector<std::wstring>& pages, const RECT& ownerClientRect,
        std::size_t initialPage = 0u, const std::wstring& title = L"PDF 文本处理");
    bool IsDocumentMode() const noexcept { return documentMode_; }
    bool UsesSplitWorkspace() const noexcept { return splitWorkspace_; }
    void FocusDocumentPage(std::size_t pageIndex, bool takeFocus = true);
    bool BeginWorkspace(HWND owner, HINSTANCE instance, const RECT& ownerClientRect,
        const std::wstring& status = L"正在识别文字…",
        const std::wstring& title = L"OCR 识别结果");
    void UpdateStatus(const std::wstring& status);
    bool ShowResult(const std::wstring& text);
    void Close();
    void UpdatePosition(const RECT& ownerClientRect);
    bool IsVisible() const noexcept {
        return popup_ && IsWindow(popup_);
    }

private:
    static constexpr UINT_PTR kSearchDebounceTimerId = 9101;

    static LRESULT CALLBACK PopupWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK EditWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK SearchEditWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static bool RegisterPopupClass(HINSTANCE instance);
    void LayoutChildren();
    void RefreshFonts(UINT dpi);
    void UpdateCornerArtwork();
    void ClearCornerArtwork() noexcept;
    bool PaintCardBody(HDC dc, const RECT& dirty, HBRUSH fill, int stroke);
    bool IsArtworkTransparent(POINT point) const noexcept;
    void LayoutDocumentChildren();
    void BuildDocumentText();
    bool BuildDocumentSearchResults();
    void JumpToDocumentSearchResult(std::size_t index, bool takeFocus = false);
    void UpdateScrollbarMetrics();
    void ScrollByLines(int lines);
    void ScrollThumbTo(int thumbTop);
    void InvalidateScrollbar();
    bool CopyAllToClipboard();
    bool FindAndHighlightText();
    void ClearSearch();
    void RequestClose();
    void CheckAndUpdateSynchronizedPage();
    void DrawSearchResultItem(DRAWITEMSTRUCT* di);

    HWND owner_ = nullptr;
    HWND popup_ = nullptr;
    std::array<HWND, 4> cornerWindows_{};
    std::array<std::vector<std::uint32_t>, 4> cornerBody_{};
    RECT cornerCard_{};
    POINT cornerScreenOrigin_{};
    UINT cornerDpi_ = 0;
    int cornerExtent_ = 0;
    HWND edit_ = nullptr;
    HWND secondEdit_ = nullptr;
    HWND searchEdit_ = nullptr;
    HWND documentResultsList_ = nullptr;
    HINSTANCE instance_ = nullptr;
    WNDPROC previousEditProc_ = nullptr;
    WNDPROC previousSearchEditProc_ = nullptr;
    RECT ownerClientRect_{};
    RECT cardRect_{};
    RECT copyButtonRect_{};
    RECT searchInputRect_{};
    RECT searchClearRect_{};
    RECT searchButtonRect_{};
    RECT closeButtonRect_{};
    RECT scrollbarTrackRect_{};
    RECT scrollbarThumbRect_{};
    std::wstring text_;
    std::vector<std::wstring> documentPages_;
    std::vector<std::size_t> documentPageOffsets_;
    std::vector<std::size_t> documentPageContentOffsets_;
    struct DocumentSearchHit {
        std::size_t pageIndex = 0u;
        std::size_t textOffset = 0u;
        std::size_t length = 0u;
        std::wstring prefix;
        std::wstring match;
        std::wstring suffix;
    };
    std::vector<DocumentSearchHit> documentSearchHits_;
    bool documentMode_ = false;
    bool splitWorkspace_ = false;
    bool documentSearchActive_ = false;
    std::wstring resultTitle_ = L"OCR 识别结果";
    UINT fontDpi_ = 0u;
    HFONT textFont_ = nullptr;
    HFONT buttonFont_ = nullptr;
    HFONT boldFont_ = nullptr;
    HFONT tagFont_ = nullptr;
    HBRUSH backgroundBrush_ = nullptr;
    bool copyButtonHovered_ = false;
    bool copyButtonPressed_ = false;
    bool searchButtonHovered_ = false;
    bool searchButtonPressed_ = false;
    bool searchClearHovered_ = false;
    bool searchClearPressed_ = false;
    bool closeButtonHovered_ = false;
    bool closeButtonPressed_ = false;
    bool scrollbarHovered_ = false;
    bool scrollbarDragging_ = false;
    int scrollbarDragOffsetY_ = 0;
    bool contentOverflow_ = false;
    int columnCount_ = 1;
    bool pending_ = false;
    bool searchNoMatch_ = false;
    std::size_t currentSynchronizedPage_ = static_cast<std::size_t>(-1);
    bool internalScrollUpdating_ = false;
};

}  // namespace fasticc::ocr
