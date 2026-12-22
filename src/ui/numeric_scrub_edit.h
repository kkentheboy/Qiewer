#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cwctype>
#include <functional>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#endif

namespace fasticc::numeric_scrub {

enum class ScrubModifier : unsigned char {
    Normal = 0,
    ShiftCoarse = 1,
    CtrlFine = 2,
};

struct NumericScrubStepSpec {
    double minValue = 0.0;
    double maxValue = 100.0;
    double defaultValue = 0.0;
    double normalStep = 1.0;
    double normalPixelsPerStepDip = 3.0;
    double shiftStep = 10.0;
    double shiftPixelsPerStepDip = 12.0;
    double ctrlStep = 1.0;
    double ctrlPixelsPerStepDip = 12.0;
    bool shiftSnapToMultiple = true;
};

struct NumericScrubAccumulator {
    double value = 0.0;
    double pixelRemainder = 0.0;
    ScrubModifier lastModifier = ScrubModifier::Normal;

    void Reset(double initialValue) noexcept {
        value = std::isfinite(initialValue) ? initialValue : 0.0;
        pixelRemainder = 0.0;
        lastModifier = ScrubModifier::Normal;
    }

    bool Advance(
        int deltaPx,
        double dpiScale,
        ScrubModifier modifier,
        const NumericScrubStepSpec& spec,
        double* outValue = nullptr) noexcept {
        if (modifier != lastModifier) {
            pixelRemainder = 0.0;
            lastModifier = modifier;
        }
        const double low = std::min(spec.minValue, spec.maxValue);
        const double high = std::max(spec.minValue, spec.maxValue);
        value = std::clamp(value, low, high);

        double step = spec.normalStep;
        double pxPerStepDip = spec.normalPixelsPerStepDip;
        if (modifier == ScrubModifier::CtrlFine) {
            step = spec.ctrlStep;
            pxPerStepDip = spec.ctrlPixelsPerStepDip;
        } else if (modifier == ScrubModifier::ShiftCoarse) {
            step = spec.shiftStep;
            pxPerStepDip = spec.shiftPixelsPerStepDip;
        }
        if (!(step > 0.0) || !std::isfinite(step)) {
            if (outValue) *outValue = value;
            return false;
        }

        const double scale = std::max(1.0, std::isfinite(dpiScale) ? dpiScale : 1.0);
        const double pxPerStep = std::max(1.0, pxPerStepDip * scale);
        const double initial = value;
        pixelRemainder += static_cast<double>(deltaPx);

        while (std::fabs(pixelRemainder) >= pxPerStep) {
            const int dir = pixelRemainder > 0.0 ? 1 : -1;
            pixelRemainder -= static_cast<double>(dir) * pxPerStep;

            double next = value;
            if (modifier == ScrubModifier::ShiftCoarse && spec.shiftSnapToMultiple) {
                const double eps = step * 1e-4;
                if (dir > 0) {
                    next = std::floor((value + eps) / step + 1.0) * step;
                } else {
                    next = std::ceil((value - eps) / step - 1.0) * step;
                }
            } else {
                next = value + static_cast<double>(dir) * step;
            }

            if (std::fabs(next) < 1e-7) next = 0.0;
            const double clamped = std::clamp(next, low, high);
            if (clamped == value && ((dir > 0 && value >= high) || (dir < 0 && value <= low))) {
                pixelRemainder = 0.0;
                break;
            }
            value = clamped;
        }

        if (std::fabs(value) < 1e-7) value = 0.0;
        if (outValue) *outValue = value;
        return std::fabs(value - initial) > 1e-9;
    }
};

#ifdef _WIN32

inline constexpr UINT_PTR kNumericScrubEditSubclassId = 0x4E534352u; // 'NSCR'

struct NumericScrubCallbacks {
    std::function<bool()> canInteract;
    std::function<NumericScrubStepSpec()> getSpec;
    std::function<double()> getValue;
    std::function<void()> onBeginScrub;
    std::function<void(double value, ScrubModifier modifier)> onScrubValue;
    std::function<void(bool commit, bool changed, double startValue)> onEndScrub;
    // Single-line owners may commit their current text on Enter. The owner
    // remains responsible for bounds validation and its own history authority.
    std::function<void()> onCommitRequested;
    std::function<void()> onReset;
    std::function<void(HWND)> onEnterInsertEdit;
    HWND unfocusTarget = nullptr;
    bool forwardWheelToParent = true;
};

namespace detail {

#if defined(QIEWER_ENABLE_TEST_HOOKS)
inline thread_local HWND numericScrubTestHost = nullptr;

class ScopedNumericScrubTestHost {
public:
    explicit ScopedNumericScrubTestHost(HWND host) noexcept : previous_(numericScrubTestHost) {
        numericScrubTestHost = host;
    }
    ~ScopedNumericScrubTestHost() { numericScrubTestHost = previous_; }
    ScopedNumericScrubTestHost(const ScopedNumericScrubTestHost&) = delete;
    ScopedNumericScrubTestHost& operator=(const ScopedNumericScrubTestHost&) = delete;

private:
    HWND previous_;
};
#endif

inline bool IsNumericScrubWindowVisible(HWND hwnd) {
    if (IsWindowVisible(hwnd)) return true;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    // On a noninteractive station the test host can have WS_VISIBLE while
    // IsWindowVisible returns false. Require every window up to that host to
    // be shown, excluding the station's desktop.
    if (numericScrubTestHost) {
        for (HWND current = hwnd; current; current = GetAncestor(current, GA_PARENT)) {
            if (!(GetWindowLongPtrW(current, GWL_STYLE) & WS_VISIBLE)) return false;
            if (current == numericScrubTestHost) return true;
        }
    }
#endif
    return false;
}

struct NumericScrubEditState {
    NumericScrubCallbacks callbacks{};
    NumericScrubAccumulator accumulator{};
    bool pointerDown = false;
    bool dragging = false;
    bool scrubChanged = false;
    bool suppressNextUp = false;
    bool imeComposing = false;
    std::wstring textBaseline;
    POINT pressPt{};
    int lastX = 0;
    double startValue = 0.0;
};

inline bool CanInteract(HWND hwnd, const NumericScrubEditState& state) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowEnabled(hwnd) || !IsNumericScrubWindowVisible(hwnd)) return false;
    const auto canInteract = state.callbacks.canInteract;
    return !canInteract || canInteract();
}

