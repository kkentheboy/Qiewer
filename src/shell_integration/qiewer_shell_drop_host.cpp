#include "../test_hooks.h"
// DEV Shell transport: a local COM server, never an Explorer-loaded DLL.
#include "qiewer_shell_selection.h"
#include <shellapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include "../ui_theme.h"
#include "../ui/toast_glyph.h"
#include <cmath>
#include <algorithm>
#include <atomic>
#include <cwchar>
#include <new>
#include <string>

namespace {
using namespace qiewer::shell_integration;
std::atomic_ulong objects{0}, locks{0};
bool requestHandled = false;
ULONGLONG lastActivity = 0;

constexpr wchar_t kSelectionErrorPromptClass[] = L"QiewerShellSelectionToast";
constexpr UINT_PTR kSelectionErrorPromptTimerId = 1u;
using ToastStyle = fasticc::UiToastStyle;
using Microsoft::WRL::ComPtr;

bool ParseSelectionErrorCode(const wchar_t* value, HRESULT& code) noexcept {
    if (!value || !*value || value[0] == L'-' || value[0] == L'+') return false;
    wchar_t* end = nullptr;
    const unsigned long parsed = wcstoul(value, &end, 0);
    if (end == value || !end || *end != L'\0') return false;
    code = static_cast<HRESULT>(parsed);
    return FAILED(code);
}

// Presentation only: no Viewer, task, Session or persisted state is created.
struct SelectionToast {
    ComPtr<ID2D1Factory> factory;
    ComPtr<IDWriteFactory> write;
    ComPtr<IDWriteTextFormat> format;
    ComPtr<IDWriteTextLayout> layout;
    ComPtr<IWICImagingFactory> imaging;
    ComPtr<IWICBitmap> pixels;
    ComPtr<ID2D1RenderTarget> target;
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    POINT origin{};
    SIZE size{};
    float scale = 1.0f;
    ULONGLONG started = 0u;
    BOOL animations = TRUE;

    ~SelectionToast() {
        if (previous) SelectObject(dc, previous);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }

