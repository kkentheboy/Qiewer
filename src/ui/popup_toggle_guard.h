#pragma once

#include <windows.h>

namespace fasticc {

// Presentation-only toggle guard for button-triggered popup menus and pickers.
// Owns no session, document, or business state; prevents a dismissal click on
// the trigger button from immediately reopening the same popup.
struct PopupButtonToggleGuard {
    HWND suppressedButton = nullptr;
    ULONGLONG suppressedAtMs = 0u;

    static constexpr ULONGLONG kSuppressWindowMs = 300u;

    static bool ConsumeQueuedTriggerClick(HWND triggerButton) noexcept {
        if (!triggerButton || !IsWindow(triggerButton)) return false;
        bool consumed = false;
        MSG msg{};
        for (const UINT message : {WM_LBUTTONDOWN, WM_LBUTTONDBLCLK}) {
            while (PeekMessageW(&msg, nullptr, message, message, PM_NOREMOVE)) {
                if (msg.hwnd != triggerButton) break;
                if (!PeekMessageW(&msg, nullptr, message, message, PM_REMOVE)) break;
                consumed = true;
            }
        }
        return consumed;
    }

    bool OnModalPopupDismissed(HWND triggerButton, bool itemSelected) noexcept {
        Clear();
        if (itemSelected || !triggerButton || !IsWindow(triggerButton)) return false;

        bool consumed = ConsumeQueuedTriggerClick(triggerButton);
        if (GetCapture() == triggerButton) {
            ReleaseCapture();
            SendMessageW(triggerButton, BM_SETSTATE, FALSE, 0);
            consumed = true;
        } else if ((SendMessageW(triggerButton, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0) {
            SendMessageW(triggerButton, BM_SETSTATE, FALSE, 0);
            consumed = true;
        }
        if (consumed) return true;

        POINT cursor{};
        RECT rc{};
        if (GetCursorPos(&cursor) && GetWindowRect(triggerButton, &rc) &&
            PtInRect(&rc, cursor) && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) {
            suppressedButton = triggerButton;
            suppressedAtMs = GetTickCount64();
            return true;
        }
        return false;
    }

    bool HandleButtonMouseMessage(HWND button, UINT message) noexcept {
        if (!suppressedButton) return false;
        if (button != suppressedButton || (GetTickCount64() - suppressedAtMs) > kSuppressWindowMs) {
            Clear();
            return false;
        }
        if (message == WM_LBUTTONUP) {
            Clear();
            return false;
        }
        if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
            Clear();
            return true;
        }
        return false;
    }

    bool ConsumePendingSuppress(HWND triggerButton) noexcept {
        if (!suppressedButton) return false;
        const bool match = (triggerButton == suppressedButton) &&
            ((GetTickCount64() - suppressedAtMs) <= kSuppressWindowMs);
        Clear();
        return match;
    }

    void Clear() noexcept {
        suppressedButton = nullptr;
        suppressedAtMs = 0u;
    }
};

inline UINT TrackTogglePopupMenuEx(
    HMENU menu,
    UINT flags,
    int x,
    int y,
    HWND ownerWindow,
    HWND triggerButton,
    PopupButtonToggleGuard& guard,
    LPTPMPARAMS tpm = nullptr) noexcept {
    if (!menu || !ownerWindow || !IsWindow(ownerWindow)) return 0u;
    if (guard.ConsumePendingSuppress(triggerButton)) return 0u;
    SetForegroundWindow(ownerWindow);
    const UINT selected = static_cast<UINT>(TrackPopupMenuEx(
        menu, flags | TPM_RETURNCMD | TPM_NONOTIFY, x, y, ownerWindow, tpm));
    guard.OnModalPopupDismissed(triggerButton, selected != 0u);
    return selected;
}

} // namespace fasticc
