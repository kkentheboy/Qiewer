#include "win32_dialogs.h"

#include <algorithm>

namespace fasticc {
namespace {

struct CenterMessageBoxHookState {
    HHOOK hook = nullptr;
    HWND owner = nullptr;
    CenterMessageBoxHookState* previous = nullptr;
};

thread_local CenterMessageBoxHookState* gCenterMessageBoxState = nullptr;

LRESULT CALLBACK CenterMessageBoxCbtProc(int code, WPARAM wParam, LPARAM lParam) {
    CenterMessageBoxHookState* const state = gCenterMessageBoxState;
    if (code == HCBT_ACTIVATE) {
        HWND dialog = reinterpret_cast<HWND>(wParam);
        RECT dialogRect{};
        RECT anchor{};
        if (GetWindowRect(dialog, &dialogRect)) {
            if (state && state->owner && IsWindow(state->owner)) {
                GetWindowRect(state->owner, &anchor);
            } else {
                SystemParametersInfoW(SPI_GETWORKAREA, 0, &anchor, 0);
            }
            MONITORINFO monitorInfo{};
            monitorInfo.cbSize = sizeof(monitorInfo);
            const HMONITOR monitor = MonitorFromWindow(
                state && state->owner && IsWindow(state->owner) ? state->owner : dialog,
                MONITOR_DEFAULTTONEAREST);
            if (monitor && GetMonitorInfoW(monitor, &monitorInfo)) {
                const LONG width = dialogRect.right - dialogRect.left;
                const LONG height = dialogRect.bottom - dialogRect.top;
                LONG x = anchor.left + ((anchor.right - anchor.left) - width) / 2;
                LONG y = anchor.top + ((anchor.bottom - anchor.top) - height) / 2;
                x = std::clamp<LONG>(x, monitorInfo.rcWork.left,
                    std::max<LONG>(monitorInfo.rcWork.left, monitorInfo.rcWork.right - width));
                y = std::clamp<LONG>(y, monitorInfo.rcWork.top,
                    std::max<LONG>(monitorInfo.rcWork.top, monitorInfo.rcWork.bottom - height));
                SetWindowPos(dialog, nullptr, x, y, 0, 0,
                    SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        if (state && state->hook) {
            UnhookWindowsHookEx(state->hook);
            state->hook = nullptr;
        }
    }
    return CallNextHookEx(state ? state->hook : nullptr, code, wParam, lParam);
}

}  // namespace

int ShowCenteredMessageBox(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type) {
    CenterMessageBoxHookState state{};
    state.owner = owner;
    state.previous = gCenterMessageBoxState;
    gCenterMessageBoxState = &state;
    state.hook = SetWindowsHookExW(WH_CBT, CenterMessageBoxCbtProc, nullptr, GetCurrentThreadId());
    const int result = ::MessageBoxW(owner, text, caption, type);
    if (state.hook) {
        UnhookWindowsHookEx(state.hook);
        state.hook = nullptr;
    }
    gCenterMessageBoxState = state.previous;
    return result;
}

}  // namespace fasticc