    bool Prepare(HWND anchor, const wchar_t* text) {
        RECT area{};
        MONITORINFO monitor{sizeof(monitor)};
        if (!GetMonitorInfoW(MonitorFromWindow(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
        area = monitor.rcWork;
        scale = static_cast<float>(anchor ? GetDpiForWindow(anchor) : 96u) / 96.0f;
        if (scale <= 0.0f) scale = 1.0f;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
        const float contentInset = (2.0f * ToastStyle::horizontalPadding + ToastStyle::glyphExtent + ToastStyle::glyphGap) * scale;
        const LONG slideSpace = static_cast<LONG>(std::ceil(4.0f * scale));
        const LONG bottomSpace = static_cast<LONG>(std::ceil(ToastStyle::bottomMargin * scale));
        float maxWidth = 0.0f, maxHeight = 0.0f;
        const auto measureArea = [&](const RECT& candidate) {
            const float areaWidth = static_cast<float>(candidate.right - candidate.left);
            maxWidth = std::floor(std::min(ToastStyle::maximumWidth * scale,
                areaWidth - 32.0f * scale));
            // Reserve both the transparent bitmap padding and the animated
            // window's upward travel, including fractional-DPI rounding.
            maxHeight = static_cast<float>(candidate.bottom - candidate.top - bottomSpace - 2 * slideSpace);
            return maxWidth > contentInset + 12.0f * scale && maxHeight >= ToastStyle::minimumHeight * scale;
        };
        RECT bounds{}, clipped{};
        if (anchor && GetWindowRect(anchor, &bounds) && IntersectRect(&clipped, &area, &bounds) &&
            measureArea(clipped)) {
            area = clipped;
        } else if (!measureArea(area)) {
            return false;
        }
        // A tiny/minimized anchor must not silently suppress selection errors:
        // use its monitor work area, never extend the toast beyond the monitor.
        const float textMaxHeight = std::min(120.0f * scale,
            maxHeight - 2.0f * ToastStyle::verticalPadding * scale);
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())) ||
            FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(write.GetAddressOf()))) ||
            FAILED(write->CreateTextFormat(ToastStyle::fontFamily, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, ToastStyle::fontSize * scale,
                L"zh-CN", format.GetAddressOf())) ||
            FAILED(write->CreateTextLayout(text, static_cast<UINT32>(wcslen(text)), format.Get(),
                maxWidth - contentInset, textMaxHeight,
                layout.GetAddressOf()))) return false;
        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(write->CreateEllipsisTrimmingSign(format.Get(), ellipsis.GetAddressOf()))) {
            const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};
            layout->SetTrimming(&trimming, ellipsis.Get());
        }
        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(layout->GetMetrics(&metrics))) return false;
        const float width = std::clamp(std::ceil(std::max(metrics.width, metrics.widthIncludingTrailingWhitespace) +
            contentInset), std::min(ToastStyle::minimumWidth * scale, maxWidth), maxWidth);
        const float textHeight = std::min(metrics.height, textMaxHeight);
        const float height = std::max(ToastStyle::minimumHeight * scale,
            textHeight + 2.0f * ToastStyle::verticalPadding * scale);
        layout->SetMaxWidth(std::max(1.0f, width - contentInset));
        layout->SetMaxHeight(std::max(1.0f, textHeight));
        size = {static_cast<LONG>(std::ceil(width)), static_cast<LONG>(std::ceil(height + 4.0f * scale))};
        origin = {(area.left + area.right - size.cx) / 2,
            std::max(area.top, area.bottom - bottomSpace - size.cy)};
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(imaging.GetAddressOf()))) ||
            FAILED(imaging->CreateBitmap(static_cast<UINT>(size.cx), static_cast<UINT>(size.cy),
                GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, pixels.GetAddressOf())) ||
            FAILED(factory->CreateWicBitmapRenderTarget(pixels.Get(), D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                96.0f, 96.0f), target.GetAddressOf()))) return false;
        ComPtr<ID2D1SolidColorBrush> background, foreground, accent, border;
        const auto accentColor = ToastStyle::Accent(fasticc::UiToastKind::WarningOrError);
        if (FAILED(target->CreateSolidColorBrush(D2D1::ColorF(ToastStyle::backgroundGray,
                ToastStyle::backgroundGray, ToastStyle::backgroundGray, ToastStyle::backgroundAlpha),
                background.GetAddressOf())) ||
            FAILED(target->CreateSolidColorBrush(D2D1::ColorF(ToastStyle::textColor.Rf(),
                ToastStyle::textColor.Gf(), ToastStyle::textColor.Bf(), ToastStyle::textAlpha),
                foreground.GetAddressOf())) ||
            FAILED(target->CreateSolidColorBrush(D2D1::ColorF(accentColor.Rf(), accentColor.Gf(), accentColor.Bf()),
                accent.GetAddressOf())) ||
            FAILED(target->CreateSolidColorBrush(D2D1::ColorF(ToastStyle::borderColor.Rf(),
                ToastStyle::borderColor.Gf(), ToastStyle::borderColor.Bf()), border.GetAddressOf()))) return false;
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target->BeginDraw();
        target->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        const float top = static_cast<float>(size.cy) - height;
        target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0.0f, top, width,
            static_cast<float>(size.cy)), ToastStyle::radius * scale, ToastStyle::radius * scale), background.Get());
        const float stroke = ToastStyle::borderWidth * scale;
        const float inset = stroke * 0.5f;
        target->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(inset, top + inset,
            width - inset, static_cast<float>(size.cy) - inset), ToastStyle::radius * scale,
            ToastStyle::radius * scale), border.Get(), stroke);
        fasticc::DrawToastStatusGlyph(target.Get(), accent.Get(), fasticc::UiToastKind::WarningOrError,
            D2D1::Point2F((ToastStyle::horizontalPadding + ToastStyle::glyphExtent * 0.5f) * scale,
                top + height * 0.5f), ToastStyle::glyphExtent * scale);
        target->DrawTextLayout(D2D1::Point2F((ToastStyle::horizontalPadding + ToastStyle::glyphExtent + ToastStyle::glyphGap) * scale,
            top + std::max(0.0f, (height - textHeight) * 0.5f)), layout.Get(), foreground.Get(),
            D2D1_DRAW_TEXT_OPTIONS_CLIP);
        if (FAILED(target->EndDraw())) return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = size.cx;
        info.bmiHeader.biHeight = -size.cy;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* data = nullptr;
        dc = CreateCompatibleDC(nullptr);
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
        if (!dc || !bitmap || !data) return false;
        previous = SelectObject(dc, bitmap);
        const UINT stride = static_cast<UINT>(size.cx) * 4u;
        return SUCCEEDED(pixels->CopyPixels(nullptr, stride, stride * static_cast<UINT>(size.cy),
            static_cast<BYTE*>(data)));
    }

    bool Present(HWND window) const {
        const auto frame = fasticc::ToastFrame(GetTickCount64() - started, ToastStyle::shellSelectionErrorDurationMs, animations != FALSE);
        POINT position = origin;
        position.y -= static_cast<LONG>(frame.slideDip * scale);
        POINT source{};
        SIZE dimensions = size;
        BLENDFUNCTION blend{AC_SRC_OVER, 0, static_cast<BYTE>(255.0f * frame.opacity), AC_SRC_ALPHA};
        return UpdateLayeredWindow(window, nullptr, &position, &dimensions, dc, &source, 0, &blend, ULW_ALPHA) != FALSE;
    }
};

