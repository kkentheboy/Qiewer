// DEV Shell transport: a local COM server, never an Explorer-loaded DLL.
#include "qiewer_shell_selection.h"
#include <shellapi.h>
#include <atomic>
#include <new>

namespace {
using namespace qiewer::shell_integration;
std::atomic_ulong objects{0}, locks{0};
bool delivered = false;
ULONGLONG lastActivity = 0;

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
        HRESULT hr = ExtractShellSelection(data, paths, 0u, false);
        if (hr == S_OK) hr = LaunchQiewerForShellSelection(SiblingQiewerExecutable(nullptr),
            paths, ShellSelectionLaunchMode::QuickCompression);
        if (hr == S_OK) { *effect = DROPEFFECT_COPY; delivered = true; }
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

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 2;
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
                (delivered ? 500u : 30000u)) running = false;
        }
        CoRevokeClassObject(cookie);
    }
    if (factory) factory->Release();
    if (ready) CloseHandle(ready);
    CoUninitialize();
    return SUCCEEDED(registered) ? 0 : 4;
}
