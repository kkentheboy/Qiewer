#include "save_copy_dialog.h"

#include "numeric_scrub_edit.h"
#include "../edit_control_centering.h"
#include "../editor_shell_theme.h"
#include "../image_format_policy.h"

#include <commctrl.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string>
#include <vector>

namespace fasticc {
namespace {

constexpr wchar_t kSaveCopyDialogClassName[] = L"QiewerSaveCopyOptionsDialog";

constexpr UINT kIdFileNameEdit = 3100;
constexpr UINT kIdFormatCombo = 3101;
constexpr UINT kIdQualitySlider = 3102;
constexpr UINT kIdQualityEdit = 3103;
constexpr UINT kIdColorSpaceCmyk = 3104;
constexpr UINT kIdColorSpaceRgb = 3105;
constexpr UINT kIdSetDefaultFormat = 3106;
constexpr UINT kIdSaveCopyConfirm = IDOK;
constexpr UINT kIdSaveCopyCancel = IDCANCEL;

constexpr COLORREF kDialogBgColor = qiewer::editorshell::kPanelColor;
constexpr COLORREF kCardBgColor = qiewer::editorshell::kSurfaceCard;
constexpr COLORREF kCardBorderColor = qiewer::editorshell::kDividerColor;
constexpr COLORREF kPillBgColor = qiewer::editorshell::kPanelColor;
constexpr COLORREF kPillBorderColor = qiewer::editorshell::kControlBorder;
constexpr COLORREF kAccentColor = qiewer::editorshell::kBrandAccent;
constexpr COLORREF kPrimarySubmitColor = qiewer::editorshell::kPrimarySubmit;
constexpr COLORREF kAccentHoverColor = qiewer::editorshell::kPrimarySubmitHover;
constexpr COLORREF kAccentPressedColor = qiewer::editorshell::kPrimarySubmitPress;
constexpr COLORREF kAccentDisabledColor = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kPrimarySubmitDisabled);
constexpr COLORREF kFocusBorderColor = qiewer::editorshell::kToolAccent;
constexpr COLORREF kErrorTextColor = qiewer::editorshell::kFeedbackError;
constexpr COLORREF kMutedTextColor = qiewer::editorshell::kTextMuted;
constexpr COLORREF kBodyTextColor = qiewer::editorshell::kTextPrimary;

struct SaveCopyDialogLayout {
    int clientW = 480;
    int clientH = 340;
    int marginX = 20;
    int cardW = 440;

    int sourceY = 16;
    int sourceH = 22;

    int formatCardTop = 46;
    int formatCardH = 194;
    int fileNameRowY = 88;
    int formatRowY = 130;
    int qualityRowY = 170;
    int defaultCheckY = 208;

    int labelX = 34;
    int labelW = 74;
    int fieldX = 114;
    int fileNameW = 274;
    int extPillX = 394;
    int extPillW = 52;
    int comboW = 332;
    int sliderW = 270;
    int qualityEditX = 390;
    int qualityEditW = 56;

    bool hasColorCard = false;
    int colorCardTop = 252;
    int colorCardH = 108;

    int hintY = 252;
    int hintH = 34;
    int dividerY = 294;
    int buttonY = 308;
    int buttonH = 36;
    int cancelX = 248;
    int cancelW = 92;
    int confirmX = 352;
    int confirmW = 108;
};

SaveCopyDialogLayout ComputeSaveCopyDialogLayout(bool sourceIsCmyk) noexcept {
    SaveCopyDialogLayout l{};
    l.hasColorCard = sourceIsCmyk;
    const int afterFormatCard = l.formatCardTop + l.formatCardH;
    int nextY = afterFormatCard + 12;
    if (sourceIsCmyk) {
        l.colorCardTop = nextY;
        nextY = l.colorCardTop + l.colorCardH + 12;
    }
    l.hintY = nextY;
    l.dividerY = l.hintY + l.hintH + 8;
    l.buttonY = l.dividerY + 14;
    l.clientH = l.buttonY + l.buttonH + 18;
    return l;
}

enum class SaveCopyFontRole { Body, Auxiliary };
struct SaveCopyChildPlacement {
    HWND child;
    int x, y, w, h;
    SaveCopyFontRole fontRole;
};

struct SaveCopyDialogState {
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    HINSTANCE instance = nullptr;
    UINT dpi = 96u;
    HFONT font = nullptr;
    HFONT boldFont = nullptr;
    HFONT smallFont = nullptr;
    HBRUSH bgBrush = nullptr;
    HBRUSH cardBrush = nullptr;

    SaveCopyDialogInput input{};
    SaveCopyDialogResult result{};
    SaveCopyDialogLayout layout{};
    bool done = false;
    bool suppressQualitySync = false;
    bool userPreferredCmyk = false;
    bool fileNameValid = true;
    std::wstring currentExtension = L".jpg";
    std::wstring fileNameError;

    std::vector<SaveCopyChildPlacement> placements;
    int scrollX = 0;
    int scrollY = 0;
    bool layingOut = false;
    HWND sourceLabel = nullptr;
    HWND fileNameEdit = nullptr;
    HWND formatCombo = nullptr;
    HWND qualityLabel = nullptr;
    HWND qualitySlider = nullptr;
    HWND qualityEdit = nullptr;
    HWND setDefaultCheck = nullptr;
    HWND cmykRadio = nullptr;
    HWND rgbRadio = nullptr;
    HWND colorSpaceHint = nullptr;
    HWND formatHint = nullptr;
    HWND cancelButton = nullptr;
    HWND confirmButton = nullptr;

    RECT formatCardRect{};
    RECT colorCardRect{};
    RECT extPillRect{};
    RECT dividerRect{};
    HWND hoveredButton = nullptr;
    HWND hoveredCombo = nullptr;
    bool trackingMouseLeave = false;
};

int ScaleDip(const SaveCopyDialogState& state, int dip) noexcept {
    return MulDiv(dip, static_cast<int>(state.dpi), 96);
}

RECT ScaleRectDip(const SaveCopyDialogState& state, int left, int top, int width, int height) noexcept {
    return {
        ScaleDip(state, left),
        ScaleDip(state, top),
        ScaleDip(state, left + width),
        ScaleDip(state, top + height)
    };
}

HFONT FontForRole(const SaveCopyDialogState& state, SaveCopyFontRole role) noexcept {
    return role == SaveCopyFontRole::Auxiliary ? state.smallFont : state.font;
}

void RefreshSaveCopyFonts(SaveCopyDialogState& state) {
    LOGFONTW lf{};
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, fasticc::UiTypography::family);
    const auto create = [&](int dip) {
        lf.lfHeight = -ScaleDip(state, dip);
        return CreateFontIndirectW(&lf);
    };
    HFONT body = create(fasticc::UiTypography::body);
    HFONT section = create(fasticc::UiTypography::section);
    HFONT auxiliary = create(fasticc::UiTypography::auxiliary);
    if (!body || !section || !auxiliary) {
        for (HFONT font : {body, section, auxiliary}) if (font) DeleteObject(font);
        return;
    }
    const auto oldFonts = std::array<HFONT, 3>{state.font, state.boldFont, state.smallFont};
    state.font = body;
    state.boldFont = section;
    state.smallFont = auxiliary;
    for (const auto& placement : state.placements) {
        SendMessageW(placement.child, WM_SETFONT,
            reinterpret_cast<WPARAM>(FontForRole(state, placement.fontRole)), FALSE);
    }
    for (HFONT font : oldFonts) if (font) DeleteObject(font);
}