LRESULT CALLBACK SelectionErrorPromptWndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<SelectionToast*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    switch (message) {
        case WM_NCHITTEST: return HTTRANSPARENT;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_TIMER:
            if (wParam == kSelectionErrorPromptTimerId && state) {
                if (GetTickCount64() - state->started >= ToastStyle::shellSelectionErrorDurationMs || !state->Present(window))
                    DestroyWindow(window);
                return 0;
            }
            break;
        case WM_CLOSE: DestroyWindow(window); return 0;
        case WM_DESTROY:
            KillTimer(window, kSelectionErrorPromptTimerId);
            PostQuitMessage(0);
            return 0;
        case WM_NCDESTROY: SetWindowLongPtrW(window, GWLP_USERDATA, 0); break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

int RunSelectionErrorPrompt(HINSTANCE instance, HRESULT code) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized)) return 3;
    int result = 3;
    {
        SelectionToast state;
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = &SelectionErrorPromptWndProc;
        windowClass.hInstance = instance;
        windowClass.lpszClassName = kSelectionErrorPromptClass;
        const ATOM atom = RegisterClassW(&windowClass);
        if ((atom || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) &&
            state.Prepare(GetForegroundWindow(), ShellSelectionErrorText(code))) {
            HWND window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
                WS_EX_TRANSPARENT | WS_EX_LAYERED, kSelectionErrorPromptClass, L"", WS_POPUP,
                state.origin.x, state.origin.y, state.size.cx, state.size.cy,
                nullptr, nullptr, instance, &state);
            if (window) {
                state.started = GetTickCount64();
                if (state.Present(window) && SetTimer(window, kSelectionErrorPromptTimerId, 16u, nullptr)) {
                    ShowWindow(window, SW_SHOWNOACTIVATE);
                    MSG message{};
                    int received = 0;
                    while ((received = static_cast<int>(GetMessageW(&message, nullptr, 0, 0))) > 0) {
                        TranslateMessage(&message);
                        DispatchMessageW(&message);
                    }
                    result = received == 0 ? 0 : 3;
                }
                if (IsWindow(window)) DestroyWindow(window);
            }
        }
    }
    CoUninitialize();
    return result;
}

class DropTarget final : public IDropTarget {
    std::atomic_ulong references_{1};
    ShellSelectionLaunchMode mode_{ShellSelectionLaunchMode::QuickCompression};
public:
    explicit DropTarget(ShellSelectionLaunchMode mode)
        : mode_(mode) {
        ++objects;
        lastActivity = GetTickCount64();
    }
    ~DropTarget() { --objects; lastActivity = GetTickCount64(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** value) override {
        if (!value) return E_POINTER;
        *value = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDropTarget) return E_NOINTERFACE;
        *value = static_cast<IDropTarget*>(this); AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --references_; if (!left) delete this; return left;
    }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD, POINTL, DWORD* effect) override {
        if (!effect) return E_POINTER;
        FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        *effect = data && SUCCEEDED(data->QueryGetData(&format)) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        lastActivity = GetTickCount64(); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD* effect) override {
        if (!effect) return E_POINTER;
        *effect = DROPEFFECT_COPY; lastActivity = GetTickCount64(); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override { lastActivity = GetTickCount64(); return S_OK; }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD, POINTL, DWORD* effect) override {
        if (!effect) return E_POINTER;
        *effect = DROPEFFECT_NONE;
        if (!data) {
            requestHandled = true;
            lastActivity = GetTickCount64();
            return E_INVALIDARG;
        }
        std::vector<std::wstring> paths;
        ShellSelectionError error;
        HRESULT hr = ExtractShellSelection(data, paths, 0u, false, &error);
        if (hr == S_OK) hr = LaunchQiewerForShellSelection(SiblingQiewerExecutable(nullptr),
            paths, mode_, &error);
        if (FAILED(hr)) {
            // The notification is a separate short-lived process. Its failure
            // must never replace the original COM Drop HRESULT.
            (void)NotifyShellSelectionError(nullptr, hr);
        }
        if (hr == S_OK) *effect = DROPEFFECT_COPY;
        requestHandled = true;
        lastActivity = GetTickCount64(); return hr;
    }
};

