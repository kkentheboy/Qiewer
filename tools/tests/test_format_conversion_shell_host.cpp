// Independent COM host: no registration, Explorer injection or registry access.
#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <commctrl.h>
#include <filesystem>
#include <fstream>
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
#include "../../src/ui_theme.h"

namespace {
constexpr CLSID kConversionClass = {0x4b109c7b, 0xe95f, 0x4c82,
    {0x94, 0x05, 0x65, 0xeb, 0x6d, 0xbd, 0x64, 0xc1}};
constexpr CLSID kExportImageClass = {0x7e3b5d92, 0x4c18, 0x4a65,
    {0xb3, 0xe1, 0x9f, 0x42, 0xd8, 0xc1, 0x05, 0xa3}};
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
    const std::vector<std::wstring> psdSample = {L"C:\\photo folder\\a.psd", L"C:\\photo folder\\b.cr3"};
    check(BuildQiewerShellSelectionCommand(modulePath, psdSample,
        ShellSelectionLaunchMode::QuickCompression, command, &error) == S_OK,
        "explicit conversion mode builds command without extension guessing");
    parsed = CommandLineToArgvW(command.c_str(), &count);
    check(parsed && count == 4 && std::wstring(parsed[1]) == L"--quick-compress",
        "QuickCompression keeps --quick-compress regardless of file extensions");
    if (parsed) LocalFree(parsed);
    check(BuildQiewerShellSelectionCommand(modulePath, psdSample,
        ShellSelectionLaunchMode::ExportImage, command, &error) == S_OK,
        "explicit ExportImage mode builds --export-image command");
    parsed = CommandLineToArgvW(command.c_str(), &count);
    check(parsed && count == 4 && std::wstring(parsed[1]) == L"--export-image" &&
        std::wstring(parsed[2]) == psdSample[0] && std::wstring(parsed[3]) == psdSample[1],
        "ExportImage retains flag and all selected paths");
    if (parsed) LocalFree(parsed);
    manyData->Release();

    const std::vector<std::wstring> mixedSixPaths = {
        L"C:\\selection-errors\\img1.jpg",
        L"C:\\selection-errors\\img2.png",
        L"C:\\selection-errors\\img3.gif",
        L"C:\\selection-errors\\img4.webp",
        L"C:\\selection-errors\\notes.txt",
        L"C:\\selection-errors\\img5.exr",
        L"C:\\selection-errors\\img6.arw"
    };
    auto* sixImagesData = new SyntheticHdropDataObject(mixedSixPaths);
    extracted.clear();
    const HRESULT sixHr = ExtractShellSelection(sixImagesData, extracted, 64u, true, &error);
    check(sixHr == S_OK && extracted.size() == 6u &&
        extracted[0] == mixedSixPaths[0] &&
        extracted[1] == mixedSixPaths[1] &&
        extracted[2] == mixedSixPaths[2] &&
        extracted[3] == mixedSixPaths[3] &&
        extracted[4] == mixedSixPaths[5] &&
        extracted[5] == mixedSixPaths[6],
        "open shell selection retains >4 supported images up to 64 and filters unsupported paths");
    sixImagesData->Release();

    std::cout << (passed ? "PASS" : "FAIL")
        << ": --selection-errors CF_HDROP extraction/command boundary\n";
    return passed ? 0 : 1;
}
}

