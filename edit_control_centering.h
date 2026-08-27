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
        case WM_NCPAINT:
            // WM_NCCALCSIZE deliberately turns the vertical padding into
            // non-client space. Let the native EDIT control paint that whole
            // area, including its focus/unfocused border. Painting the padding
            // with the parent's white brush erased the top/bottom border and
            // left two isolated black side bars until the next focus repaint.
            return DefSubclassProc(hwnd, message, wParam, lParam);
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
