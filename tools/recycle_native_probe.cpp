#ifndef _WIN32
#error "recycle_native_probe.cpp is a Windows-only diagnostic host"
#endif

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl_core.h>
#include <shlobj.h>
#include <wrl/client.h>

#include "../src/file_commit_transaction.h"
#include "../src/file_identity.h"

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "uuid.lib")

#include <algorithm>
#include <cstddef>
#include <clocale>
#include <cwchar>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <memory>
#include <new>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr int kUsageError = 2;
constexpr int kUnsupportedMode = 3;
constexpr int kExecutionError = 4;

constexpr wchar_t kFixtureRelativePath[] =
    L"tools\\test_assets\\jpeg_exif\\left01.jpg";
constexpr wchar_t kProbeRelativeRoot[] =
    L"test_artifacts\\recycle-native-probe";

enum class Mode {
    None,
    Hold,
    Stage,
    NativeRoundtrip,
};

struct Options {
    bool selfTest = false;
    bool plan = false;
    bool execute = false;
    Mode mode = Mode::None;
    std::wstring fixtureArgument;
};

struct FileIdentity {
    bool valid = false;
    DWORD volumeSerial = 0;
    DWORD fileIndexHigh = 0;
    DWORD fileIndexLow = 0;
    ULONGLONG fileSize = 0;
};

struct RunPaths {
    std::wstring root;
    std::wstring fixture;
    std::wstring runDirectory;
    std::wstring copy;
};

struct ProgressResult {
    bool startCalled = false;
    bool finishCalled = false;
    HRESULT finishHr = E_UNEXPECTED;
    bool postDeleteCalled = false;
    HRESULT postDeleteHr = E_UNEXPECTED;
    bool postDeleteCreatedItem = false;
};

struct ShellResult {
    HRESULT coInitializeHr = E_UNEXPECTED;
    HRESULT createOperationHr = E_UNEXPECTED;
    HRESULT setFlagsHr = E_UNEXPECTED;
    HRESULT adviseHr = E_UNEXPECTED;
    HRESULT createItemHr = E_UNEXPECTED;
    HRESULT deleteItemHr = E_UNEXPECTED;
    HRESULT performOperationsHr = E_UNEXPECTED;
    HRESULT unadviseHr = E_UNEXPECTED;
    HRESULT abortedHr = E_UNEXPECTED;
    BOOL aborted = FALSE;
    DWORD createItemLastError = ERROR_SUCCESS;
    DWORD operationLastError = ERROR_SUCCESS;
    ProgressResult progress;
};

template <typename T>
void SafeRelease(T*& value) noexcept {
    if (value) {
        value->Release();
        value = nullptr;
    }
}

class ScopedHandle {
public:
    ScopedHandle() noexcept = default;
    explicit ScopedHandle(HANDLE value) noexcept : value_(value) {}
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    ScopedHandle(ScopedHandle&& other) noexcept : value_(other.release()) {}
    ScopedHandle& operator=(ScopedHandle&& other) noexcept {
        if (this != &other) reset(other.release());
        return *this;
    }
    ~ScopedHandle() { reset(); }

    HANDLE get() const noexcept { return value_; }
    bool valid() const noexcept { return value_ != nullptr && value_ != INVALID_HANDLE_VALUE; }
    HANDLE release() noexcept {
        HANDLE result = value_;
        value_ = nullptr;
        return result;
    }
    void reset(HANDLE value = nullptr) noexcept {
        if (valid()) CloseHandle(value_);
        value_ = value;
    }

private:
    HANDLE value_ = nullptr;
};

std::wstring JoinPath(const std::wstring& parent, const std::wstring& child) {
    if (parent.empty()) return child;
    if (parent.back() == L'\\') return parent + child;
    return parent + L"\\" + child;
}

std::wstring ParentPath(const std::wstring& path) {
    const std::size_t separator = path.find_last_of(L"\\/");
    if (separator == std::wstring::npos) return {};
    if (separator == 0u) return path.substr(0u, 1u);
    if (separator == 2u && path.size() > 2u && path[1] == L':') {
        return path.substr(0u, 3u);
    }
    return path.substr(0u, separator);
}

std::wstring FullPath(const std::wstring& path) {
    if (path.empty()) return {};
    DWORD required = GetFullPathNameW(path.c_str(), 0u, nullptr, nullptr);
    if (required == 0u) return {};
    std::vector<wchar_t> buffer(static_cast<std::size_t>(required) + 1u, L'\0');
    const DWORD length = GetFullPathNameW(
        path.c_str(), static_cast<DWORD>(buffer.size()), buffer.data(), nullptr);
    if (length == 0u || length >= buffer.size()) return {};
    return std::wstring(buffer.data(), length);
}

bool SamePath(const std::wstring& left, const std::wstring& right) {
    return !left.empty() && !right.empty() && _wcsicmp(left.c_str(), right.c_str()) == 0;
}

bool IsDirectory(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u &&
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0u;
}

bool IsRegularFile(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u &&
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0u;
}

