#pragma once

#include "editor_shell_theme.h"

#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <cstdint>

namespace fasticc {

constexpr UINT_PTR kCenteredEditSubclassId = 0x45444954; // 'EDIT'
constexpr DWORD_PTR kCenteredEditRoundedFrameFlag = 0x10000u;
constexpr wchar_t kCenteredEditBaseColorProp[] = L"QiewerCenteredEditBaseColor";
constexpr wchar_t kCenteredEditCombinedBoxProp[] = L"QiewerCombinedBoxMember";

inline int CenteredEditFrameThicknessPx(UINT dpi, bool focused, int focusedFrameDip = 1) noexcept {
    if (!focused || focusedFrameDip <= 1) return 1;
    const int effectiveDpi = dpi > 0u ? static_cast<int>(dpi) : 96;
    return std::max(1, MulDiv(focusedFrameDip, effectiveDpi, 96));
}

inline LRESULT CALLBACK CenteredEditSubclassProc(
    HWND hwnd,
    UINT message,
    WPARAM wParam,
    LPARAM lParam,
    UINT_PTR uIdSubclass,
    DWORD_PTR refData) {
    const bool roundedFrame = (refData & kCenteredEditRoundedFrameFlag) != 0u;
    const DWORD_PTR drawFrame = roundedFrame ? 0u : refData;
    switch (message) {
        case WM_NCCALCSIZE: {
            if (wParam || drawFrame || roundedFrame) {
                RECT& client = wParam ? reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0]
                    : *reinterpret_cast<RECT*>(lParam);
                const LONG style = GetWindowLongW(hwnd, GWL_STYLE);
                const LONG exStyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
                const bool hasNativeBorder = !drawFrame && !roundedFrame && (style & WS_BORDER) != 0 &&
                    (exStyle & WS_EX_CLIENTEDGE) == 0;
                const LRESULT nativeResult = hasNativeBorder
                    ? DefSubclassProc(hwnd, message, wParam, lParam) : 0;
                if (roundedFrame) {
                    const UINT dpi = GetDpiForWindow(hwnd);
                    const int effectiveDpi = dpi > 0u ? static_cast<int>(dpi) : 96;
                    const int insetX = std::max(3, MulDiv(5, effectiveDpi, 96));
                    const int insetY = std::max(1, MulDiv(2, effectiveDpi, 96));
                    if (client.right - client.left > insetX * 2) {
                        client.left += insetX;
                        client.right -= insetX;
                    }
                    if (client.bottom - client.top > insetY * 2) {
                        client.top += insetY;
                        client.bottom -= insetY;
                    }
                } else if (drawFrame) {
                    const int frameDip = std::max(2, static_cast<int>(drawFrame));
                    const UINT dpi = GetDpiForWindow(hwnd);
                    const int inset = std::max(1, MulDiv(frameDip, static_cast<int>(dpi > 0u ? dpi : 96u), 96));
                    InflateRect(&client, -inset, -inset);
                }
                HDC dc = GetDC(hwnd);
                HFONT font = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
                HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
                TEXTMETRICW tm{};
                GetTextMetricsW(dc, &tm);
                if (old) SelectObject(dc, old);
                ReleaseDC(hwnd, dc);
                const int totalH = client.bottom - client.top;
                const int fontH = tm.tmHeight > 0 ? tm.tmHeight : 14;
                if (totalH > fontH) {
                    const int padTop = (totalH - fontH) / 2;
                    client.top += padTop;
                    client.bottom = client.top + fontH;
                }
                return nativeResult;
            }
            break;
        }
        case WM_NCHITTEST:
            return HTCLIENT;
        case WM_NCPAINT: {
            // WM_NCCALCSIZE moves the vertical padding into non-client space so
            // a single-line EDIT can keep its text vertically centered. Borderless
            // edits fill all non-client padding with the WM_CTLCOLOREDIT brush.
            // WS_BORDER edits keep the native frame and fill only the top/bottom
            // padding inside it. Client-edge edits retain native painting unchanged.
            const LONG style = GetWindowLongW(hwnd, GWL_STYLE);
            const LONG exStyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
            if ((exStyle & WS_EX_CLIENTEDGE) != 0)
                return DefSubclassProc(hwnd, message, wParam, lParam);
            const bool hasNativeBorder = !roundedFrame && (style & WS_BORDER) != 0;
            const LRESULT nativeResult = (drawFrame || roundedFrame)
                ? 0 : DefSubclassProc(hwnd, message, wParam, lParam);

            RECT windowRect{};
            RECT clientRect{};
            if (!GetWindowRect(hwnd, &windowRect) || !GetClientRect(hwnd, &clientRect))
                return nativeResult;

            POINT clientOrigin{0, 0};
            if (!ClientToScreen(hwnd, &clientOrigin))
                return nativeResult;

            const LONG windowWidth = std::max<LONG>(0, windowRect.right - windowRect.left);
            const LONG windowHeight = std::max<LONG>(0, windowRect.bottom - windowRect.top);
            const LONG clientLeft = std::clamp<LONG>(clientOrigin.x - windowRect.left, 0, windowWidth);
            const LONG clientTop = std::clamp<LONG>(clientOrigin.y - windowRect.top, 0, windowHeight);
            const LONG clientRight = std::clamp<LONG>(
                clientLeft + (clientRect.right - clientRect.left), 0, windowWidth);
            const LONG clientBottom = std::clamp<LONG>(
                clientTop + (clientRect.bottom - clientRect.top), 0, windowHeight);

            HDC dc = GetWindowDC(hwnd);
            if (!dc) return nativeResult;

            if (roundedFrame) {
                ExcludeClipRect(dc, clientLeft, clientTop, clientRight, clientBottom);
                const UINT dpi = GetDpiForWindow(hwnd);
                const float scale = static_cast<float>(dpi > 0u ? dpi : 96u) / 96.0f;
                const bool focused = GetFocus() == hwnd;
                const HANDLE rawBase = GetPropW(hwnd, kCenteredEditBaseColorProp);
                const COLORREF baseColor = rawBase
                    ? static_cast<COLORREF>(reinterpret_cast<std::uintptr_t>(rawBase) & 0x00FFFFFFu)
                    : RGB(255, 255, 255);
                const COLORREF borderColor = focused
                    ? qiewer::editorshell::kToolAccent
                    : qiewer::editorshell::kControlBorder;
                const RECT bounds{0, 0, windowWidth, windowHeight};
                qiewer::editorshell::PaintSmoothRoundRect(
                    dc,
                    bounds,
                    static_cast<float>(qiewer::editorshell::kInputRadius) * scale,
                    baseColor,
                    true,
                    RGB(255, 255, 255),
                    true,
                    borderColor,
                    std::max(1.0f, 1.0f * scale));
                ReleaseDC(hwnd, dc);
                return 0;
            }

            HWND parent = GetParent(hwnd);
            HBRUSH brush = nullptr;
            if (parent) {
                brush = reinterpret_cast<HBRUSH>(SendMessageW(
                    parent, WM_CTLCOLOREDIT, reinterpret_cast<WPARAM>(dc),
                    reinterpret_cast<LPARAM>(hwnd)));
            }
            if (!brush) brush = reinterpret_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));

