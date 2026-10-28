// Independent COM host: no registration, Explorer injection or registry access.
#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <commctrl.h>
#include <filesystem>
#include <cstring>
#include <iostream>
#include <string>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
unsigned selectionProcessLaunches = 0u;
BOOL WINAPI TrackSelectionCreateProcessW(LPCWSTR application, LPWSTR command,
    LPSECURITY_ATTRIBUTES processAttributes, LPSECURITY_ATTRIBUTES threadAttributes,
    BOOL inheritHandles, DWORD flags, LPVOID environment, LPCWSTR directory,
    LPSTARTUPINFOW startup, LPPROCESS_INFORMATION process) {
    ++selectionProcessLaunches;
    return ::CreateProcessW(application, command, processAttributes, threadAttributes,
        inheritHandles, flags, environment, directory, startup, process);
}
}
#define CreateProcessW TrackSelectionCreateProcessW
#include "../../src/shell_integration/qiewer_shell_selection.cpp"
#undef CreateProcessW

namespace {
constexpr CLSID kConversionClass = {0x4b109c7b, 0xe95f, 0x4c82,
    {0x94, 0x05, 0x65, 0xeb, 0x6d, 0xbd, 0x64, 0xc1}};
struct WindowSearch {
    DWORD pid;
    HWND window = nullptr;
    unsigned int count = 0;
    const wchar_t* className = L"QiewerBatchConversionDialog";
};
BOOL CALLBACK FindBatchWindow(HWND window, LPARAM parameter) {
    auto& search = *reinterpret_cast<WindowSearch*>(parameter);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    wchar_t name[100]{};
    if (pid == search.pid && IsWindowVisible(window) && GetClassNameW(window, name, 100) &&
        wcscmp(name, search.className) == 0) {
        search.window = window;
        ++search.count;
    }
    return TRUE;
}
HANDLE FindOwnedChild(const std::wstring& expected, DWORD& childPid, DWORD parentPid) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return nullptr;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    HANDLE result = nullptr;
    if (Process32FirstW(snapshot, &entry)) do {
        if (entry.th32ParentProcessID != parentPid) continue;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE,
            FALSE, entry.th32ProcessID);
        if (!process) continue;
        wchar_t path[32768]{};
        DWORD length = 32768;
        if (QueryFullProcessImageNameW(process, 0, path, &length) &&
            _wcsicmp(path, expected.c_str()) == 0) {
            result = process;
            childPid = entry.th32ProcessID;
            break;
        }
        CloseHandle(process);
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    return result;
}

class SyntheticHdropDataObject final : public IDataObject {
public:
    explicit SyntheticHdropDataObject(std::vector<std::wstring> paths, bool throwOnRead = false)
        : paths_(std::move(paths)), throwOnRead_(throwOnRead) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** value) override {
        if (!value) return E_POINTER;
        *value = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDataObject) return E_NOINTERFACE;
        *value = static_cast<IDataObject*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --references_;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* format, STGMEDIUM* medium) override {
        if (throwOnRead_) throw std::runtime_error("in-process data object failed");
        if (!format || !medium) return E_POINTER;
        if (format->cfFormat != CF_HDROP || !(format->tymed & TYMED_HGLOBAL) ||
            format->dwAspect != DVASPECT_CONTENT) return DV_E_FORMATETC;
        SIZE_T bytes = sizeof(DROPFILES) + sizeof(wchar_t);
        for (const auto& path : paths_) bytes += (path.size() + 1u) * sizeof(wchar_t);
        HGLOBAL global = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
        if (!global) return E_OUTOFMEMORY;
        auto* drop = static_cast<DROPFILES*>(GlobalLock(global));
        if (!drop) {
            GlobalFree(global);
            return E_OUTOFMEMORY;
        }
        drop->pFiles = static_cast<DWORD>(sizeof(DROPFILES));
        drop->fWide = TRUE;
        auto* target = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(drop) + drop->pFiles);
        for (const auto& path : paths_) {
            std::memcpy(target, path.c_str(), (path.size() + 1u) * sizeof(wchar_t));
            target += path.size() + 1u;
        }
        *target = L'\0';
        GlobalUnlock(global);
        *medium = STGMEDIUM{};
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = global;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* format) override {
        if (!format) return E_POINTER;
        return format->cfFormat == CF_HDROP && (format->tymed & TYMED_HGLOBAL) &&
                format->dwAspect == DVASPECT_CONTENT ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        if (out) out->ptd = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD, IEnumFORMATETC**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    ~SyntheticHdropDataObject() = default;
    ULONG references_ = 1u;
    std::vector<std::wstring> paths_;
    bool throwOnRead_ = false;
};