bool IsPathUnder(const std::wstring& root, const std::wstring& path) {
    if (!SamePath(root, path) &&
        (path.size() <= root.size() ||
         _wcsnicmp(root.c_str(), path.c_str(), root.size()) != 0 ||
         path[root.size()] != L'\\')) {
        return false;
    }
    return true;
}

bool EnsureDirectory(const std::wstring& path, std::wstring& error) {
    if (path.empty()) {
        error = L"目录路径为空。";
        return false;
    }
    if (IsDirectory(path)) return true;

    const DWORD existingAttributes = GetFileAttributesW(path.c_str());
    if (existingAttributes != INVALID_FILE_ATTRIBUTES) {
        error = L"目标路径已存在且不是普通目录：" + path;
        return false;
    }

    const std::wstring parent = ParentPath(path);
    if (!parent.empty() && !SamePath(parent, path) && !EnsureDirectory(parent, error)) {
        return false;
    }
    if (CreateDirectoryW(path.c_str(), nullptr) != FALSE) return true;
    const DWORD createError = GetLastError();
    if (createError == ERROR_ALREADY_EXISTS && IsDirectory(path)) return true;
    std::wostringstream message;
    message << L"无法创建目录：" << path << L"，Win32=" << createError;
    error = message.str();
    return false;
}

std::wstring GetCurrentDirectoryPath() {
    DWORD capacity = MAX_PATH;
    for (;;) {
        std::vector<wchar_t> buffer(static_cast<std::size_t>(capacity), L'\0');
        const DWORD length = GetCurrentDirectoryW(capacity, buffer.data());
        if (length == 0u) return {};
        if (length < capacity - 1u) return std::wstring(buffer.data(), length);
        capacity = length + 2u;
    }
}

std::wstring GetExecutableDirectory() {
    DWORD capacity = MAX_PATH;
    for (;;) {
        std::vector<wchar_t> buffer(static_cast<std::size_t>(capacity), L'\0');
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), capacity);
        if (length == 0u) return {};
        if (length < capacity - 1u) {
            return ParentPath(std::wstring(buffer.data(), length));
        }
        capacity *= 2u;
        if (capacity > 32768u) return {};
    }
}

bool LooksLikeQiewerRoot(const std::wstring& candidate) {
    return IsRegularFile(JoinPath(candidate, L"AGENTS.md")) &&
        IsRegularFile(JoinPath(candidate, L"CMakeLists.txt")) &&
        IsRegularFile(JoinPath(candidate, kFixtureRelativePath));
}

std::wstring FindProjectRoot() {
    std::vector<std::wstring> seeds;
    const std::wstring current = FullPath(GetCurrentDirectoryPath());
    const std::wstring executable = FullPath(GetExecutableDirectory());
    if (!current.empty()) seeds.push_back(current);
    if (!executable.empty() && !SamePath(executable, current)) seeds.push_back(executable);

    for (const std::wstring& seed : seeds) {
        std::wstring candidate = seed;
        for (unsigned int depth = 0u; depth < 32u && !candidate.empty(); ++depth) {
            if (LooksLikeQiewerRoot(candidate)) return candidate;
            const std::wstring parent = ParentPath(candidate);
            if (parent.empty() || SamePath(parent, candidate)) break;
            candidate = parent;
        }
    }
    return {};
}

bool ValidateFixturePath(
    const std::wstring& root,
    const std::wstring& argument,
    std::wstring& fixture,
    std::wstring& error) {
    const bool absolute =
        (argument.size() >= 2u && argument[1] == L':') ||
        (!argument.empty() && (argument.front() == L'\\' || argument.front() == L'/'));
    fixture = FullPath(absolute ? argument : JoinPath(root, argument));
    const std::wstring expected = FullPath(JoinPath(root, kFixtureRelativePath));
    if (fixture.empty() || expected.empty() || !SamePath(fixture, expected)) {
        error = L"fixture 只能是项目内已跟踪文件 tools/test_assets/jpeg_exif/left01.jpg。";
        return false;
    }
    if (!IsRegularFile(fixture)) {
        error = L"允许的 fixture 不存在、是目录或是 reparse point。";
        return false;
    }
    return true;
}

std::wstring NewRunName() {
    GUID guid{};
    if (FAILED(CoCreateGuid(&guid))) return {};
    wchar_t text[64]{};
    if (StringFromGUID2(guid, text, static_cast<int>(std::size(text))) <= 0) return {};
    std::wstring name(text);
    name.erase(std::remove(name.begin(), name.end(), L'{'), name.end());
    name.erase(std::remove(name.begin(), name.end(), L'}'), name.end());
    return L"run-" + name;
}