            if (drawFrame) {
                if (GetPropW(hwnd, kCenteredEditCombinedBoxProp) != nullptr) {
                    ExcludeClipRect(dc, clientLeft, clientTop, clientRight, clientBottom);
                    RECT bounds{0, 0, windowWidth, windowHeight};
                    FillRect(dc, &bounds, brush);
                    ReleaseDC(hwnd, dc);
                    return 0;
                }
                // Paint the complete padding and frame together. Native EDIT
                // theme repainting must not overwrite one edge on focus changes.
                ExcludeClipRect(dc, clientLeft, clientTop, clientRight, clientBottom);
                RECT bounds{0, 0, windowWidth, windowHeight};
                FillRect(dc, &bounds, brush);
                const bool focused = GetFocus() == hwnd;
                const int focusedFrameDip = std::max(1, static_cast<int>(drawFrame));
                const int thickness = CenteredEditFrameThicknessPx(
                    GetDpiForWindow(hwnd), focused, focusedFrameDip);
                const HBRUSH frame = reinterpret_cast<HBRUSH>(GetStockObject(DC_BRUSH));
                // Use system contrast colors, including Windows high-contrast
                // overrides, instead of a fixed focus brown on every theme.
                const COLORREF oldColor = SetDCBrushColor(dc,
                    focused ? GetSysColor(COLOR_HIGHLIGHT) : GetSysColor(COLOR_3DSHADOW));
                RECT frameBounds = bounds;
                for (int layer = 0; layer < thickness &&
                     frameBounds.right > frameBounds.left &&
                     frameBounds.bottom > frameBounds.top; ++layer) {
                    FrameRect(dc, &frameBounds, frame);
                    InflateRect(&frameBounds, -1, -1);
                }
                SetDCBrushColor(dc, oldColor);
                ReleaseDC(hwnd, dc);
                return 0;
            }