inline void FinishDrag(HWND hwnd, NumericScrubEditState& state, bool commit, bool releaseCapture) {
    const bool wasDragging = state.dragging;
    const bool changed = state.scrubChanged;
    const double startValue = state.startValue;
    // ReleaseCapture sends synchronous notifications. Retain the callback
    // before releasing capture; a reentrant window teardown may retire state.
    const auto onEnd = wasDragging ? state.callbacks.onEndScrub : decltype(state.callbacks.onEndScrub){};
    state.pointerDown = false;
    state.dragging = false;
    state.scrubChanged = false;
    if (releaseCapture && GetCapture() == hwnd) {
        ReleaseCapture();
    }
    if (onEnd) {
        const bool stillInteractive = IsWindow(hwnd) && IsWindowEnabled(hwnd) && IsNumericScrubWindowVisible(hwnd);
        onEnd(commit && stillInteractive, changed, startValue);
    }
    SetCursor(LoadCursor(nullptr, GetFocus() == hwnd ? IDC_IBEAM : IDC_ARROW));
}

inline void PlaceInsertCaretAtPoint(HWND hwnd, POINT pt) {
    RECT client{};
    GetClientRect(hwnd, &client);
    const int textLen = GetWindowTextLengthW(hwnd);
    int charIndex = 0;
    if (pt.x >= client.right) {
        charIndex = textLen;
    } else if (pt.x <= client.left) {
        charIndex = 0;
    } else {
        const LONG cx = std::clamp<LONG>(pt.x, client.left, std::max<LONG>(client.left, client.right - 1));
        const LONG cy = std::clamp<LONG>(pt.y, client.top, std::max<LONG>(client.top, client.bottom - 1));
        const LRESULT pos = SendMessageW(hwnd, EM_CHARFROMPOS, 0, MAKELPARAM(cx, cy));
        charIndex = static_cast<int>(LOWORD(pos));
    }
    charIndex = std::clamp(charIndex, 0, textLen);
    SendMessageW(hwnd, EM_SETSEL, static_cast<WPARAM>(charIndex), static_cast<LPARAM>(charIndex));
}

inline std::wstring NumericScrubReadText(HWND hwnd) {
    const int length = GetWindowTextLengthW(hwnd);
    std::wstring text(static_cast<std::size_t>(length) + 1u, L'\0');
    text.resize(static_cast<std::size_t>(GetWindowTextW(hwnd, text.data(), length + 1)));
    return text;
}

inline bool NumericScrubTextIsNumber(const std::wstring& text) {
    wchar_t* end = nullptr;
    const double value = std::wcstod(text.c_str(), &end);
    if (end == text.c_str() || !std::isfinite(value)) return false;
    while (*end && std::iswspace(*end)) ++end;
    return *end == L'\0';
}