bool CreateOwnedFixtureCopy(
    const std::wstring& root,
    const std::wstring& fixture,
    RunPaths& paths,
    std::wstring& error) {
    const std::wstring probeRoot = FullPath(JoinPath(root, kProbeRelativeRoot));
    if (probeRoot.empty() || !IsPathUnder(root, probeRoot)) {
        error = L"实验输出目录不在项目 test_artifacts 目录内。";
        return false;
    }
    if (!EnsureDirectory(probeRoot, error)) return false;

    for (unsigned int attempt = 0u; attempt < 8u; ++attempt) {
        const std::wstring name = NewRunName();
        if (name.empty()) {
            error = L"无法生成本轮唯一 run 名称。";
            return false;
        }
        const std::wstring runDirectory = JoinPath(probeRoot, name);
        if (GetFileAttributesW(runDirectory.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        if (CreateDirectoryW(runDirectory.c_str(), nullptr) == FALSE) {
            if (GetLastError() == ERROR_ALREADY_EXISTS) continue;
            error = L"无法创建唯一 run 目录。";
            return false;
        }

        const std::wstring copy = JoinPath(runDirectory, L"left01.jpg");
        if (!IsPathUnder(probeRoot, copy) ||
            CopyFileW(fixture.c_str(), copy.c_str(), TRUE) == FALSE) {
            const DWORD copyError = GetLastError();
            std::wostringstream message;
            message << L"无法在新 run 目录中创建 fixture 副本，Win32=" << copyError;
            error = message.str();
            return false;
        }
        if (!IsRegularFile(copy)) {
            error = L"新建副本不是普通文件，拒绝继续。";
            return false;
        }

        paths.root = root;
        paths.fixture = fixture;
        paths.runDirectory = runDirectory;
        paths.copy = copy;
        return true;
    }

    error = L"连续创建唯一 run 目录失败。";
    return false;
}

bool ReadIdentity(HANDLE handle, FileIdentity& identity) {
    identity = {};
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION information{};
    if (GetFileInformationByHandle(handle, &information) == FALSE) return false;
    identity.valid = true;
    identity.volumeSerial = information.dwVolumeSerialNumber;
    identity.fileIndexHigh = information.nFileIndexHigh;
    identity.fileIndexLow = information.nFileIndexLow;
    identity.fileSize = (static_cast<ULONGLONG>(information.nFileSizeHigh) << 32u) |
        information.nFileSizeLow;
    return true;
}

bool SameIdentity(const FileIdentity& left, const FileIdentity& right) {
    return left.valid && right.valid && left.volumeSerial == right.volumeSerial &&
        left.fileIndexHigh == right.fileIndexHigh && left.fileIndexLow == right.fileIndexLow;
}

std::wstring FormatHresult(HRESULT value) {
    std::wostringstream stream;
    stream << L"0x" << std::uppercase << std::hex << std::setw(8) << std::setfill(L'0')
           << static_cast<unsigned long>(value);
    return stream.str();
}

class ProgressSink final : public IFileOperationProgressSink {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid == IID_IUnknown || iid == IID_IFileOperationProgressSink) {
            *object = static_cast<IFileOperationProgressSink*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&references_));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = static_cast<ULONG>(InterlockedDecrement(&references_));
        if (count == 0u) delete this;
        return count;
    }

    HRESULT STDMETHODCALLTYPE StartOperations() override {
        result_.startCalled = true;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE FinishOperations(HRESULT result) override {
        result_.finishCalled = true;
        result_.finishHr = result;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PreRenameItem(
        DWORD, IShellItem*, LPCWSTR) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PostRenameItem(
        DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PreMoveItem(
        DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PostMoveItem(
        DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PreCopyItem(
        DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PostCopyItem(
        DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PreDeleteItem(DWORD, IShellItem*) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PostDeleteItem(
        DWORD, IShellItem*, HRESULT result, IShellItem* newlyCreated) override {
        result_.postDeleteCalled = true;
        result_.postDeleteHr = result;
        result_.postDeleteCreatedItem = newlyCreated != nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PreNewItem(
        DWORD, IShellItem*, LPCWSTR) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PostNewItem(
        DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE UpdateProgress(UINT, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResetTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PauseTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResumeTimer() override { return S_OK; }

    const ProgressResult& result() const noexcept { return result_; }

private:
    ~ProgressSink() = default;

    LONG references_ = 1;
    ProgressResult result_{};
};

ShellResult RunSilentRecycleDelete(const std::wstring& path) {
    ShellResult result{};
    result.coInitializeHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(result.coInitializeHr)) return result;

    IFileOperation* operation = nullptr;
    result.createOperationHr = CoCreateInstance(
        CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&operation));
    if (FAILED(result.createOperationHr) || !operation) {
        CoUninitialize();
        return result;
    }

    constexpr DWORD flags = FOF_ALLOWUNDO | FOF_NOERRORUI | FOF_NOCONFIRMATION |
        FOF_NOCONFIRMMKDIR |
        FOFX_EARLYFAILURE | FOFX_RECYCLEONDELETE;
    result.setFlagsHr = operation->SetOperationFlags(flags);

    ProgressSink* sink = new (std::nothrow) ProgressSink();
    DWORD adviseCookie = 0u;
    if (sink) {
        result.adviseHr = operation->Advise(sink, &adviseCookie);
    } else {
        result.adviseHr = E_OUTOFMEMORY;
    }

    IShellItem* item = nullptr;
    if (SUCCEEDED(result.setFlagsHr) && SUCCEEDED(result.adviseHr)) {
        SetLastError(ERROR_SUCCESS);
        result.createItemHr = SHCreateItemFromParsingName(
            path.c_str(), nullptr, IID_PPV_ARGS(&item));
        result.createItemLastError = GetLastError();
    }
    if (SUCCEEDED(result.createItemHr) && item) {
        result.deleteItemHr = operation->DeleteItem(item, nullptr);
    }
    if (SUCCEEDED(result.deleteItemHr)) {
        SetLastError(ERROR_SUCCESS);
        result.performOperationsHr = operation->PerformOperations();
        result.operationLastError = GetLastError();
        result.abortedHr = operation->GetAnyOperationsAborted(&result.aborted);
    }

    SafeRelease(item);
    if (sink && SUCCEEDED(result.adviseHr)) {
        result.unadviseHr = operation->Unadvise(adviseCookie);
    }
    if (sink) {
        result.progress = sink->result();
        sink->Release();
    }
    SafeRelease(operation);
    CoUninitialize();
    return result;
}

void PrintShellResult(const ShellResult& result) {
    std::wcout << L"co_initialize=" << FormatHresult(result.coInitializeHr) << L"\n"
               << L"create_operation=" << FormatHresult(result.createOperationHr) << L"\n"
               << L"set_flags=" << FormatHresult(result.setFlagsHr) << L"\n"
               << L"advise=" << FormatHresult(result.adviseHr) << L"\n"
               << L"create_item=" << FormatHresult(result.createItemHr)
               << L" last_error=" << result.createItemLastError << L"\n"
               << L"delete_item=" << FormatHresult(result.deleteItemHr) << L"\n"
               << L"perform_operations=" << FormatHresult(result.performOperationsHr)
               << L" last_error=" << result.operationLastError << L"\n"
               << L"start_called=" << (result.progress.startCalled ? L"true" : L"false") << L"\n"
               << L"post_delete_called=" << (result.progress.postDeleteCalled ? L"true" : L"false")
               << L" post_delete=" << FormatHresult(result.progress.postDeleteHr)
               << L" post_delete_created_item="
               << (result.progress.postDeleteCreatedItem ? L"true" : L"false") << L"\n"
               << L"finish_called=" << (result.progress.finishCalled ? L"true" : L"false")
               << L" finish=" << FormatHresult(result.progress.finishHr) << L"\n"
               << L"get_any_operations_aborted=" << FormatHresult(result.abortedHr)
               << L" aborted=" << (result.aborted ? L"true" : L"false") << L"\n"
               << L"unadvise=" << FormatHresult(result.unadviseHr) << L"\n";
}

void PrintIdentity(const wchar_t* label, const FileIdentity& identity) {
    std::wcout << label << L"_valid=" << (identity.valid ? L"true" : L"false");
    if (identity.valid) {
        std::wcout << L" volume=" << identity.volumeSerial
                   << L" index_high=" << identity.fileIndexHigh
                   << L" index_low=" << identity.fileIndexLow
                   << L" size=" << identity.fileSize;
    }
    std::wcout << L"\n";
}

void PrintUsage() {
    std::wcout
        << L"用法：\n"
        << L"  recycle_native_probe.exe --plan [--hold|--stage] [fixture]\n"
        << L"  recycle_native_probe.exe --hold <project fixture path>\n"
        << L"  recycle_native_probe.exe --execute --hold <project fixture path>\n"
        << L"  recycle_native_probe.exe --native-roundtrip\n"
        << L"  recycle_native_probe.exe --execute --native-roundtrip\n"
        << L"  recycle_native_probe.exe --stage <project fixture path>\n\n"
        << L"只有显式 --execute 才会创建副本并调用 Shell；stage 永不执行。\n"
        << L"native-roundtrip 使用 production FileCommitTransaction 原生回收接口；\n"
        << L"不会枚举回收站、直接写入 $I 文件或自动处理其他回收项目。\n"
        << L"允许的 fixture：tools\\test_assets\\jpeg_exif\\left01.jpg\n";
}

void PrintPlan(Mode mode, const std::wstring& fixtureArgument) {
    if (mode == Mode::NativeRoundtrip) {
        std::wcout
            << L"原生回收/还原计划（本次仅展示，不创建文件、不调用 Shell）：\n"
            << L"命令：recycle_native_probe.exe --execute --native-roundtrip\n"
            << L"读取：项目内 tools/test_assets/jpeg_exif/left01.jpg，不修改该样本。\n"
            << L"写入：独占新建 test_artifacts/recycle-native-probe/run-<GUID>/left01.jpg。\n"
            << L"执行：同一 production RecycleNativeSource 回收该副本，再仅对其回调返回\n"
            << L"      的确切回收项调用 Windows 原生 undelete，核对原路径/身份/原字节。\n"
            << L"边界：不枚举或清空回收站，不永久删除，不写注册表，不操作用户原图，\n"
            << L"      不覆盖已有还原目标；保留本轮副本和日志。\n"
            << L"回滚：正常执行后副本已还原；还原失败时保留确切回收项，供人工原生还原。\n"
            << L"本执行涉及系统回收站，须获得项目规定的授权及再次确认。\n";
        return;
    }
    std::wcout
        << L"实验计划（本次只输出计划，不创建文件、不调用 Shell、不接触回收站）：\n"
        << L"目的：验证持有 DELETE + FILE_SHARE_READ 句柄时，IFileOperation(DeleteItem) 的\n"
        << L"      HRESULT、PostDeleteItem 和 GetAnyOperationsAborted 结果。\n"
        << L"范围：只允许读取项目内 tools\\test_assets\\jpeg_exif\\left01.jpg，执行时复制到\n"
        << L"      新建的 test_artifacts\\recycle-native-probe\\<run>\\left01.jpg。\n"
        << L"安全：不会永久删除，不调用 DeleteFile/SHEmptyRecycleBin，不清理系统回收站，\n"
        << L"      不覆盖已有文件；若 Shell 意外成功，保留结果供人工检查。\n"
        << L"回滚：只对本轮测试副本人工执行 Windows 原生 Restore；run 目录和回收站项目\n"
        << L"      由用户在审阅结果后自行处理，宿主不自动删除。\n"
        << L"fixture 参数：" << (fixtureArgument.empty() ? L"（未提供）" : fixtureArgument) << L"\n";

    if (mode == Mode::Stage) {
        std::wcout
            << L"stage：仅输出待验证设计，不执行 source→staging 重命名或回收操作，\n"
            << L"       以避免把实验宿主变成第二套事务/恢复实现。\n";
    } else if (mode == Mode::Hold) {
        std::wcout
            << L"hold：需要显式追加 --execute 才创建副本并调用静默 IFileOperation。\n";
    } else if (mode == Mode::NativeRoundtrip) {
        std::wcout
            << L"native-roundtrip：仅 --execute 才会复制项目 JPEG 副本并调用\n"
            << L"       production FileCommitTransaction::RecycleNativeSource。\n"
            << L"       回收项由 PostDeleteItem 提供；不会枚举/操作其他回收项目，\n"
            << L"       也不会直接写入 $I。当前 probe 不自动执行 Restore，\n"
            << L"       仅输出确切 Shell item，供人工对该 item 执行原生 Restore。\n";
    } else {
        std::wcout
            << L"执行命令（审阅后由主 agent 串行运行）：\n"
            << L"  recycle_native_probe.exe --execute --hold "
            << kFixtureRelativePath << L"\n";
    }
}

int RunHold(const std::wstring& fixtureArgument) {
    const std::wstring root = FindProjectRoot();
    if (root.empty()) {
        std::wcerr << L"找不到 Qiewer 项目根目录。\n";
        return kExecutionError;
    }

    std::wstring fixture;
    std::wstring error;
    if (!ValidateFixturePath(root, fixtureArgument, fixture, error)) {
        std::wcerr << error << L"\n";
        return kUsageError;
    }

    RunPaths paths;
    if (!CreateOwnedFixtureCopy(root, fixture, paths, error)) {
        std::wcerr << error << L"\n";
        return kExecutionError;
    }

    std::wcout << L"project_root=" << paths.root << L"\n"
               << L"fixture=" << paths.fixture << L"\n"
               << L"owned_run_directory=" << paths.runDirectory << L"\n"
               << L"owned_copy=" << paths.copy << L"\n";

    ScopedHandle exclusive(CreateFileW(
        paths.copy.c_str(),
        DELETE | FILE_READ_ATTRIBUTES | READ_CONTROL,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr));
    if (!exclusive.valid()) {
        const DWORD openError = GetLastError();
        std::wcerr << L"无法取得 DELETE + FILE_SHARE_READ 独占句柄，Win32="
                   << openError << L"\n";
        return kExecutionError;
    }

    FileIdentity before;
    PrintIdentity(L"before", ReadIdentity(exclusive.get(), before) ? before : FileIdentity{});
    const ShellResult shell = RunSilentRecycleDelete(paths.copy);
    PrintShellResult(shell);
    exclusive.reset();

    const DWORD postAttributes = GetFileAttributesW(paths.copy.c_str());
    const bool postExists = postAttributes != INVALID_FILE_ATTRIBUTES;
    std::wcout << L"post_source_exists=" << (postExists ? L"true" : L"false") << L"\n";
    if (postExists && IsRegularFile(paths.copy)) {
        ScopedHandle post(CreateFileW(
            paths.copy.c_str(),
            GENERIC_READ | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
            nullptr));
        FileIdentity after;
        PrintIdentity(L"after", ReadIdentity(post.get(), after) ? after : FileIdentity{});
        std::wcout << L"identity_unchanged="
                   << (post.valid() && SameIdentity(before, after) ? L"true" : L"false")
                   << L"\n";
    }

    std::wcout << L"结果仅针对本轮副本；未清理 run 目录或系统回收站。\n";
    const bool operationSetupFailed = FAILED(shell.coInitializeHr) ||
        FAILED(shell.createOperationHr) || FAILED(shell.setFlagsHr) ||
        FAILED(shell.adviseHr) || FAILED(shell.createItemHr) ||
        FAILED(shell.deleteItemHr);
    if (operationSetupFailed) return kExecutionError;
    return SUCCEEDED(shell.performOperationsHr) && !shell.aborted
        ? kExecutionError
        : 0;
}

HRESULT RestoreReturnedItem(const std::wstring& recyclePath, const std::wstring& originalPath,
    const fasticc::FileIdentityRecord& expected) {
    if (!IsRegularFile(recyclePath) || !fasticc::SameFileIdentityIgnoringChangeTime(
            expected, fasticc::QueryFileIdentity(recyclePath, false))) {
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }

    // PostDeleteItem can return a filesystem item. Its folder menu has no
    // Restore verb. Parse the exact, identity-verified path through the virtual
    // Recycle Bin folder so Windows supplies its own undelete command.
    PIDLIST_ABSOLUTE binId = nullptr;
    HRESULT hr = SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0u, nullptr, &binId);
    const std::unique_ptr<void, decltype(&CoTaskMemFree)> binIdOwner(binId, CoTaskMemFree);
    if (FAILED(hr)) return hr;
    Microsoft::WRL::ComPtr<IShellFolder> bin;
    hr = SHBindToObject(nullptr, binId, nullptr, IID_PPV_ARGS(&bin));
    if (FAILED(hr)) return hr;
    std::wstring parsingName = recyclePath;
    PIDLIST_RELATIVE relative = nullptr;
    hr = bin->ParseDisplayName(nullptr, nullptr, parsingName.data(), nullptr, &relative, nullptr);
    const std::unique_ptr<void, decltype(&CoTaskMemFree)> relativeOwner(relative, CoTaskMemFree);
    if (FAILED(hr) || !relative) return FAILED(hr) ? hr : E_INVALIDARG;
    const auto* child = ILFindLastID(relative);
    if (!child || child->mkid.cb == 0u ||
        static_cast<const void*>(child) != static_cast<const void*>(relative)) return E_INVALIDARG;

    Microsoft::WRL::ComPtr<IShellItem> item;
    hr = SHCreateItemWithParent(binId, bin.Get(), child, IID_PPV_ARGS(&item));
    if (FAILED(hr)) return hr;
    const auto matchesName = [&](SIGDN nameKind, const std::wstring& path) {
        PWSTR value = nullptr;
        const HRESULT nameHr = item->GetDisplayName(nameKind, &value);
        const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> valueOwner(value, CoTaskMemFree);
        return SUCCEEDED(nameHr) && value && SamePath(value, path);
    };
    if (!matchesName(SIGDN_FILESYSPATH, recyclePath) ||
        !matchesName(SIGDN_NORMALDISPLAY, originalPath)) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    Microsoft::WRL::ComPtr<IContextMenu> context;
    hr = bin->GetUIObjectOf(nullptr, 1u, &child, IID_IContextMenu, nullptr,
        reinterpret_cast<void**>(context.GetAddressOf()));
    if (FAILED(hr) || !context) return FAILED(hr) ? hr : E_NOINTERFACE;
    HMENU menu = CreatePopupMenu();
    if (!menu) return HRESULT_FROM_WIN32(GetLastError());
    hr = context->QueryContextMenu(menu, 0u, 1u, 0x1000u, CMF_NORMAL);
    UINT restoreOffset = 0u;
    bool found = false;
    if (SUCCEEDED(hr)) {
        const UINT count = LOWORD(hr);
        for (UINT offset = 0u; offset < count; ++offset) {
            wchar_t wideVerb[256]{};
            char ansiVerb[256]{};
            const bool wideMatch = SUCCEEDED(context->GetCommandString(offset, GCS_VERBW, nullptr,
                reinterpret_cast<char*>(wideVerb), static_cast<UINT>(std::size(wideVerb)))) &&
                std::wcscmp(wideVerb, L"undelete") == 0;
            if (wideMatch || (SUCCEEDED(context->GetCommandString(offset, GCS_VERBA, nullptr,
                    ansiVerb, static_cast<UINT>(std::size(ansiVerb)))) &&
                std::strcmp(ansiVerb, "undelete") == 0)) {
                restoreOffset = offset;
                found = true;
                break;
            }
        }
        if (!found) hr = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }
    DestroyMenu(menu);
    if (found) {
        if (!fasticc::SameFileIdentityIgnoringChangeTime(
                expected, fasticc::QueryFileIdentity(recyclePath, false))) {
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }
        if (GetFileAttributesW(originalPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        }
        const DWORD originalError = GetLastError();
        if (originalError != ERROR_FILE_NOT_FOUND && originalError != ERROR_PATH_NOT_FOUND)
            return HRESULT_FROM_WIN32(originalError);
        CMINVOKECOMMANDINFOEX invoke{};
        invoke.cbSize = sizeof(invoke);
        invoke.fMask = CMIC_MASK_UNICODE | CMIC_MASK_FLAG_NO_UI;
        invoke.lpVerb = MAKEINTRESOURCEA(restoreOffset);
        invoke.lpVerbW = MAKEINTRESOURCEW(restoreOffset);
        invoke.nShow = SW_HIDE;
        hr = context->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&invoke));
    }
    return hr;
}

bool SameFileBytes(const std::wstring& left, const std::wstring& right) {
    ScopedHandle a(CreateFileW(left.c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    ScopedHandle b(CreateFileW(right.c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!a.valid() || !b.valid()) return false;
    unsigned char first[16384]{};
    unsigned char second[16384]{};
    for (;;) {
        DWORD firstBytes = 0u, secondBytes = 0u;
        if (!ReadFile(a.get(), first, sizeof(first), &firstBytes, nullptr) ||
            !ReadFile(b.get(), second, sizeof(second), &secondBytes, nullptr) ||
            firstBytes != secondBytes) return false;
        if (firstBytes == 0u) return true;
        if (std::memcmp(first, second, firstBytes) != 0) return false;
    }
}

int RunNativeRoundtrip() {
    const std::wstring root = FindProjectRoot();
    if (root.empty()) {
        std::wcerr << L"找不到 Qiewer 项目根目录。\n";
        return kExecutionError;
    }

    std::wstring fixture;
    std::wstring error;
    if (!ValidateFixturePath(root, kFixtureRelativePath, fixture, error)) {
        std::wcerr << error << L"\n";
        return kUsageError;
    }

    RunPaths paths;
    if (!CreateOwnedFixtureCopy(root, fixture, paths, error)) {
        std::wcerr << error << L"\n";
        return kExecutionError;
    }

    const fasticc::FileIdentityRecord expected =
        fasticc::QueryFileIdentity(paths.copy, false);
    if (!expected.valid || !expected.hasStableFileId) {
        std::wcerr << L"无法为本轮副本取得稳定身份，未调用原生回收。\n"
                   << L"owned_copy=" << paths.copy << L"\n";
        return kExecutionError;
    }

    std::wcout << L"project_root=" << paths.root << L"\n"
               << L"fixture=" << paths.fixture << L"\n"
               << L"owned_run_directory=" << paths.runDirectory << L"\n"
               << L"owned_copy=" << paths.copy << L"\n"
               << L"expected_original_path=" << paths.copy << L"\n";

    const auto result = fasticc::FileCommitTransaction::RecycleNativeSource(
        paths.copy, &expected, nullptr);
    std::wcout << L"recycled=" << (result.recycled ? L"true" : L"false") << L"\n"
               << L"error_code=" << result.errorCode << L"\n"
               << L"native_post_delete_called="
               << (result.nativePostDeleteCalled ? L"true" : L"false") << L"\n"
               << L"native_post_delete_hr="
               << FormatHresult(static_cast<HRESULT>(result.nativePostDeleteHr)) << L"\n"
               << L"native_newly_created="
               << (result.nativeNewlyCreated ? L"true" : L"false") << L"\n"
               << L"native_perform_operations_hr="
               << FormatHresult(static_cast<HRESULT>(result.nativePerformOperationsHr)) << L"\n"
               << L"native_operations_aborted="
               << (result.nativeOperationsAborted ? L"true" : L"false") << L"\n"
               << L"native_recycle_item="
               << (result.nativeRecycleItemDisplayName.empty()
                   ? L"(display name unavailable)" : result.nativeRecycleItemDisplayName)
               << L"\n"
               << L"native_recycle_item_idlist_bytes="
               << result.nativeRecycleItemIdList.size() << L"\n"
               << L"source_exists_after="
               << (GetFileAttributesW(paths.copy.c_str()) != INVALID_FILE_ATTRIBUTES
                   ? L"true" : L"false") << L"\n";
    if (!result.error.empty()) std::wcout << L"diagnostic=" << result.error << L"\n";

    if (!result.recycled) {
        std::wcout << L"未确认原生回收；本轮副本不执行 Restore。\n";
        return kExecutionError;
    }

    // The original slot belongs exclusively to this newly-created run. A
    // competing occupant is never overwritten or removed by this probe.
    SetLastError(ERROR_SUCCESS);
    const DWORD afterRecycle = GetFileAttributesW(paths.copy.c_str());
    const DWORD missingError = GetLastError();
    if (afterRecycle != INVALID_FILE_ATTRIBUTES ||
        (missingError != ERROR_FILE_NOT_FOUND && missingError != ERROR_PATH_NOT_FOUND)) {
        std::wcout << L"native_restore=refused_original_slot_unavailable\n";
        return kExecutionError;
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com)) {
        std::wcout << L"native_restore_com=" << FormatHresult(com) << L"\n";
        return kExecutionError;
    }
    const HRESULT restore = RestoreReturnedItem(result.nativeRecycleFilePath, paths.copy, expected);
    CoUninitialize();
    std::wcout << L"native_restore_hr=" << FormatHresult(restore) << L"\n";
    if (FAILED(restore)) {
        std::wcout << L"native_restore=failed_item_retained_for_manual_restore\n";
        return kExecutionError;
    }
    const ULONGLONG deadline = GetTickCount64() + 15000u;
    while (GetTickCount64() < deadline &&
        GetFileAttributesW(paths.copy.c_str()) == INVALID_FILE_ATTRIBUTES) Sleep(20u);
    const auto restored = fasticc::QueryFileIdentity(paths.copy, false);
    const bool identityMatches = fasticc::SameFileIdentityIgnoringChangeTime(expected, restored);
    const bool bytesMatch = SameFileBytes(paths.copy, paths.fixture);
    std::wcout << L"restored_original_path=" << paths.copy << L"\n"
        << L"restored_identity_matches=" << (identityMatches ? L"true" : L"false") << L"\n"
        << L"restored_bytes_match=" << (bytesMatch ? L"true" : L"false") << L"\n"
        << L"native_restore=" << (identityMatches && bytesMatch ? L"passed" : L"unconfirmed") << L"\n"
        << L"本轮副本及目录保留；未清空回收站、未修改其他项目。\n";
    return identityMatches && bytesMatch ? 0 : kExecutionError;
}

bool ParseOptions(int argc, wchar_t** argv, Options& options, std::wstring& error) {
    for (int index = 1; index < argc; ++index) {
        const std::wstring argument(argv[index]);
        if (argument == L"--self-test") {
            options.selfTest = true;
        } else if (argument == L"--plan") {
            options.plan = true;
        } else if (argument == L"--execute") {
            options.execute = true;
        } else if (argument == L"--native-roundtrip") {
            if (options.mode != Mode::None) {
                error = L"native-roundtrip 不能与其他执行模式同时使用。";
                return false;
            }
            options.mode = Mode::NativeRoundtrip;
        } else if (argument == L"--hold" || argument == L"--stage") {
            if (options.mode != Mode::None) {
                error = L"--hold 和 --stage 只能选择一个。";
                return false;
            }
            if (index + 1 >= argc || argv[index + 1][0] == L'\0') {
                error = argument + L" 必须带 fixture 路径。";
                return false;
            }
            options.mode = argument == L"--hold" ? Mode::Hold : Mode::Stage;
            options.fixtureArgument = argv[++index];
        } else {
            error = L"未知参数：" + argument;
            return false;
        }
    }

    if (options.selfTest) {
        if (argc == 2) return true;
        error = L"--self-test 不接受其他参数。";
        return false;
    }
    if (options.plan && options.execute) {
        error = L"--plan 与 --execute 不能同时使用。";
        return false;
    }
    if (options.mode == Mode::None && !options.plan) {
        error = L"必须指定 --plan、--hold 或 --stage。";
        return false;
    }
    return true;
}

int RunSelfTest() {
    // Exercise admission without opening files, creating COM objects or
    // calling the native recycle adapter. CTest never submits --execute.
    const auto parses = [](std::initializer_list<const wchar_t*> arguments,
                           bool accepted, bool executes) {
        std::vector<std::wstring> storage;
        for (const auto* argument : arguments) storage.emplace_back(argument);
        std::vector<wchar_t*> argv;
        for (auto& argument : storage) argv.push_back(argument.data());
        Options options;
        std::wstring error;
        const bool actual = ParseOptions(static_cast<int>(argv.size()),
            argv.data(), options, error);
        return actual == accepted && (!actual || options.execute == executes);
    };
    if (!parses({L"probe"}, false, false) ||
        !parses({L"probe", L"--execute"}, false, false) ||
        !parses({L"probe", L"--plan"}, true, false) ||
        !parses({L"probe", L"--hold", kFixtureRelativePath}, true, false) ||
        !parses({L"probe", L"--native-roundtrip"}, true, false) ||
        !parses({L"probe", L"--execute", L"--native-roundtrip"}, true, true) ||
        !parses({L"probe", L"--plan", L"--execute"}, false, false) ||
        !parses({L"probe", L"--hold"}, false, false) ||
        !parses({L"probe", L"--native-roundtrip", kFixtureRelativePath}, false, false) ||
        !parses({L"probe", L"--hold", kFixtureRelativePath,
            L"--stage", kFixtureRelativePath}, false, false) ||
        !parses({L"probe", L"--self-test", L"--execute"}, false, false) ||
        !parses({L"probe", L"--unknown"}, false, false)) return 1;
    if (!IsPathUnder(L"C:\\project", L"C:\\project\\test_artifacts\\run") ||
        IsPathUnder(L"C:\\project", L"C:\\project-other\\run") ||
        IsPathUnder(L"C:\\project", L"C:\\elsewhere")) return 1;
    std::wcout << L"Recycle probe admission self-test: PASS (no Shell/file execution)\n";
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    std::setlocale(LC_ALL, ".UTF8");
    Options options;
    std::wstring error;
    if (!ParseOptions(argc, argv, options, error)) {
        std::wcerr << error << L"\n";
        PrintUsage();
        return kUsageError;
    }

    if (options.selfTest) return RunSelfTest();
    if (options.plan) {
        PrintPlan(options.mode, options.fixtureArgument);
        return 0;
    }

    if (options.mode == Mode::Stage) {
        PrintPlan(Mode::Stage, options.fixtureArgument);
        std::wcout << L"stage 模式当前不支持执行；未读取 fixture，未创建副本。\n";
        return options.execute ? kUnsupportedMode : 0;
    }

    if (options.mode == Mode::NativeRoundtrip) {
        if (!options.execute) {
            PrintPlan(Mode::NativeRoundtrip, {});
            return 0;
        }
        return RunNativeRoundtrip();
    }

    if (!options.execute) {
        PrintPlan(Mode::Hold, options.fixtureArgument);
        return 0;
    }

    return RunHold(options.fixtureArgument);
}
