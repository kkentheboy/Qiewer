#include "custom_compression_ui.h"

#include "tooltip_catalog.h"
#include "ui_display_format.h"
#include "edit_control_centering.h"

#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <limits>
#include <string>

namespace fasticc {
namespace {

constexpr UINT kWidthEdit = 4101;
constexpr UINT kHeightEdit = 4102;
constexpr UINT kUnitPixels = 4103;
constexpr UINT kUnitCentimeters = 4109;
constexpr UINT kMaximumEdit = 4104;
constexpr UINT kMaximumUnitKb = 4105;
constexpr UINT kNext = IDOK;
constexpr UINT kCancel = IDCANCEL;
constexpr UINT kMaximumUnitMb = 4108;
constexpr UINT kSyncDimensions = 4110;

struct DialogState {
    CustomCompressionSpec spec{};
    bool accepted = false;
    UINT sourceWidth = 0u;
    UINT sourceHeight = 0u;
    std::uint64_t sourceBytes = 0u;
    UINT lastEditedDimension = kWidthEdit;
    bool programmaticDimensionEdit = false;
    HWND widthEdit = nullptr;
    HWND heightEdit = nullptr;
    HWND unitPixels = nullptr;
    HWND unitCentimeters = nullptr;
    HWND syncDimensions = nullptr;
    HWND maximumEdit = nullptr;
    HWND maximumUnitKb = nullptr;
    HWND maximumUnitMb = nullptr;
    HWND preview = nullptr;
    HWND tooltip = nullptr;
    HFONT font = nullptr;
    HBRUSH background = nullptr;
};

std::wstring WindowText(HWND control) {
    if (!control) return {};
    const int length = GetWindowTextLengthW(control);
    std::wstring text(static_cast<std::size_t>(std::max(0, length)) + 1u, L'\0');
    GetWindowTextW(control, text.data(), static_cast<int>(text.size()));
    text.resize(static_cast<std::size_t>(std::max(0, length)));
    return text;
}

bool ParsePositiveNumber(HWND control, double& value) {
    const std::wstring text = WindowText(control);
    if (text.empty()) return false;
    wchar_t* end = nullptr;
    value = wcstod(text.c_str(), &end);
    while (end && *end && iswspace(*end)) ++end;
    return end && end != text.c_str() && *end == L'\0' &&
        std::isfinite(value) && value > 0.0;
}

std::wstring FormatAutoDimension(double value, bool pixels) {
    if (!std::isfinite(value) || value <= 0.0) return {};
    if (pixels) {
        return std::to_wstring(static_cast<unsigned long long>(
            std::max(1.0, std::floor(value + 0.5))));
    }
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%.3f", value);
    std::wstring result(buffer);
    while (!result.empty() && result.back() == L'0') result.pop_back();
    if (!result.empty() && result.back() == L'.') result.pop_back();
    return result;
}

void SyncDimensions(DialogState& state) {
    if (state.sourceWidth == 0u || state.sourceHeight == 0u) return;
    const UINT changedId = state.lastEditedDimension == kHeightEdit ? kHeightEdit : kWidthEdit;
    HWND changed = changedId == kWidthEdit ? state.widthEdit : state.heightEdit;
    HWND other = changedId == kWidthEdit ? state.heightEdit : state.widthEdit;
    double entered = 0.0;
    if (!ParsePositiveNumber(changed, entered)) {
        HWND fallback = changedId == kWidthEdit ? state.heightEdit : state.widthEdit;
        if (!ParsePositiveNumber(fallback, entered)) return;
        state.lastEditedDimension = changedId == kWidthEdit ? kHeightEdit : kWidthEdit;
        return SyncDimensions(state);
    }
    const bool pixels = SendMessageW(state.unitCentimeters, BM_GETCHECK, 0, 0) != BST_CHECKED;
    const double ratio = changedId == kWidthEdit
        ? static_cast<double>(state.sourceHeight) / static_cast<double>(state.sourceWidth)
        : static_cast<double>(state.sourceWidth) / static_cast<double>(state.sourceHeight);
    const std::wstring filled = FormatAutoDimension(entered * ratio, pixels);
    if (filled.empty()) return;
    state.programmaticDimensionEdit = true;
    SetWindowTextW(other, filled.c_str());
    state.programmaticDimensionEdit = false;
}

void UpdateCompressionPreview(DialogState& state) {
    if (!state.preview) return;
    std::wstring preview = L"留空则仅按尺寸调整";
    double maximum = 0.0;
    if (ParsePositiveNumber(state.maximumEdit, maximum)) {
        const bool useKb = SendMessageW(state.maximumUnitKb, BM_GETCHECK, 0, 0) == BST_CHECKED;
        wchar_t sizeText[80]{};
        swprintf_s(sizeText, L"体积上限 %.2f %s", maximum, useKb ? L"KB" : L"MB");
        preview = sizeText;
    }
    SetWindowTextW(state.preview, preview.c_str());
}

void AddTooltip(DialogState& state, HWND owner, HWND control, const wchar_t* text) {
    if (!state.tooltip || !owner || !control || !text || !*text) return;
    TOOLINFOW tool{};
    tool.cbSize = sizeof(tool);
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = owner;
    tool.uId = reinterpret_cast<UINT_PTR>(control);
    tool.lpszText = const_cast<LPWSTR>(text);
    SendMessageW(state.tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
}

LRESULT CALLBACK DialogProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        state = reinterpret_cast<DialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    }

