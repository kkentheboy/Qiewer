#include "ocr_overlay.h"
#include "tencent_ocr_client.h"
#include "../editor_shell_theme.h"
#include <windowsx.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <vector>

namespace fasticc::ocr {
namespace {

constexpr wchar_t kPopupClassName[] = L"QiewerOcrOverlay";
constexpr BYTE kPopupOpacity = 242;
constexpr COLORREF kPopupTransparentColor = RGB(1, 2, 3);
constexpr COLORREF kCardColor = qiewer::editorshell::kSurfaceCard;
constexpr COLORREF kTextColor = qiewer::editorshell::kTextPrimary;
constexpr COLORREF kCardBorderColor = qiewer::editorshell::kDividerColor;
constexpr COLORREF kScrollbarTrackColor = RGB(229, 232, 236);
constexpr COLORREF kScrollbarThumbColor = RGB(151, 158, 167);
constexpr COLORREF kScrollbarThumbHoverColor = RGB(119, 127, 137);

BITMAPINFO CornerBitmapInfo(int extent) noexcept {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = extent;
    info.bmiHeader.biHeight = -extent;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    return info;
}

RECT CornerRect(const RECT& card, int extent, std::size_t corner) noexcept {
    const LONG x = corner & 1u ? card.right - extent : card.left;
    const LONG y = corner & 2u ? card.bottom - extent : card.top;
    return {x, y, x + extent, y + extent};
}

constexpr std::uint32_t CornerPixel(COLORREF color) noexcept {
    return ((color & 0xffu) << 16) | (color & 0xff00u) | ((color >> 16) & 0xffu);
}

constexpr int kCornerSamples = 4;
constexpr int kCornerSampleArea = kCornerSamples * kCornerSamples;

void PaintCornerPixels(int extent, float radius, float stroke, std::size_t corner,
    std::uint32_t* body, std::uint32_t* fringe) noexcept {
    const float innerRadius = std::max(0.0f, radius - stroke);
    const auto color = [](int inside, int fill) {
        const auto channel = [inside, fill](int shift) {
            const auto fillValue = (CornerPixel(kCardColor) >> shift) & 0xffu;
            const auto borderValue = (CornerPixel(kCardBorderColor) >> shift) & 0xffu;
            return (fill * fillValue + (inside - fill) * borderValue + kCornerSampleArea / 2) / kCornerSampleArea;
        };
        return (channel(16) << 16) | (channel(8) << 8) | channel(0);
    };
    for (int row = 0; row < extent; ++row) {
        const int y = corner & 2u ? extent - 1 - row : row;
        for (int column = 0; column < extent; ++column) {
            const int x = corner & 1u ? extent - 1 - column : column;
            int inside = 0;
            int fill = 0;
            for (int sy = 0; sy < kCornerSamples; ++sy) {
                for (int sx = 0; sx < kCornerSamples; ++sx) {
                    const float dx = radius - (x + (sx + 0.5f) / kCornerSamples);
                    const float dy = radius - (y + (sy + 0.5f) / kCornerSamples);
                    const float distance = dx * dx + dy * dy;
                    inside += distance <= radius * radius;
                    fill += distance <= innerRadius * innerRadius;
                }
            }
            const auto index = static_cast<std::size_t>(row) * extent + column;
            const auto rgb = color(inside, fill);
            // The native body uses the key at partially covered pixels.
            // The layered fringe supplies their premultiplied color.
            body[index] = inside == kCornerSampleArea ? rgb : CornerPixel(kPopupTransparentColor);
            const auto alpha = static_cast<std::uint32_t>((inside * 255 + kCornerSampleArea / 2) / kCornerSampleArea);
            fringe[index] = inside == kCornerSampleArea ? 0u : (alpha << 24) | rgb;
        }
    }
}

std::wstring LowercaseCopy(std::wstring text) {
    std::transform(text.begin(), text.end(), text.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return text;
}

std::wstring CleanSearchSnippet(std::wstring text) {
    bool previousSpace = false;
    std::wstring cleaned;
    cleaned.reserve(text.size());
    for (wchar_t ch : text) {
        const bool isSpace = std::iswspace(ch) != 0;
        if (isSpace) {
            if (!previousSpace) cleaned.push_back(L' ');
        } else {
            cleaned.push_back(ch);
        }
        previousSpace = isSpace;
    }
    while (!cleaned.empty() && cleaned.front() == L' ') cleaned.erase(cleaned.begin());
    while (!cleaned.empty() && cleaned.back() == L' ') cleaned.pop_back();
    return cleaned;
}

int MeasureWrappedTextHeight(HDC dc, HFONT font, const std::wstring& text, int width) {
    if (!dc || !font || width <= 0) return INT_MAX;
    HGDIOBJ oldFont = SelectObject(dc, font);
    RECT measured{0, 0, width, 0};
    DrawTextW(dc, text.c_str(), static_cast<int>(std::min<std::size_t>(text.size(), INT_MAX)),
        &measured, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
    if (oldFont) SelectObject(dc, oldFont);
    return std::max(0, static_cast<int>(measured.bottom - measured.top));
}

std::vector<std::wstring> SplitOcrLines(const std::wstring& text) {
    std::vector<std::wstring> lines;
    std::size_t offset = 0u;
    while (offset <= text.size()) {
        const std::size_t end = text.find_first_of(L"\r\n", offset);
        lines.push_back(text.substr(offset,
            end == std::wstring::npos ? std::wstring::npos : end - offset));
        if (end == std::wstring::npos) break;
        offset = end + 1u;
        if (offset < text.size() && text[end] == L'\r' && text[offset] == L'\n') ++offset;
    }
    return lines;
}

std::wstring JoinOcrLines(
    const std::vector<std::wstring>& lines, std::size_t begin, std::size_t end) {
    std::wstring joined;
    for (std::size_t index = begin; index < end; ++index) {
        if (index != begin) joined += L"\r\n";
        joined += lines[index];
    }
    return joined;
}

bool BalanceOcrColumns(HDC dc, HFONT font, const std::wstring& text, int width,
    std::wstring& left, std::wstring& right, int& maximumHeight) {
    const std::vector<std::wstring> lines = SplitOcrLines(text);
    if (lines.size() < 2u) return false;
    int bestHeight = INT_MAX;
    std::size_t bestSplit = 1u;
    for (std::size_t split = 1u; split < lines.size(); ++split) {
        const std::wstring candidateLeft = JoinOcrLines(lines, 0u, split);
        const std::wstring candidateRight = JoinOcrLines(lines, split, lines.size());
        const int height = std::max(
            MeasureWrappedTextHeight(dc, font, candidateLeft, width),
            MeasureWrappedTextHeight(dc, font, candidateRight, width));
        if (height < bestHeight) {
            bestHeight = height;
            bestSplit = split;
        }
    }
    left = JoinOcrLines(lines, 0u, bestSplit);
    right = JoinOcrLines(lines, bestSplit, lines.size());
    maximumHeight = bestHeight;
    return true;
}

}  // namespace

OcrOverlay::~OcrOverlay() {
    Close();
}

bool OcrOverlay::RegisterPopupClass(HINSTANCE instance) {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = PopupWndProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = nullptr;
    windowClass.lpszClassName = kPopupClassName;
    if (RegisterClassExW(&windowClass) != 0) return true;
    return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

bool OcrOverlay::Show(HWND owner, HINSTANCE instance, const std::wstring& text,
    const RECT& ownerClientRect, const std::wstring& title) {
    if (!BeginWorkspace(owner, instance, ownerClientRect, L"正在准备内容…", title)) return false;
    return ShowResult(text);
}

bool OcrOverlay::ShowDocument(HWND owner, HINSTANCE instance,
    const std::vector<std::wstring>& pages, const RECT& ownerClientRect,
    std::size_t initialPage, const std::wstring& title) {
    Close();
    if (!owner || !IsWindow(owner) || pages.empty() || !RegisterPopupClass(instance)) return false;
    owner_ = owner;
    instance_ = instance;
    ownerClientRect_ = ownerClientRect;
    resultTitle_ = title.empty() ? L"PDF 文本处理" : title;
    documentMode_ = true;
    splitWorkspace_ = true;
    documentPages_ = pages;
    BuildDocumentText();
    if (!ShowResult(text_)) {
        Close();
        return false;
    }
    documentMode_ = true;
    if (searchEdit_) {
        SendMessageW(searchEdit_, 0x1501u /* EM_SETCUEBANNER */, TRUE,
            reinterpret_cast<LPARAM>(L"搜索文档文字，按 Enter 查找"));
    }
    if (edit_) {
        const LONG_PTR style = GetWindowLongPtrW(edit_, GWL_STYLE);
        SetWindowLongPtrW(edit_, GWL_STYLE, style | WS_VSCROLL | ES_AUTOVSCROLL);
        SetWindowPos(edit_, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    LayoutChildren();
    FocusDocumentPage(std::min(initialPage, pages.size() - 1u));
    return true;
}

void OcrOverlay::BuildDocumentText() {
    text_.clear();
    documentPageOffsets_.clear();
    documentPageContentOffsets_.clear();
    documentPageOffsets_.reserve(documentPages_.size());
    documentPageContentOffsets_.reserve(documentPages_.size());
    const std::size_t total = documentPages_.size();
    for (std::size_t pageIndex = 0u; pageIndex < total; ++pageIndex) {
        if (pageIndex != 0u) text_ += L"\r\n\r\n";
        documentPageOffsets_.push_back(text_.size());
        text_ += L"──────────────── 第 " + std::to_wstring(pageIndex + 1u) + L" 页 / " +
            std::to_wstring(total) + L" ────────────────\r\n\r\n";
        documentPageContentOffsets_.push_back(text_.size());
        if (documentPages_[pageIndex].empty()) {
            text_ += L"（本页没有可提取文字）\r\n";
        } else {
            text_ += documentPages_[pageIndex];
            if (!text_.empty() && text_.back() != L'\n') text_ += L"\r\n";
        }
    }
}

void OcrOverlay::FocusDocumentPage(std::size_t pageIndex, bool takeFocus) {
    if (!documentMode_ || !edit_ || pageIndex >= documentPageOffsets_.size()) return;
    internalScrollUpdating_ = true;
    currentSynchronizedPage_ = pageIndex;
    const std::size_t offset = documentPageOffsets_[pageIndex];
    const WPARAM caret = static_cast<WPARAM>(std::min<std::size_t>(offset, LONG_MAX));
    HWND previousFocus = nullptr;
    if (!takeFocus) previousFocus = GetFocus();
    if (takeFocus) SetFocus(edit_);
    SendMessageW(edit_, EM_SETSEL, caret, caret);
    SendMessageW(edit_, EM_SCROLLCARET, 0, 0);
    // Synchronizing the right-hand text view after normal PDF page navigation
    // must not steal keyboard focus from the viewer. Otherwise the first arrow
    // key changes page and the next arrow key starts moving the text caret.
    if (!takeFocus && previousFocus && previousFocus != edit_ && IsWindow(previousFocus)) {
        SetFocus(previousFocus);
    }
    internalScrollUpdating_ = false;
}

bool OcrOverlay::BeginWorkspace(HWND owner, HINSTANCE instance, const RECT& ownerClientRect,
    const std::wstring& status, const std::wstring& title) {
    Close();
    if (!owner || !IsWindow(owner) || !RegisterPopupClass(instance)) return false;
    owner_ = owner;
    instance_ = instance;
    ownerClientRect_ = ownerClientRect;
    resultTitle_ = title.empty() ? L"OCR 识别结果" : title;
    splitWorkspace_ = true;
    if (!ShowResult(status.empty() ? L"正在识别文字…" : status)) return false;
    pending_ = true;
    LayoutChildren();
    InvalidateRect(popup_, nullptr, FALSE);
    return true;
}

bool OcrOverlay::ShowResult(const std::wstring& text) {
    if (!owner_ || !IsWindow(owner_) || !instance_) return false;
    ClearCornerArtwork();
    pending_ = false;
    searchNoMatch_ = false;
    if (popup_ && IsWindow(popup_)) DestroyWindow(popup_);
    popup_ = nullptr;
    edit_ = nullptr;
    secondEdit_ = nullptr;
    searchEdit_ = nullptr;
    documentResultsList_ = nullptr;
    previousEditProc_ = nullptr;
    previousSearchEditProc_ = nullptr;
    if (textFont_) { DeleteObject(textFont_); textFont_ = nullptr; }
    if (buttonFont_) { DeleteObject(buttonFont_); buttonFont_ = nullptr; }
    if (boldFont_) { DeleteObject(boldFont_); boldFont_ = nullptr; }
    if (tagFont_) { DeleteObject(tagFont_); tagFont_ = nullptr; }
    if (backgroundBrush_) { DeleteObject(backgroundBrush_); backgroundBrush_ = nullptr; }
    text_ = NormalizeOcrLineBreaks(text);
    popup_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        kPopupClassName,
        resultTitle_.c_str(),
        WS_POPUP | WS_CLIPCHILDREN,
        0, 0, 1, 1,
        owner_, nullptr, instance_, this);
    if (!popup_) return false;
    SetLayeredWindowAttributes(
        popup_, kPopupTransparentColor, kPopupOpacity, LWA_COLORKEY | LWA_ALPHA);
    edit_ = CreateWindowExW(
        documentMode_ ? WS_EX_CLIENTEDGE : 0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT | ES_MULTILINE | ES_AUTOVSCROLL |
            ES_NOHIDESEL | ES_READONLY,
        0, 0, 1, 1, popup_, nullptr, instance_, nullptr);
    secondEdit_ = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_LEFT | ES_MULTILINE | ES_AUTOVSCROLL |
            ES_NOHIDESEL | ES_READONLY,
        0, 0, 1, 1, popup_, nullptr, instance_, nullptr);
    searchEdit_ = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT | ES_AUTOHSCROLL,
        0, 0, 1, 1, popup_, nullptr, instance_, nullptr);
    documentResultsList_ = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"LISTBOX", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT |
            LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
        0, 0, 1, 1, popup_, nullptr, instance_, nullptr);
    if (!edit_ || !secondEdit_ || !searchEdit_ || !documentResultsList_) {
        HWND failed = popup_;
        popup_ = nullptr;
        edit_ = nullptr;
        secondEdit_ = nullptr;
        searchEdit_ = nullptr;
        documentResultsList_ = nullptr;
        if (failed && IsWindow(failed)) DestroyWindow(failed);
        return false;
    }
    const UINT dpi = std::max<UINT>(96u, GetDpiForWindow(owner_));
    textFont_ = CreateFontW(-MulDiv(11, static_cast<int>(dpi), 72), 0, 0, 0,
        FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        L"Microsoft YaHei UI");
    buttonFont_ = CreateFontW(-MulDiv(10, static_cast<int>(dpi), 72), 0, 0, 0,
        FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        L"Microsoft YaHei UI");
    boldFont_ = CreateFontW(-MulDiv(10, static_cast<int>(dpi), 72), 0, 0, 0,
        FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        L"Microsoft YaHei UI");
    tagFont_ = CreateFontW(-MulDiv(9, static_cast<int>(dpi), 72), 0, 0, 0,
        FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        L"Microsoft YaHei UI");
    backgroundBrush_ = CreateSolidBrush(kCardColor);
    // A standard multiline EDIT can otherwise retain a legacy text limit and
    // silently truncate longer multi-page PDF text. Raise the limit before
    // assigning the complete document so a 50+ page native-text PDF remains
    // fully browsable and searchable.
    const WPARAM documentTextLimit = static_cast<WPARAM>(std::min<std::size_t>(
        std::max<std::size_t>(text_.size() + 1u, 64u * 1024u),
        static_cast<std::size_t>(LONG_MAX)));
    SendMessageW(edit_, EM_SETLIMITTEXT, documentTextLimit, 0);
    SetWindowTextW(edit_, text_.c_str());
    SendMessageW(edit_, WM_SETFONT,
        reinterpret_cast<WPARAM>(textFont_ ? textFont_ : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    SendMessageW(secondEdit_, WM_SETFONT,
        reinterpret_cast<WPARAM>(textFont_ ? textFont_ : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    SendMessageW(searchEdit_, WM_SETFONT,
        reinterpret_cast<WPARAM>(buttonFont_ ? buttonFont_ : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    SendMessageW(documentResultsList_, WM_SETFONT,
        reinterpret_cast<WPARAM>(textFont_ ? textFont_ : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    SendMessageW(searchEdit_, 0x1501u /* EM_SETCUEBANNER */, TRUE,
        reinterpret_cast<LPARAM>(L"搜索识别结果"));
    const int editLeftMargin = MulDiv(4, static_cast<int>(dpi), 96);
    const int editRightMargin = MulDiv(12, static_cast<int>(dpi), 96);
    SendMessageW(edit_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
        MAKELPARAM(editLeftMargin, editRightMargin));
    SendMessageW(secondEdit_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
        MAKELPARAM(editLeftMargin, editRightMargin));
    SetWindowLongPtrW(edit_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    previousEditProc_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
        edit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditWndProc)));
    SetWindowLongPtrW(secondEdit_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    SetWindowLongPtrW(secondEdit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditWndProc));
    SetWindowLongPtrW(searchEdit_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    previousSearchEditProc_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
        searchEdit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(SearchEditWndProc)));
    ShowWindow(documentResultsList_, SW_HIDE);
    LayoutChildren();
    ShowWindow(popup_, SW_SHOWNOACTIVATE);
    SetWindowPos(popup_, HWND_TOP, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateCornerArtwork();
    RedrawWindow(popup_, nullptr, nullptr,
        RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    SetForegroundWindow(popup_);
    SetFocus(edit_);
    SendMessageW(edit_, EM_SETSEL, 0, 0);
    return true;
}

void OcrOverlay::UpdateStatus(const std::wstring& status) {
    if (!popup_ || !IsWindow(popup_) || !edit_ || !IsWindow(edit_)) return;
    pending_ = true;
    text_ = status.empty() ? L"正在识别文字…" : status;
    SetWindowTextW(edit_, text_.c_str());
    SendMessageW(edit_, EM_SETSEL, 0, 0);
    LayoutChildren();
    InvalidateRect(popup_, nullptr, FALSE);
}

void OcrOverlay::Close() {
    ClearCornerArtwork();
    HWND popup = popup_;
    popup_ = nullptr;
    edit_ = nullptr;
    secondEdit_ = nullptr;
    searchEdit_ = nullptr;
    documentResultsList_ = nullptr;
    previousEditProc_ = nullptr;
    previousSearchEditProc_ = nullptr;
    owner_ = nullptr;
    if (popup && IsWindow(popup)) {
        KillTimer(popup, kSearchDebounceTimerId);
        DestroyWindow(popup);
    }
    if (textFont_) DeleteObject(textFont_);
    if (buttonFont_) DeleteObject(buttonFont_);
    if (boldFont_) DeleteObject(boldFont_);
    if (tagFont_) DeleteObject(tagFont_);
    if (backgroundBrush_) DeleteObject(backgroundBrush_);
    textFont_ = nullptr;
    buttonFont_ = nullptr;
    boldFont_ = nullptr;
    tagFont_ = nullptr;
    backgroundBrush_ = nullptr;
    text_.clear();
    documentPages_.clear();
    documentPageOffsets_.clear();
    documentPageContentOffsets_.clear();
    documentSearchHits_.clear();
    documentMode_ = false;
    splitWorkspace_ = false;
    documentSearchActive_ = false;
    copyButtonHovered_ = false;
    copyButtonPressed_ = false;
    closeButtonHovered_ = false;
    closeButtonPressed_ = false;
    scrollbarHovered_ = false;
    scrollbarDragging_ = false;
    scrollbarDragOffsetY_ = 0;
    searchButtonHovered_ = false;
    searchButtonPressed_ = false;
    searchClearHovered_ = false;
    searchClearPressed_ = false;
    searchInputRect_ = RECT{};
    searchClearRect_ = RECT{};
    scrollbarTrackRect_ = RECT{};
    scrollbarThumbRect_ = RECT{};
    contentOverflow_ = false;
    columnCount_ = 1;
    cardRect_ = RECT{};
    pending_ = false;
    currentSynchronizedPage_ = static_cast<std::size_t>(-1);
    internalScrollUpdating_ = false;
}

void OcrOverlay::RequestClose() {
    if (owner_ && IsWindow(owner_)) {
        PostMessageW(owner_, kMessageCloseRequested, 0, 0);
        return;
    }
    Close();
}

void OcrOverlay::UpdatePosition(const RECT& ownerClientRect) {
    if (!IsVisible() || !owner_ || !IsWindow(owner_)) return;
    ownerClientRect_ = ownerClientRect;
    LayoutChildren();
}

void OcrOverlay::LayoutDocumentChildren() {
    if (!owner_ || !IsWindow(owner_) || !popup_ || !IsWindow(popup_)) return;
    RECT popupClient{};
    GetClientRect(popup_, &popupClient);
    const int width = std::max(1, static_cast<int>(popupClient.right - popupClient.left));
    const int height = std::max(1, static_cast<int>(popupClient.bottom - popupClient.top));
    const UINT dpi = std::max<UINT>(96u, GetDpiForWindow(owner_));
    const auto scale = [dpi](int value) { return MulDiv(value, static_cast<int>(dpi), 96); };

    const int pad = scale(14);
    const int headerHeight = scale(44);
    const int searchHeight = scale(34);
    const int gap = scale(10);
    cardRect_ = RECT{pad, pad, std::max<LONG>(pad + 1, width - pad), std::max<LONG>(pad + 1, height - pad)};

    const int closeWidth = scale(64);
    const int closeHeight = scale(30);
    closeButtonRect_ = RECT{
        std::max<LONG>(cardRect_.left + pad, cardRect_.right - pad - closeWidth),
        cardRect_.top + scale(8),
        cardRect_.right - pad,
        cardRect_.top + scale(8) + closeHeight};
    copyButtonRect_ = RECT{};
    searchButtonRect_ = RECT{};

    const int searchTop = static_cast<int>(cardRect_.top) + headerHeight;
    searchInputRect_ = RECT{
        cardRect_.left + pad,
        searchTop,
        cardRect_.right - pad,
        searchTop + searchHeight};
    searchClearRect_ = RECT{
        std::max<LONG>(searchInputRect_.left, searchInputRect_.right - scale(30)),
        searchInputRect_.top,
        searchInputRect_.right,
        searchInputRect_.bottom};
    if (searchEdit_) {
        const int inset = scale(10);
        const int clearReserve = scale(28);
        const int editHeight = std::min(scale(20), searchHeight - scale(6));
        const int editTop = static_cast<int>(searchInputRect_.top) + (searchHeight - editHeight) / 2;
        MoveWindow(searchEdit_, static_cast<int>(searchInputRect_.left) + inset, editTop,
            std::max<int>(1, static_cast<int>(searchInputRect_.right - searchInputRect_.left) - inset * 2 - clearReserve),
            editHeight, TRUE);
        ShowWindow(searchEdit_, SW_SHOW);
    }

    const int contentTop = static_cast<int>(searchInputRect_.bottom) + gap;
    const int contentBottom = std::max<int>(contentTop + 1, static_cast<int>(cardRect_.bottom) - pad);
    const int contentWidth = std::max<int>(1, static_cast<int>(cardRect_.right - cardRect_.left) - pad * 2);
    const bool showResults = documentSearchActive_ && !documentSearchHits_.empty();
    int textLeft = static_cast<int>(cardRect_.left) + pad;
    if (showResults && documentResultsList_) {
        const int sidebarWidth = std::clamp(contentWidth * 36 / 100, scale(180), scale(320));
        MoveWindow(documentResultsList_, textLeft, contentTop, sidebarWidth,
            std::max<int>(1, contentBottom - contentTop), TRUE);
        ShowWindow(documentResultsList_, SW_SHOW);
        textLeft += sidebarWidth + gap;
    } else if (documentResultsList_) {
        ShowWindow(documentResultsList_, SW_HIDE);
    }

    if (edit_) {
        MoveWindow(edit_, textLeft, contentTop,
            std::max<int>(1, static_cast<int>(cardRect_.right) - pad - textLeft),
            std::max<int>(1, contentBottom - contentTop), TRUE);
        ShowWindow(edit_, SW_SHOW);
    }
    if (secondEdit_) ShowWindow(secondEdit_, SW_HIDE);
    scrollbarTrackRect_ = RECT{};
    scrollbarThumbRect_ = RECT{};
    contentOverflow_ = false;
    columnCount_ = 1;
    pending_ = false;
    if (popup_) InvalidateRect(popup_, nullptr, FALSE);
}

void OcrOverlay::LayoutChildren() {
    if (!owner_ || !IsWindow(owner_)) return;
    RECT client = ownerClientRect_;
    POINT origin{client.left, client.top};
    ClientToScreen(owner_, &origin);
    const int width = std::max(1, static_cast<int>(client.right - client.left));
    const int height = std::max(1, static_cast<int>(client.bottom - client.top));
    if (!popup_ || !IsWindow(popup_)) return;
    SetWindowPos(popup_, HWND_TOP, origin.x, origin.y, width, height, SWP_NOACTIVATE);
    if (documentMode_) {
        LayoutDocumentChildren();
        UpdateCornerArtwork();
        return;
    }

    const UINT dpi = std::max<UINT>(96u, GetDpiForWindow(owner_));
    const auto scale = [dpi](int value) { return MulDiv(value, static_cast<int>(dpi), 96); };
    const int viewportPadding = scale(24);
    const int availableWidth = std::max(1, width - std::min(width - 1, viewportPadding * 2));
    const int availableHeight = std::max(1, height - std::min(height - 1, viewportPadding * 2));
    const int maximumCardWidth = std::min(scale(1200), availableWidth);
    const int maximumCardHeight = std::min(scale(990), availableHeight);
    const int outerPadding = scale(24);
    const int headerHeight = scale(50);
    const int bottomPadding = scale(18);
    const int buttonHeight = std::max(1, std::min(scale(36), maximumCardHeight / 5));
    const int buttonAreaGap = scale(16);

    HDC measurementDc = GetDC(popup_);
    int longestLine = 0;
    if (measurementDc) {
        HGDIOBJ oldFont = SelectObject(measurementDc, textFont_
            ? textFont_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT)));
        std::size_t offset = 0u;
        while (offset <= text_.size()) {
            const std::size_t lineEnd = text_.find_first_of(L"\r\n", offset);
            const std::size_t count = lineEnd == std::wstring::npos
                ? text_.size() - offset : lineEnd - offset;
            SIZE measured{};
            if (count > 0u && count <= static_cast<std::size_t>(INT_MAX)) {
                GetTextExtentPoint32W(measurementDc, text_.data() + offset,
                    static_cast<int>(count), &measured);
                longestLine = std::max(longestLine, static_cast<int>(measured.cx));
            }
            if (lineEnd == std::wstring::npos) break;
            offset = lineEnd + 1u;
            if (offset < text_.size() && text_[lineEnd] == L'\r' && text_[offset] == L'\n') ++offset;
        }
        if (oldFont) SelectObject(measurementDc, oldFont);
    }
    const int minimumCardWidth = std::min(scale(text_.size() > 320u ? 620 : 560), maximumCardWidth);
    const int desiredTextWidth = std::clamp(longestLine + scale(40),
        std::max(1, minimumCardWidth - outerPadding * 2),
        std::max(1, maximumCardWidth - outerPadding * 2));
    const int cardWidth = std::clamp(desiredTextWidth + outerPadding * 2,
        minimumCardWidth, maximumCardWidth);
    const int textWidth = std::max(1, cardWidth - outerPadding * 2);

    HFONT sizingFont = CreateFontW(-MulDiv(11, static_cast<int>(dpi), 72),
        0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    int desiredTextHeight = scale(72);
    if (measurementDc && sizingFont) {
        desiredTextHeight = std::max(scale(72), MeasureWrappedTextHeight(
            measurementDc, sizingFont, text_, std::max(1, textWidth - scale(24))) + scale(8));
    }
    if (sizingFont) DeleteObject(sizingFont);
    const int fixedHeight = headerHeight + buttonAreaGap + buttonHeight + bottomPadding;
    const int minimumCardHeight = std::min(scale(210), maximumCardHeight);
    const int cardHeight = std::clamp(fixedHeight + desiredTextHeight,
        minimumCardHeight, maximumCardHeight);
    const int cardLeft = (width - cardWidth) / 2;
    const int cardTop = (height - cardHeight) / 2;
    cardRect_ = RECT{cardLeft, cardTop, cardLeft + cardWidth, cardTop + cardHeight};

    const int topPadding = cardTop + headerHeight;
    const int buttonGap = std::min(scale(8), std::max(0, cardWidth / 10));
    const int availableButtonsWidth = std::max(2, cardWidth - outerPadding * 2 - buttonGap);
    // Copy/search/close used to be 118 DIP wide. Keep action buttons at 80%
    // of that footprint and spend the recovered width on the actual query box.
    const int buttonWidth = std::max(1, std::min(scale(94), availableButtonsWidth / 3));
    const int editBottom = std::max(topPadding + 1,
        static_cast<int>(cardRect_.bottom) - bottomPadding - buttonHeight - buttonAreaGap);
    const int editHeight = std::max(1, editBottom - topPadding);
    const int columnGap = scale(28);
    const int minimumColumnWidth = scale(270);
    const int twoColumnTextWidth = std::min(textWidth, scale(820));
    // Keep OCR reading order stable. Long plain text scrolls in one column.
    const bool canUseTwoColumns = false && twoColumnTextWidth >= minimumColumnWidth * 2 + columnGap;

    int chosenColumns = 1;
    int chosenTextWidth = textWidth;
    int chosenMeasuredHeight = INT_MAX;
    std::wstring firstColumn = text_;
    std::wstring secondColumn;
    HFONT chosenFont = nullptr;
    for (int pointSize = 11; pointSize >= 9 && !chosenFont; --pointSize) {
        HFONT candidate = CreateFontW(-MulDiv(pointSize, static_cast<int>(dpi), 72),
            0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
        if (!candidate) continue;
        const int singleHeight = MeasureWrappedTextHeight(
            measurementDc, candidate, text_, std::max(1, textWidth - scale(24)));
        if (singleHeight <= editHeight) {
            chosenColumns = 1;
            chosenMeasuredHeight = singleHeight;
            chosenFont = candidate;
            break;
        }
        if (canUseTwoColumns) {
            const int columnWidth = (twoColumnTextWidth - columnGap) / 2;
            std::wstring left;
            std::wstring right;
            int twoColumnHeight = INT_MAX;
            if (BalanceOcrColumns(measurementDc, candidate, text_,
                    std::max(1, columnWidth - scale(24)), left, right, twoColumnHeight) &&
                twoColumnHeight <= editHeight) {
                    chosenColumns = 2;
                chosenTextWidth = twoColumnTextWidth;
                chosenMeasuredHeight = twoColumnHeight;
                firstColumn = std::move(left);
                secondColumn = std::move(right);
                chosenFont = candidate;
                break;
            }
        }
        DeleteObject(candidate);
    }
    if (!chosenFont) {
        chosenFont = CreateFontW(-MulDiv(9, static_cast<int>(dpi), 72),
            0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
        if (chosenFont) {
            chosenMeasuredHeight = MeasureWrappedTextHeight(measurementDc, chosenFont,
                text_, std::max(1, textWidth - scale(24)));
        }
    }
    if (measurementDc) ReleaseDC(popup_, measurementDc);
    if (chosenFont) {
        if (textFont_) DeleteObject(textFont_);
        textFont_ = chosenFont;
        SendMessageW(edit_, WM_SETFONT, reinterpret_cast<WPARAM>(textFont_), TRUE);
        SendMessageW(secondEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(textFont_), TRUE);
    }

    columnCount_ = chosenColumns;
    contentOverflow_ = chosenMeasuredHeight > editHeight;
    const int textX = cardLeft + (cardWidth - chosenTextWidth) / 2;
    const int scrollbarReserve = contentOverflow_ ? scale(20) : 0;
    const int effectiveTextWidth = std::max(scale(96), chosenTextWidth - scrollbarReserve);
    SetWindowTextW(edit_, firstColumn.c_str());
    // The current reading layout intentionally stays single-column so reading
    // order and text selection remain predictable. Keep secondEdit_ dormant.
    MoveWindow(edit_, textX, topPadding, effectiveTextWidth, editHeight, TRUE);
    SetWindowTextW(secondEdit_, L"");
    ShowWindow(secondEdit_, SW_HIDE);

    if (contentOverflow_) {
        const int trackWidth = std::max(scale(6), 4);
        const int trackRight = textX + chosenTextWidth - scale(4);
        scrollbarTrackRect_ = RECT{
            trackRight - trackWidth, topPadding + scale(2), trackRight, editBottom - scale(2)};
    } else {
        scrollbarTrackRect_ = RECT{};
        scrollbarThumbRect_ = RECT{};
    }
    UpdateScrollbarMetrics();

    const int buttonTop = static_cast<int>(cardRect_.bottom) - bottomPadding - buttonHeight;
    const int searchIconWidth = std::max(scale(34), buttonHeight);
    const int clearWidth = scale(28);
    const int searchFieldWidth = std::clamp(scale(210), scale(130),
        std::max(scale(130), cardWidth - outerPadding * 2 - buttonWidth * 2 -
            searchIconWidth - buttonGap * 3));
    const int searchClusterWidth = searchFieldWidth + searchIconWidth;
    const int groupWidth = pending_ ? buttonWidth :
        buttonWidth * 2 + searchClusterWidth + buttonGap * 2;
    const int groupLeft = cardLeft + (cardWidth - groupWidth) / 2;
    if (pending_) {
        copyButtonRect_ = RECT{};
        searchInputRect_ = RECT{};
        searchClearRect_ = RECT{};
        searchButtonRect_ = RECT{};
        closeButtonRect_ = RECT{groupLeft, buttonTop, groupLeft + buttonWidth,
            cardRect_.bottom - bottomPadding};
        if (searchEdit_) ShowWindow(searchEdit_, SW_HIDE);
    } else {
        copyButtonRect_ = RECT{groupLeft, buttonTop, groupLeft + buttonWidth,
            cardRect_.bottom - bottomPadding};
        const int searchLeft = groupLeft + buttonWidth + buttonGap;
        searchInputRect_ = RECT{searchLeft, buttonTop, searchLeft + searchFieldWidth,
            cardRect_.bottom - bottomPadding};
        searchClearRect_ = RECT{searchInputRect_.right - clearWidth, searchInputRect_.top,
            searchInputRect_.right, searchInputRect_.bottom};
        searchButtonRect_ = RECT{searchInputRect_.right, buttonTop,
            searchInputRect_.right + searchIconWidth, cardRect_.bottom - bottomPadding};
        closeButtonRect_ = RECT{searchButtonRect_.right + buttonGap, buttonTop,
            searchButtonRect_.right + buttonGap + buttonWidth, cardRect_.bottom - bottomPadding};
        if (searchEdit_) {
            const int inset = scale(9);
            const int searchBoxEditHeight = std::min(scale(20), buttonHeight - scale(6));
            const int editTop = searchInputRect_.top + (buttonHeight - searchBoxEditHeight) / 2;
            MoveWindow(searchEdit_, searchInputRect_.left + inset, editTop,
                std::max(1, searchFieldWidth - inset - clearWidth),
                searchBoxEditHeight, TRUE);
            ShowWindow(searchEdit_, SW_SHOWNA);
        }
    }
    UpdateCornerArtwork();
    if (popup_ && IsWindow(popup_)) InvalidateRect(popup_, nullptr, FALSE);
}

void OcrOverlay::ClearCornerArtwork() noexcept {
    for (auto& window : cornerWindows_) {
        if (window && GetWindow(window, GW_OWNER) == popup_) DestroyWindow(window);
        window = nullptr;
    }
    cornerDpi_ = 0;
    cornerExtent_ = 0;
    cornerCard_ = {};
    cornerScreenOrigin_ = {};
}

void OcrOverlay::UpdateCornerArtwork() {
    if (!popup_) return;
    if (!IsWindowVisible(popup_) || IsIconic(owner_)) {
        ClearCornerArtwork();
        return;
    }
    const UINT dpi = std::max<UINT>(96u, GetDpiForWindow(popup_));
    const int diameter = MulDiv(16, static_cast<int>(dpi), 96);
    const int extent = (diameter + 1) / 2;
    const int stroke = std::max(1, MulDiv(1, static_cast<int>(dpi), 96));
    if (extent <= 0 || cardRect_.right - cardRect_.left <= 2 * extent ||
        cardRect_.bottom - cardRect_.top <= 2 * extent) {
        if (cornerExtent_) {
            ClearCornerArtwork();
            InvalidateRect(popup_, nullptr, FALSE);
        }
        return;
    }
    POINT screenOrigin{};
    if (!ClientToScreen(popup_, &screenOrigin)) {
        ClearCornerArtwork();
        InvalidateRect(popup_, nullptr, FALSE);
        return;
    }
    const bool refresh = cornerDpi_ != dpi;
    const bool rectChanged = !EqualRect(&cornerCard_, &cardRect_);
    if (!refresh && !rectChanged && screenOrigin.x == cornerScreenOrigin_.x &&
        screenOrigin.y == cornerScreenOrigin_.y) return;
    if (refresh) {
        ClearCornerArtwork();
        try {
            for (auto& body : cornerBody_)
                body.resize(static_cast<std::size_t>(extent) * extent);
        } catch (...) {
            return;
        }
    }

    HDC memory = refresh ? CreateCompatibleDC(nullptr) : nullptr;
    void* bits = nullptr;
    const BITMAPINFO bitmapInfo = CornerBitmapInfo(extent);
    HBITMAP bitmap = memory ? CreateDIBSection(memory, &bitmapInfo, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    HGDIOBJ oldBitmap = bitmap ? SelectObject(memory, bitmap) : nullptr;
    bool ok = !refresh || (bits && oldBitmap && oldBitmap != HGDI_ERROR);
    for (std::size_t index = 0; ok && index < cornerWindows_.size(); ++index) {
        const RECT rect = CornerRect(cardRect_, extent, index);
        POINT origin{screenOrigin.x + rect.left, screenOrigin.y + rect.top};
        if (refresh) {
            cornerWindows_[index] = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                L"STATIC", L"QiewerOcrCorner", WS_POPUP,
                origin.x, origin.y, extent, extent, popup_, nullptr, instance_, nullptr);
            if (!cornerWindows_[index]) {
                ok = false;
                break;
            }
            PaintCornerPixels(extent, diameter * 0.5f, static_cast<float>(stroke), index,
                cornerBody_[index].data(), static_cast<std::uint32_t*>(bits));
            POINT source{};
            SIZE size{extent, extent};
            BLENDFUNCTION blend{AC_SRC_OVER, 0, kPopupOpacity, AC_SRC_ALPHA};
            ok = UpdateLayeredWindow(cornerWindows_[index], nullptr, &origin, &size,
                memory, &source, 0, &blend, ULW_ALPHA) != FALSE;
        } else {
            ok = SetWindowPos(cornerWindows_[index], nullptr, origin.x, origin.y, 0, 0,
                SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER) != FALSE;
        }
    }
    if (oldBitmap && oldBitmap != HGDI_ERROR) SelectObject(memory, oldBitmap);
    if (bitmap) DeleteObject(bitmap);
    if (memory) DeleteDC(memory);
    if (!ok) {
        // Keep the original GDI card if any corner cannot be displayed.
        ClearCornerArtwork();
        InvalidateRect(popup_, nullptr, FALSE);
        return;
    }
    cornerScreenOrigin_ = screenOrigin;
    if (refresh || rectChanged) {
        cornerDpi_ = dpi;
        cornerExtent_ = extent;
        cornerCard_ = cardRect_;
        InvalidateRect(popup_, nullptr, FALSE);
    }
    if (refresh)
        for (HWND window : cornerWindows_) ShowWindow(window, SW_SHOWNOACTIVATE);
}

bool OcrOverlay::PaintCardBody(HDC dc, const RECT& dirty, HBRUSH fill, int stroke) {
    if (!cornerExtent_ || !EqualRect(&cardRect_, &cornerCard_)) return false;
    // Use the same inside border as the supersampled corners. A centred GDI
    // pen can paint one pixel outside this rectangle at fractional DPI.
    const auto dcBrush = reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    const auto previous = SetDCBrushColor(dc, kCardBorderColor);
    FillRect(dc, &cardRect_, dcBrush);
    SetDCBrushColor(dc, previous);
    RECT interior = cardRect_;
    InflateRect(&interior, -stroke, -stroke);
    FillRect(dc, &interior, fill);

    const auto info = CornerBitmapInfo(cornerExtent_);
    for (std::size_t index = 0; index < cornerWindows_.size(); ++index) {
        const auto rect = CornerRect(cardRect_, cornerExtent_, index);
        RECT overlap{};
        if (!IntersectRect(&overlap, &rect, &dirty)) continue;
        const int scanLines = StretchDIBits(dc, rect.left, rect.top, cornerExtent_, cornerExtent_,
            0, 0, cornerExtent_, cornerExtent_, cornerBody_[index].data(), &info, DIB_RGB_COLORS, SRCCOPY);
        if (scanLines == GDI_ERROR) {
            ClearCornerArtwork();
            const auto previousColor = SetDCBrushColor(dc, kPopupTransparentColor);
            FillRect(dc, &dirty, dcBrush);
            SetDCBrushColor(dc, previousColor);
            InvalidateRect(popup_, nullptr, FALSE);
            return false;
        }
    }
    return true;
}

bool OcrOverlay::IsArtworkTransparent(POINT point) const noexcept {
    if (!cornerExtent_ || !EqualRect(&cardRect_, &cornerCard_)) return false;
    if (!PtInRect(&cardRect_, point)) {
        const auto child = ChildWindowFromPointEx(popup_, point, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED);
        if (child && child != popup_) return false;
        for (const RECT* interactive : {&copyButtonRect_, &searchButtonRect_, &searchClearRect_,
                                        &closeButtonRect_, &scrollbarTrackRect_}) {
            if (PtInRect(interactive, point)) return false;
        }
        return true;
    }
    for (std::size_t index = 0; index < cornerWindows_.size(); ++index) {
        const auto rect = CornerRect(cardRect_, cornerExtent_, index);
        if (PtInRect(&rect, point)) {
            const auto offset = static_cast<std::size_t>(point.y - rect.top) * cornerExtent_ + point.x - rect.left;
            return cornerBody_[index][offset] == CornerPixel(kPopupTransparentColor);
        }
    }
    return false;
}

void OcrOverlay::InvalidateScrollbar() {
    if (!popup_ || IsRectEmpty(&scrollbarTrackRect_)) return;
    RECT dirty = scrollbarTrackRect_;
    InflateRect(&dirty, 4, 4);
    InvalidateRect(popup_, &dirty, FALSE);
}

void OcrOverlay::UpdateScrollbarMetrics() {
    if (!edit_ || !contentOverflow_ || IsRectEmpty(&scrollbarTrackRect_)) {
        scrollbarThumbRect_ = RECT{};
        return;
    }
    RECT editClient{};
    GetClientRect(edit_, &editClient);
    HDC dc = GetDC(edit_);
    int lineHeight = 1;
    if (dc) {
        HGDIOBJ oldFont = SelectObject(dc, textFont_
            ? textFont_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT)));
        TEXTMETRICW metric{};
        if (GetTextMetricsW(dc, &metric)) lineHeight = std::max(1, static_cast<int>(metric.tmHeight + metric.tmExternalLeading));
        if (oldFont) SelectObject(dc, oldFont);
        ReleaseDC(edit_, dc);
    }
    const int lineCount = std::max(1, static_cast<int>(SendMessageW(edit_, EM_GETLINECOUNT, 0, 0)));
    const int visibleLines = std::max(1, static_cast<int>(editClient.bottom - editClient.top) / lineHeight);
    const int maximumFirst = std::max(0, lineCount - visibleLines);
    const int firstVisible = std::clamp(
        static_cast<int>(SendMessageW(edit_, EM_GETFIRSTVISIBLELINE, 0, 0)), 0, maximumFirst);
    const int trackHeight = std::max(1, static_cast<int>(scrollbarTrackRect_.bottom - scrollbarTrackRect_.top));
    const UINT dpi = std::max<UINT>(96u, GetDpiForWindow(popup_));
    const int minimumThumb = MulDiv(30, static_cast<int>(dpi), 96);
    const int proportional = std::max(1,
        static_cast<int>((static_cast<long long>(trackHeight) * visibleLines) / std::max(1, lineCount)));
    const int thumbHeight = std::clamp(proportional, std::min(minimumThumb, trackHeight), trackHeight);
    const int travel = std::max(0, trackHeight - thumbHeight);
    const int trackTop = static_cast<int>(scrollbarTrackRect_.top);
    const int thumbTop = maximumFirst > 0
        ? trackTop + static_cast<int>((static_cast<long long>(travel) * firstVisible) / maximumFirst)
        : trackTop;
    scrollbarThumbRect_ = RECT{
        scrollbarTrackRect_.left, thumbTop, scrollbarTrackRect_.right, thumbTop + thumbHeight};
}

void OcrOverlay::ScrollByLines(int lines) {
    if (!edit_ || !contentOverflow_ || lines == 0) return;
    const int before = static_cast<int>(SendMessageW(edit_, EM_GETFIRSTVISIBLELINE, 0, 0));
    SendMessageW(edit_, EM_LINESCROLL, 0, lines);
    const int after = static_cast<int>(SendMessageW(edit_, EM_GETFIRSTVISIBLELINE, 0, 0));
    if (after != before) {
        UpdateScrollbarMetrics();
        InvalidateScrollbar();
    }
}

void OcrOverlay::ScrollThumbTo(int thumbTop) {
    if (!edit_ || !contentOverflow_ || IsRectEmpty(&scrollbarTrackRect_) ||
        IsRectEmpty(&scrollbarThumbRect_)) return;
    RECT editClient{};
    GetClientRect(edit_, &editClient);
    HDC dc = GetDC(edit_);
    int lineHeight = 1;
    if (dc) {
        HGDIOBJ oldFont = SelectObject(dc, textFont_
            ? textFont_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT)));
        TEXTMETRICW metric{};
        if (GetTextMetricsW(dc, &metric)) lineHeight = std::max(1, static_cast<int>(metric.tmHeight + metric.tmExternalLeading));
        if (oldFont) SelectObject(dc, oldFont);
        ReleaseDC(edit_, dc);
    }
    const int lineCount = std::max(1, static_cast<int>(SendMessageW(edit_, EM_GETLINECOUNT, 0, 0)));
    const int visibleLines = std::max(1, static_cast<int>(editClient.bottom - editClient.top) / lineHeight);
    const int maximumFirst = std::max(0, lineCount - visibleLines);
    const int thumbHeight = static_cast<int>(scrollbarThumbRect_.bottom - scrollbarThumbRect_.top);
    const int travel = std::max(0,
        static_cast<int>(scrollbarTrackRect_.bottom - scrollbarTrackRect_.top) - thumbHeight);
    const int clampedTop = std::clamp(thumbTop, static_cast<int>(scrollbarTrackRect_.top),
        static_cast<int>(scrollbarTrackRect_.top) + travel);
    const int targetFirst = travel > 0 && maximumFirst > 0
        ? static_cast<int>((static_cast<long long>(clampedTop - scrollbarTrackRect_.top) * maximumFirst + travel / 2) / travel)
        : 0;
    const int currentFirst = static_cast<int>(SendMessageW(edit_, EM_GETFIRSTVISIBLELINE, 0, 0));
    if (targetFirst != currentFirst) SendMessageW(edit_, EM_LINESCROLL, 0, targetFirst - currentFirst);
    UpdateScrollbarMetrics();
    InvalidateScrollbar();
}

bool OcrOverlay::CopyAllToClipboard() {
    if (text_.empty()) return false;
    const std::size_t bytes = (text_.size() + 1u) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory) return false;
    void* data = GlobalLock(memory);
    if (!data) { GlobalFree(memory); return false; }
    memcpy(data, text_.c_str(), bytes);
    GlobalUnlock(memory);
    if (!OpenClipboard(popup_ ? popup_ : owner_)) { GlobalFree(memory); return false; }
    EmptyClipboard();
    const bool ok = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
    CloseClipboard();
    if (!ok) {
        GlobalFree(memory);
        return false;
    }
    if (owner_ && IsWindow(owner_)) {
        PostMessageW(owner_, kMessageCopySucceeded, 0, 0);
    }
    return true;
}

bool OcrOverlay::BuildDocumentSearchResults() {
    if (!documentMode_ || !searchEdit_ || !documentResultsList_) return false;
    const int queryLength = GetWindowTextLengthW(searchEdit_);
    if (queryLength <= 0) {
        documentSearchHits_.clear();
        documentSearchActive_ = false;
        SendMessageW(documentResultsList_, LB_RESETCONTENT, 0, 0);
        LayoutChildren();
        return false;
    }
    std::wstring query(static_cast<std::size_t>(queryLength) + 1u, L'\0');
    const int copied = GetWindowTextW(searchEdit_, query.data(), queryLength + 1);
    if (copied <= 0) return false;
    query.resize(static_cast<std::size_t>(copied));
    const auto notSpace = [](wchar_t ch) { return std::iswspace(ch) == 0; };
    const auto first = std::find_if(query.begin(), query.end(), notSpace);
    const auto last = std::find_if(query.rbegin(), query.rend(), notSpace).base();
    if (first >= last) {
        documentSearchHits_.clear();
        documentSearchActive_ = false;
        SendMessageW(documentResultsList_, LB_RESETCONTENT, 0, 0);
        LayoutChildren();
        return false;
    }
    query = std::wstring(first, last);
    const std::wstring needle = LowercaseCopy(query);

    documentSearchHits_.clear();
    SendMessageW(documentResultsList_, LB_RESETCONTENT, 0, 0);
    constexpr std::size_t kMaximumResults = 500u;
    for (std::size_t pageIndex = 0u;
         pageIndex < documentPages_.size() && documentSearchHits_.size() < kMaximumResults;
         ++pageIndex) {
        const std::wstring& pageText = documentPages_[pageIndex];
        if (pageText.empty()) continue;
        const std::wstring haystack = LowercaseCopy(pageText);
        std::size_t offset = 0u;
        while (offset < haystack.size() && documentSearchHits_.size() < kMaximumResults) {
            const std::size_t found = haystack.find(needle, offset);
            if (found == std::wstring::npos) break;
            const std::size_t prefixLen = (found > 14u) ? 14u : found;
            const std::size_t snippetStart = found - prefixLen;
            const std::size_t suffixLen = std::min<std::size_t>(28u, pageText.size() - (found + query.size()));
            const std::size_t snippetEnd = found + query.size() + suffixLen;
            std::wstring prefix = CleanSearchSnippet(pageText.substr(snippetStart, prefixLen));
            std::wstring match = pageText.substr(found, query.size());
            std::wstring suffix = CleanSearchSnippet(pageText.substr(found + query.size(), suffixLen));
            if (snippetStart > 0u) prefix = L"…" + prefix;
            if (snippetEnd < pageText.size()) suffix = suffix + L"…";

            const std::size_t globalOffset = (pageIndex < documentPageContentOffsets_.size() ? documentPageContentOffsets_[pageIndex] : 0u) + found;
            documentSearchHits_.push_back(DocumentSearchHit{
                pageIndex, globalOffset, query.size(), prefix, match, suffix});

            std::wstring label = L"第 " + std::to_wstring(pageIndex + 1u) + L" 页  " + match;
            const LRESULT row = SendMessageW(documentResultsList_, LB_ADDSTRING, 0,
                reinterpret_cast<LPARAM>(label.c_str()));
            if (row != LB_ERR && row != LB_ERRSPACE) {
                SendMessageW(documentResultsList_, LB_SETITEMDATA,
                    static_cast<WPARAM>(row),
                    static_cast<LPARAM>(documentSearchHits_.size() - 1u));
            }
            offset = found + std::max<std::size_t>(1u, needle.size());
        }
    }
    documentSearchActive_ = true;
    LayoutChildren();
    if (documentSearchHits_.empty()) {
        MessageBeep(MB_ICONINFORMATION);
        return false;
    }
    SendMessageW(documentResultsList_, LB_SETCURSEL, 0, 0);
    JumpToDocumentSearchResult(0u, false /* do not steal focus from searchEdit_ */);
    return true;
}

void OcrOverlay::JumpToDocumentSearchResult(std::size_t index, bool takeFocus) {
    if (!documentMode_ || !edit_ || index >= documentSearchHits_.size()) return;
    const auto& hit = documentSearchHits_[index];
    const WPARAM begin = static_cast<WPARAM>(std::min<std::size_t>(hit.textOffset, LONG_MAX));
    const LPARAM end = static_cast<LPARAM>(std::min<std::size_t>(
        hit.textOffset + hit.length, LONG_MAX));
    HWND previousFocus = nullptr;
    if (!takeFocus) previousFocus = GetFocus();
    if (takeFocus) SetFocus(edit_);
    SendMessageW(edit_, EM_SETSEL, begin, end);
    SendMessageW(edit_, EM_SCROLLCARET, 0, 0);
    if (!takeFocus && previousFocus && previousFocus != edit_ && IsWindow(previousFocus)) {
        SetFocus(previousFocus);
    }
    if (owner_ && IsWindow(owner_)) {
        PostMessageW(owner_, kMessageSyncPage, static_cast<WPARAM>(hit.pageIndex), 0);
    }
}

bool OcrOverlay::FindAndHighlightText() {
    if (documentMode_) return BuildDocumentSearchResults();
    if (!edit_ || !searchEdit_ || text_.empty()) return false;
    const int queryLength = GetWindowTextLengthW(searchEdit_);
    if (queryLength <= 0) return false;
    std::wstring query(static_cast<std::size_t>(queryLength) + 1u, L'\0');
    const int copied = GetWindowTextW(searchEdit_, query.data(), queryLength + 1);
    if (copied <= 0) return false;
    query.resize(static_cast<std::size_t>(copied));
    const auto notSpace = [](wchar_t ch) { return std::iswspace(ch) == 0; };
    const auto first = std::find_if(query.begin(), query.end(), notSpace);
    const auto last = std::find_if(query.rbegin(), query.rend(), notSpace).base();
    if (first >= last) return false;
    query = std::wstring(first, last);

    std::wstring haystack = text_;
    std::wstring needle = query;
    std::transform(haystack.begin(), haystack.end(), haystack.begin(),
        [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    std::transform(needle.begin(), needle.end(), needle.begin(),
        [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    DWORD selectionStart = 0u;
    DWORD selectionEnd = 0u;
    SendMessageW(edit_, EM_GETSEL, reinterpret_cast<WPARAM>(&selectionStart),
        reinterpret_cast<LPARAM>(&selectionEnd));
    std::size_t found = haystack.find(needle,
        std::min<std::size_t>(selectionEnd, haystack.size()));
    if (found == std::wstring::npos) found = haystack.find(needle);
    if (found == std::wstring::npos) {
        SendMessageW(edit_, EM_SETSEL, 0, 0);
        searchNoMatch_ = true;
        SetFocus(searchEdit_);
        InvalidateRect(popup_, nullptr, FALSE);
        return false;
    }
    searchNoMatch_ = false;
    InvalidateRect(popup_, nullptr, FALSE);
    SendMessageW(edit_, EM_SETSEL, static_cast<WPARAM>(found),
        static_cast<LPARAM>(found + query.size()));
    SendMessageW(edit_, EM_SCROLLCARET, 0, 0);
    UpdateScrollbarMetrics();
    InvalidateScrollbar();
    return true;
}

void OcrOverlay::ClearSearch() {
    searchNoMatch_ = false;
    if (popup_) InvalidateRect(popup_, nullptr, FALSE);
    if (searchEdit_) {
        SetWindowTextW(searchEdit_, L"");
        SetFocus(searchEdit_);
    }
    if (documentMode_) {
        documentSearchHits_.clear();
        documentSearchActive_ = false;
        if (documentResultsList_) SendMessageW(documentResultsList_, LB_RESETCONTENT, 0, 0);
        LayoutChildren();
        return;
    }
    if (edit_) SendMessageW(edit_, EM_SETSEL, 0, 0);
}

void OcrOverlay::CheckAndUpdateSynchronizedPage() {
    if (!documentMode_ || !edit_ || internalScrollUpdating_ || documentPageOffsets_.empty()) return;
    const int firstLine = static_cast<int>(SendMessageW(edit_, EM_GETFIRSTVISIBLELINE, 0, 0));
    const int charOffset = static_cast<int>(SendMessageW(edit_, EM_LINEINDEX, firstLine, 0));
    if (charOffset < 0) return;
    std::size_t page = 0u;
    for (std::size_t i = 0u; i < documentPageOffsets_.size(); ++i) {
        if (charOffset >= static_cast<int>(documentPageOffsets_[i])) {
            page = i;
        } else {
            break;
        }
    }
    if (page != currentSynchronizedPage_) {
        currentSynchronizedPage_ = page;
        if (owner_ && IsWindow(owner_)) {
            PostMessageW(owner_, kMessageSyncPage, static_cast<WPARAM>(page), 0);
        }
    }
}

void OcrOverlay::DrawSearchResultItem(DRAWITEMSTRUCT* di) {
    if (!di || di->itemID == static_cast<UINT>(-1) || di->itemID >= documentSearchHits_.size()) return;
    const auto& hit = documentSearchHits_[di->itemID];
    HDC dc = di->hDC;
    RECT rc = di->rcItem;
    const bool selected = (di->itemState & ODS_SELECTED) != 0;
    const UINT dpi = std::max<UINT>(96u, GetDpiForWindow(popup_));
    const auto scale = [dpi](int value) { return MulDiv(value, static_cast<int>(dpi), 96); };

    // Item background
    HBRUSH bgBrush = CreateSolidBrush(selected ? RGB(232, 242, 255) : RGB(255, 255, 255));
    FillRect(dc, &rc, bgBrush);
    DeleteObject(bgBrush);

    if (selected) {
        HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(180, 210, 245));
        HGDIOBJ oldPen = SelectObject(dc, borderPen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, rc.left, rc.top, rc.right, rc.bottom);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(borderPen);
    }

    SetBkMode(dc, TRANSPARENT);

    // Page badge: e.g. "第 1 页"
    std::wstring pageBadge = L"第 " + std::to_wstring(hit.pageIndex + 1u) + L" 页";
    RECT badgeRect = rc;
    badgeRect.left += scale(6);
    badgeRect.right = badgeRect.left + scale(48);
    badgeRect.top += scale(4);
    badgeRect.bottom -= scale(4);

    HBRUSH badgeBg = CreateSolidBrush(selected ? RGB(200, 222, 250) : RGB(240, 243, 246));
    HGDIOBJ oldBrush = SelectObject(dc, badgeBg);
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, badgeRect.left, badgeRect.top, badgeRect.right, badgeRect.bottom, scale(6), scale(6));
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(badgeBg);

    HGDIOBJ oldFont = SelectObject(dc, tagFont_ ? tagFont_ : (buttonFont_ ? buttonFont_ : GetStockObject(DEFAULT_GUI_FONT)));
    SetTextColor(dc, selected ? RGB(24, 80, 160) : RGB(90, 96, 106));
    DrawTextW(dc, pageBadge.c_str(), -1, &badgeRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Text snippet area: prefix + [match] + suffix
    int curX = badgeRect.right + scale(6);
    const int textY = rc.top;
    const int textH = rc.bottom - rc.top;
    const int maxX = rc.right - scale(6);

    // Draw prefix
    SelectObject(dc, textFont_ ? textFont_ : GetStockObject(DEFAULT_GUI_FONT));
    SetTextColor(dc, RGB(90, 95, 102));
    if (!hit.prefix.empty() && curX < maxX) {
        SIZE prefSize{};
        GetTextExtentPoint32W(dc, hit.prefix.c_str(), static_cast<int>(hit.prefix.size()), &prefSize);
        RECT prefRect{curX, textY, std::min<LONG>(maxX, curX + prefSize.cx), textY + textH};
        DrawTextW(dc, hit.prefix.c_str(), -1, &prefRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        curX += prefSize.cx;
    }

    // Draw match with highlighted background and bold text
    if (!hit.match.empty() && curX < maxX) {
        SelectObject(dc, boldFont_ ? boldFont_ : (textFont_ ? textFont_ : GetStockObject(DEFAULT_GUI_FONT)));
        SIZE matchSize{};
        GetTextExtentPoint32W(dc, hit.match.c_str(), static_cast<int>(hit.match.size()), &matchSize);
        const int matchW = matchSize.cx;
        RECT hlRect{curX - scale(2), textY + (textH - matchSize.cy) / 2 - scale(1),
                    std::min<LONG>(maxX, curX + matchW + scale(2)),
                    textY + (textH + matchSize.cy) / 2 + scale(1)};
        HBRUSH hlBrush = CreateSolidBrush(RGB(255, 230, 110)); // Bright yellow highlight
        FillRect(dc, &hlRect, hlBrush);
        DeleteObject(hlBrush);

        RECT matchRect{curX, textY, std::min<LONG>(maxX, curX + matchW), textY + textH};
        SetTextColor(dc, RGB(180, 70, 0)); // Dark amber/orange bold text
        DrawTextW(dc, hit.match.c_str(), -1, &matchRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        curX += matchW + scale(2);
    }

    // Draw suffix
    if (!hit.suffix.empty() && curX < maxX) {
        SelectObject(dc, textFont_ ? textFont_ : GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, RGB(90, 95, 102));
        RECT sufRect{curX, textY, maxX, textY + textH};
        DrawTextW(dc, hit.suffix.c_str(), -1, &sufRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    if (oldFont) SelectObject(dc, oldFont);
}

LRESULT CALLBACK OcrOverlay::PopupWndProc(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* overlay = reinterpret_cast<OcrOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        overlay = static_cast<OcrOverlay*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(overlay));
    }
    if (!overlay) return DefWindowProcW(hwnd, message, wParam, lParam);
    switch (message) {
        case WM_NCHITTEST: {
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (ScreenToClient(hwnd, &point) && overlay->IsArtworkTransparent(point)) return HTTRANSPARENT;
            break;
        }
        case WM_WINDOWPOSCHANGED: {
            const auto* position = reinterpret_cast<const WINDOWPOS*>(lParam);
            if (position->flags & SWP_HIDEWINDOW) overlay->ClearCornerArtwork();
            else if (position->flags & SWP_SHOWWINDOW) overlay->UpdateCornerArtwork();
            break;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_MEASUREITEM: {
            auto* mi = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
            if (mi && mi->CtlType == ODT_LISTBOX) {
                const UINT dpi = std::max<UINT>(96u, GetDpiForWindow(hwnd));
                mi->itemHeight = MulDiv(30, static_cast<int>(dpi), 96);
                return TRUE;
            }
            break;
        }
        case WM_DRAWITEM: {
            auto* di = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (di && di->CtlType == ODT_LISTBOX) {
                overlay->DrawSearchResultItem(di);
                return TRUE;
            }
            break;
        }
        case WM_TIMER:
            if (wParam == kSearchDebounceTimerId) {
                KillTimer(hwnd, kSearchDebounceTimerId);
                overlay->FindAndHighlightText();
                return 0;
            }
            break;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(hwnd, &paint);
            const UINT paintDpi = std::max<UINT>(96u, GetDpiForWindow(hwnd));
            const auto scale = [paintDpi](int value) { return MulDiv(value, static_cast<int>(paintDpi), 96); };
            RECT rect{};
            GetClientRect(hwnd, &rect);
            HBRUSH transparentBrush = CreateSolidBrush(kPopupTransparentColor);
            if (transparentBrush) {
                FillRect(dc, &rect, transparentBrush);
                DeleteObject(transparentBrush);
            }
            HBRUSH cardBrush = overlay->backgroundBrush_
                ? overlay->backgroundBrush_ : CreateSolidBrush(kCardColor);

            const int cardStroke = std::max(1, scale(1));
            if (cardBrush && !overlay->PaintCardBody(dc, paint.rcPaint, cardBrush, cardStroke)) {
                HPEN cardPen = CreatePen(PS_SOLID, cardStroke, kCardBorderColor);
                HGDIOBJ oldBrush = SelectObject(dc, cardBrush);
                HGDIOBJ oldPen = SelectObject(dc, cardPen
                    ? static_cast<HGDIOBJ>(cardPen) : GetStockObject(NULL_PEN));
                RoundRect(dc, overlay->cardRect_.left, overlay->cardRect_.top,
                    overlay->cardRect_.right, overlay->cardRect_.bottom, scale(16), scale(16));
                if (oldPen) SelectObject(dc, oldPen);
                if (oldBrush) SelectObject(dc, oldBrush);
                if (cardPen) DeleteObject(cardPen);
            }
            if (cardBrush && cardBrush != overlay->backgroundBrush_) DeleteObject(cardBrush);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, kTextColor);
            HGDIOBJ oldHeaderFont = SelectObject(dc, overlay->buttonFont_
                ? overlay->buttonFont_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT)));
            RECT titleRect = overlay->cardRect_;
            titleRect.left += scale(24);
            titleRect.right -= scale(24);
            titleRect.top += scale(14);
            titleRect.bottom = titleRect.top + scale(24);
            DrawTextW(dc, overlay->searchNoMatch_ ? L"未找到匹配文字" : overlay->resultTitle_.c_str(), -1, &titleRect,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            if (oldHeaderFont) SelectObject(dc, oldHeaderFont);

            if (overlay->documentMode_) {
                HBRUSH searchField = CreateSolidBrush(RGB(255, 255, 255));
                HPEN searchBorder = CreatePen(PS_SOLID, std::max(1, scale(1)),
                    GetFocus() == overlay->searchEdit_
                        ? qiewer::editorshell::kToolAccent
                        : qiewer::editorshell::kControlBorder);
                HGDIOBJ oldSearchBrush = searchField ? SelectObject(dc, searchField) : nullptr;
                HGDIOBJ oldSearchPen = searchBorder ? SelectObject(dc, searchBorder) : nullptr;
                RoundRect(dc, overlay->searchInputRect_.left, overlay->searchInputRect_.top,
                    overlay->searchInputRect_.right, overlay->searchInputRect_.bottom,
                    scale(12), scale(12));
                if (oldSearchPen) SelectObject(dc, oldSearchPen);
                if (oldSearchBrush) SelectObject(dc, oldSearchBrush);
                if (searchBorder) DeleteObject(searchBorder);
                if (searchField) DeleteObject(searchField);
                if (overlay->searchEdit_ && GetWindowTextLengthW(overlay->searchEdit_) > 0) {
                    SetTextColor(dc, overlay->searchClearHovered_ ? kTextColor : qiewer::editorshell::kTextMuted);
                    RECT clearRect = overlay->searchClearRect_;
                    DrawTextW(dc, L"×", 1, &clearRect,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
                const COLORREF closeColor = overlay->closeButtonPressed_ ? RGB(226, 230, 235)
                    : overlay->closeButtonHovered_ ? RGB(241, 245, 249) : RGB(255, 255, 255);
                HBRUSH closeBrush = CreateSolidBrush(closeColor);
                HPEN closeBorder = CreatePen(PS_SOLID, std::max(1, scale(1)), qiewer::editorshell::kControlBorder);
                HGDIOBJ oldCloseBrush = closeBrush ? SelectObject(dc, closeBrush) : nullptr;
                HGDIOBJ oldClosePen = closeBorder ? SelectObject(dc, closeBorder) : SelectObject(dc, GetStockObject(NULL_PEN));
                RoundRect(dc, overlay->closeButtonRect_.left, overlay->closeButtonRect_.top,
                    overlay->closeButtonRect_.right, overlay->closeButtonRect_.bottom,
                    scale(14), scale(14));
                if (oldClosePen) SelectObject(dc, oldClosePen);
                if (oldCloseBrush) SelectObject(dc, oldCloseBrush);
                if (closeBorder) DeleteObject(closeBorder);
                if (closeBrush) DeleteObject(closeBrush);
                SetTextColor(dc, kTextColor);
                HGDIOBJ oldDocButtonFont = SelectObject(dc, overlay->buttonFont_
                    ? overlay->buttonFont_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT)));
                RECT closeTextRect = overlay->closeButtonRect_;
                DrawTextW(dc, L"关闭", -1, &closeTextRect,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                if (oldDocButtonFont) SelectObject(dc, oldDocButtonFont);
                EndPaint(hwnd, &paint);
                return 0;
            }

            if (overlay->contentOverflow_ && !IsRectEmpty(&overlay->scrollbarTrackRect_)) {
                HBRUSH trackBrush = CreateSolidBrush(kScrollbarTrackColor);
                if (trackBrush) {
                    HGDIOBJ oldBrush = SelectObject(dc, trackBrush);
                    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
                    RoundRect(dc, overlay->scrollbarTrackRect_.left, overlay->scrollbarTrackRect_.top,
                        overlay->scrollbarTrackRect_.right, overlay->scrollbarTrackRect_.bottom,
                        scale(6), scale(6));
                    if (oldPen) SelectObject(dc, oldPen);
                    if (oldBrush) SelectObject(dc, oldBrush);
                    DeleteObject(trackBrush);
                }
                if (!IsRectEmpty(&overlay->scrollbarThumbRect_)) {
                    HBRUSH thumbBrush = CreateSolidBrush(overlay->scrollbarHovered_ || overlay->scrollbarDragging_
                        ? kScrollbarThumbHoverColor : kScrollbarThumbColor);
                    if (thumbBrush) {
                        HGDIOBJ oldBrush = SelectObject(dc, thumbBrush);
                        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
                        RoundRect(dc, overlay->scrollbarThumbRect_.left, overlay->scrollbarThumbRect_.top,
                            overlay->scrollbarThumbRect_.right, overlay->scrollbarThumbRect_.bottom,
                            scale(6), scale(6));
                        if (oldPen) SelectObject(dc, oldPen);
                        if (oldBrush) SelectObject(dc, oldBrush);
                        DeleteObject(thumbBrush);
                    }
                }
            }

            auto drawButton = [&](const RECT& buttonRect, bool hovered, bool pressed, const wchar_t* caption, bool primary, int radiusDip = 7) {
                const COLORREF color = primary
                    ? (pressed ? qiewer::editorshell::kPrimarySubmitPress
                        : (hovered ? qiewer::editorshell::kPrimarySubmitHover : qiewer::editorshell::kPrimarySubmit))
                    : (pressed ? RGB(226, 230, 235)
                        : (hovered ? RGB(241, 245, 249) : RGB(255, 255, 255)));
                HBRUSH brush = CreateSolidBrush(color);
                HPEN pen = primary ? nullptr : CreatePen(PS_SOLID, std::max(1, scale(1)), qiewer::editorshell::kControlBorder);
                HGDIOBJ oldBrush = brush ? SelectObject(dc, brush) : nullptr;
                HGDIOBJ oldPen = pen ? SelectObject(dc, pen) : SelectObject(dc, GetStockObject(NULL_PEN));
                const int diam = scale(radiusDip * 2);
                RoundRect(dc, buttonRect.left, buttonRect.top, buttonRect.right, buttonRect.bottom, diam, diam);
                if (oldPen) SelectObject(dc, oldPen);
                if (oldBrush) SelectObject(dc, oldBrush);
                if (pen) DeleteObject(pen);
                if (brush) DeleteObject(brush);
                SetTextColor(dc, primary ? RGB(255, 255, 255) : kTextColor);
                RECT textRect = buttonRect;
                DrawTextW(dc, caption, -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            };
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, kTextColor);
            HGDIOBJ oldButtonFont = SelectObject(dc, overlay->buttonFont_
                ? overlay->buttonFont_ : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT)));
            if (!overlay->pending_) {
                drawButton(overlay->copyButtonRect_, overlay->copyButtonHovered_,
                    overlay->copyButtonPressed_, L"复制全部", true, 7);
                HBRUSH searchField = CreateSolidBrush(RGB(255, 255, 255));
                HPEN searchBorder = CreatePen(PS_SOLID, std::max(1, scale(1)),
                    GetFocus() == overlay->searchEdit_
                        ? qiewer::editorshell::kToolAccent
                        : qiewer::editorshell::kControlBorder);
                HGDIOBJ oldBrush = searchField ? SelectObject(dc, searchField) : nullptr;
                HGDIOBJ oldPen = searchBorder ? SelectObject(dc, searchBorder) : nullptr;
                RoundRect(dc, overlay->searchInputRect_.left, overlay->searchInputRect_.top,
                    overlay->searchInputRect_.right, overlay->searchInputRect_.bottom,
                    scale(12), scale(12));
                if (oldPen) SelectObject(dc, oldPen);
                if (oldBrush) SelectObject(dc, oldBrush);
                if (searchBorder) DeleteObject(searchBorder);
                if (searchField) DeleteObject(searchField);
                if (overlay->searchEdit_ && GetWindowTextLengthW(overlay->searchEdit_) > 0) {
                    RECT clearRect = overlay->searchClearRect_;
                    SetTextColor(dc, overlay->searchClearHovered_ ? kTextColor : qiewer::editorshell::kTextMuted);
                    DrawTextW(dc, L"×", 1, &clearRect,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
                drawButton(overlay->searchButtonRect_, overlay->searchButtonHovered_,
                    overlay->searchButtonPressed_, L"", false, 6);
                const int cx = (overlay->searchButtonRect_.left + overlay->searchButtonRect_.right) / 2;
                const int cy = (overlay->searchButtonRect_.top + overlay->searchButtonRect_.bottom) / 2;
                const int radius = scale(5);
                HPEN iconPen = CreatePen(PS_SOLID, std::max(1, scale(2)), qiewer::editorshell::kTextSecondary);
                HGDIOBJ oldIconPen = iconPen ? SelectObject(dc, iconPen) : nullptr;
                HGDIOBJ oldIconBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
                Ellipse(dc, cx - radius - scale(2), cy - radius - scale(2),
                    cx + radius - scale(2), cy + radius - scale(2));
                MoveToEx(dc, cx + scale(2), cy + scale(2), nullptr);
                LineTo(dc, cx + scale(7), cy + scale(7));
                if (oldIconBrush) SelectObject(dc, oldIconBrush);
                if (oldIconPen) SelectObject(dc, oldIconPen);
                if (iconPen) DeleteObject(iconPen);
            }
            drawButton(overlay->closeButtonRect_, overlay->closeButtonHovered_,
                overlay->closeButtonPressed_, overlay->pending_ ? L"取消" : L"关闭", false, 7);
            if (oldButtonFont) SelectObject(dc, oldButtonFont);
            EndPaint(hwnd, &paint);
            return 0;
        }
        case WM_MOUSEMOVE: {
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const int pointY = static_cast<int>(point.y);
            if (overlay->scrollbarDragging_) {
                overlay->ScrollThumbTo(pointY - overlay->scrollbarDragOffsetY_);
                return 0;
            }
            const bool copyHovered = !overlay->pending_ &&
                PtInRect(&overlay->copyButtonRect_, point) != FALSE;
            const bool searchHovered = !overlay->pending_ &&
                PtInRect(&overlay->searchButtonRect_, point) != FALSE;
            const bool searchClearHovered = !overlay->pending_ && overlay->searchEdit_ &&
                GetWindowTextLengthW(overlay->searchEdit_) > 0 &&
                PtInRect(&overlay->searchClearRect_, point) != FALSE;
            const bool closeHovered = PtInRect(&overlay->closeButtonRect_, point) != FALSE;
            const bool scrollbarHovered = overlay->contentOverflow_ &&
                PtInRect(&overlay->scrollbarTrackRect_, point) != FALSE;
            if (copyHovered != overlay->copyButtonHovered_) {
                overlay->copyButtonHovered_ = copyHovered;
                InvalidateRect(hwnd, &overlay->copyButtonRect_, FALSE);
            }
            if (searchHovered != overlay->searchButtonHovered_) {
                overlay->searchButtonHovered_ = searchHovered;
                InvalidateRect(hwnd, &overlay->searchButtonRect_, FALSE);
            }
            if (searchClearHovered != overlay->searchClearHovered_) {
                overlay->searchClearHovered_ = searchClearHovered;
                InvalidateRect(hwnd, &overlay->searchClearRect_, FALSE);
            }
            if (closeHovered != overlay->closeButtonHovered_) {
                overlay->closeButtonHovered_ = closeHovered;
                InvalidateRect(hwnd, &overlay->closeButtonRect_, FALSE);
            }
            if (scrollbarHovered != overlay->scrollbarHovered_) {
                overlay->scrollbarHovered_ = scrollbarHovered;
                overlay->InvalidateScrollbar();
            }
            TRACKMOUSEEVENT tracking{};
            tracking.cbSize = sizeof(tracking);
            tracking.dwFlags = TME_LEAVE;
            tracking.hwndTrack = hwnd;
            TrackMouseEvent(&tracking);
            return 0;
        }
        case WM_MOUSELEAVE: {
            const bool invalidateCopy = overlay->copyButtonHovered_ || overlay->copyButtonPressed_;
            const bool invalidateSearch = overlay->searchButtonHovered_ || overlay->searchButtonPressed_;
            const bool invalidateSearchClear = overlay->searchClearHovered_ || overlay->searchClearPressed_;
            const bool invalidateClose = overlay->closeButtonHovered_ || overlay->closeButtonPressed_;
            const bool invalidateScroll = overlay->scrollbarHovered_ && !overlay->scrollbarDragging_;
            overlay->copyButtonHovered_ = false;
            overlay->copyButtonPressed_ = false;
            overlay->searchButtonHovered_ = false;
            overlay->searchButtonPressed_ = false;
            overlay->searchClearHovered_ = false;
            overlay->searchClearPressed_ = false;
            overlay->closeButtonHovered_ = false;
            overlay->closeButtonPressed_ = false;
            if (!overlay->scrollbarDragging_) overlay->scrollbarHovered_ = false;
            // Do not invalidate the whole layered popup when the pointer crosses
            // into the child EDIT. That parent/child transition caused the visible
            // OCR flash on every hover. Only repaint stateful controls.
            if (invalidateCopy) InvalidateRect(hwnd, &overlay->copyButtonRect_, FALSE);
            if (invalidateSearch) InvalidateRect(hwnd, &overlay->searchButtonRect_, FALSE);
            if (invalidateSearchClear) InvalidateRect(hwnd, &overlay->searchClearRect_, FALSE);
            if (invalidateClose) InvalidateRect(hwnd, &overlay->closeButtonRect_, FALSE);
            if (invalidateScroll) overlay->InvalidateScrollbar();
            return 0;
        }
        case WM_LBUTTONDOWN: {
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const int pointY = static_cast<int>(point.y);
            if (overlay->contentOverflow_ && PtInRect(&overlay->scrollbarTrackRect_, point)) {
                if (!PtInRect(&overlay->scrollbarThumbRect_, point)) {
                    const int thumbHeight = static_cast<int>(
                        overlay->scrollbarThumbRect_.bottom - overlay->scrollbarThumbRect_.top);
                    overlay->ScrollThumbTo(pointY - thumbHeight / 2);
                }
                overlay->UpdateScrollbarMetrics();
                if (GetCapture() != hwnd) SetCapture(hwnd);
                overlay->scrollbarDragging_ = GetCapture() == hwnd;
                overlay->scrollbarHovered_ = true;
                overlay->scrollbarDragOffsetY_ = std::clamp(
                    pointY - static_cast<int>(overlay->scrollbarThumbRect_.top), 0,
                    std::max(0, static_cast<int>(
                        overlay->scrollbarThumbRect_.bottom - overlay->scrollbarThumbRect_.top)));
                overlay->InvalidateScrollbar();
            } else if (!overlay->pending_ && PtInRect(&overlay->copyButtonRect_, point)) {
                overlay->copyButtonPressed_ = true;
                SetCapture(hwnd);
                InvalidateRect(hwnd, &overlay->copyButtonRect_, FALSE);
            } else if (!overlay->pending_ && PtInRect(&overlay->searchButtonRect_, point)) {
                overlay->searchButtonPressed_ = true;
                SetCapture(hwnd);
                InvalidateRect(hwnd, &overlay->searchButtonRect_, FALSE);
            } else if (!overlay->pending_ && overlay->searchEdit_ &&
                       GetWindowTextLengthW(overlay->searchEdit_) > 0 &&
                       PtInRect(&overlay->searchClearRect_, point)) {
                overlay->searchClearPressed_ = true;
                SetCapture(hwnd);
                InvalidateRect(hwnd, &overlay->searchClearRect_, FALSE);
            } else if (PtInRect(&overlay->closeButtonRect_, point)) {
                overlay->closeButtonPressed_ = true;
                SetCapture(hwnd);
                InvalidateRect(hwnd, &overlay->closeButtonRect_, FALSE);
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (overlay->scrollbarDragging_) {
                overlay->scrollbarDragging_ = false;
                overlay->scrollbarHovered_ = false;
                overlay->scrollbarDragOffsetY_ = 0;
                overlay->InvalidateScrollbar();
            }
            return 0;
        case WM_LBUTTONUP: {
            const bool copyWasPressed = overlay->copyButtonPressed_;
            const bool searchWasPressed = overlay->searchButtonPressed_;
            const bool searchClearWasPressed = overlay->searchClearPressed_;
            const bool closeWasPressed = overlay->closeButtonPressed_;
            const bool scrollbarWasDragging = overlay->scrollbarDragging_;
            overlay->copyButtonPressed_ = false;
            overlay->searchButtonPressed_ = false;
            overlay->searchClearPressed_ = false;
            overlay->closeButtonPressed_ = false;
            overlay->scrollbarDragging_ = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const bool copyInside = PtInRect(&overlay->copyButtonRect_, point) != FALSE;
            const bool searchInside = PtInRect(&overlay->searchButtonRect_, point) != FALSE;
            const bool searchClearInside = overlay->searchEdit_ &&
                GetWindowTextLengthW(overlay->searchEdit_) > 0 &&
                PtInRect(&overlay->searchClearRect_, point) != FALSE;
            const bool closeInside = PtInRect(&overlay->closeButtonRect_, point) != FALSE;
            overlay->copyButtonHovered_ = copyInside;
            overlay->searchButtonHovered_ = searchInside;
            overlay->searchClearHovered_ = searchClearInside;
            overlay->closeButtonHovered_ = closeInside;
            overlay->scrollbarHovered_ = overlay->contentOverflow_ &&
                PtInRect(&overlay->scrollbarTrackRect_, point) != FALSE;
            if (scrollbarWasDragging) {
                overlay->UpdateScrollbarMetrics();
                overlay->InvalidateScrollbar();
                return 0;
            }
            if (copyWasPressed && copyInside) {
                overlay->CopyAllToClipboard();
                InvalidateRect(hwnd, &overlay->copyButtonRect_, FALSE);
                return 0;
            }
            if (searchWasPressed && searchInside) {
                overlay->FindAndHighlightText();
                InvalidateRect(hwnd, &overlay->searchButtonRect_, FALSE);
                return 0;
            }
            if (searchClearWasPressed && searchClearInside) {
                overlay->ClearSearch();
                InvalidateRect(hwnd, &overlay->searchInputRect_, FALSE);
                return 0;
            }
            if (closeWasPressed && closeInside) {
                overlay->RequestClose();
                return 0;
            }
            if (copyWasPressed) InvalidateRect(hwnd, &overlay->copyButtonRect_, FALSE);
            if (searchWasPressed) InvalidateRect(hwnd, &overlay->searchButtonRect_, FALSE);
            if (searchClearWasPressed) InvalidateRect(hwnd, &overlay->searchClearRect_, FALSE);
            if (closeWasPressed) InvalidateRect(hwnd, &overlay->closeButtonRect_, FALSE);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const int detents = GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA;
            if (detents != 0) {
                overlay->ScrollByLines(-detents * 3);
                return 0;
            }
            break;
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            HWND control = reinterpret_cast<HWND>(lParam);
            if (control == overlay->edit_ || control == overlay->secondEdit_ ||
                control == overlay->searchEdit_ || control == overlay->documentResultsList_) {
                SetTextColor(dc, kTextColor);
                SetBkColor(dc, kCardColor);
                return reinterpret_cast<LRESULT>(overlay->backgroundBrush_);
            }
            break;
        }
        case WM_COMMAND:
            if (reinterpret_cast<HWND>(lParam) == overlay->searchEdit_ && HIWORD(wParam) == EN_CHANGE) {
                overlay->searchNoMatch_ = false;
                if (!overlay->documentMode_ && overlay->edit_) SendMessageW(overlay->edit_, EM_SETSEL, 0, 0);
                InvalidateRect(hwnd, nullptr, FALSE);
                InvalidateRect(hwnd, &overlay->searchInputRect_, FALSE);
                KillTimer(hwnd, kSearchDebounceTimerId);
                SetTimer(hwnd, kSearchDebounceTimerId, 500u, nullptr);
                return 0;
            }
            if (overlay->documentMode_ && reinterpret_cast<HWND>(lParam) == overlay->documentResultsList_ &&
                HIWORD(wParam) == LBN_SELCHANGE) {
                const LRESULT row = SendMessageW(overlay->documentResultsList_, LB_GETCURSEL, 0, 0);
                if (row != LB_ERR) {
                    const LRESULT itemData = SendMessageW(overlay->documentResultsList_,
                        LB_GETITEMDATA, static_cast<WPARAM>(row), 0);
                    if (itemData != LB_ERR)
                        overlay->JumpToDocumentSearchResult(static_cast<std::size_t>(itemData), false);
                }
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                overlay->RequestClose();
                return 0;
            }
            break;
        case WM_CLOSE:
            overlay->RequestClose();
            return 0;
        case WM_DESTROY:
            if (overlay->popup_ == hwnd) {
                overlay->ClearCornerArtwork();
                overlay->popup_ = nullptr;
            }
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK OcrOverlay::EditWndProc(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* overlay = reinterpret_cast<OcrOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (overlay && message == WM_KEYDOWN && wParam == VK_ESCAPE) {
        overlay->RequestClose();
        return 0;
    }
    if (overlay && message == WM_MOUSEWHEEL && !overlay->documentMode_) {
        const int detents = GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA;
        if (detents != 0) {
            overlay->ScrollByLines(-detents * 3);
            return 0;
        }
    }
    WNDPROC baseProc = overlay ? overlay->previousEditProc_ : nullptr;
    const LRESULT result = baseProc
        ? CallWindowProcW(baseProc, hwnd, message, wParam, lParam)
        : DefWindowProcW(hwnd, message, wParam, lParam);
    if (overlay && (message == WM_KEYDOWN || message == WM_VSCROLL ||
        message == EM_LINESCROLL || message == WM_MOUSEWHEEL)) {
        overlay->UpdateScrollbarMetrics();
        overlay->InvalidateScrollbar();
        overlay->CheckAndUpdateSynchronizedPage();
    }
    return result;
}

LRESULT CALLBACK OcrOverlay::SearchEditWndProc(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* overlay = reinterpret_cast<OcrOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (overlay && message == WM_KEYDOWN) {
        if (wParam == VK_RETURN) {
            if (overlay->popup_ && IsWindow(overlay->popup_)) {
                KillTimer(overlay->popup_, kSearchDebounceTimerId);
            }
            overlay->FindAndHighlightText();
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            overlay->RequestClose();
            return 0;
        }
    }
    WNDPROC baseProc = overlay ? overlay->previousSearchEditProc_ : nullptr;
    return baseProc ? CallWindowProcW(baseProc, hwnd, message, wParam, lParam)
                    : DefWindowProcW(hwnd, message, wParam, lParam);
}

}  // namespace fasticc::ocr