void LayoutSaveCopyControls(SaveCopyDialogState& state) {
    if (state.layingOut) return;
    state.layingOut = true;
    const auto& l = state.layout;
    // A small high-DPI monitor must not put the confirmation buttons off screen.
    // The native scrollbars are visible only when their content needs them.
    const int width = ScaleDip(state, l.clientW);
    const int height = ScaleDip(state, l.clientH);
    auto updateScroll = [&](int axis, int extent, int page, int& offset) {
        offset = std::clamp(offset, 0, std::max(0, extent - page));
        SCROLLINFO info{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
        info.nMin = 0;
        info.nMax = std::max(0, extent - 1);
        info.nPage = static_cast<UINT>(std::max(1, page));
        info.nPos = offset;
        SetScrollInfo(state.hwnd, axis, &info, TRUE);
    };
    RECT outer{}, frame{};
    GetWindowRect(state.hwnd, &outer);
    const auto style = static_cast<DWORD>(GetWindowLongPtrW(state.hwnd, GWL_STYLE));
    AdjustWindowRectExForDpi(&frame, style & ~(WS_HSCROLL | WS_VSCROLL), FALSE,
        static_cast<DWORD>(GetWindowLongPtrW(state.hwnd, GWL_EXSTYLE)), state.dpi);
    const int fullW = std::max(1, static_cast<int>((outer.right - outer.left) - (frame.right - frame.left)));
    const int fullH = std::max(1, static_cast<int>((outer.bottom - outer.top) - (frame.bottom - frame.top)));
    const int verticalBarW = GetSystemMetricsForDpi(SM_CXVSCROLL, state.dpi);
    const int horizontalBarH = GetSystemMetricsForDpi(SM_CYHSCROLL, state.dpi);
    bool needH = width > fullW, needV = height > fullH;
    needH = needH || (needV && width > fullW - verticalBarW);
    needV = needV || (needH && height > fullH - horizontalBarH);
    // Decide both bars from the no-scroll viewport first; otherwise two
    // unnecessary bars can keep each other visible at the normal dialog size.
    ShowScrollBar(state.hwnd, SB_HORZ, needH);
    ShowScrollBar(state.hwnd, SB_VERT, needV);
    RECT client{};
    GetClientRect(state.hwnd, &client);
    updateScroll(SB_HORZ, width, client.right, state.scrollX);
    updateScroll(SB_VERT, height, client.bottom, state.scrollY);
    const auto place = [&](int x, int y, int w, int h) {
        RECT r = ScaleRectDip(state, x, y, w, h);
        OffsetRect(&r, -state.scrollX, -state.scrollY);
        return r;
    };
    state.formatCardRect = place(l.marginX, l.formatCardTop, l.cardW, l.formatCardH);
    state.extPillRect = place(l.extPillX, l.fileNameRowY, l.extPillW, qiewer::editorshell::kInputHeight);
    state.colorCardRect = l.hasColorCard ? place(l.marginX, l.colorCardTop, l.cardW, l.colorCardH) : RECT{};
    state.dividerRect = place(l.marginX, l.dividerY, l.cardW, 1);
    constexpr UINT positionFlags = SWP_NOZORDER | SWP_NOACTIVATE;
    HDWP batch = BeginDeferWindowPos(static_cast<int>(state.placements.size()));
    for (const auto& placement : state.placements) {
        if (!batch) break;
        const RECT r = place(placement.x, placement.y, placement.w, placement.h);
        batch = DeferWindowPos(batch, placement.child, nullptr, r.left, r.top,
            r.right - r.left, r.bottom - r.top, positionFlags);
    }
    if (!batch || !EndDeferWindowPos(batch)) {
        for (const auto& placement : state.placements) {
            const RECT r = place(placement.x, placement.y, placement.w, placement.h);
            SetWindowPos(placement.child, nullptr, r.left, r.top,
                r.right - r.left, r.bottom - r.top, positionFlags);
        }
    }
    state.layingOut = false;
    RedrawWindow(state.hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_ALLCHILDREN);
}

void ScrollSaveCopyDialog(SaveCopyDialogState& state, int axis, UINT code) {
    SCROLLINFO info{sizeof(SCROLLINFO), SIF_ALL};
    if (!GetScrollInfo(state.hwnd, axis, &info)) return;
    int& offset = axis == SB_HORZ ? state.scrollX : state.scrollY;
    const int previous = offset;
    switch (code) {
        case SB_LINEUP: offset -= ScaleDip(state, 24); break;
        case SB_LINEDOWN: offset += ScaleDip(state, 24); break;
        case SB_PAGEUP: offset -= static_cast<int>(info.nPage); break;
        case SB_PAGEDOWN: offset += static_cast<int>(info.nPage); break;
        case SB_THUMBPOSITION:
        case SB_THUMBTRACK: offset = info.nTrackPos; break;
        case SB_TOP: offset = info.nMin; break;
        case SB_BOTTOM: offset = info.nMax; break;
        default: return;
    }
    offset = std::clamp(offset, info.nMin, std::max(info.nMin, info.nMax - static_cast<int>(info.nPage) + 1));
    if (offset != previous) LayoutSaveCopyControls(state);
}

void RevealSaveCopyFocus(SaveCopyDialogState& state) {
    HWND focused = GetFocus();
    if (!focused || GetParent(focused) != state.hwnd) return;
    RECT rect{}, client{};
    if (!GetWindowRect(focused, &rect) || !GetClientRect(state.hwnd, &client)) return;
    MapWindowPoints(nullptr, state.hwnd, reinterpret_cast<POINT*>(&rect), 2);
    const int prevX = state.scrollX, prevY = state.scrollY;
    if (rect.left < 0) state.scrollX += rect.left;
    else if (rect.right > client.right) state.scrollX += rect.right - client.right;
    if (rect.top < 0) state.scrollY += rect.top;
    else if (rect.bottom > client.bottom) state.scrollY += rect.bottom - client.bottom;
    if (prevX != state.scrollX || prevY != state.scrollY) LayoutSaveCopyControls(state);
}

int FormatIndexFromSaveFormat(SaveFormat format) noexcept {
    for (std::size_t i = 0; i < kSaveCopyFormats.size(); ++i) {
        if (kSaveCopyFormats[i].format == format) return static_cast<int>(i);
    }
    return 0;
}

SaveFormat SelectedFormat(const SaveCopyDialogState& state) noexcept {
    if (!state.formatCombo) return state.input.initialFormat;
    const LRESULT sel = SendMessageW(state.formatCombo, CB_GETCURSEL, 0, 0);
    if (sel >= 0 && static_cast<std::size_t>(sel) < kSaveCopyFormats.size()) {
        return kSaveCopyFormats[static_cast<std::size_t>(sel)].format;
    }
    return SaveFormat::Jpeg;
}

int ReadQualityFromEdit(const SaveCopyDialogState& state) {
    if (!state.qualityEdit) return std::clamp(state.result.jpegQuality, 60, 100);
    wchar_t buf[32]{};
    GetWindowTextW(state.qualityEdit, buf, static_cast<int>(std::size(buf)));
    wchar_t* end = nullptr;
    const long parsed = std::wcstol(buf, &end, 10);
    if (!end || end == buf) return std::clamp(state.result.jpegQuality, 60, 100);
    return static_cast<int>(std::clamp<long>(parsed, 60, 100));
}

std::wstring ReadFileNameText(const SaveCopyDialogState& state) {
    if (!state.fileNameEdit) return {};
    const int len = GetWindowTextLengthW(state.fileNameEdit);
    if (len <= 0) return {};
    std::wstring buf(static_cast<std::size_t>(len) + 1u, L'\0');
    const int copied = GetWindowTextW(state.fileNameEdit, buf.data(), static_cast<int>(buf.size()));
    buf.resize(copied > 0 ? static_cast<std::size_t>(copied) : 0u);
    return buf;
}

void ValidateFileNameInput(SaveCopyDialogState& state) {
    const SaveFormat format = SelectedFormat(state);
    std::wstring normalized;
    std::wstring err;
    state.fileNameValid = NormalizeSaveCopyBaseName(
        ReadFileNameText(state), format, normalized, &err, IsImageExtension);
    state.fileNameError = state.fileNameValid ? std::wstring{} : std::move(err);
    if (state.fileNameEdit) InvalidateRect(state.fileNameEdit, nullptr, FALSE);
    if (state.confirmButton) {
        EnableWindow(state.confirmButton, state.fileNameValid ? TRUE : FALSE);
        InvalidateRect(state.confirmButton, nullptr, FALSE);
    }
}

void SyncControlsForFormat(SaveCopyDialogState& state) {
    const SaveFormat format = SelectedFormat(state);
    const SaveCopyFormatInfo* info = FindSaveCopyFormatInfo(format);
    const wchar_t* ext = info ? info->extension : L".jpg";
    const bool supportsQuality = info && info->supportsQuality;
    const bool supportsCmyk = info && info->supportsCmyk;
    state.currentExtension = ext;

    ValidateFileNameInput(state);

    if (state.qualityLabel) EnableWindow(state.qualityLabel, supportsQuality ? TRUE : FALSE);
    if (state.qualitySlider) {
        EnableWindow(state.qualitySlider, supportsQuality ? TRUE : FALSE);
        InvalidateRect(state.qualitySlider, nullptr, TRUE);
    }
    if (state.qualityEdit) {
        EnableWindow(state.qualityEdit, supportsQuality ? TRUE : FALSE);
        RedrawWindow(state.qualityEdit, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
    }

    if (state.input.sourceIsCmyk && state.cmykRadio && state.rgbRadio) {
        EnableWindow(state.cmykRadio, supportsCmyk ? TRUE : FALSE);
        if (!supportsCmyk) {
            SendMessageW(state.cmykRadio, BM_SETCHECK, BST_UNCHECKED, 0);
            SendMessageW(state.rgbRadio, BM_SETCHECK, BST_CHECKED, 0);
            if (state.colorSpaceHint) {
                const std::wstring fmtName = info ? info->shortLabel : L"该格式";
                const std::wstring hint = fmtName + L" 不支持 CMYK，将自动通过色彩管理转换为 RGB (sRGB) 保存。";
                SetWindowTextW(state.colorSpaceHint, hint.c_str());
            }
        } else {
            const bool useCmyk = state.userPreferredCmyk;
            SendMessageW(state.cmykRadio, BM_SETCHECK, useCmyk ? BST_CHECKED : BST_UNCHECKED, 0);
            SendMessageW(state.rgbRadio, BM_SETCHECK, useCmyk ? BST_UNCHECKED : BST_CHECKED, 0);
            if (state.colorSpaceHint) {
                if (useCmyk && state.input.hasMeaningfulAlpha) {
                    SetWindowTextW(state.colorSpaceHint,
                        L"CMYK 副本保存为不透明图像，透明区域将填充为白色；若需透明请切换为 RGB + PNG / TIFF。");
                } else if (useCmyk) {
                    SetWindowTextW(state.colorSpaceHint,
                        L"将保留原图 CMYK 色彩空间并写入对应的 CMYK ICC 配置文件。");
                } else {
                    SetWindowTextW(state.colorSpaceHint,
                        L"将通过色彩管理转换为标准 RGB (sRGB) 副本，适合网页与屏幕分享。");
                }
            }
        }
    }

    if (state.formatHint) {
        std::wstring hint;
        if (!state.fileNameValid && !state.fileNameError.empty()) {
            hint = state.fileNameError;
        } else if (state.input.hasMeaningfulAlpha) {
            if (format == SaveFormat::Jpeg || format == SaveFormat::Bmp) {
                hint = L"提示：当前图像包含透明像素，保存为 " +
                    std::wstring(info ? info->shortLabel : L"此格式") +
                    L" 时透明区域将填充为白色。";
            } else if (format == SaveFormat::Gif) {
                hint = L"提示：GIF 仅支持 256 色与单色透明，半透明边缘将按阈值处理。";
            } else {
                hint = L"提示：当前格式完整保留透明通道，副本保存在原图文件夹。";
            }
        } else if (format == SaveFormat::Gif) {
            hint = L"提示：GIF 为 256 色索引格式，色彩丰富的照片建议使用 JPEG / PNG / TIFF。";
        } else if (format == SaveFormat::Jpeg) {
            hint = L"提示：JPEG 体积小、兼容性好，质量建议 85–95；留空名称则使用默认命名。";
        } else {
            hint = L"提示：无损静态图像格式，留空名称则使用默认命名，不会覆盖原文件。";
        }
        SetWindowTextW(state.formatHint, hint.c_str());
        InvalidateRect(state.formatHint, nullptr, TRUE);
    }
    if (state.hwnd) InvalidateRect(state.hwnd, &state.extPillRect, FALSE);
}

bool DrawSaveCopyComboItem(const SaveCopyDialogState& state, const DRAWITEMSTRUCT& draw) {
    if (draw.CtlType != ODT_COMBOBOX || draw.CtlID != kIdFormatCombo || !draw.hDC) return false;
    const bool selected = (draw.itemState & ODS_SELECTED) != 0;
    const bool disabled = (draw.itemState & ODS_DISABLED) != 0;
    const COLORREF bg = selected ? qiewer::editorshell::kToolSelectedFill : kCardBgColor;
    HBRUSH fill = CreateSolidBrush(bg);
    if (fill) {
        FillRect(draw.hDC, &draw.rcItem, fill);
        DeleteObject(fill);
    }
    if (draw.itemID != static_cast<UINT>(-1)) {
        const LRESULT len = SendMessageW(draw.hwndItem, CB_GETLBTEXTLEN, draw.itemID, 0);
        if (len > 0 && len < 256) {
            std::wstring text(static_cast<std::size_t>(len) + 1u, L'\0');
            SendMessageW(draw.hwndItem, CB_GETLBTEXT, draw.itemID,
                reinterpret_cast<LPARAM>(text.data()));
            text.resize(static_cast<std::size_t>(len));
            RECT textRc = draw.rcItem;
            textRc.left += ScaleDip(state, 10);
            textRc.right -= ScaleDip(state, 8);
            SetBkMode(draw.hDC, TRANSPARENT);
            SetTextColor(draw.hDC, disabled ? qiewer::editorshell::kTextDisabled
                : (selected ? qiewer::editorshell::kToolSelectedText : kBodyTextColor));
            const HGDIOBJ oldFont = SelectObject(draw.hDC, state.font);
            DrawTextW(draw.hDC, text.c_str(), -1, &textRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(draw.hDC, oldFont);
        }
    }
    return true;
}

LRESULT CALLBACK SaveCopyComboSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
    LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    auto* state = reinterpret_cast<SaveCopyDialogState*>(refData);
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        if (dc && state) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            if (w > 0 && h > 0) {
                HDC memDc = CreateCompatibleDC(dc);
                HBITMAP memBmp = memDc ? CreateCompatibleBitmap(dc, w, h) : nullptr;
                HGDIOBJ oldBmp = (memDc && memBmp) ? SelectObject(memDc, memBmp) : nullptr;
                const bool offscreen = memDc && memBmp && oldBmp;
                if (memDc && !offscreen) {
                    if (memBmp) DeleteObject(memBmp);
                    DeleteDC(memDc);
                    memDc = nullptr;
                    memBmp = nullptr;
                }
                HDC targetDc = offscreen ? memDc : dc;
                const RECT surface{0, 0, w, h};
                const bool enabled = IsWindowEnabled(hwnd) != FALSE;
                const bool dropped = SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != 0;
                const bool focused = enabled && (GetFocus() == hwnd || dropped);
                const bool hovered = enabled && state->hoveredCombo == hwnd;
                const COLORREF fill = enabled ? kCardBgColor : qiewer::editorshell::kPanelColor;
                const COLORREF border = !enabled ? kCardBorderColor
                    : focused ? kFocusBorderColor
                    : hovered ? qiewer::editorshell::kToolSelectedBorder : kPillBorderColor;
                qiewer::editorshell::PaintSmoothRoundRect(
                    targetDc, surface,
                    static_cast<float>(ScaleDip(*state, qiewer::editorshell::kInputRadius)),
                    kCardBgColor, true, fill,
                    true, border, std::max(1.0f, static_cast<float>(state->dpi) / 96.0f));
                const LRESULT sel = SendMessageW(hwnd, CB_GETCURSEL, 0, 0);
                if (sel >= 0) {
                    const LRESULT len = SendMessageW(hwnd, CB_GETLBTEXTLEN, static_cast<WPARAM>(sel), 0);
                    if (len > 0 && len < 256) {
                        std::wstring itemText(static_cast<std::size_t>(len) + 1u, L'\0');
                        SendMessageW(hwnd, CB_GETLBTEXT, static_cast<WPARAM>(sel),
                            reinterpret_cast<LPARAM>(itemText.data()));
                        itemText.resize(static_cast<std::size_t>(len));
                        RECT textRc = surface;
                        textRc.left += ScaleDip(*state, 10);
                        textRc.right -= ScaleDip(*state, 24);
                        SetBkMode(targetDc, TRANSPARENT);
                        SetTextColor(targetDc, enabled ? kBodyTextColor : qiewer::editorshell::kTextDisabled);
                        const HGDIOBJ oldFont = SelectObject(targetDc, state->font);
                        DrawTextW(targetDc, itemText.c_str(), -1, &textRc,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                        SelectObject(targetDc, oldFont);
                    }
                }
                const int iconSize = ScaleDip(*state, 14);
                const int iconX = surface.right - ScaleDip(*state, 7) - iconSize;
                const int iconY = (surface.bottom - iconSize) / 2;
                const RECT iconRc{iconX, iconY, iconX + iconSize, iconY + iconSize};
                qiewer::lucide::Draw(targetDc, iconRc, qiewer::lucide::Icon::ChevronDown,
                    enabled ? qiewer::editorshell::kNeutralIcon : qiewer::editorshell::kTextDisabled);
                if (offscreen) {
                    BitBlt(dc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
                    SelectObject(memDc, oldBmp);
                    DeleteObject(memBmp);
                    DeleteDC(memDc);
                }
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (state && state->hoveredCombo != hwnd) {
            state->hoveredCombo = hwnd;
            InvalidateRect(hwnd, nullptr, FALSE);
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
        }
        break;
    case WM_MOUSELEAVE:
        if (state && state->hoveredCombo == hwnd) {
            state->hoveredCombo = nullptr;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE:
    case CB_SETCURSEL:
    case CB_SHOWDROPDOWN: {
        const LRESULT res = DefSubclassProc(hwnd, message, wParam, lParam);
        InvalidateRect(hwnd, nullptr, FALSE);
        return res;
    }
    case WM_NCDESTROY:
        if (state && state->hoveredCombo == hwnd) state->hoveredCombo = nullptr;
        RemoveWindowSubclass(hwnd, SaveCopyComboSubclassProc, subclassId);
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

void DrawOwnerButton(const SaveCopyDialogState& state, const DRAWITEMSTRUCT& draw) {
    FillRect(draw.hDC, &draw.rcItem, state.bgBrush);
    RECT rc = draw.rcItem;
    InflateRect(&rc, -ScaleDip(state, 1), -ScaleDip(state, 1));
    const bool primary = draw.CtlID == kIdSaveCopyConfirm;
    const bool disabled = (draw.itemState & ODS_DISABLED) != 0;
    const bool pressed = (draw.itemState & ODS_SELECTED) != 0;
    const bool hovered = !disabled && state.hoveredButton == draw.hwndItem;

    COLORREF fillColor = primary
        ? (hovered ? kAccentHoverColor : kPrimarySubmitColor)
        : (hovered ? qiewer::editorshell::kBrandHoverFill : kCardBgColor);
    if (pressed && !disabled) fillColor = primary ? kAccentPressedColor : qiewer::editorshell::kBrandPressedFill;
    if (disabled) fillColor = primary ? kAccentDisabledColor : kPillBgColor;
    const COLORREF borderColor = primary
        ? fillColor
        : ((draw.itemState & ODS_FOCUS) ? kFocusBorderColor
            : (hovered ? qiewer::editorshell::kToolSelectedBorder : kPillBorderColor));

    const float radius = static_cast<float>(ScaleDip(state, 7));
    qiewer::editorshell::PaintSmoothRoundRect(
        draw.hDC, rc, radius,
        kDialogBgColor, true, fillColor,
        true, borderColor, std::max(1.0f, static_cast<float>(state.dpi) / 96.0f));

    wchar_t label[64]{};
    GetWindowTextW(draw.hwndItem, label, static_cast<int>(std::size(label)));
    SetBkMode(draw.hDC, TRANSPARENT);
    SetTextColor(draw.hDC, disabled ? qiewer::editorshell::kTextDisabled
        : (primary ? RGB(255, 255, 255) : kBodyTextColor));
    HGDIOBJ oldFont = SelectObject(draw.hDC, state.font);
    DrawTextW(draw.hDC, label, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(draw.hDC, oldFont);
    if ((draw.itemState & ODS_FOCUS) != 0 && !disabled) {
        RECT focus = rc;
        InflateRect(&focus, -ScaleDip(state, 3), -ScaleDip(state, 3));
        DrawFocusRect(draw.hDC, &focus);
    }
}

void DrawRoundedCard(HDC hdc, const SaveCopyDialogState& state, const RECT& rect, const wchar_t* title) {
    const float radius = static_cast<float>(ScaleDip(state, 10));
    qiewer::editorshell::PaintSmoothRoundRect(
        hdc, rect, radius,
        kDialogBgColor, true, kCardBgColor,
        true, kCardBorderColor, std::max(1.0f, static_cast<float>(state.dpi) / 96.0f));

    if (title && *title) {
        RECT titleRect = rect;
        titleRect.left += ScaleDip(state, 14);
        titleRect.top += ScaleDip(state, 11);
        titleRect.right -= ScaleDip(state, 14);
        titleRect.bottom = titleRect.top + ScaleDip(state, 20);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, kBodyTextColor);
        HGDIOBJ oldFont = SelectObject(hdc, state.boldFont ? state.boldFont : state.font);
        DrawTextW(hdc, title, -1, &titleRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(hdc, oldFont);
    }
}

void DrawExtensionPill(HDC hdc, const SaveCopyDialogState& state) {
    if (state.extPillRect.right <= state.extPillRect.left) return;
    const float radius = static_cast<float>(ScaleDip(state, 5));
    qiewer::editorshell::PaintSmoothRoundRect(
        hdc, state.extPillRect, radius,
        kCardBgColor, true, kPillBgColor,
        true, kPillBorderColor, std::max(1.0f, static_cast<float>(state.dpi) / 96.0f));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, kMutedTextColor);
    HGDIOBJ oldFont = SelectObject(hdc, state.font);
    RECT textRc = state.extPillRect;
    DrawTextW(hdc, state.currentExtension.c_str(), -1, &textRc,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdc, oldFont);
}

LRESULT HandleQualitySliderCustomDraw(const SaveCopyDialogState& state, const NMCUSTOMDRAW* cd) {
    if (!cd) return CDRF_DODEFAULT;
    if (cd->dwDrawStage == CDDS_PREPAINT) {
        return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
    }
    if (cd->dwDrawStage == CDDS_POSTPAINT) {
        if (GetFocus() == state.qualitySlider && IsWindowEnabled(state.qualitySlider)) {
            RECT focus{}; GetClientRect(state.qualitySlider, &focus);
            InflateRect(&focus, -1, -1);
            DrawFocusRect(cd->hdc, &focus);
        }
        return CDRF_DODEFAULT;
    }
    if (cd->dwDrawStage != CDDS_ITEMPREPAINT) {
        return CDRF_DODEFAULT;
    }
    const bool disabled = !IsWindowEnabled(state.qualitySlider);
    if (cd->dwItemSpec == TBCD_CHANNEL) {
        RECT client{};
        GetClientRect(state.qualitySlider, &client);
        FillRect(cd->hdc, &client, state.cardBrush);

        RECT ch = cd->rc;
        const int trackH = std::max(2, ScaleDip(state, 2));
        const int cy = (ch.top + ch.bottom) / 2;
        RECT track{ch.left, cy - trackH / 2, ch.right, cy + (trackH + 1) / 2};
        const float r = static_cast<float>(trackH) / 2.0f;
        qiewer::editorshell::PaintSmoothRoundRect(
            cd->hdc, track, r,
            kCardBgColor, true, qiewer::editorshell::ToColorRef(fasticc::UiPalette::kProgressTrack), false, 0, 0.0f);

        RECT thumbRc{};
        SendMessageW(state.qualitySlider, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumbRc));
        const LONG thumbCenter = (thumbRc.left + thumbRc.right) / 2;
        if (thumbCenter > track.left) {
            RECT active{track.left, track.top, std::min(track.right, thumbCenter), track.bottom};
            qiewer::editorshell::PaintSmoothRoundRect(
                cd->hdc, active, r,
                kCardBgColor, true, disabled ? qiewer::editorshell::kTextDisabled : kAccentColor,
                false, 0, 0.0f);
        }
        return CDRF_SKIPDEFAULT;
    }
    if (cd->dwItemSpec == TBCD_THUMB) {
        RECT t = cd->rc;
        const int d = std::min(std::max(1, static_cast<int>(std::min(t.right - t.left, t.bottom - t.top))), ScaleDip(state, 10));
        const float cx = static_cast<float>(t.left + t.right) * 0.5f;
        const float cy = static_cast<float>(t.top + t.bottom) * 0.5f;
        const COLORREF fill = disabled ? qiewer::editorshell::kTextDisabled
            : ((cd->uItemState & CDIS_SELECTED) ? kAccentPressedColor
                : ((cd->uItemState & CDIS_HOT) ? kAccentHoverColor : kAccentColor));
        // Composite onto the actual channel, rather than erasing it with a square.
        qiewer::editorshell::PaintSmoothCircle(cd->hdc, cx, cy,
            static_cast<float>(d) * 0.5f, fill);
        return CDRF_SKIPDEFAULT;
    }
    return CDRF_DODEFAULT;
}

void CommitAndClose(SaveCopyDialogState& state, bool accepted) {
    if (accepted) {
        const SaveFormat format = SelectedFormat(state);
        std::wstring normalized;
        std::wstring err;
        if (!NormalizeSaveCopyBaseName(ReadFileNameText(state), format, normalized, &err, IsImageExtension)) {
            state.fileNameValid = false;
            state.fileNameError = err;
            SyncControlsForFormat(state);
            if (state.fileNameEdit) SetFocus(state.fileNameEdit);
            return;
        }
        const SaveCopyColorSpace effectiveColorSpace =
            (state.input.sourceIsCmyk && state.cmykRadio &&
             IsWindowEnabled(state.cmykRadio) &&
             SendMessageW(state.cmykRadio, BM_GETCHECK, 0, 0) == BST_CHECKED &&
             SaveFormatSupportsCmyk(format))
                ? SaveCopyColorSpace::Cmyk
                : SaveCopyColorSpace::Rgb;
        if (SaveCopySelectionLosesAlpha(state.input.hasMeaningfulAlpha, format, effectiveColorSpace)) {
            const SaveCopyFormatInfo* info = FindSaveCopyFormatInfo(format);
            const std::wstring fmtName = info ? info->shortLabel : L"所选格式";
            std::wstring message;
            if (!SaveFormatSupportsAlpha(format)) {
                message = L"当前图像包含透明通道信息。\n\n" + fmtName +
                    L" 格式不支持透明通道，保存后透明区域将被填充为白色，原透明信息会丢失。\n"
                    L"如需保留透明通道，建议取消并选择 PNG (*.png) 或 TIFF (*.tiff)。\n\n"
                    L"是否确认仍要保存为 " + fmtName + L"？";
            } else {
                message = L"当前图像包含透明通道信息。\n\n"
                    L"以 CMYK 色彩空间保存副本时将输出为不透明图像，透明区域将被填充为白色。\n"
                    L"如需保留透明通道，建议取消并切换为 RGB (sRGB) + PNG / TIFF。\n\n"
                    L"是否确认仍要继续保存？";
            }
            const int choice = MessageBoxW(
                state.hwnd,
                message.c_str(),
                L"透明信息提示",
                MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
            if (choice != IDYES) {
                if (state.formatCombo) SetFocus(state.formatCombo);
                return;
            }
        }
        state.result.accepted = true;
        state.result.format = format;
        state.result.jpegQuality = ReadQualityFromEdit(state);
        state.result.setAsEditDefaultFormat = state.setDefaultCheck &&
            SendMessageW(state.setDefaultCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (normalized.empty() || normalized == state.input.previewBaseName) {
            state.result.customBaseName.clear();
        } else {
            state.result.customBaseName = std::move(normalized);
        }
        state.result.colorSpace = effectiveColorSpace;
    } else {
        state.result.accepted = false;
    }
    state.done = true;
}

LRESULT CALLBACK SaveCopyDialogWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<SaveCopyDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<SaveCopyDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        state->hwnd = hwnd;
    }
    if (!state) return DefWindowProcW(hwnd, message, wParam, lParam);

    switch (message) {
        case WM_CREATE: {
            state->dpi = GetDpiForWindow(hwnd);
            if (state->dpi == 0u) state->dpi = 96u;
            const auto& l = state->layout;
            RefreshSaveCopyFonts(*state);

            state->bgBrush = CreateSolidBrush(kDialogBgColor);
            state->cardBrush = CreateSolidBrush(kCardBgColor);

            const auto makeChild = [&](const wchar_t* cls, const wchar_t* text, DWORD style,
                                       DWORD exStyle, int x, int y, int w, int h, UINT id,
                                       SaveCopyFontRole role = SaveCopyFontRole::Body) -> HWND {
                const RECT r = ScaleRectDip(*state, x, y, w, h);
                HWND child = CreateWindowExW(
                    exStyle, cls, text, WS_CHILD | WS_VISIBLE | style,
                    r.left, r.top, r.right - r.left, r.bottom - r.top, hwnd,
                    reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), state->instance, nullptr);
                if (child) {
                    state->placements.push_back({child, x, y, w, h, role});
                    if (HFONT font = FontForRole(*state, role)) {
                        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
                    }
                }
                return child;
            };

            const std::wstring sourceText = L"源文件：" +
                (state->input.sourceFileName.empty() ? std::wstring(L"当前图像") : state->input.sourceFileName);
            state->sourceLabel = makeChild(L"STATIC", sourceText.c_str(),
                SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS, 0,
                l.marginX, l.sourceY, l.cardW, l.sourceH, 0);

            makeChild(L"STATIC", L"文件名称", SS_LEFT | SS_CENTERIMAGE, 0,
                l.labelX, l.fileNameRowY, l.labelW, qiewer::editorshell::kInputHeight, 0);
            const std::wstring initialName = state->input.previewBaseName.empty()
                ? std::wstring(L"image_edited") : state->input.previewBaseName;
            state->fileNameEdit = makeChild(L"EDIT", initialName.c_str(),
                WS_TABSTOP | ES_AUTOHSCROLL, 0,
                l.fieldX, l.fileNameRowY, l.fileNameW, qiewer::editorshell::kInputHeight, kIdFileNameEdit);
            if (state->fileNameEdit) {
                SendMessageW(state->fileNameEdit, 0x1501u /* EM_SETCUEBANNER */, TRUE,
                    reinterpret_cast<LPARAM>(initialName.c_str()));
                EnableCenteredEditRoundedBorder(state->fileNameEdit, kCardBgColor);
            }

            makeChild(L"STATIC", L"图片格式", SS_LEFT | SS_CENTERIMAGE, 0,
                l.labelX, l.formatRowY, l.labelW, 28, 0);
            state->formatCombo = makeChild(WC_COMBOBOXW, L"",
                WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL, 0,
                l.fieldX, l.formatRowY, l.comboW, 180, kIdFormatCombo);
            if (state->formatCombo) {
                const int itemH = std::max(20, ScaleDip(*state, qiewer::editorshell::kInputHeight));
                SendMessageW(state->formatCombo, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), itemH);
                SendMessageW(state->formatCombo, CB_SETITEMHEIGHT, 0, itemH);
                SetWindowSubclass(state->formatCombo, SaveCopyComboSubclassProc, 1u,
                    reinterpret_cast<DWORD_PTR>(state));
            }
            for (const auto& info : kSaveCopyFormats) {
                SendMessageW(state->formatCombo, CB_ADDSTRING, 0,
                    reinterpret_cast<LPARAM>(info.label));
            }
            const int initialIdx = FormatIndexFromSaveFormat(state->input.initialFormat);
            SendMessageW(state->formatCombo, CB_SETCURSEL, static_cast<WPARAM>(initialIdx), 0);

            state->qualityLabel = makeChild(L"STATIC", L"JPEG 质量", SS_LEFT | SS_CENTERIMAGE, 0,
                l.labelX, l.qualityRowY, l.labelW, 28, 0);
            state->qualitySlider = makeChild(TRACKBAR_CLASSW, L"",
                WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 0,
                l.fieldX, l.qualityRowY, l.sliderW, 28, kIdQualitySlider);
            qiewer::editorshell::AttachPropertyTrackbarFullRepaint(state->qualitySlider);
            SendMessageW(state->qualitySlider, TBM_SETRANGE, TRUE, MAKELPARAM(60, 100));
            const int initQuality = std::clamp(state->input.initialJpegQuality, 60, 100);
            SendMessageW(state->qualitySlider, TBM_SETPOS, TRUE, initQuality);

            state->qualityEdit = makeChild(L"EDIT", std::to_wstring(initQuality).c_str(),
                WS_TABSTOP | ES_NUMBER | ES_RIGHT, 0,
                l.qualityEditX, l.qualityRowY, l.qualityEditW, 28, kIdQualityEdit);
            if (state->qualityEdit) {
                EnableCenteredEditRoundedBorder(state->qualityEdit, kCardBgColor);
                numeric_scrub::NumericScrubCallbacks cb;
                cb.unfocusTarget = hwnd;
                cb.forwardWheelToParent = false;
                cb.canInteract = [state] {
                    return state->qualityEdit && IsWindowEnabled(state->qualityEdit) != FALSE;
                };
                cb.getSpec = [] {
                    numeric_scrub::NumericScrubStepSpec spec{};
                    spec.minValue = 60.0;
                    spec.maxValue = 100.0;
                    spec.defaultValue = 95.0;
                    spec.normalStep = 1.0;
                    spec.normalPixelsPerStepDip = 4.0;
                    spec.shiftStep = 5.0;
                    spec.shiftPixelsPerStepDip = 12.0;
                    spec.ctrlStep = 1.0;
                    spec.ctrlPixelsPerStepDip = 12.0;
                    return spec;
                };
                cb.getValue = [state] {
                    return static_cast<double>(ReadQualityFromEdit(*state));
                };
                const auto applyQuality = [state](int q) {
                    const int clamped = std::clamp(q, 60, 100);
                    state->result.jpegQuality = clamped;
                    state->suppressQualitySync = true;
                    if (state->qualityEdit) {
                        SetWindowTextW(state->qualityEdit, std::to_wstring(clamped).c_str());
                        RedrawWindow(state->qualityEdit, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
                    }
                    if (state->qualitySlider) {
                        SendMessageW(state->qualitySlider, TBM_SETPOS, TRUE, clamped);
                    }
                    state->suppressQualitySync = false;
                };
                cb.onScrubValue = [applyQuality](double val, numeric_scrub::ScrubModifier) {
                    applyQuality(static_cast<int>(std::lround(val)));
                };
                cb.onEndScrub = [applyQuality](bool commit, bool changed, double startValue) {
                    if (!commit && changed) applyQuality(static_cast<int>(std::lround(startValue)));
                };
                cb.onReset = [applyQuality] {
                    applyQuality(95);
                };
                numeric_scrub::AttachNumericScrubEdit(state->qualityEdit, std::move(cb));
            }

            state->setDefaultCheck = makeChild(L"BUTTON", L"将此格式设为编辑模式默认格式",
                WS_TABSTOP | BS_AUTOCHECKBOX, 0,
                l.labelX, l.defaultCheckY, l.cardW - 28, 22, kIdSetDefaultFormat);

            if (l.hasColorCard) {
                state->cmykRadio = makeChild(L"BUTTON", L"CMYK（保留原图色彩空间）",
                    WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON, 0,
                    l.labelX, l.colorCardTop + 40, 212, 24, kIdColorSpaceCmyk);
                state->rgbRadio = makeChild(L"BUTTON", L"RGB（sRGB）",
                    WS_TABSTOP | BS_AUTORADIOBUTTON, 0,
                    l.labelX + 226, l.colorCardTop + 40, 174, 24, kIdColorSpaceRgb);
                state->colorSpaceHint = makeChild(L"STATIC", L"", SS_LEFT, 0,
                    l.labelX, l.colorCardTop + 68, l.cardW - 28, 32, 0, SaveCopyFontRole::Auxiliary);
                state->userPreferredCmyk =
                    (state->input.initialColorSpace != SaveCopyColorSpace::Rgb);
            } else {
                state->userPreferredCmyk = false;
            }

            state->formatHint = makeChild(L"STATIC", L"", SS_LEFT, 0,
                l.marginX + 2, l.hintY, l.cardW - 4, l.hintH, 0, SaveCopyFontRole::Auxiliary);

            state->cancelButton = makeChild(L"BUTTON", L"取消",
                WS_TABSTOP | BS_OWNERDRAW, 0,
                l.cancelX, l.buttonY, l.cancelW, l.buttonH, kIdSaveCopyCancel);
            state->confirmButton = makeChild(L"BUTTON", L"保存副本",
                WS_TABSTOP | BS_OWNERDRAW | BS_DEFPUSHBUTTON, 0,
                l.confirmX, l.buttonY, l.confirmW, l.buttonH, kIdSaveCopyConfirm);

            state->result.jpegQuality = initQuality;
            LayoutSaveCopyControls(*state);
            SyncControlsForFormat(*state);
            return 0;
        }

        case WM_DPICHANGED: {
            const UINT nextDpi = HIWORD(wParam);
            if (!nextDpi || nextDpi == state->dpi) return 0;
            state->scrollX = MulDiv(state->scrollX, nextDpi, state->dpi);
            state->scrollY = MulDiv(state->scrollY, nextDpi, state->dpi);
            state->dpi = nextDpi;
            RefreshSaveCopyFonts(*state);
            if (const auto* suggested = reinterpret_cast<const RECT*>(lParam)) {
                RECT frame{0, 0, ScaleDip(*state, state->layout.clientW), ScaleDip(*state, state->layout.clientH)};
                AdjustWindowRectExForDpi(&frame, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)) & ~(WS_HSCROLL | WS_VSCROLL), FALSE,
                    static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)), nextDpi);
                int w = frame.right - frame.left, h = frame.bottom - frame.top;
                int x = suggested->left, y = suggested->top;
                MONITORINFO monitor{sizeof(MONITORINFO)};
                if (GetMonitorInfoW(MonitorFromRect(suggested, MONITOR_DEFAULTTONEAREST), &monitor)) {
                    const int workW = monitor.rcWork.right - monitor.rcWork.left;
                    const int workH = monitor.rcWork.bottom - monitor.rcWork.top;
                    if (h > workH) w += GetSystemMetricsForDpi(SM_CXVSCROLL, nextDpi);
                    if (w > workW) h += GetSystemMetricsForDpi(SM_CYHSCROLL, nextDpi);
                    w = std::min(w, workW);
                    h = std::min(h, workH);
                    x = std::clamp(x, static_cast<int>(monitor.rcWork.left), static_cast<int>(monitor.rcWork.right) - w);
                    y = std::clamp(y, static_cast<int>(monitor.rcWork.top), static_cast<int>(monitor.rcWork.bottom) - h);
                }
                SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            LayoutSaveCopyControls(*state);
            RevealSaveCopyFocus(*state);
            return 0;
        }

        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED && !state->placements.empty()) LayoutSaveCopyControls(*state);
            return 0;
        case WM_VSCROLL:
            if (!lParam) { ScrollSaveCopyDialog(*state, SB_VERT, LOWORD(wParam)); return 0; }
            break;
        case WM_MOUSEWHEEL: {
            SCROLLINFO info{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE};
            if (GetScrollInfo(hwnd, SB_VERT, &info) && info.nMax + 1 > static_cast<int>(info.nPage)) {
                ScrollSaveCopyDialog(*state, SB_VERT, GET_WHEEL_DELTA_WPARAM(wParam) < 0 ? SB_LINEDOWN : SB_LINEUP);
                return 0;
            }
            break;
        }
        case WM_ERASEBKGND: {
            return 1;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc = ps.rcPaint;
            if (rc.right <= rc.left || rc.bottom <= rc.top) {
                GetClientRect(hwnd, &rc);
            }
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            HDC memDc = (w > 0 && h > 0) ? CreateCompatibleDC(hdc) : nullptr;
            HBITMAP memBmp = memDc ? CreateCompatibleBitmap(hdc, w, h) : nullptr;
            HGDIOBJ oldBmp = (memDc && memBmp) ? SelectObject(memDc, memBmp) : nullptr;
            const bool offscreen = memDc && memBmp && oldBmp;
            if (memDc && !offscreen) {
                if (memBmp) DeleteObject(memBmp);
                DeleteDC(memDc);
                memDc = nullptr;
                memBmp = nullptr;
            }
            HDC targetDc = offscreen ? memDc : hdc;
            if (offscreen) {
                SetViewportOrgEx(memDc, -rc.left, -rc.top, nullptr);
            }
            if (state->bgBrush) {
                FillRect(targetDc, &rc, state->bgBrush);
            }
            DrawRoundedCard(targetDc, *state, state->formatCardRect, L"输出文件与格式");
            DrawExtensionPill(targetDc, *state);
            if (state->layout.hasColorCard &&
                state->colorCardRect.right > state->colorCardRect.left) {
                DrawRoundedCard(targetDc, *state, state->colorCardRect, L"色彩空间");
            }
            if (state->dividerRect.right > state->dividerRect.left) {
                HGDIOBJ stockBrush = GetStockObject(DC_BRUSH);
                const COLORREF prevBrushColor = SetDCBrushColor(targetDc, kCardBorderColor);
                FillRect(targetDc, &state->dividerRect, static_cast<HBRUSH>(stockBrush));
                if (prevBrushColor != CLR_INVALID) {
                    SetDCBrushColor(targetDc, prevBrushColor);
                }
            }
            if (offscreen) {
                SetViewportOrgEx(memDc, 0, 0, nullptr);
                BitBlt(hdc, rc.left, rc.top, w, h, memDc, 0, 0, SRCCOPY);
                SelectObject(memDc, oldBmp);
                DeleteObject(memBmp);
                DeleteDC(memDc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkMode(hdc, OPAQUE);
            SetBkColor(hdc, kCardBgColor);
            const HWND child = reinterpret_cast<HWND>(lParam);
            SetTextColor(hdc, !IsWindowEnabled(child) ? qiewer::editorshell::kTextDisabled
                : (child == state->fileNameEdit && !state->fileNameValid ? kErrorTextColor : kBodyTextColor));
            return reinterpret_cast<INT_PTR>(state->cardBrush);
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND child = reinterpret_cast<HWND>(lParam);
            const bool onBackground = child == state->sourceLabel ||
                child == state->formatHint ||
                child == state->cancelButton ||
                child == state->confirmButton;
            const bool isError = child == state->formatHint && !state->fileNameValid;
            const bool mutedText = child == state->colorSpaceHint ||
                (child == state->formatHint && state->fileNameValid);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, !IsWindowEnabled(child) ? qiewer::editorshell::ToColorRef(fasticc::UiPalette::kTextDisabled)
                : (isError ? kErrorTextColor : (mutedText ? kMutedTextColor : kBodyTextColor)));
            return reinterpret_cast<INT_PTR>(onBackground ? state->bgBrush : state->cardBrush);
        }

        case WM_MEASUREITEM: {
            auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
            if (measure && measure->CtlType == ODT_COMBOBOX && measure->CtlID == kIdFormatCombo) {
                measure->itemHeight = static_cast<UINT>(std::max(20, ScaleDip(*state, 26)));
                return TRUE;
            }
            break;
        }

        case WM_DRAWITEM: {
            const auto* draw = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            if (draw && DrawSaveCopyComboItem(*state, *draw)) return TRUE;
            if (draw && draw->CtlType == ODT_BUTTON &&
                (draw->CtlID == kIdSaveCopyConfirm || draw->CtlID == kIdSaveCopyCancel)) {
                DrawOwnerButton(*state, *draw);
                return TRUE;
            }
            break;
        }

        case WM_NOTIFY: {
            const auto* hdr = reinterpret_cast<const NMHDR*>(lParam);
            if (hdr && hdr->hwndFrom == state->qualitySlider && hdr->code == NM_CUSTOMDRAW) {
                return HandleQualitySliderCustomDraw(*state, reinterpret_cast<const NMCUSTOMDRAW*>(lParam));
            }
            break;
        }

        case WM_HSCROLL: {
            if (!lParam) { ScrollSaveCopyDialog(*state, SB_HORZ, LOWORD(wParam)); return 0; }
            if (reinterpret_cast<HWND>(lParam) == state->qualitySlider && !state->suppressQualitySync) {
                const int pos = static_cast<int>(std::clamp<LRESULT>(
                    SendMessageW(state->qualitySlider, TBM_GETPOS, 0, 0), 60, 100));
                state->result.jpegQuality = pos;
                state->suppressQualitySync = true;
                if (state->qualityEdit) {
                    SetWindowTextW(state->qualityEdit, std::to_wstring(pos).c_str());
                }
                state->suppressQualitySync = false;
                return 0;
            }
            break;
        }

        case WM_COMMAND: {
            const UINT id = LOWORD(wParam);
            const UINT code = HIWORD(wParam);
            if (id == kIdFileNameEdit && code == EN_CHANGE) {
                SyncControlsForFormat(*state);
                return 0;
            }
            if (id == kIdFormatCombo && code == CBN_SELCHANGE) {
                SyncControlsForFormat(*state);
                return 0;
            }
            if (id == kIdQualityEdit && code == EN_CHANGE && !state->suppressQualitySync) {
                wchar_t buf[32]{};
                GetWindowTextW(state->qualityEdit, buf, static_cast<int>(std::size(buf)));
                wchar_t* end = nullptr;
                const long parsed = std::wcstol(buf, &end, 10);
                if (end && end != buf && parsed >= 60 && parsed <= 100) {
                    state->result.jpegQuality = static_cast<int>(parsed);
                    state->suppressQualitySync = true;
                    if (state->qualitySlider) {
                        SendMessageW(state->qualitySlider, TBM_SETPOS, TRUE, parsed);
                    }
                    state->suppressQualitySync = false;
                }
                return 0;
            }
            if ((id == kIdColorSpaceCmyk || id == kIdColorSpaceRgb) && code == BN_CLICKED) {
                state->userPreferredCmyk = (id == kIdColorSpaceCmyk);
                SyncControlsForFormat(*state);
                return 0;
            }
            if (id == kIdSaveCopyConfirm && code == BN_CLICKED) {
                CommitAndClose(*state, true);
                return 0;
            }
            if (id == kIdSaveCopyCancel && code == BN_CLICKED) {
                CommitAndClose(*state, false);
                return 0;
            }
            break;
        }

        case WM_MOUSEMOVE: {
            if (!state->trackingMouseLeave) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                state->trackingMouseLeave = TrackMouseEvent(&tme) != FALSE;
            }
            POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            HWND child = ChildWindowFromPointEx(hwnd, pt, CWP_SKIPINVISIBLE);
            HWND nextHover = (child == state->confirmButton || child == state->cancelButton)
                ? child : nullptr;
            if (nextHover != state->hoveredButton) {
                HWND prev = state->hoveredButton;
                state->hoveredButton = nextHover;
                if (prev) InvalidateRect(prev, nullptr, FALSE);
                if (nextHover) InvalidateRect(nextHover, nullptr, FALSE);
            }
            break;
        }

        case WM_MOUSELEAVE: {
            state->trackingMouseLeave = false;
            if (state->hoveredButton) {
                HWND prev = state->hoveredButton;
                state->hoveredButton = nullptr;
                InvalidateRect(prev, nullptr, FALSE);
            }
            break;
        }

        case WM_CLOSE:
            CommitAndClose(*state, false);
            return 0;

        case WM_DESTROY:
            if (state->font) { DeleteObject(state->font); state->font = nullptr; }
            if (state->boldFont) { DeleteObject(state->boldFont); state->boldFont = nullptr; }
            if (state->smallFont) { DeleteObject(state->smallFont); state->smallFont = nullptr; }
            if (state->bgBrush) { DeleteObject(state->bgBrush); state->bgBrush = nullptr; }
            if (state->cardBrush) { DeleteObject(state->cardBrush); state->cardBrush = nullptr; }
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

}  // namespace

SaveCopyDialogResult ShowSaveCopyOptionsDialog(
    HWND owner,
    HINSTANCE instance,
    const SaveCopyDialogInput& input) {
    SaveCopyDialogState state{};
    state.owner = owner;
    state.instance = instance ? instance : GetModuleHandleW(nullptr);
    state.input = input;
    state.layout = ComputeSaveCopyDialogLayout(input.sourceIsCmyk);
    state.result.format = input.initialFormat;
    state.result.colorSpace = input.initialColorSpace;
    state.result.jpegQuality = std::clamp(input.initialJpegQuality, 60, 100);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = SaveCopyDialogWndProc;
    wc.hInstance = state.instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kSaveCopyDialogClassName;
    RegisterClassExW(&wc);

    const UINT ownerDpi = (owner && IsWindow(owner)) ? GetDpiForWindow(owner) : 96u;
    const UINT dpi = ownerDpi ? ownerDpi : 96u;
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    const DWORD exStyle = WS_EX_DLGMODALFRAME;

    RECT desired{0, 0, MulDiv(state.layout.clientW, static_cast<int>(dpi), 96),
                 MulDiv(state.layout.clientH, static_cast<int>(dpi), 96)};
    AdjustWindowRectExForDpi(&desired, style, FALSE, exStyle, dpi);
    int windowWidth = desired.right - desired.left;
    int windowHeight = desired.bottom - desired.top;

    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    RECT workArea{};
    HMONITOR monitor = (owner && IsWindow(owner))
        ? MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST)
        : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (monitor && GetMonitorInfoW(monitor, &monitorInfo)) {
        workArea = monitorInfo.rcWork;
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    }
    const int workW = workArea.right - workArea.left;
    const int workH = workArea.bottom - workArea.top;
    if (windowHeight > workH) windowWidth += GetSystemMetricsForDpi(SM_CXVSCROLL, dpi);
    if (windowWidth > workW) windowHeight += GetSystemMetricsForDpi(SM_CYHSCROLL, dpi);
    windowWidth = std::min(windowWidth, workW);
    windowHeight = std::min(windowHeight, workH);
    if (owner && IsWindow(owner)) {
        RECT ownerRect{};
        if (GetWindowRect(owner, &ownerRect)) {
            x = ownerRect.left + ((ownerRect.right - ownerRect.left) - windowWidth) / 2;
            y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - windowHeight) / 2;
        }
    }
    if (x == CW_USEDEFAULT) {
        x = workArea.left + ((workArea.right - workArea.left) - windowWidth) / 2;
        y = workArea.top + ((workArea.bottom - workArea.top) - windowHeight) / 2;
    }
    x = std::clamp(x, static_cast<int>(workArea.left),
        std::max<int>(workArea.left, workArea.right - windowWidth));
    y = std::clamp(y, static_cast<int>(workArea.top),
        std::max<int>(workArea.top, workArea.bottom - windowHeight));

    HWND dialog = CreateWindowExW(
        exStyle, kSaveCopyDialogClassName, L"保存副本",
        style | WS_HSCROLL | WS_VSCROLL, x, y, windowWidth, windowHeight,
        owner, nullptr, state.instance, &state);
    if (!dialog) return {};

    const bool ownerWasEnabled = owner && IsWindow(owner) && IsWindowEnabled(owner);
    if (ownerWasEnabled) EnableWindow(owner, FALSE);
    ShowWindow(dialog, SW_SHOWNORMAL);
    UpdateWindow(dialog);
    if (state.fileNameEdit) {
        SetFocus(state.fileNameEdit);
        SendMessageW(state.fileNameEdit, EM_SETSEL, 0, -1);
        RevealSaveCopyFocus(state);
    }

    MSG msg{};
    while (!state.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (numeric_scrub::RouteNumericScrubMessage(msg)) continue;
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            if (numeric_scrub::CancelActiveNumericScrub(GetCapture())) {
                continue;
            }
            CommitAndClose(state, false);
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            const bool comboDropped = state.formatCombo &&
                SendMessageW(state.formatCombo, CB_GETDROPPEDSTATE, 0, 0) != FALSE;
            if (!comboDropped && state.fileNameValid) {
                CommitAndClose(state, true);
                if (state.done) break;
                continue;
            }
        }
        HWND beforeFocus = GetFocus();
        if (IsDialogMessageW(dialog, &msg)) {
            if (!state.done && GetFocus() != beforeFocus) RevealSaveCopyFocus(state);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (ownerWasEnabled && IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
    }
    if (IsWindow(dialog)) DestroyWindow(dialog);
    return state.result;
}

}  // namespace fasticc