// Explicit interactive probe, separate from the non-GUI CTest modes.
int RunToastTest(const wchar_t* executable, const wchar_t* screenshot) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HWND foreground = GetForegroundWindow();
    std::wstring command = qiewer::shell_integration::QuoteShellArgument(executable) +
        L" --selection-error 0x80070057";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const auto started = GetTickCount64();
    if (!CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE, 0,
            nullptr, nullptr, &startup, &process)) return 1;
    WindowSearch search{process.dwProcessId};
    search.className = L"QiewerShellSelectionToast";
    while (GetTickCount64() - started < 4000u) {
        search.window = nullptr;
        search.count = 0;
        EnumWindows(FindBatchWindow, reinterpret_cast<LPARAM>(&search));
        if (search.window || WaitForSingleObject(process.hProcess, 0) == WAIT_OBJECT_0) break;
        Sleep(10);
    }
    bool passed = search.window && search.count == 1;
    if (passed) {
        const LONG_PTR style = GetWindowLongPtrW(search.window, GWL_STYLE);
        const LONG_PTR extended = GetWindowLongPtrW(search.window, GWL_EXSTYLE);
        const LONG_PTR required = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_LAYERED;
        RECT rect{};
        GetWindowRect(search.window, &rect);
        const float scale = static_cast<float>(GetDpiForWindow(search.window)) / 96.0f;
        passed = (style & WS_POPUP) && !(style & (WS_CAPTION | WS_SYSMENU | WS_THICKFRAME)) &&
            (extended & required) == required && GetWindow(search.window, GW_CHILD) == nullptr &&
            GetWindowTextLengthW(search.window) == 0 && GetForegroundWindow() == foreground &&
            rect.right - rect.left <= static_cast<LONG>(fasticc::UiToastStyle::maximumWidth * scale + 1.0f) &&
            rect.bottom - rect.top < static_cast<LONG>(150.0f * scale);
        // Capture the real desktop composition after the shared entrance fade.
        Sleep(200);
        const int width = rect.right - rect.left + 32;
        const int height = rect.bottom - rect.top + 32;
        HDC screen = GetDC(nullptr);
        HDC capture = CreateCompatibleDC(screen);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* data = nullptr;
        HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &data, nullptr, 0);
        HGDIOBJ old = bitmap && capture ? SelectObject(capture, bitmap) : nullptr;
        bool captured = old && data && BitBlt(capture, 0, 0, width, height, screen,
            rect.left - 16, rect.top - 16, SRCCOPY | CAPTUREBLT);
        if (captured) {
            GdiFlush();
            BITMAPFILEHEADER header{};
            header.bfType = 0x4d42;
            header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
            const DWORD bytes = static_cast<DWORD>(width * height * 4);
            header.bfSize = header.bfOffBits + bytes;
            std::ofstream output(std::filesystem::path(screenshot), std::ios::binary);
            output.write(reinterpret_cast<const char*>(&header), sizeof(header));
            output.write(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(info.bmiHeader));
            output.write(static_cast<const char*>(data), bytes);
            captured = output.good();
        }
        passed = passed && captured;
        if (old) SelectObject(capture, old);
        if (bitmap) DeleteObject(bitmap);
        if (capture) DeleteDC(capture);
        if (screen) ReleaseDC(nullptr, screen);
    }
    const DWORD completion = WaitForSingleObject(process.hProcess, 5000);
    const auto elapsed = GetTickCount64() - started;
    if (completion != WAIT_OBJECT_0) {
        // Retained handle belongs only to the child started by this probe.
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 1000);
    }
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    passed = passed && completion == WAIT_OBJECT_0 && code == 0 &&
        elapsed >= fasticc::UiToastStyle::shellSelectionErrorDurationMs && elapsed < 4000u &&
        GetForegroundWindow() == foreground;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    std::cout << (passed ? "PASS" : "FAIL")
        << ": real Shell toast; no caption/buttons/focus change; automatic expiry ms=" << elapsed << "\n";
    return passed ? 0 : 1;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 4 && wcscmp(argv[1], L"--toast-only") == 0) {
        return RunToastTest(argv[2], argv[3]);
    }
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
    const bool rejectNull = wcscmp(argv[2], L"--reject-null") == 0;
    const bool rejection = rejectPath || rejectCommand || rejectNull;
    const std::filesystem::path dll = std::filesystem::absolute(argv[1]);
    const std::filesystem::path source = std::filesystem::absolute(argv[2]);
    const bool exportMode = !rejection &&
        (qiewer::preview::HasFormatFeature(qiewer::preview::DescribeFormat(source.wstring()).features, qiewer::preview::FormatFeature::Psd) ||
         qiewer::preview::HasFormatFeature(qiewer::preview::DescribeFormat(source.wstring()).features, qiewer::preview::FormatFeature::Ai) ||
         qiewer::preview::HasFormatFeature(qiewer::preview::DescribeFormat(source.wstring()).features, qiewer::preview::FormatFeature::Raw));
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
        std::wstring command = L"\"" + dll.wstring() + L"\" --isolated-test " + guid + L" \"" + eventName + L"\"" +
            (exportMode ? L" --export-image" : L"");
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
        hr = getClass(exportMode ? kExportImageClass : kConversionClass, IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr)) hr = factory->CreateInstance(nullptr, IID_PPV_ARGS(&target));
    }
    if (SUCCEEDED(hr)) {
        if (rejectNull) {
            data = nullptr;
        } else if (rejection) {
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
    if (SUCCEEDED(hr) && !rejectNull) hr = target->DragEnter(data, 0, point, &effect);
    passed = SUCCEEDED(hr) && effect == DROPEFFECT_COPY;
    const auto dropStarted = GetTickCount64();
    if (passed) hr = target->Drop(data, 0, point, &effect);
    const auto dropMs = GetTickCount64() - dropStarted;
    if (rejectNull) {
        passed = passed && hr == E_INVALIDARG && effect == DROPEFFECT_NONE && dropMs < 2000u;
        for (const auto* name : {L"QiewerShellDropHost.exe", L"Qiewer.exe"}) {
            DWORD childPid = 0;
            HANDLE child = FindOwnedChild((dll.parent_path() / name).wstring(), childPid,
                localServer ? server.dwProcessId : GetCurrentProcessId());
            passed = passed && !child;
            if (child) CloseHandle(child);
        }
        if (target) target->Release();
        if (factory) factory->Release();
        CoTaskMemFree(secondId);
        CoTaskMemFree(firstId);
        CoTaskMemFree(folder);
        if (module) FreeLibrary(module);
        if (server.hProcess) {
            const DWORD completed = WaitForSingleObject(server.hProcess, 2500u);
            if (completed != WAIT_OBJECT_0) { TerminateProcess(server.hProcess, 1); passed = false; }
            DWORD code = 1;
            GetExitCodeProcess(server.hProcess, &code);
            passed = passed && code == 0;
            CloseHandle(server.hProcess);
            CloseHandle(server.hThread);
        }
        if (ready) CloseHandle(ready);
        CoUninitialize();
        std::cout << (passed ? "PASS" : "FAIL") << ": null Drop; no notification/Viewer; bounded host exit\n";
        return passed ? 0 : 1;
    }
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
            if (rejection) search.className = L"QiewerShellSelectionToast";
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
        if (exportMode) {
            wchar_t title[80]{};
            GetWindowTextW(search.window, title, 80);
            passed = passed && wcscmp(title, L"导出图片") == 0;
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
    // Command-overflow mode also proves the toast's automatic brief expiry.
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
        << (rejection ? " complete selection rejected; bounded independent toast; no Viewer\n"
                      : " conversion COM factory + CF_HDROP -> one two-row batch window\n");
    return passed ? 0 : 1;
}
