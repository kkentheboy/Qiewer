#pragma once

#include <windows.h>
#include <commctrl.h>
#include <algorithm>

namespace fasticc {

constexpr UINT_PTR kCenteredEditSubclassId = 0x45444954; // 'EDIT'

inline LRESULT CALLBACK CenteredEditSubclassProc(
    HWND hwnd,
    UINT message,
    WPARAM wParam,
    LPARAM lParam,
    UINT_PTR uIdSubclass,
    DWORD_PTR /*dwRefData*/) {
    switch (message) {
        case WM_NCCALCSIZE: {
            if (wParam) {
                NCCALCSIZE_PARAMS* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                HDC dc = GetDC(hwnd);
                HFONT font = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
                HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
                TEXTMETRICW tm{};
                GetTextMetricsW(dc, &tm);
                if (old) SelectObject(dc, old);
                ReleaseDC(hwnd, dc);
                const int totalH = p->rgrc[0].bottom - p->rgrc[0].top;
                const int fontH = tm.tmHeight > 0 ? tm.tmHeight : 14;
                if (totalH > fontH) {
                    const int padTop = (totalH - fontH) / 2;
                    p->rgrc[0].top += padTop;
                    p->rgrc[0].bottom = p->rgrc[0].top + fontH;
                }
                return 0;
            }
            break;
        }
        case WM_NCHITTEST:
            return HTCLIENT;
        case WM_NCPAINT: {
            // WM_NCCALCSIZE moves the vertical padding into non-client space so
            // a single-line EDIT can keep its text vertically centered. Borderless
            // edit controls (thumbnail search + crop dimensions) have no native
            // frame to paint there; DefWindowProc may therefore expose stale/dark
            // compositor pixels in the top/bottom padding. Paint only that
            // non-client padding with the same brush returned by WM_CTLCOLOREDIT.
            // Bordered/client-edge edits keep the native non-client painter.
            const LONG style = GetWindowLongW(hwnd, GWL_STYLE);
            const LONG exStyle = GetWindowLongW(hwnd, GWL_EXSTYLE);
            if ((style & WS_BORDER) != 0 || (exStyle & WS_EX_CLIENTEDGE) != 0)
                return DefSubclassProc(hwnd, message, wParam, lParam);

            RECT windowRect{};
            RECT clientRect{};
            if (!GetWindowRect(hwnd, &windowRect) || !GetClientRect(hwnd, &clientRect))
                return DefSubclassProc(hwnd, message, wParam, lParam);

            POINT clientOrigin{0, 0};
            if (!ClientToScreen(hwnd, &clientOrigin))
                return DefSubclassProc(hwnd, message, wParam, lParam);

            const LONG windowWidth = std::max<LONG>(0, windowRect.right - windowRect.left);
            const LONG windowHeight = std::max<LONG>(0, windowRect.bottom - windowRect.top);
            const LONG clientLeft = std::clamp<LONG>(clientOrigin.x - windowRect.left, 0, windowWidth);
            const LONG clientTop = std::clamp<LONG>(clientOrigin.y - windowRect.top, 0, windowHeight);
            const LONG clientRight = std::clamp<LONG>(
                clientLeft + (clientRect.right - clientRect.left), 0, windowWidth);
            const LONG clientBottom = std::clamp<LONG>(
                clientTop + (clientRect.bottom - clientRect.top), 0, windowHeight);

            HDC dc = GetWindowDC(hwnd);
            if (!dc) return 0;
            HWND parent = GetParent(hwnd);
            HBRUSH brush = nullptr;
            if (parent) {
                brush = reinterpret_cast<HBRUSH>(SendMessageW(
                    parent, WM_CTLCOLOREDIT, reinterpret_cast<WPARAM>(dc),
                    reinterpret_cast<LPARAM>(hwnd)));
            }
            if (!brush) brush = reinterpret_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));

            RECT strip{};
            if (clientTop > 0) {
                strip = RECT{0, 0, windowWidth, clientTop};
                FillRect(dc, &strip, brush);
            }
            if (clientBottom < windowHeight) {
                strip = RECT{0, clientBottom, windowWidth, windowHeight};
                FillRect(dc, &strip, brush);
            }
            if (clientLeft > 0 && clientBottom > clientTop) {
                strip = RECT{0, clientTop, clientLeft, clientBottom};
                FillRect(dc, &strip, brush);
            }
            if (clientRight < windowWidth && clientBottom > clientTop) {
                strip = RECT{clientRight, clientTop, windowWidth, clientBottom};
                FillRect(dc, &strip, brush);
            }
            ReleaseDC(hwnd, dc);
            return 0;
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
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, CenteredEditSubclassProc, uIdSubclass);
            break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

inline bool MakeEditControlVerticallyCentered(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    const LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    if ((style & ES_MULTILINE) != 0) return false;
    SetWindowSubclass(hwnd, CenteredEditSubclassProc, kCenteredEditSubclassId, 0);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    InvalidateRect(hwnd, nullptr, TRUE);
    return true;
}

} // namespace fasticc