class Factory final : public IClassFactory {
    std::atomic_ulong references_{1};
    ShellSelectionLaunchMode mode_{ShellSelectionLaunchMode::QuickCompression};
public:
    explicit Factory(ShellSelectionLaunchMode mode)
        : mode_(mode) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** value) override {
        if (!value) return E_POINTER;
        *value = nullptr;
        if (iid != IID_IUnknown && iid != IID_IClassFactory) return E_NOINTERFACE;
        *value = static_cast<IClassFactory*>(this); AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --references_; if (!left) delete this; return left;
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** value) override {
        if (!value) return E_POINTER;
        *value = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        auto* target = new (std::nothrow) DropTarget(mode_);
        if (!target) return E_OUTOFMEMORY;
        const HRESULT hr = target->QueryInterface(iid, value); target->Release(); return hr;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock) ++locks; else if (locks) --locks;
        lastActivity = GetTickCount64(); return S_OK;
    }
};
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 2;
    if (argc == 3 && wcscmp(argv[1], L"--selection-error") == 0) {
        HRESULT code = E_FAIL;
        const bool parsed = ParseSelectionErrorCode(argv[2], code);
        LocalFree(argv);
        return parsed ? RunSelectionErrorPrompt(instance, code) : 2;
    }
    ShellSelectionLaunchMode mode = ShellSelectionLaunchMode::QuickCompression;
    CLSID clsid = kDevShellDropHostClsid;
    HANDLE ready = nullptr;
    bool hasEmbedding = false;
    bool hasInvalidArg = false;
    bool hasIsolatedTest = false;
    std::wstring isolatedClsid;
    std::wstring isolatedEvent;
    for (int index = 1; index < argc; ++index) {
        if (_wcsicmp(argv[index], L"--export-image") == 0) {
            mode = ShellSelectionLaunchMode::ExportImage;
        } else if (_wcsicmp(argv[index], L"--quick-compress") == 0) {
            mode = ShellSelectionLaunchMode::QuickCompression;
        } else if (_wcsicmp(argv[index], L"-Embedding") == 0 ||
                   _wcsicmp(argv[index], L"/Embedding") == 0) {
            hasEmbedding = true;
        } else if (wcscmp(argv[index], L"--isolated-test") == 0 && index + 2 < argc && !hasIsolatedTest) {
            hasIsolatedTest = true;
            isolatedClsid = argv[++index];
            isolatedEvent = argv[++index];
        } else {
            hasInvalidArg = true;
            break;
        }
    }
    if (mode == ShellSelectionLaunchMode::ExportImage) {
        clsid = kDevExportImageDropHostClsid;
    }
    bool allowed = !hasInvalidArg && hasEmbedding && !hasIsolatedTest;
    // The independent test host supplies a fresh process-local activation CLSID.
    // This branch never writes registration and cannot activate the real DEV class.
    wchar_t controlled[4]{};
    if (!hasInvalidArg && !hasEmbedding && hasIsolatedTest &&
        ::qiewer::test_hooks::ReadEnvironmentVariable(L"QIEWER_CONTROLLED_GUI_TEST", controlled, 4) == 1 &&
        controlled[0] == L'1' && SUCCEEDED(CLSIDFromString(isolatedClsid.c_str(), &clsid)) &&
        clsid != kDevShellDropHostClsid && clsid != kDevExportImageDropHostClsid) {
        ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, isolatedEvent.c_str());
        allowed = ready != nullptr;
    }
    LocalFree(argv);
    if (!allowed) return 2;
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized)) { if (ready) CloseHandle(ready); return 3; }
    auto* factory = new (std::nothrow) Factory(mode);
    DWORD cookie = 0;
    const HRESULT registered = factory ? CoRegisterClassObject(clsid, factory, CLSCTX_LOCAL_SERVER,
        REGCLS_SINGLEUSE, &cookie) : E_OUTOFMEMORY;
    if (SUCCEEDED(registered)) {
        lastActivity = GetTickCount64();
        if (ready) SetEvent(ready);
        bool running = true;
        while (running) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) running = false;
                else { TranslateMessage(&message); DispatchMessageW(&message); }
            }
            if (objects == 0 && locks == 0 && GetTickCount64() - lastActivity >
                (requestHandled ? 500u : 30000u)) running = false;
        }
        CoRevokeClassObject(cookie);
    }
    if (factory) factory->Release();
    if (ready) CloseHandle(ready);
    CoUninitialize();
    return SUCCEEDED(registered) ? 0 : 4;
}
