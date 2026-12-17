#include "win32_dialogs.h"

#include <algorithm>
#include <iterator>

namespace fasticc {
namespace {

struct CenterMessageBoxHookState {
    HHOOK hook = nullptr;
    HWND owner = nullptr;
    LPCWSTR caption = nullptr;
    CenterMessageBoxHookState* previous = nullptr;
};

thread_local CenterMessageBoxHookState* gCenterMessageBoxState = nullptr;

LRESULT CALLBACK CenterMessageBoxCbtProc(int code, WPARAM wParam, LPARAM lParam) {
    CenterMessageBoxHookState* const state = gCenterMessageBoxState;
    if (code == HCBT_ACTIVATE && state && state->hook) {
        const HWND dialog = reinterpret_cast<HWND>(wParam);
        const HWND owner = state->owner && IsWindow(state->owner)
            ? GetAncestor(state->owner, GA_ROOT) : nullptr;
        wchar_t className[16]{};
        // The thread-wide hook also sees unrelated window activations. Only
        // consume it for the expected native dialog; leave other windows alone.
        if (!GetClassNameW(dialog, className, static_cast<int>(std::size(className))) ||
            lstrcmpW(className, L"#32770") != 0 || GetWindow(dialog, GW_OWNER) != owner) {
            return CallNextHookEx(nullptr, code, wParam, lParam);
        }
        if (state->caption) {
            wchar_t caption[256]{};
            if (GetWindowTextLengthW(dialog) >= static_cast<int>(std::size(caption)))
                return CallNextHookEx(nullptr, code, wParam, lParam);
            GetWindowTextW(dialog, caption, static_cast<int>(std::size(caption)));
            if (lstrcmpW(caption, state->caption) != 0)
                return CallNextHookEx(nullptr, code, wParam, lParam);
        }
        // Detach before moving the window so reentrant activation cannot
        // reposition it again or consume an outer message box's hook.
        UnhookWindowsHookEx(state->hook);
        state->hook = nullptr;
        RECT dialogRect{};
        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(monitorInfo);
        const HMONITOR monitor = MonitorFromWindow(owner ? owner : dialog, MONITOR_DEFAULTTONEAREST);
        if (GetWindowRect(dialog, &dialogRect) && monitor && GetMonitorInfoW(monitor, &monitorInfo)) {
            RECT anchor = monitorInfo.rcWork;
            RECT ownerRect{};
            if (owner && GetWindowRect(owner, &ownerRect)) anchor = ownerRect;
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
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

}  // namespace

int ShowCenteredMessageBox(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type) {
    CenterMessageBoxHookState state{};
    state.owner = owner;
    state.caption = caption;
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
