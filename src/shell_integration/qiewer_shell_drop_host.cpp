// DEV Shell transport: a local COM server, never an Explorer-loaded DLL.
#include "qiewer_shell_selection.h"
#include <shellapi.h>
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

constexpr wchar_t kSelectionErrorPromptClass[] = L"QiewerShellSelectionErrorPrompt";
constexpr UINT_PTR kSelectionErrorPromptTimerId = 1u;
constexpr UINT kSelectionErrorPromptTimeoutMs = 15000u;

struct SelectionErrorPromptState {
    std::wstring text;
    HWND label = nullptr;
    HWND close = nullptr;
};

bool ParseSelectionErrorCode(const wchar_t* value, HRESULT& code) noexcept {
    if (!value || !*value || value[0] == L'-' || value[0] == L'+') return false;
    wchar_t* end = nullptr;
    const unsigned long parsed = wcstoul(value, &end, 0);
    if (end == value || !end || *end != L'\0') return false;
    code = static_cast<HRESULT>(parsed);
    return FAILED(code);
}

LRESULT CALLBACK SelectionErrorPromptWndProc(HWND window, UINT message,
    WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<SelectionErrorPromptState*>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        state = create ? reinterpret_cast<SelectionErrorPromptState*>(create->lpCreateParams) : nullptr;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    }
    switch (message) {
        case WM_CREATE:
            if (!state) return -1;
            state->label = CreateWindowExW(0, L"STATIC", state->text.c_str(),
                WS_CHILD | WS_VISIBLE | SS_LEFT, 16, 16, 500, 110,
                window, nullptr, GetModuleHandleW(nullptr), nullptr);
            state->close = CreateWindowExW(0, L"BUTTON", L"关闭",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                220, 145, 100, 30, window, reinterpret_cast<HMENU>(1),
                GetModuleHandleW(nullptr), nullptr);
            if (!state->label || !state->close ||
                !SetTimer(window, kSelectionErrorPromptTimerId,
                    kSelectionErrorPromptTimeoutMs, nullptr)) return -1;
            return 0;
        case WM_SIZE:
            if (state && state->label && state->close) {
                const int width = LOWORD(lParam);
                const int height = HIWORD(lParam);
                MoveWindow(state->label, 16, 16, std::max(0, width - 32),
                    std::max(0, height - 68), TRUE);
                MoveWindow(state->close, std::max(16, (width - 100) / 2),
                    std::max(20, height - 45), 100, 30, TRUE);
            }
            return 0;
        case WM_COMMAND:
            if (LOWORD(wParam) == 1u && HIWORD(wParam) == BN_CLICKED) {
                DestroyWindow(window);
                return 0;
            }
            break;
        case WM_TIMER:
            if (wParam == kSelectionErrorPromptTimerId) {
                DestroyWindow(window);
                return 0;
            }
            break;
        case WM_CLOSE:
            DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            KillTimer(window, kSelectionErrorPromptTimerId);
            PostQuitMessage(0);
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

int RunSelectionErrorPrompt(HINSTANCE instance, HRESULT code) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = &SelectionErrorPromptWndProc;
        windowClass.hInstance = instance;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        windowClass.lpszClassName = kSelectionErrorPromptClass;
        const ATOM atom = RegisterClassW(&windowClass);
        if (!atom && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 2;
        registered = true;
    }

    SelectionErrorPromptState state;
    state.text = std::wstring(ShellSelectionErrorText(code)) +
        L"\n\n所选操作未启动。此提示将在 15 秒后自动关闭。";
    const int width = 560;
    const int height = 220;
    const int x = std::max(0, (GetSystemMetrics(SM_CXSCREEN) - width) / 2);
    const int y = std::max(0, (GetSystemMetrics(SM_CYSCREEN) - height) / 2);
    HWND window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kSelectionErrorPromptClass, L"Qiewer", WS_CAPTION | WS_SYSMENU,
        x, y, width, height, nullptr, nullptr, instance, &state);
    if (!window) return 3;
    ShowWindow(window, SW_SHOWNORMAL);
    UpdateWindow(window);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE) {
            DestroyWindow(window);
            continue;
        }
        if (IsDialogMessageW(window, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}

class DropTarget final : public IDropTarget {
    std::atomic_ulong references_{1};
public:
    DropTarget() { ++objects; lastActivity = GetTickCount64(); }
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
        std::vector<std::wstring> paths;
        ShellSelectionError error;
        HRESULT hr = ExtractShellSelection(data, paths, 0u, false, &error);
        if (hr == S_OK) hr = LaunchQiewerForShellSelection(SiblingQiewerExecutable(nullptr),
            paths, ShellSelectionLaunchMode::QuickCompression, &error);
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
public:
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
        auto* target = new (std::nothrow) DropTarget;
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
    CLSID clsid = kDevShellDropHostClsid;
    HANDLE ready = nullptr;
    bool allowed = argc == 2 && (_wcsicmp(argv[1], L"-Embedding") == 0 ||
        _wcsicmp(argv[1], L"/Embedding") == 0);
    // The independent test host supplies a fresh process-local activation CLSID.
    // This branch never writes registration and cannot activate the real DEV class.
    wchar_t controlled[4]{};
    if (argc == 4 && wcscmp(argv[1], L"--isolated-test") == 0 &&
        GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST", controlled, 4) == 1 &&
        controlled[0] == L'1' && SUCCEEDED(CLSIDFromString(argv[2], &clsid)) &&
        clsid != kDevShellDropHostClsid) {
        ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, argv[3]);
        allowed = ready != nullptr;
    }
    LocalFree(argv);
    if (!allowed) return 2;
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized)) { if (ready) CloseHandle(ready); return 3; }
    auto* factory = new (std::nothrow) Factory;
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