    switch (message) {
        case WM_CREATE: {
            if (!state) return -1;
            const UINT dpi = std::max<UINT>(96u, GetDpiForWindow(hwnd));
            const auto U = [dpi](int value) {
                return MulDiv(value, static_cast<int>(dpi), 96);
            };
            state->background = CreateSolidBrush(RGB(248, 249, 250));
            state->font = CreateFontW(
                -MulDiv(9, static_cast<int>(dpi), 72), 0, 0, 0, FW_NORMAL,
                FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");

            state->tooltip = CreateWindowExW(
                WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (state->tooltip) {
                SendMessageW(state->tooltip, TTM_SETMAXTIPWIDTH, 0, U(420));
                SendMessageW(state->tooltip, TTM_SETDELAYTIME, TTDT_INITIAL, 500);
                SendMessageW(state->tooltip, TTM_SETDELAYTIME, TTDT_RESHOW, 500);
            }

            const DWORD labelStyle = WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE;
            const auto makeLabel = [&](const wchar_t* text, int x, int y, int w, int h) {
                HWND control = CreateWindowExW(
                    0, L"STATIC", text, labelStyle,
                    U(x), U(y), U(w), U(h), hwnd, nullptr,
                    GetModuleHandleW(nullptr), nullptr);
                if (control && state->font) {
                    SendMessageW(control, WM_SETFONT,
                        reinterpret_cast<WPARAM>(state->font), TRUE);
                }
                return control;
            };
            const DWORD editStyle =
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL;

            const std::wstring sourceInfo = std::to_wstring(state->sourceWidth) + L" × " +
                std::to_wstring(state->sourceHeight) + L" — " +
                FormatDisplayAspectRatio(state->sourceWidth, state->sourceHeight) + L" — " +
                FormatDisplayFileSize(state->sourceBytes);
            makeLabel(sourceInfo.c_str(), 24, 20, 490, 28);

            makeLabel(L"宽度", 24, 66, 48, 28);
            state->widthEdit = CreateWindowExW(
                0, L"EDIT", L"", editStyle, U(76), U(69), U(82), U(22), hwnd,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kWidthEdit)),
                GetModuleHandleW(nullptr), nullptr);
            MakeEditControlVerticallyCentered(state->widthEdit);
            makeLabel(L"高度", 174, 66, 48, 28);
            state->heightEdit = CreateWindowExW(
                0, L"EDIT", L"", editStyle, U(226), U(69), U(82), U(22), hwnd,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kHeightEdit)),
                GetModuleHandleW(nullptr), nullptr);
            MakeEditControlVerticallyCentered(state->heightEdit);
            state->syncDimensions = CreateWindowExW(
                0, L"BUTTON", L"↔",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                U(316), U(66), U(38), U(28), hwnd,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kSyncDimensions)),
                GetModuleHandleW(nullptr), nullptr);
            state->unitPixels = CreateWindowExW(
                0, L"BUTTON", L"px",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP |
                    BS_AUTORADIOBUTTON | BS_PUSHLIKE,
                U(364), U(66), U(54), U(28), hwnd,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kUnitPixels)),
                GetModuleHandleW(nullptr), nullptr);
            state->unitCentimeters = CreateWindowExW(
                0, L"BUTTON", L"cm",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE,
                U(422), U(66), U(54), U(28), hwnd,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kUnitCentimeters)),
                GetModuleHandleW(nullptr), nullptr);
            SendMessageW(state->unitPixels, BM_SETCHECK, BST_CHECKED, 0);

            makeLabel(L"体积上限", 24, 112, 64, 28);
            state->maximumEdit = CreateWindowExW(
                0, L"EDIT", L"", editStyle, U(94), U(115), U(104), U(22), hwnd,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kMaximumEdit)),
                GetModuleHandleW(nullptr), nullptr);
            MakeEditControlVerticallyCentered(state->maximumEdit);
            state->maximumUnitMb = CreateWindowExW(
                0, L"BUTTON", L"MB",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP |
                    BS_AUTORADIOBUTTON | BS_PUSHLIKE,
                U(208), U(112), U(54), U(28), hwnd,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kMaximumUnitMb)),
                GetModuleHandleW(nullptr), nullptr);
            state->maximumUnitKb = CreateWindowExW(
                0, L"BUTTON", L"KB",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE,
                U(264), U(112), U(54), U(28), hwnd,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kMaximumUnitKb)),
                GetModuleHandleW(nullptr), nullptr);
            SendMessageW(state->maximumUnitMb, BM_SETCHECK, BST_CHECKED, 0);

            state->preview = CreateWindowExW(
                0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
                U(330), U(108), U(188), U(34), hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);

            HWND cancel = CreateWindowExW(
                0, L"BUTTON", L"取消",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                U(334), U(180), U(82), U(32), hwnd,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kCancel)),
                GetModuleHandleW(nullptr), nullptr);
            HWND next = CreateWindowExW(
                0, L"BUTTON", L"下一步",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                U(426), U(180), U(82), U(32), hwnd,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kNext)),
                GetModuleHandleW(nullptr), nullptr);

            for (HWND control : {
                    state->widthEdit, state->heightEdit, state->syncDimensions,
                    state->unitPixels, state->unitCentimeters,
                    state->maximumEdit, state->maximumUnitKb, state->maximumUnitMb, state->preview,
                    next, cancel}) {
                if (control && state->font) {
                    SendMessageW(control, WM_SETFONT,
                        reinterpret_cast<WPARAM>(state->font), TRUE);
                }
            }

            AddTooltip(*state, hwnd, state->syncDimensions, L"按原图比例，用最后编辑的宽/高自动计算另一项");
            AddTooltip(*state, hwnd, state->unitPixels, TooltipText(TooltipId::CustomUnitPixels));
            AddTooltip(*state, hwnd, state->unitCentimeters, TooltipText(TooltipId::CustomUnitCentimeters));
            AddTooltip(*state, hwnd, state->maximumEdit, TooltipText(TooltipId::CustomMaximumSize));
            AddTooltip(*state, hwnd, state->maximumUnitKb, TooltipText(TooltipId::CustomMaximumSize));
            AddTooltip(*state, hwnd, state->maximumUnitMb, TooltipText(TooltipId::CustomMaximumSize));
            AddTooltip(*state, hwnd, next, TooltipText(TooltipId::CustomNext));

            UpdateCompressionPreview(*state);
            SetFocus(state->widthEdit);
            return 0;
        }

        case WM_ERASEBKGND: {
            if (state && state->background) {
                RECT rect{};
                GetClientRect(hwnd, &rect);
                FillRect(reinterpret_cast<HDC>(wParam), &rect, state->background);
                return 1;
            }
            break;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            if (state && state->background) {
                HDC dc = reinterpret_cast<HDC>(wParam);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(40, 40, 40));
                return reinterpret_cast<LRESULT>(state->background);
            }
            break;
        }

        case WM_COMMAND: {
            if (!state) break;
            const UINT id = LOWORD(wParam);
            const UINT notification = HIWORD(wParam);
            if ((id == kWidthEdit || id == kHeightEdit) && notification == EN_CHANGE) {
                if (!state->programmaticDimensionEdit) state->lastEditedDimension = id;
                UpdateCompressionPreview(*state);
                return 0;
            }
            if (id == kSyncDimensions && notification == BN_CLICKED) {
                SyncDimensions(*state);
                UpdateCompressionPreview(*state);
                return 0;
            }
            if (id == kMaximumEdit && notification == EN_CHANGE) {
                UpdateCompressionPreview(*state);
                return 0;
            }
            if ((id == kUnitPixels || id == kUnitCentimeters || id == kMaximumUnitKb || id == kMaximumUnitMb) && notification == BN_CLICKED) {
                UpdateCompressionPreview(*state);
                return 0;
            }
            if (id == kCancel) {
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == kNext) {
                bool widthProvided = !WindowText(state->widthEdit).empty();
                bool heightProvided = !WindowText(state->heightEdit).empty();
                double width = 0.0;
                double height = 0.0;
                if (widthProvided != heightProvided) {
                    MessageBoxW(hwnd,
                        L"宽度和高度需要同时填写；只填一项时，请点击 ↔ 按原图比例同步另一项。",
                        L"Qiewer", MB_OK | MB_ICONWARNING);
                    return 0;
                }
                const bool hasDimensions = widthProvided && heightProvided;
                if (hasDimensions &&
                    (!ParsePositiveNumber(state->widthEdit, width) ||
                     !ParsePositiveNumber(state->heightEdit, height))) {
                    MessageBoxW(hwnd, L"宽度或高度格式无效。", L"Qiewer", MB_OK | MB_ICONWARNING);
                    return 0;
                }

                const bool pixels = SendMessageW(
                    state->unitCentimeters, BM_GETCHECK, 0, 0) != BST_CHECKED;
                if (hasDimensions && pixels &&
                    (std::fabs(width - std::round(width)) > 0.001 ||
                     std::fabs(height - std::round(height)) > 0.001)) {
                    MessageBoxW(hwnd, L"px 模式的宽度和高度必须是整数。",
                        L"Qiewer", MB_OK | MB_ICONWARNING);
                    return 0;
                }
                if (hasDimensions && (width > 100000.0 || height > 100000.0)) {
                    MessageBoxW(hwnd, L"尺寸过大，请输入不超过 100000 的数值。",
                        L"Qiewer", MB_OK | MB_ICONWARNING);
                    return 0;
                }

                std::uint64_t maximumBytes = 0u;
                const std::wstring maximumText = WindowText(state->maximumEdit);
                if (!maximumText.empty()) {
                    double maximum = 0.0;
                    if (!ParsePositiveNumber(state->maximumEdit, maximum)) {
                        MessageBoxW(hwnd, L"体积上限格式无效。", L"Qiewer", MB_OK | MB_ICONWARNING);
                        return 0;
                    }
                    const bool useKb = SendMessageW(
                        state->maximumUnitKb, BM_GETCHECK, 0, 0) == BST_CHECKED;
                    const double multiplier = useKb ? 1000.0 : 1000000.0;
                    const double bytes = maximum * multiplier;
                    if (!std::isfinite(bytes) || bytes < 1.0 ||
                        bytes > static_cast<double>(std::numeric_limits<std::uint64_t>::max())) {
                        MessageBoxW(hwnd, L"体积上限超出支持范围。",
                            L"Qiewer", MB_OK | MB_ICONWARNING);
                        return 0;
                    }
                    maximumBytes = static_cast<std::uint64_t>(std::floor(bytes));
                    if (state->sourceBytes > 0u && maximumBytes >= state->sourceBytes) {
                        const std::wstring warningText = L"体积上限必须小于原文件 " +
                            FormatDisplayFileSize(state->sourceBytes) + L"。";
                        MessageBoxW(hwnd, warningText.c_str(), L"Qiewer", MB_OK | MB_ICONWARNING);
                        SetFocus(state->maximumEdit);
                        return 0;
                    }
                }
                if (!hasDimensions && maximumBytes == 0u) {
                    MessageBoxW(hwnd, L"尺寸和体积上限至少填写一项。",
                        L"Qiewer", MB_OK | MB_ICONWARNING);
                    return 0;
                }

                state->spec.width = hasDimensions ? width : 0.0;
                state->spec.height = hasDimensions ? height : 0.0;
                state->spec.unit = pixels
                    ? CustomCompressionUnit::Pixels
                    : CustomCompressionUnit::Centimeters;
                state->spec.maximumBytes = maximumBytes;
                state->accepted = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            if (state && state->tooltip) {
                DestroyWindow(state->tooltip);
                state->tooltip = nullptr;
            }
            if (state && state->font) {
                DeleteObject(state->font);
                state->font = nullptr;
            }
            if (state && state->background) {
                DeleteObject(state->background);
                state->background = nullptr;
            }
            return 0;

        default:
            break;
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace

bool ShowCustomCompressionDialog(
    HWND owner,
    HINSTANCE instance,
    UINT sourceWidth,
    UINT sourceHeight,
    std::uint64_t sourceBytes,
    CustomCompressionSpec& spec) {
    static constexpr wchar_t kClassName[] = L"QiewerCustomCompressionDialog";
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DialogProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.lpszClassName = kClassName;
        if (!RegisterClassExW(&wc) &&
            GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }
        registered = true;
    }

    DialogState state;
    state.sourceWidth = sourceWidth;
    state.sourceHeight = sourceHeight;
    state.sourceBytes = sourceBytes;
    const UINT dpi = owner ? std::max<UINT>(96u, GetDpiForWindow(owner)) : 96u;
    constexpr DWORD dialogStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    constexpr DWORD dialogExStyle = WS_EX_DLGMODALFRAME;
    // Layout coordinates below are client coordinates. The old code treated
    // 510x310 as the outer window size, so the caption/frame stole client space
    // and clipped the cm button/right-hand help text at common DPI settings.
    RECT desiredWindow{0, 0,
        MulDiv(540, static_cast<int>(dpi), 96),
        MulDiv(238, static_cast<int>(dpi), 96)};
    if (!AdjustWindowRectExForDpi(&desiredWindow, dialogStyle, FALSE, dialogExStyle, dpi)) {
        AdjustWindowRectEx(&desiredWindow, dialogStyle, FALSE, dialogExStyle);
    }
    const int width = static_cast<int>(desiredWindow.right - desiredWindow.left);
    const int height = static_cast<int>(desiredWindow.bottom - desiredWindow.top);
    RECT ownerRect{};
    if (!owner || !GetWindowRect(owner, &ownerRect)) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &ownerRect, 0);
    }
    const int x = static_cast<int>(ownerRect.left) +
        (static_cast<int>(ownerRect.right - ownerRect.left) - width) / 2;
    const int y = static_cast<int>(ownerRect.top) +
        (static_cast<int>(ownerRect.bottom - ownerRect.top) - height) / 2;

    HWND dialog = CreateWindowExW(
        dialogExStyle, kClassName, L"自定义压缩",
        dialogStyle,
        x, y, width, height, owner, nullptr, instance, &state);
    if (!dialog) return false;

    if (owner) EnableWindow(owner, FALSE);
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);

    MSG message{};
    int getMessageResult = 1;
    while (IsWindow(dialog) &&
           (getMessageResult = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        if (!IsDialogMessageW(dialog, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (getMessageResult == 0) {
        PostQuitMessage(static_cast<int>(message.wParam));
    }

    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    if (state.accepted) spec = state.spec;
    return state.accepted;
}

} // namespace fasticc