            UINT dpi = GetDpiForWindow(hwnd);
            if (dpi == 0u) dpi = 96u;
            const int frameLeft = hasNativeBorder
                ? std::max(1, GetSystemMetricsForDpi(SM_CXBORDER, dpi)) : 0;
            const int frameTop = hasNativeBorder
                ? std::max(1, GetSystemMetricsForDpi(SM_CYBORDER, dpi)) : 0;
            const int frameRight = hasNativeBorder ? frameLeft : 0;
            const int frameBottom = hasNativeBorder ? frameTop : 0;
            if (clientTop > frameTop) {
                RECT strip{frameLeft, frameTop, windowWidth - frameRight, clientTop};
                FillRect(dc, &strip, brush);
            }
            if (clientBottom < windowHeight - frameBottom) {
                RECT strip{frameLeft, clientBottom, windowWidth - frameRight, windowHeight - frameBottom};
                FillRect(dc, &strip, brush);
            }
            if (clientLeft > frameLeft && clientBottom > clientTop) {
                RECT strip{frameLeft, clientTop, clientLeft, clientBottom};
                FillRect(dc, &strip, brush);
            }
            if (clientRight < windowWidth - frameRight && clientBottom > clientTop) {
                RECT strip{clientRight, clientTop, windowWidth - frameRight, clientBottom};
                FillRect(dc, &strip, brush);
            }
            ReleaseDC(hwnd, dc);
            return nativeResult;
        }
        case WM_PAINT: {
            const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
            SendMessageW(hwnd, WM_NCPAINT, 1, 0);
            return result;
        }
        case WM_ERASEBKGND: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            HWND parent = GetParent(hwnd);
            HBRUSH brush = nullptr;
            if (parent) {
                brush = reinterpret_cast<HBRUSH>(SendMessageW(
                    parent, WM_CTLCOLOREDIT, reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(hwnd)));
            }
            if (!brush) brush = reinterpret_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
            FillRect(dc, &rc, brush);
            return 1;
        }
        case WM_SETFONT: {
            LRESULT res = DefSubclassProc(hwnd, message, wParam, lParam);
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            InvalidateRect(hwnd, nullptr, TRUE);
            return res;
        }
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            if (drawFrame || roundedFrame) {
                const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
                RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
                if (GetPropW(hwnd, kCenteredEditCombinedBoxProp) != nullptr) {
                    if (HWND parent = GetParent(hwnd)) {
                        RECT wr{};
                        if (GetWindowRect(hwnd, &wr)) {
                            MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&wr), 2);
                            InflateRect(&wr, 28, 6);
                            InvalidateRect(parent, &wr, FALSE);
                        }
                    }
                }
                return result;
            }
            break;
        case WM_NCDESTROY:
            RemovePropW(hwnd, kCenteredEditBaseColorProp);
            RemovePropW(hwnd, kCenteredEditCombinedBoxProp);
            RemoveWindowSubclass(hwnd, CenteredEditSubclassProc, uIdSubclass);
            break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

inline int GetCenteredEditFocusedFrameDip(HWND hwnd) noexcept {
    if (!hwnd || !IsWindow(hwnd)) return 0;
    DWORD_PTR refData = 0u;
    if (!GetWindowSubclass(hwnd, CenteredEditSubclassProc, kCenteredEditSubclassId, &refData)) {
        return 0;
    }
    if ((refData & kCenteredEditRoundedFrameFlag) != 0u) return 1;
    return static_cast<int>(refData);
}

inline bool SetCenteredEditCombinedBoxMember(HWND hwnd, bool enabled) noexcept {
    if (!hwnd || !IsWindow(hwnd)) return false;
    if (enabled) {
        return SetPropW(hwnd, kCenteredEditCombinedBoxProp, reinterpret_cast<HANDLE>(1)) != FALSE;
    }
    RemovePropW(hwnd, kCenteredEditCombinedBoxProp);
    return true;
}

inline bool SetCenteredEditRoundedBorderBaseColor(HWND hwnd, COLORREF baseColor) noexcept {
    if (!hwnd || !IsWindow(hwnd)) return false;
    const auto tagged = static_cast<std::uintptr_t>(baseColor & 0x00FFFFFFu) |
        static_cast<std::uintptr_t>(0x01000000u);
    return SetPropW(hwnd, kCenteredEditBaseColorProp, reinterpret_cast<HANDLE>(tagged)) != FALSE;
}

inline bool EnableCenteredEditRoundedBorder(
    HWND hwnd,
    COLORREF baseColor = RGB(255, 255, 255)) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    const LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    if ((style & ES_MULTILINE) != 0) return false;
    if ((style & WS_BORDER) != 0) {
        SetWindowLongW(hwnd, GWL_STYLE, style & ~WS_BORDER);
    }
    SetCenteredEditRoundedBorderBaseColor(hwnd, baseColor);
    if (!SetWindowSubclass(hwnd, CenteredEditSubclassProc, kCenteredEditSubclassId,
            kCenteredEditRoundedFrameFlag)) {
        return false;
    }
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ERASE);
    return true;
}

inline bool MakeEditControlVerticallyCentered(
    HWND hwnd,
    bool drawFrame = false,
    int focusedFrameDip = 1) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    const LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    if ((style & ES_MULTILINE) != 0) return false;
    const DWORD_PTR refData = drawFrame
        ? static_cast<DWORD_PTR>(std::max(1, focusedFrameDip)) : 0u;
    if (!SetWindowSubclass(hwnd, CenteredEditSubclassProc, kCenteredEditSubclassId, refData))
        return false;
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    InvalidateRect(hwnd, nullptr, TRUE);
    return true;
}

} // namespace fasticc