inline HWND NumericScrubUnfocusTarget(HWND hwnd, const NumericScrubEditState& state) {
    return state.callbacks.unfocusTarget && IsWindow(state.callbacks.unfocusTarget)
        ? state.callbacks.unfocusTarget : GetParent(hwnd);
}

inline LRESULT CALLBACK NumericScrubEditSubclassProc(
    HWND hwnd,
    UINT message,
    WPARAM wParam,
    LPARAM lParam,
    UINT_PTR subclassId,
    DWORD_PTR data) {
    auto* state = reinterpret_cast<NumericScrubEditState*>(data);
    if (!state) return DefSubclassProc(hwnd, message, wParam, lParam);
    const auto stillAttached = [&] {
        DWORD_PTR current = 0;
        return GetWindowSubclass(hwnd, NumericScrubEditSubclassProc, subclassId, &current) && current == data;
    };
    const auto canInteractNow = [&] {
        if (!stillAttached()) return false;
        const bool allowed = CanInteract(hwnd, *state);
        return allowed && stillAttached() && IsWindowEnabled(hwnd) && IsNumericScrubWindowVisible(hwnd);
    };

    switch (message) {
        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT && canInteractNow() &&
                (GetFocus() != hwnd || state->dragging)) {
                SetCursor(LoadCursor(nullptr, IDC_SIZEWE));
                return TRUE;
            }
            if (!stillAttached()) return 0;
            break;
        }
        case WM_MOUSEWHEEL: {
            if (state->callbacks.forwardWheelToParent) {
                HWND parent = GetParent(hwnd);
                if (parent && IsWindow(parent)) {
                    return SendMessageW(parent, message, wParam, lParam);
                }
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            state->suppressNextUp = false;
            if (!canInteractNow()) return 0;
            if ((GetKeyState(VK_MENU) & 0x8000) && state->callbacks.onReset) {
                const auto reset = state->callbacks.onReset;
                const HWND target = NumericScrubUnfocusTarget(hwnd, *state);
                state->suppressNextUp = true;
                if (GetFocus() == hwnd) {
                    const std::wstring baseline = state->textBaseline;
                    SetWindowTextW(hwnd, baseline.c_str());
                    if (!stillAttached()) return 0;
                    if (target) SetFocus(target);
                }
                if (canInteractNow()) reset();
                return 0;
            }
            if (GetFocus() == hwnd) break;
            state->pointerDown = true;
            state->dragging = false;
            state->scrubChanged = false;
            state->pressPt = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            state->lastX = state->pressPt.x;
            SetCapture(hwnd);
            if (stillAttached() && GetCapture() != hwnd) FinishDrag(hwnd, *state, false, false);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!state->pointerDown) break;
            if (!canInteractNow()) {
                if (stillAttached()) FinishDrag(hwnd, *state, false, true);
                return 0;
            }
            if (!state->pointerDown) return 0;
            const int curX = GET_X_LPARAM(lParam);
            const UINT dpi = GetDpiForWindow(hwnd);
            const double dpiScale = static_cast<double>(dpi > 0u ? dpi : 96u) / 96.0;
            const int deadzone = std::max(3, static_cast<int>(std::lround(4.0 * dpiScale)));
            if (!state->dragging) {
                if (std::abs(curX - state->pressPt.x) < deadzone) return 0;
                const auto getValue = state->callbacks.getValue;
                const double startValue = getValue ? getValue() : 0.0;
                if (!stillAttached() || !state->pointerDown) return 0;
                state->dragging = true;
                state->scrubChanged = false;
                state->startValue = startValue;
                state->accumulator.Reset(startValue);
                state->lastX = state->pressPt.x + (curX > state->pressPt.x ? deadzone : -deadzone);
                const auto beginScrub = state->callbacks.onBeginScrub;
                if (beginScrub) beginScrub();
                // The owner can hide/disable/retire this field during Begin.
                if (!stillAttached() || !state->pointerDown || !state->dragging) return 0;
                SetCursor(LoadCursor(nullptr, IDC_SIZEWE));
            }
            const int dx = curX - state->lastX;
            state->lastX = curX;
            if (dx == 0) return 0;
            const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const ScrubModifier mod = ctrlDown ? ScrubModifier::CtrlFine
                : (shiftDown ? ScrubModifier::ShiftCoarse : ScrubModifier::Normal);
            const auto getSpec = state->callbacks.getSpec;
            const NumericScrubStepSpec spec = getSpec ? getSpec() : NumericScrubStepSpec{};
            if (!stillAttached() || !state->pointerDown || !state->dragging) return 0;
            double nextValue = state->accumulator.value;
            if (state->accumulator.Advance(dx, dpiScale, mod, spec, &nextValue)) {
                state->scrubChanged = true;
                // The value callback can synchronously hide or destroy this edit.
                const auto onValue = state->callbacks.onScrubValue;
                if (onValue) onValue(nextValue, mod);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (state->suppressNextUp) {
                state->suppressNextUp = false;
                if (GetCapture() == hwnd) ReleaseCapture();
                return 0;
            }
            if (!state->pointerDown) break;
            if (state->dragging) {
                // A control can become disabled while it still owns capture.
                // The last mouse-up must not turn that interrupted gesture into
                // a commit just because no final WM_MOUSEMOVE was delivered.
                const bool commit = canInteractNow();
                // The policy callback can synchronously cancel or retire the gesture.
                if (stillAttached() && state->pointerDown && state->dragging) {
                    FinishDrag(hwnd, *state, commit, true);
                }
                return 0;
            }
            state->pointerDown = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            if (!canInteractNow()) return 0;
            SetFocus(hwnd);
            if (!canInteractNow()) return 0;
            PlaceInsertCaretAtPoint(hwnd, state->pressPt);
            if (!stillAttached()) return 0;
            const auto onEnter = state->callbacks.onEnterInsertEdit;
            if (onEnter) onEnter(hwnd);
            if (stillAttached()) SetCursor(LoadCursor(nullptr, IDC_IBEAM));
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            if (!canInteractNow()) return 0;
            // The first click already entered text edit. Double-click is
            // exclusively a text-selection gesture, never a value reset.
            if (GetKeyState(VK_MENU) & 0x8000) {
                state->suppressNextUp = true;
                return 0;
            }
            state->pointerDown = false;
            state->suppressNextUp = true;
            if (GetCapture() == hwnd) ReleaseCapture();
            if (!canInteractNow()) return 0;
            if (GetFocus() != hwnd) SetFocus(hwnd);
            if (stillAttached()) SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
        case WM_SETFOCUS: {
            state->textBaseline = NumericScrubReadText(hwnd);
            break;
        }
        case WM_CAPTURECHANGED: {
            if (state->pointerDown || state->dragging) {
                FinishDrag(hwnd, *state, false, false);
                return 0;
            }
            break;
        }
        case WM_CANCELMODE: {
            if (state->pointerDown || state->dragging) {
                FinishDrag(hwnd, *state, false, true);
                return 0;
            }
            break;
        }
        case WM_ENABLE:
        case WM_SHOWWINDOW: {
            if (!wParam && (state->pointerDown || state->dragging)) {
                FinishDrag(hwnd, *state, false, true);
                // The drag is cancelled above, but Win32 must still deliver the
                // native enable/show-window notification to the EDIT and any
                // remaining subclass chain. Swallowing it left the control's
                // default lifecycle handling incomplete.
                break;
            }
            break;
        }
        case WM_IME_STARTCOMPOSITION:
            state->imeComposing = true;
            break;
        case WM_IME_ENDCOMPOSITION:
            state->imeComposing = false;
            break;
        case WM_KEYDOWN: {
            if (state->imeComposing) break;
            if (wParam == VK_RETURN) {
                if (state->pointerDown || state->dragging) {
                    FinishDrag(hwnd, *state, true, true);
                    return 0;
                }
                if (GetFocus() == hwnd) {
                    const auto commitRequested = state->callbacks.onCommitRequested;
                    const HWND target = NumericScrubUnfocusTarget(hwnd, *state);
                    if (commitRequested) commitRequested();
                    if (stillAttached() && GetFocus() == hwnd && target) SetFocus(target);
                    return 0;
                }
                break;
            }
            if (wParam == VK_ESCAPE) {
                if (state->pointerDown || state->dragging) {
                    FinishDrag(hwnd, *state, false, true);
                    return 0;
                }
                if (GetFocus() == hwnd) {
                    const HWND target = NumericScrubUnfocusTarget(hwnd, *state);
                    const std::wstring baseline = state->textBaseline;
                    SetWindowTextW(hwnd, baseline.c_str());
                    if (stillAttached() && GetFocus() == hwnd && target) SetFocus(target);
                    return 0;
                }
            }
            break;
        }
        case WM_KILLFOCUS: {
            state->imeComposing = false;
            const auto baseline = std::move(state->textBaseline);
            state->textBaseline.clear();
            const auto draft = NumericScrubReadText(hwnd);
            // Only normalize an invalid numeric draft. Bounds and unit
            // semantics continue to belong to the native control owner.
            if (draft != baseline && NumericScrubTextIsNumber(baseline) &&
                !NumericScrubTextIsNumber(draft)) {
                SetWindowTextW(hwnd, baseline.c_str());
                if (!stillAttached()) return 0;
            }
            break;
        }
        case WM_NCDESTROY: {
            // Detach first: capture release/cancel callbacks may synchronously
            // dispatch more messages while the child is being destroyed.
            RemoveWindowSubclass(hwnd, NumericScrubEditSubclassProc, subclassId);
            if (state->pointerDown || state->dragging) {
                FinishDrag(hwnd, *state, false, true);
            }
            delete state;
            return DefSubclassProc(hwnd, message, wParam, lParam);
        }
        default:
            break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

}  // namespace detail

inline bool AttachNumericScrubEdit(HWND hwnd, NumericScrubCallbacks callbacks) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    DWORD_PTR existing = 0;
    if (GetWindowSubclass(hwnd, detail::NumericScrubEditSubclassProc, kNumericScrubEditSubclassId, &existing) && existing) {
        auto* state = reinterpret_cast<detail::NumericScrubEditState*>(existing);
        state->callbacks = std::move(callbacks);
        return true;
    }
    auto* state = new detail::NumericScrubEditState();
    state->callbacks = std::move(callbacks);
    if (!SetWindowSubclass(hwnd, detail::NumericScrubEditSubclassProc,
            kNumericScrubEditSubclassId, reinterpret_cast<DWORD_PTR>(state))) {
        delete state;
        return false;
    }
    return true;
}