int RunSelectionErrorTests() {
    using namespace qiewer::shell_integration;
    bool passed = true;
    const auto check = [&](bool value, const char* label) {
        if (!value) {
            std::cerr << "FAIL: " << label << "\n";
            passed = false;
        }
    };

    std::wstring longPath = L"C:\\selection-errors\\" + std::wstring(32760u, L'x') + L".jpg";
    const auto started = GetTickCount64();
    auto* longData = new SyntheticHdropDataObject({L"C:\\selection-errors\\valid.jpg", longPath});
    std::vector<std::wstring> extracted = {L"stale path must be cleared"};
    ShellSelectionError error;
    const HRESULT pathHr = ExtractShellSelection(longData, extracted, 0u, false, &error);
    check(pathHr == HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE),
        "overlong CF_HDROP path returns ERROR_FILENAME_EXCED_RANGE");
    check(extracted.empty(), "failed extraction clears partial paths");
    check(error.code == pathHr && !error.text.empty(), "path failure exposes HRESULT and text");
    longData->Release();
    auto* throwingData = new SyntheticHdropDataObject({}, true);
    extracted = {L"stale"};
    check(ExtractShellSelection(throwingData, extracted, 0u, false, &error) == E_UNEXPECTED &&
        extracted.empty() && error.code == E_UNEXPECTED && !error.text.empty(),
        "data-object exceptions cannot escape the noexcept COM helper");
    throwingData->Release();

    std::vector<std::wstring> manyPaths;
    manyPaths.reserve(700u);
    for (std::size_t index = 0u; index < 700u; ++index) {
        manyPaths.push_back(L"C:\\selection-errors\\" + std::wstring(64u, L'y') +
            std::to_wstring(index) + L".jpg");
    }
    auto* manyData = new SyntheticHdropDataObject(manyPaths);
    extracted.clear();
    const HRESULT extractionHr = ExtractShellSelection(manyData, extracted, 0u, false, &error);
    check(extractionHr == S_OK && extracted.size() == manyPaths.size(),
        "large CF_HDROP selection extracts completely");

    wchar_t modulePath[32768]{};
    const DWORD moduleLength = GetModuleFileNameW(nullptr, modulePath, _countof(modulePath));
    std::wstring command = L"sentinel";
    const HRESULT commandHr = moduleLength == 0u
        ? E_FAIL
        : BuildQiewerShellSelectionCommand(modulePath, extracted,
            ShellSelectionLaunchMode::QuickCompression, command, &error);
    check(commandHr == HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW),
        "oversized complete selection returns ERROR_BUFFER_OVERFLOW");
    check(command.empty(), "oversized command is not partially retained");
    check(error.code == commandHr && !error.text.empty(), "command failure exposes HRESULT and text");
    const unsigned launchesBefore = selectionProcessLaunches;
    const HRESULT launchHr = LaunchQiewerForShellSelection(modulePath, extracted,
        ShellSelectionLaunchMode::QuickCompression, &error);
    check(launchHr == commandHr && error.code == launchHr && !error.text.empty(),
        "production launcher propagates complete-selection error");
    check(selectionProcessLaunches == launchesBefore,
        "production rejection never calls CreateProcessW");
    check(GetTickCount64() - started < 1000u, "selection errors return without modal waiting");
    const std::vector<std::wstring> normal = {L"C:\\photo folder\\a.jpg", L"C:\\photo folder\\b.jpg"};
    check(BuildQiewerShellSelectionCommand(modulePath, normal,
        ShellSelectionLaunchMode::QuickCompression, command, &error) == S_OK,
        "normal complete selection builds successfully");
    int count = 0;
    LPWSTR* parsed = CommandLineToArgvW(command.c_str(), &count);
    check(parsed && count == 4 && std::wstring(parsed[1]) == L"--quick-compress" &&
        std::wstring(parsed[2]) == normal[0] && std::wstring(parsed[3]) == normal[1],
        "normal conversion retains flag and all selected paths");
    if (parsed) LocalFree(parsed);
    manyData->Release();

    std::cout << (passed ? "PASS" : "FAIL")
        << ": --selection-errors CF_HDROP extraction/command boundary\n";
    return passed ? 0 : 1;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && wcscmp(argv[1], L"--selection-errors") == 0) {
        return RunSelectionErrorTests();
    }
    if (argc == 2 && wcscmp(argv[1], L"--quote-only") == 0) {
        const std::vector<std::wstring> paths = {
            L"", L"C:\\", L"C:\\photo folder\\", L"C:\\photo folder\\a.jpg",
            L"\\\\server\\share\\", L"quoted\"value", L"C:\\double\\\\"};
        std::wstring command = L"host.exe";
        for (const auto& path : paths) {
            command += L" " + qiewer::shell_integration::QuoteShellArgument(path);
        }
        int count = 0;
        LPWSTR* parsed = CommandLineToArgvW(command.c_str(), &count);
        bool passed = parsed && count == static_cast<int>(paths.size() + 1u);
        for (std::size_t i = 0; passed && i < paths.size(); ++i) passed = paths[i] == parsed[i + 1u];
        if (parsed) LocalFree(parsed);
        std::cout << (passed ? "PASS" : "FAIL") << ": shell arguments round-trip without launching a viewer\n";
        return passed ? 0 : 1;
    }
    if (argc != 4 && argc != 5) return 2;
    const bool localServer = argc == 5;
    const bool rejectPath = wcscmp(argv[2], L"--reject-path") == 0;
    const bool rejectCommand = wcscmp(argv[2], L"--reject-command") == 0;
    const bool rejection = rejectPath || rejectCommand;
    const std::filesystem::path dll = std::filesystem::absolute(argv[1]);
    const std::filesystem::path source = std::filesystem::absolute(argv[2]);
    const std::filesystem::path root = std::filesystem::absolute(argv[3]) /
        (L"host-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    std::filesystem::create_directories(root);
    const auto first = root / (L"first photo" + source.extension().wstring());
    const auto second = root / (L"second photo" + source.extension().wstring());
    if (!rejection) {
        std::filesystem::copy_file(source, first);
        std::filesystem::copy_file(source, second);
    }
    SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
    SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", root.c_str());
    SetEnvironmentVariableW(L"TEMP", root.c_str());
    SetEnvironmentVariableW(L"TMP", root.c_str());
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 3;
    HMODULE module = localServer ? nullptr : LoadLibraryW(dll.c_str());
    if (!localServer && !module) return 4;
    PROCESS_INFORMATION server{};
    HANDLE ready = nullptr;
    CLSID isolated{};
    bool serverReady = true;
    if (localServer) {
        CoCreateGuid(&isolated);
        wchar_t guid[50]{}; StringFromGUID2(isolated, guid, 50);
        const std::wstring eventName = L"Local\\QiewerShellHostTest-" + std::to_wstring(GetCurrentProcessId());
        ready = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());
        std::wstring command = L"\"" + dll.wstring() + L"\" --isolated-test " + guid + L" \"" + eventName + L"\"";
        STARTUPINFOW startup{}; startup.cb = sizeof(startup);
        serverReady = ready && CreateProcessW(dll.c_str(), command.data(), nullptr, nullptr,
            FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &server);
        if (serverReady) serverReady = WaitForSingleObject(ready, 10000) == WAIT_OBJECT_0;
    }
    using GetClassObject = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
    const auto getClass = module ? reinterpret_cast<GetClassObject>(GetProcAddress(module, "DllGetClassObject")) : nullptr;
    IClassFactory* factory = nullptr;
    IDropTarget* target = nullptr;
    IDataObject* data = nullptr;
    PIDLIST_ABSOLUTE folder = ILCreateFromPathW(root.c_str());
    PIDLIST_ABSOLUTE firstId = ILCreateFromPathW(first.c_str());
    PIDLIST_ABSOLUTE secondId = ILCreateFromPathW(second.c_str());
    bool passed = (localServer ? serverReady : getClass != nullptr) &&
        (rejection || (folder && firstId && secondId));
    HRESULT hr = E_FAIL;
    if (passed && localServer) hr = CoCreateInstance(isolated, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&target));
    else if (passed) {
        hr = getClass(kConversionClass, IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr)) hr = factory->CreateInstance(nullptr, IID_PPV_ARGS(&target));
    }
    if (SUCCEEDED(hr)) {
        if (rejection) {
            std::vector<std::wstring> paths;
            if (rejectPath) paths.push_back(L"C:\\" + std::wstring(32767u, L'x') + L".jpg");
            else for (unsigned index = 0u; index < 700u; ++index)
                paths.push_back(L"C:\\" + std::wstring(64u, L'x') + std::to_wstring(index) + L".jpg");
            data = new SyntheticHdropDataObject(std::move(paths));
        } else {
            PCUITEMID_CHILD children[] = {ILFindLastID(firstId), ILFindLastID(secondId)};
            hr = SHCreateDataObject(folder, 2, children, nullptr, IID_PPV_ARGS(&data));
        }
    }
    DWORD effect = DROPEFFECT_COPY;
    POINTL point{};
    if (SUCCEEDED(hr)) hr = target->DragEnter(data, 0, point, &effect);
    passed = SUCCEEDED(hr) && effect == DROPEFFECT_COPY;
    const auto dropStarted = GetTickCount64();
    if (passed) hr = target->Drop(data, 0, point, &effect);
    const auto dropMs = GetTickCount64() - dropStarted;
    passed = passed && (rejection
        ? hr == HRESULT_FROM_WIN32(rejectPath ? ERROR_FILENAME_EXCED_RANGE : ERROR_BUFFER_OVERFLOW) &&
            effect == DROPEFFECT_NONE && dropMs < 2000u
        : SUCCEEDED(hr));
    DWORD pid = 0;
    HANDLE process = nullptr;
    WindowSearch search{};
    const ULONGLONG deadline = GetTickCount64() + 30000;
    while (passed && GetTickCount64() < deadline) {
        if (!process) process = FindOwnedChild((dll.parent_path() /
            (rejection ? L"QiewerShellDropHost.exe" : L"Qiewer.exe")).wstring(), pid,
            localServer ? server.dwProcessId : GetCurrentProcessId());
        if (process) {
            search = {pid};
            if (rejection) search.className = L"QiewerShellSelectionErrorPrompt";
            EnumWindows(FindBatchWindow, reinterpret_cast<LPARAM>(&search));
            if (search.window) break;
            if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0) break;
        }
        Sleep(20);
    }
    passed = passed && process && search.window && search.count == 1;
    if (passed && rejection) {
        DWORD viewerPid = 0u;
        HANDLE unexpected = FindOwnedChild((dll.parent_path() / L"Qiewer.exe").wstring(),
            viewerPid, localServer ? server.dwProcessId : GetCurrentProcessId());
        passed = unexpected == nullptr;
        if (unexpected) CloseHandle(unexpected);
        std::cout << "rejected HRESULT=0x" << std::hex << static_cast<unsigned long>(hr)
            << std::dec << " DropMs=" << dropMs << " promptPid=" << pid
            << " normalViewerLaunched=" << (unexpected ? 1 : 0) << "\n";
    }
    if (passed && !rejection) {
        DWORD_PTR count = 0;
        passed = SendMessageTimeoutW(GetDlgItem(search.window, 6209), LVM_GETITEMCOUNT,
            0, 0, SMTO_ABORTIFHUNG, 5000, &count) && count == 2;
        if (source.extension() == L".psd" || source.extension() == L".psb") {
            wchar_t title[80]{};
            GetWindowTextW(search.window, title, 80);
            passed = passed && wcscmp(title, L"PSD / PSB 导出图片") == 0;
            const ULONGLONG exportDeadline = GetTickCount64() + 30000;
            bool exported = false;
            while (passed && GetTickCount64() < exportDeadline) {
                exported = (std::filesystem::exists(root / L"first photo.png") ||
                    std::filesystem::exists(root / L"first photo.jpg")) &&
                    (std::filesystem::exists(root / L"second photo.png") ||
                    std::filesystem::exists(root / L"second photo.jpg"));
                if (exported) break;
                Sleep(20);
            }
            passed = passed && exported;
        }
    }
    // The process is our direct child launched by this Drop call. Request normal
    // cancellation/close and wait for its executor; never terminate a user viewer.
    // Command-overflow mode also proves the prompt's automatic 15-second exit.
    if (search.window && !rejectCommand) PostMessageW(search.window, WM_CLOSE, 0, 0);
    if (process) {
        const DWORD completion = WaitForSingleObject(process, 30000);
        if (completion == WAIT_TIMEOUT) {
            // This retained handle belongs only to our verified direct child.
            // A broken close must not leave a test-created viewer behind.
            TerminateProcess(process, 1);
            WaitForSingleObject(process, 5000);
        }
        passed = completion == WAIT_OBJECT_0 && passed;
        CloseHandle(process);
    }
    if (data) data->Release();
    if (target) target->Release();
    if (factory) factory->Release();
    CoTaskMemFree(secondId);
    CoTaskMemFree(firstId);
    CoTaskMemFree(folder);
    if (module) FreeLibrary(module);
    if (server.hProcess) {
        const DWORD completed = WaitForSingleObject(server.hProcess, 35000);
        if (completed != WAIT_OBJECT_0) { TerminateProcess(server.hProcess, 1); passed = false; }
        DWORD code = 1; GetExitCodeProcess(server.hProcess, &code);
        passed = passed && code == 0;
        CloseHandle(server.hProcess); CloseHandle(server.hThread);
    }
    if (ready) CloseHandle(ready);
    CoUninitialize();
    std::cout << (passed ? "PASS" : "FAIL")
        << (localServer ? ": isolated out-of-process RPC" : ": isolated in-process factory")
        << (rejection ? " complete selection rejected; bounded independent prompt; no Viewer\n"
                      : " conversion COM factory + CF_HDROP -> one two-row batch window\n");
    return passed ? 0 : 1;
}