// Route only the active numeric edit in the same top-level window. No
// global focus manager or business-state ownership is introduced.
inline bool IsNumericScrubEdit(HWND hwnd) noexcept {
    DWORD_PTR data = 0;
    return hwnd && IsWindow(hwnd) &&
        GetWindowSubclass(hwnd, detail::NumericScrubEditSubclassProc,
            kNumericScrubEditSubclassId, &data) && data;
}

inline void BlurNumericScrubOnOutsideClick(HWND clicked) {
    const HWND focus = GetFocus();
    if (!clicked || clicked == focus || !IsNumericScrubEdit(focus) ||
        GetAncestor(clicked, GA_ROOT) != GetAncestor(focus, GA_ROOT)) return;
    DWORD_PTR data = 0;
    if (!GetWindowSubclass(focus, detail::NumericScrubEditSubclassProc,
            kNumericScrubEditSubclassId, &data) || !data) return;
    const auto* state = reinterpret_cast<const detail::NumericScrubEditState*>(data);
    if (state->pointerDown || state->dragging) return;
    const HWND target = detail::NumericScrubUnfocusTarget(focus, *state);
    if (target && target != focus) SetFocus(target);
}

inline bool RouteNumericScrubMessage(const MSG& message) {
    if (message.message == WM_LBUTTONDOWN || message.message == WM_LBUTTONDBLCLK)
        BlurNumericScrubOnOutsideClick(message.hwnd);
    if (message.message == WM_KEYDOWN && (message.wParam == VK_RETURN || message.wParam == VK_ESCAPE) &&
        message.hwnd == GetFocus() && IsNumericScrubEdit(message.hwnd)) {
        // Route before dialog/default-button or workspace-wide Escape handling.
        DWORD_PTR data = 0;
        if (!GetWindowSubclass(message.hwnd, detail::NumericScrubEditSubclassProc,
                kNumericScrubEditSubclassId, &data) || !data ||
            reinterpret_cast<const detail::NumericScrubEditState*>(data)->imeComposing) return false;
        SendMessageW(message.hwnd, message.message, message.wParam, message.lParam);
        return true;
    }
    return false;
}

inline bool IsNumericScrubDragging(HWND hwnd) noexcept {
    if (!hwnd || !IsWindow(hwnd)) return false;
    DWORD_PTR data = 0;
    if (!GetWindowSubclass(hwnd, detail::NumericScrubEditSubclassProc, kNumericScrubEditSubclassId, &data) || !data) {
        return false;
    }
    const auto* state = reinterpret_cast<const detail::NumericScrubEditState*>(data);
    return state->dragging;
}

inline bool CancelActiveNumericScrub(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    DWORD_PTR data = 0;
    if (!GetWindowSubclass(hwnd, detail::NumericScrubEditSubclassProc, kNumericScrubEditSubclassId, &data) || !data) {
        return false;
    }
    auto* state = reinterpret_cast<detail::NumericScrubEditState*>(data);
    if (!state->pointerDown && !state->dragging) return false;
    detail::FinishDrag(hwnd, *state, false, true);
    return true;
}

#endif  // _WIN32

}  // namespace fasticc::numeric_scrub
