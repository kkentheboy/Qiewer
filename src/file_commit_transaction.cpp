#include "test_hooks.h"
#include "file_commit_transaction.h"

#include <windows.h>
#include <aclapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj_core.h>
#include <shobjidl_core.h>

#if defined(_MSC_VER)
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "uuid.lib")
#endif

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iterator>
#include <limits>
#include <new>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

namespace fasticc {
namespace {

bool HasStableIdentity(const FileIdentityRecord& identity) noexcept;
bool MatchesStableIdentity(
    const FileIdentityRecord& expected,
    const FileIdentityRecord& actual) noexcept;

struct ScopedFileHandle {
    HANDLE value = INVALID_HANDLE_VALUE;

    ScopedFileHandle() = default;
    explicit ScopedFileHandle(HANDLE handle) noexcept : value(handle) {}
    ScopedFileHandle(const ScopedFileHandle&) = delete;
    ScopedFileHandle& operator=(const ScopedFileHandle&) = delete;
    ~ScopedFileHandle() { reset(); }

    void reset(HANDLE replacement = INVALID_HANDLE_VALUE) noexcept {
        if (value != INVALID_HANDLE_VALUE) CloseHandle(value);
        value = replacement;
    }
};

bool ControlledGuiTestEnabled() noexcept;

bool SimulateUnassignableSourceOwnerForControlledTest() noexcept {
    if (!ControlledGuiTestEnabled()) return false;
    wchar_t enabled[8]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_TEST_UNASSIGNABLE_SOURCE_OWNER", enabled,
        static_cast<DWORD>(std::size(enabled)));
    return length == 1u && enabled[0] == L'1';
}

bool AllocateSimulatedUnassignableOwnerSid(PSID& sidOut) noexcept {
    sidOut = nullptr;
    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    return AllocateAndInitializeSid(
        &ntAuthority, 5,
        SECURITY_NT_NON_UNIQUE, 999999999ul, 888888888ul, 777777777ul, 1001ul,
        0, 0, 0, &sidOut) != FALSE && sidOut != nullptr;
}

bool BuildDescriptorWithOwnerSid(
    PSECURITY_DESCRIPTOR base,
    PSID ownerSid,
    PSECURITY_DESCRIPTOR& outDescriptor) noexcept {
    outDescriptor = nullptr;
    if (!base || !IsValidSecurityDescriptor(base) || !ownerSid || !IsValidSid(ownerSid)) {
        return false;
    }
    SECURITY_DESCRIPTOR absolute{};
    if (!InitializeSecurityDescriptor(&absolute, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorOwner(&absolute, ownerSid, FALSE)) {
        return false;
    }
    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    PACL dacl = nullptr;
    if (!GetSecurityDescriptorDacl(base, &daclPresent, &dacl, &daclDefaulted) ||
        !SetSecurityDescriptorDacl(&absolute, daclPresent, dacl, daclDefaulted)) {
        return false;
    }
    SECURITY_DESCRIPTOR_CONTROL control = 0u;
    DWORD revision = 0u;
    if (GetSecurityDescriptorControl(base, &control, &revision)) {
        constexpr SECURITY_DESCRIPTOR_CONTROL kMask =
            SE_DACL_PROTECTED | SE_DACL_AUTO_INHERITED;
        (void)SetSecurityDescriptorControl(&absolute, kMask, control & kMask);
    }
    DWORD length = 0u;
    (void)MakeSelfRelativeSD(&absolute, nullptr, &length);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || length == 0u) {
        return false;
    }
    PSECURITY_DESCRIPTOR relative = static_cast<PSECURITY_DESCRIPTOR>(
        LocalAlloc(LMEM_FIXED, length));
    if (!relative) return false;
    if (!MakeSelfRelativeSD(&absolute, relative, &length)) {
        (void)LocalFree(relative);
        return false;
    }
    outDescriptor = relative;
    return true;
}

ScopedFileHandle OpenEffectiveTokenForQuery() noexcept {
    HANDLE token = nullptr;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token)) {
        const DWORD threadError = GetLastError();
        if (threadError != ERROR_NO_TOKEN ||
            !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
            return ScopedFileHandle{};
        }
    }
    if (!token || token == INVALID_HANDLE_VALUE) return ScopedFileHandle{};
    return ScopedFileHandle(token);
}

bool QueryTokenInfoBuffer(
    HANDLE token,
    TOKEN_INFORMATION_CLASS infoClass,
    std::vector<BYTE>& buffer) noexcept {
    buffer.clear();
    if (!token || token == INVALID_HANDLE_VALUE) return false;
    DWORD needed = 0u;
    if (GetTokenInformation(token, infoClass, nullptr, 0u, &needed) != FALSE) {
        return false;
    }
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || needed == 0u) {
        return false;
    }
    try {
        buffer.resize(needed);
    } catch (...) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return false;
    }
    return GetTokenInformation(
        token, infoClass, buffer.data(), needed, &needed) != FALSE;
}

bool IsCurrentTokenDefaultOwnerSid(PSID candidate) noexcept {
    if (!candidate || IsValidSid(candidate) == FALSE) return false;
    const ScopedFileHandle token = OpenEffectiveTokenForQuery();
    if (token.value == INVALID_HANDLE_VALUE) return false;
    std::vector<BYTE> ownerBuffer;
    if (!QueryTokenInfoBuffer(token.value, TokenOwner, ownerBuffer) ||
        ownerBuffer.size() < sizeof(TOKEN_OWNER)) {
        return false;
    }
    const auto* ownerInfo = reinterpret_cast<const TOKEN_OWNER*>(ownerBuffer.data());
    return ownerInfo->Owner != nullptr &&
        IsValidSid(ownerInfo->Owner) != FALSE &&
        EqualSid(candidate, ownerInfo->Owner) != FALSE;
}

// Checkpoint/restore copies start with the source protection, before any data
// is written. Never enable privileges or alter the source descriptor. When
// Windows rejects an unassignable source Owner SID with ERROR_INVALID_OWNER
// (1307), fall back to the source DACL descriptor so the created object still
// starts with the exact source DACL and the current token's default Owner.
struct CopySecurityDescriptor {
    PSECURITY_DESCRIPTOR value = nullptr;
    PSECURITY_DESCRIPTOR daclOnlyValue = nullptr;
    PSECURITY_DESCRIPTOR simulatedValue = nullptr;
    PSID simulatedOwnerSid = nullptr;
    bool usedDefaultOwner = false;
    ~CopySecurityDescriptor() {
        if (simulatedValue) LocalFree(simulatedValue);
        if (simulatedOwnerSid) FreeSid(simulatedOwnerSid);
        if (daclOnlyValue) LocalFree(daclOnlyValue);
        if (value) LocalFree(value);
    }

    PSECURITY_DESCRIPTOR PrimaryDescriptor() const noexcept {
        return simulatedValue ? simulatedValue : value;
    }

    DWORD Read(HANDLE source) noexcept {
        const DWORD status = GetSecurityInfo(source, SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            nullptr, nullptr, nullptr, nullptr, &value);
        if (status != ERROR_SUCCESS) return status;
        if (!value || !IsValidSecurityDescriptor(value)) return ERROR_INVALID_SECURITY_DESCR;
        if (SimulateUnassignableSourceOwnerForControlledTest()) {
            if (!AllocateSimulatedUnassignableOwnerSid(simulatedOwnerSid) ||
                !BuildDescriptorWithOwnerSid(value, simulatedOwnerSid, simulatedValue)) {
                return ERROR_INVALID_SECURITY_DESCR;
            }
        }
        return ERROR_SUCCESS;
    }

    DWORD ReadDaclOnly(HANDLE source) noexcept {
        if (daclOnlyValue) return ERROR_SUCCESS;
        const DWORD status = GetSecurityInfo(source, SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION,
            nullptr, nullptr, nullptr, nullptr, &daclOnlyValue);
        if (status != ERROR_SUCCESS) return status;
        if (!daclOnlyValue || !IsValidSecurityDescriptor(daclOnlyValue)) {
            return ERROR_INVALID_SECURITY_DESCR;
        }
        return ERROR_SUCCESS;
    }
};

HANDLE CreateFileWithSourceSecurity(
    const std::wstring& path,
    DWORD desiredAccess,
    DWORD shareMode,
    DWORD creationDisposition,
    DWORD flagsAndAttributes,
    HANDLE sourceHandle,
    CopySecurityDescriptor& security,
    DWORD& errorOut) noexcept {
    errorOut = ERROR_SUCCESS;
    security.usedDefaultOwner = false;
    SECURITY_ATTRIBUTES attributes{
        sizeof(SECURITY_ATTRIBUTES), security.PrimaryDescriptor(), FALSE};
    HANDLE handle = CreateFileW(
        path.c_str(), desiredAccess, shareMode,
        attributes.lpSecurityDescriptor ? &attributes : nullptr,
        creationDisposition, flagsAndAttributes, nullptr);
    if (handle != INVALID_HANDLE_VALUE) return handle;
    errorOut = GetLastError();
    if (errorOut != ERROR_INVALID_OWNER || sourceHandle == INVALID_HANDLE_VALUE) {
        return INVALID_HANDLE_VALUE;
    }
    const DWORD daclStatus = security.ReadDaclOnly(sourceHandle);
    if (daclStatus != ERROR_SUCCESS) {
        errorOut = daclStatus;
        SetLastError(daclStatus);
        return INVALID_HANDLE_VALUE;
    }
    SECURITY_ATTRIBUTES daclAttributes{
        sizeof(SECURITY_ATTRIBUTES), security.daclOnlyValue, FALSE};
    handle = CreateFileW(
        path.c_str(), desiredAccess, shareMode, &daclAttributes,
        creationDisposition, flagsAndAttributes, nullptr);
    security.usedDefaultOwner = handle != INVALID_HANDLE_VALUE;
    errorOut = handle == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    return handle;
}

bool QueryHandleFileInfo(
    HANDLE file,
    BY_HANDLE_FILE_INFORMATION& info) noexcept {
    std::memset(&info, 0, sizeof(info));
    return file != INVALID_HANDLE_VALUE &&
        GetFileInformationByHandle(file, &info) != FALSE;
}

bool IsRegularFileHandle(
    HANDLE file,
    BY_HANDLE_FILE_INFORMATION* infoOut = nullptr) noexcept {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!QueryHandleFileInfo(file, info)) return false;
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
        SetLastError(ERROR_NOT_SUPPORTED);
        return false;
    }
    if (infoOut) *infoOut = info;
    return true;
}

std::wstring UniqueBackupLeaf() {
    static std::atomic<std::uint64_t> sequence{0u};
    // Recovery copies are independent objects and must not be mistaken for
    // legacy PID-owned Undo files by stale cleanup.  The containing
    // `.qiewer_undo` directory remains the discovery authority.
    return std::wstring(L"qiewer_recovery_") +
        std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64()) + L"_" +
        std::to_wstring(sequence.fetch_add(1u, std::memory_order_relaxed)) + L".bak";
}

std::wstring Win32ErrorText(const wchar_t* prefix, DWORD error) {
    return std::wstring(prefix) + std::to_wstring(error);
}

std::wstring HresultText(const wchar_t* prefix, HRESULT hr) {
    std::wostringstream text;
    text << (prefix ? prefix : L"") << L"0x" << std::uppercase << std::hex
         << std::setw(8) << std::setfill(L'0')
         << static_cast<unsigned long>(hr);
    return text.str();
}

bool CancellationRequested(
    const std::function<bool()>& shouldCancel) noexcept {
    try {
        return shouldCancel && shouldCancel();
    } catch (...) {
        return true;
    }
}

class NativeRecycleProgressSink final : public IFileOperationProgressSink {
public:
    NativeRecycleProgressSink(
        const std::wstring& source,
        const FileIdentityRecord& expectedIdentity,
        const std::function<bool()>& shouldCancel) noexcept
        : source_(source), expectedIdentity_(expectedIdentity),
          shouldCancel_(shouldCancel) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(
        REFIID iid, void** object) override {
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

    HRESULT STDMETHODCALLTYPE StartOperations() override { return S_OK; }

    HRESULT STDMETHODCALLTYPE FinishOperations(HRESULT result) override {
        finishHr_ = result;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PreRenameItem(
        DWORD, IShellItem*, LPCWSTR) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PostRenameItem(
        DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PreMoveItem(
        DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PostMoveItem(
        DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PreCopyItem(
        DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PostCopyItem(
        DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PreDeleteItem(
        DWORD flags, IShellItem* item) override {
        // FOFX_RECYCLEONDELETE asks the Shell to recycle, but the callback's
        // transfer flags are the only per-item evidence that the actual
        // ITransferSource path still permits recycle.  Refuse a callback that
        // would take the permanent-delete branch even if the outer operation
        // flags were configured correctly.
        if ((flags & TSF_DELETE_RECYCLE_IF_POSSIBLE) == 0u) {
            permanentDeleteBranch_ = true;
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        }
        if (CancellationRequested(shouldCancel_)) {
            cancelled_ = true;
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }

        if (!item) {
            identityMismatch_ = true;
            return E_INVALIDARG;
        }

        PWSTR callbackPath = nullptr;
        const HRESULT pathHr = item->GetDisplayName(SIGDN_FILESYSPATH, &callbackPath);
        if (FAILED(pathHr) || !callbackPath || !*callbackPath) {
            if (callbackPath) CoTaskMemFree(callbackPath);
            identityMismatch_ = true;
            return FAILED(pathHr) ? pathHr : E_INVALIDARG;
        }
        std::wstring callbackPathValue;
        try {
            callbackPathValue.assign(callbackPath);
        } catch (...) {
            CoTaskMemFree(callbackPath);
            identityMismatch_ = true;
            return E_OUTOFMEMORY;
        }
        CoTaskMemFree(callbackPath);

        // Validate the item supplied by Shell, not only the original source
        // pathname.  A source-path query alone can follow a pathname swap and
        // therefore cannot establish that psiItem is the authorized object.
        const FileIdentityRecord callbackIdentity =
            QueryFileIdentity(callbackPathValue, false);
        if (!MatchesStableIdentity(expectedIdentity_, callbackIdentity) ||
            !SameFileIdentity(expectedIdentity_, callbackIdentity)) {
            identityMismatch_ = true;
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }

        const FileIdentityRecord current = QueryFileIdentity(source_, false);
        if (!MatchesStableIdentity(expectedIdentity_, current) ||
            !SameFileIdentity(expectedIdentity_, current)) {
            identityMismatch_ = true;
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PostDeleteItem(
        DWORD, IShellItem*, HRESULT result, IShellItem* newlyCreated) override {
        postDeleteCalled_ = true;
        postDeleteHr_ = result;
        newlyCreated_ = newlyCreated != nullptr;
        if (newlyCreated) {
            CaptureDisplayName(newlyCreated);
            CaptureIdList(newlyCreated);
            if (SUCCEEDED(result)) CaptureRetainedVersion(newlyCreated);
        }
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

    bool cancelled() const noexcept { return cancelled_; }
    bool identityMismatch() const noexcept { return identityMismatch_; }
    bool postDeleteCalled() const noexcept { return postDeleteCalled_; }
    bool newlyCreated() const noexcept { return newlyCreated_; }
    bool permanentDeleteBranch() const noexcept { return permanentDeleteBranch_; }
    HRESULT postDeleteHr() const noexcept { return postDeleteHr_; }
    HRESULT finishHr() const noexcept { return finishHr_; }
    const std::wstring& displayName() const noexcept { return displayName_; }
    const std::vector<unsigned char>& idList() const noexcept { return idList_; }
    const std::wstring& retainedPath() const noexcept { return retainedPath_; }
    const FileIdentityRecord& retainedIdentity() const noexcept { return retainedIdentity_; }

private:
    void CaptureRetainedVersion(IShellItem* item) noexcept {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
            try {
                const auto identity = QueryFileIdentity(path, false);
                // Recycling renames the same object and may update ChangeTime.
                // A missing, copied or changed object is not cleanup evidence.
                if (SameFileIdentityIgnoringChangeTime(expectedIdentity_, identity)) {
                    retainedPath_ = path;
                    retainedIdentity_ = identity;
                }
            } catch (...) { retainedPath_.clear(); retainedIdentity_ = {}; }
        }
        if (path) CoTaskMemFree(path);
    }

    void CaptureDisplayName(IShellItem* item) noexcept {
        PWSTR value = nullptr;
        HRESULT hr = item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &value);
        if (FAILED(hr) || !value) {
            if (value) CoTaskMemFree(value);
            value = nullptr;
            hr = item->GetDisplayName(SIGDN_NORMALDISPLAY, &value);
        }
        if (SUCCEEDED(hr) && value) {
            try { displayName_ = value; } catch (...) { displayName_.clear(); }
        }
        if (value) CoTaskMemFree(value);
    }

    void CaptureIdList(IShellItem* item) noexcept {
        PIDLIST_ABSOLUTE pidl = nullptr;
        const HRESULT hr = SHGetIDListFromObject(item, &pidl);
        if (FAILED(hr) || !pidl) return;
        const UINT size = ILGetSize(pidl);
        if (size != 0u) {
            try {
                idList_.assign(
                    reinterpret_cast<const unsigned char*>(pidl),
                    reinterpret_cast<const unsigned char*>(pidl) + size);
            } catch (...) {
                idList_.clear();
            }
        }
        CoTaskMemFree(pidl);
    }

    ~NativeRecycleProgressSink() = default;

    LONG references_ = 1;
    const std::wstring& source_;
    const FileIdentityRecord& expectedIdentity_;
    const std::function<bool()>& shouldCancel_;
    bool cancelled_ = false;
    bool identityMismatch_ = false;
    bool postDeleteCalled_ = false;
    bool newlyCreated_ = false;
    bool permanentDeleteBranch_ = false;
    HRESULT postDeleteHr_ = E_UNEXPECTED;
    HRESULT finishHr_ = E_UNEXPECTED;
    std::wstring displayName_;
    std::vector<unsigned char> idList_;
    std::wstring retainedPath_;
    FileIdentityRecord retainedIdentity_{};
};

struct ScopedComApartment {
    HRESULT result = E_UNEXPECTED;
    bool initialized = false;

    ScopedComApartment() noexcept
        : result(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)),
          initialized(SUCCEEDED(result)) {}

    ~ScopedComApartment() {
        if (initialized) CoUninitialize();
    }

    ScopedComApartment(const ScopedComApartment&) = delete;
    ScopedComApartment& operator=(const ScopedComApartment&) = delete;
};

HANDLE OpenExclusiveDeleteHandle(const std::wstring& path, DWORD extraAccess = 0u) noexcept {
    HANDLE file = CreateFileW(
        path.c_str(), DELETE | FILE_READ_ATTRIBUTES | READ_CONTROL | extraAccess,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return file;
    if (!IsRegularFileHandle(file)) {
        const DWORD lastError = GetLastError();
        const DWORD error = lastError == ERROR_SUCCESS ? ERROR_NOT_SUPPORTED : lastError;
        CloseHandle(file);
        SetLastError(error);
        return INVALID_HANDLE_VALUE;
    }
    return file;
}

bool DeleteHandleObject(
    HANDLE file,
    const FileIdentityRecord& expectedIdentity) noexcept {
    if (file == INVALID_HANDLE_VALUE || !HasStableIdentity(expectedIdentity)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return false;
    }
    const FileIdentityRecord current = QueryFileHandleIdentity(file);
    if (!MatchesStableIdentity(expectedIdentity, current)) {
        SetLastError(ERROR_INVALID_DATA);
        return false;
    }
    FILE_DISPOSITION_INFO disposition{};
    disposition.DeleteFile = TRUE;
    if (!SetFileInformationByHandle(
            file, FileDispositionInfo, &disposition, sizeof(disposition))) {
        return false;
    }
    return true;
}

bool RenameFileHandleWithoutReplacement(
    HANDLE file,
    const std::wstring& destination,
    DWORD& error) {
    error = ERROR_SUCCESS;
    if (file == INVALID_HANDLE_VALUE || destination.empty()) {
        error = ERROR_INVALID_PARAMETER;
        return false;
    }
    const std::size_t nameBytes = destination.size() * sizeof(wchar_t);
    if (nameBytes > static_cast<std::size_t>(std::numeric_limits<DWORD>::max()) -
            sizeof(FILE_RENAME_INFO)) {
        error = ERROR_FILENAME_EXCED_RANGE;
        return false;
    }
    std::vector<BYTE> buffer(sizeof(FILE_RENAME_INFO) + nameBytes);
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    rename->ReplaceIfExists = FALSE;
    rename->RootDirectory = nullptr;
    rename->FileNameLength = static_cast<DWORD>(nameBytes);
    if (nameBytes != 0u) {
        std::memcpy(rename->FileName, destination.data(), nameBytes);
    }
    if (!SetFileInformationByHandle(
            file, FileRenameInfo, rename, static_cast<DWORD>(buffer.size()))) {
        error = GetLastError();
        return false;
    }
    return true;
}

std::wstring RecycleStagingPath(
    const std::wstring& source,
    std::uint64_t sequence) {
    const std::filesystem::path sourcePath(source);
    const std::filesystem::path parent = sourcePath.parent_path().empty()
        ? std::filesystem::path(L".") : sourcePath.parent_path();
    const std::wstring leaf = L".qiewer_recycle_" +
        std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64()) + L"_" +
        std::to_wstring(sequence) + L".staging";
    return (parent / leaf).wstring();
}

enum class StagedObjectState : std::uint8_t {
    Missing,
    SameObject,
    DifferentObject,
    Unknown,
};

StagedObjectState InspectStagedObject(
    const std::wstring& stagingPath,
    const FileIdentityRecord& stagedIdentity) noexcept {
    const DWORD attributes = GetFileAttributesW(stagingPath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            return StagedObjectState::Missing;
        }
        return StagedObjectState::Unknown;
    }
    const FileIdentityRecord current = QueryFileIdentity(stagingPath, false);
    if (!current.valid || !current.hasStableFileId) return StagedObjectState::Unknown;
    return SameStableFileObject(stagedIdentity, current)
        ? StagedObjectState::SameObject : StagedObjectState::DifferentObject;
}

bool RecoverStagedObject(
    const std::wstring& source,
    const std::wstring& stagingPath,
    const FileIdentityRecord& stagedIdentity,
    FileCommitRecycleResult& result) {
    try {
        ScopedFileHandle staging(OpenExclusiveDeleteHandle(stagingPath));
        if (staging.value == INVALID_HANDLE_VALUE) {
            result.errorCode = GetLastError();
            result.recoveryPath = stagingPath;
            result.error = Win32ErrorText(L"无法重新取得回收暂存对象，暂存路径已保留。Windows 错误代码：", result.errorCode);
            return false;
        }

        const FileIdentityRecord current = QueryFileHandleIdentity(staging.value);
        if (!SameStableFileObject(stagedIdentity, current)) {
            result.errorCode = ERROR_INVALID_DATA;
            result.recoveryPath = stagingPath;
            result.error = L"回收暂存路径上的对象身份已变化，未触碰该对象。";
            return false;
        }

        DWORD renameError = ERROR_SUCCESS;
        const bool restored = RenameFileHandleWithoutReplacement(staging.value, source, renameError);
        if (!restored) {
            result.errorCode = renameError;
            result.recoveryPath = stagingPath;
            result.error = Win32ErrorText(L"原路径无法安全恢复，回收暂存路径已保留。Windows 错误代码：", renameError);
            return false;
        }

        const FileIdentityRecord restoredIdentity = QueryFileHandleIdentity(staging.value);
        if (!SameStableFileObject(stagedIdentity, restoredIdentity)) {
            result.errorCode = ERROR_INVALID_DATA;
            result.recoveryPath = source;
            result.error = L"恢复后的源文件身份无法确认，请保留当前源文件并人工核对。";
            return false;
        }
        result.recoveryPath.clear();
        return true;
    } catch (...) {
        result.errorCode = ERROR_FUNCTION_FAILED;
        result.recoveryPath = stagingPath;
        result.error = L"回收恢复发生异常，暂存路径已保留。";
        return false;
    }
}

bool HasStableIdentity(const FileIdentityRecord& identity) noexcept {
    return identity.valid && identity.hasStableFileId;
}

bool MatchesStableIdentity(
    const FileIdentityRecord& expected,
    const FileIdentityRecord& actual) noexcept {
    return HasStableIdentity(expected) && HasStableIdentity(actual) &&
        SameStableFileObject(expected, actual) && SameFileIdentity(expected, actual);
}

void RetainStagePathNoThrow(
    FileCommitPublishResult& result,
    const std::wstring& stagedPath) noexcept {
    try {
        result.stagedPath = stagedPath;
    } catch (...) {
        result.stagedPath.clear();
    }
}

// A rename can legitimately advance NTFS ChangeTime while the object is
// still the prepared version named by a journal.  Commit-phase inspection
// therefore keeps the stable object id plus size/last-write version, while
// checkpoint restore continues to require the complete captured identity.
bool MatchesStableVersion(
    const FileIdentityRecord& expected,
    const FileIdentityRecord& actual) noexcept {
    return HasStableIdentity(expected) && HasStableIdentity(actual) &&
        SameStableFileObject(expected, actual) &&
        expected.fileSize == actual.fileSize &&
        CompareFileTime(&expected.lastWrite, &actual.lastWrite) == 0;
}

constexpr LONGLONG kMaximumZoneBytes = 1024ll * 1024ll;

bool QuerySupportedDataStreams(
    HANDLE file,
    bool& hasZone,
    DWORD& error) {
    error = ERROR_SUCCESS;
    hasZone = false;
    constexpr std::size_t kInitialBytes = 64u * 1024u;
    constexpr std::size_t kMaximumBytes = 16u * 1024u * 1024u;
    try {
        for (std::size_t capacity = kInitialBytes;;) {
            std::vector<BYTE> buffer(capacity);
            if (!GetFileInformationByHandleEx(
                    file, FileStreamInfo, buffer.data(), static_cast<DWORD>(buffer.size()))) {
                error = GetLastError();
                if (error == ERROR_MORE_DATA && capacity < kMaximumBytes) {
                    capacity = std::min(kMaximumBytes, capacity * 2u);
                    continue;
                }
                return false;
            }

            std::size_t offset = 0u;
            bool sawStream = false;
            for (;;) {
                if (offset > buffer.size() ||
                    buffer.size() - offset < offsetof(FILE_STREAM_INFO, StreamName)) {
                    error = ERROR_INVALID_DATA;
                    return false;
                }
                auto* stream = reinterpret_cast<const FILE_STREAM_INFO*>(
                    buffer.data() + offset);
                const std::size_t nameOffset = offsetof(FILE_STREAM_INFO, StreamName);
                if ((stream->StreamNameLength % sizeof(wchar_t)) != 0u ||
                    stream->StreamNameLength > buffer.size() - offset - nameOffset) {
                    error = ERROR_INVALID_DATA;
                    return false;
                }
                const std::wstring name(
                    stream->StreamName,
                    stream->StreamNameLength / sizeof(wchar_t));
                if (name.size() == std::size(L":Zone.Identifier:$DATA") - 1u &&
                    _wcsicmp(name.c_str(), L":Zone.Identifier:$DATA") == 0 && !hasZone &&
                    stream->StreamSize.QuadPart >= 0 &&
                    stream->StreamSize.QuadPart <= kMaximumZoneBytes) {
                    hasZone = true;
                } else if (name != L"::$DATA") {
                    // A replacement that silently drops an ADS is unsafe. Keep
                    // the original object untouched and make the caller report
                    // the refusal instead of trying to copy opaque metadata.
                    error = ERROR_INVALID_DATA;
                    return false;
                }
                sawStream = true;
                if (stream->NextEntryOffset == 0u) return sawStream;
                if (stream->NextEntryOffset < nameOffset ||
                    stream->NextEntryOffset > buffer.size() - offset) {
                    error = ERROR_INVALID_DATA;
                    return false;
                }
                offset += stream->NextEntryOffset;
            }
        }
    } catch (...) {
        error = ERROR_NOT_ENOUGH_MEMORY;
        return false;
    }
}

// Backup APIs address streams through the protected file object, rather than
// reopening a mutable pathname with an ADS suffix. No backup/restore privilege
// or security-descriptor processing is enabled.
struct ScopedBackupContext {
    HANDLE file;
    bool writing = false;
    LPVOID context = nullptr;
    bool Finish(DWORD& error) {
        DWORD ignored = 0;
        const BOOL ok = writing
            ? BackupWrite(file, nullptr, 0, &ignored, TRUE, FALSE, &context)
            : BackupRead(file, nullptr, 0, &ignored, TRUE, FALSE, &context);
        if (!ok) error = GetLastError();
        return ok != FALSE;
    }
    ~ScopedBackupContext() {
        if (!context) return;
        DWORD ignored = 0;
        if (writing) BackupWrite(file, nullptr, 0, &ignored, TRUE, FALSE, &context);
        else BackupRead(file, nullptr, 0, &ignored, TRUE, FALSE, &context);
    }
};

// Named streams have independent read/write sharing. Pin an existing Zone
// stream as well as the base object, so an ADS writer cannot alter provenance
// during copying/publication. The path only locates a candidate: its handle
// must identify the already-protected base object before any stream I/O.
bool PinZoneIdentifier(HANDLE file, ScopedFileHandle& zone, DWORD access, DWORD& error) {
    bool present = false;
    if (!QuerySupportedDataStreams(file, present, error)) return false;
    if (!present) return true;
    std::vector<wchar_t> path(32768u);
    const DWORD length = GetFinalPathNameByHandleW(file, path.data(), static_cast<DWORD>(path.size()),
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!length || length >= path.size()) {
        error = length ? ERROR_FILENAME_EXCED_RANGE : GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_INVALID_DATA;
        return false;
    }
    const std::wstring name = std::wstring(path.data(), length) + L":Zone.Identifier";
    zone.reset(CreateFileW(name.c_str(), access, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (zone.value == INVALID_HANDLE_VALUE) {
        error = GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_OPEN_FAILED;
        return false;
    }
    if (!SameStableFileObject(QueryFileHandleIdentity(file), QueryFileHandleIdentity(zone.value))) {
        error = ERROR_INVALID_DATA;
        zone.reset();
        return false;
    }
    return true;
}

bool ReadZoneIdentifier(HANDLE file, bool& present, std::vector<BYTE>& bytes, DWORD& error) {
    bytes.clear();
    if (!QuerySupportedDataStreams(file, present, error)) return false;
    if (!present) return true;
    ScopedBackupContext backup{file};
    const auto readExact = [&](BYTE* destination, DWORD count) {
        DWORD offset = 0;
        while (offset < count) {
            DWORD read = 0;
            if (!BackupRead(file, destination + offset, count - offset, &read,
                    FALSE, FALSE, &backup.context)) { error = GetLastError(); return false; }
            if (!read) { error = ERROR_INVALID_DATA; return false; }
            offset += read;
        }
        return true;
    };
    for (unsigned entry = 0; entry < 64u; ++entry) {
        WIN32_STREAM_ID header{};
        constexpr DWORD headerBytes = offsetof(WIN32_STREAM_ID, cStreamName);
        if (!readExact(reinterpret_cast<BYTE*>(&header), headerBytes)) return false;
        if (header.dwStreamNameSize > 1024u || header.dwStreamNameSize % sizeof(wchar_t) ||
            header.Size.QuadPart < 0) { error = ERROR_INVALID_DATA; return false; }
        std::wstring name(header.dwStreamNameSize / sizeof(wchar_t), L'\0');
        if (!readExact(reinterpret_cast<BYTE*>(name.data()), header.dwStreamNameSize)) return false;
        if (header.dwStreamId == BACKUP_ALTERNATE_DATA) {
            if (name.size() != std::size(L":Zone.Identifier:$DATA") - 1u ||
                _wcsicmp(name.c_str(), L":Zone.Identifier:$DATA") != 0 ||
                header.dwStreamAttributes != 0u ||
                header.Size.QuadPart > kMaximumZoneBytes) { error = ERROR_NOT_SUPPORTED; return false; }
            bytes.resize(static_cast<std::size_t>(header.Size.QuadPart));
            return readExact(bytes.data(), static_cast<DWORD>(bytes.size())) && backup.Finish(error);
        }
        if (header.Size.QuadPart) {
            DWORD low = 0, high = 0;
            if (!BackupSeek(file, header.Size.LowPart, header.Size.HighPart, &low, &high,
                    &backup.context) || low != header.Size.LowPart || high != static_cast<DWORD>(header.Size.HighPart)) {
                error = GetLastError();
                if (!error) error = ERROR_INVALID_DATA;
                return false;
            }
        }
    }
    error = ERROR_INVALID_DATA;
    return false;
}

bool PreserveZoneIdentifier(HANDLE source, HANDLE staged, DWORD& error) {
    bool sourcePresent = false, stagedPresent = false;
    std::vector<BYTE> sourceBytes, stagedBytes;
    if (!ReadZoneIdentifier(source, sourcePresent, sourceBytes, error) ||
        !ReadZoneIdentifier(staged, stagedPresent, stagedBytes, error)) return false;
    if (stagedPresent) {
        if (sourcePresent && sourceBytes == stagedBytes) return true;
        error = ERROR_INVALID_DATA;
        return false;
    }
    if (!sourcePresent) return true;
    const std::wstring name = L":Zone.Identifier:$DATA";
    constexpr DWORD headerBytes = offsetof(WIN32_STREAM_ID, cStreamName);
    std::vector<BYTE> packet(headerBytes + name.size() * sizeof(wchar_t) + sourceBytes.size());
    WIN32_STREAM_ID header{};
    header.dwStreamId = BACKUP_ALTERNATE_DATA;
    header.Size.QuadPart = static_cast<LONGLONG>(sourceBytes.size());
    header.dwStreamNameSize = static_cast<DWORD>(name.size() * sizeof(wchar_t));
    std::memcpy(packet.data(), &header, headerBytes);
    std::memcpy(packet.data() + headerBytes, name.data(), header.dwStreamNameSize);
    if (!sourceBytes.empty()) std::memcpy(packet.data() + headerBytes + header.dwStreamNameSize,
        sourceBytes.data(), sourceBytes.size());
    {
        ScopedBackupContext backup{staged, true};
        DWORD written = 0;
        if (!BackupWrite(staged, packet.data(), static_cast<DWORD>(packet.size()), &written,
                FALSE, FALSE, &backup.context)) { error = GetLastError(); return false; }
        if (written != packet.size()) { error = ERROR_WRITE_FAULT; return false; }
        if (!backup.Finish(error)) return false;
    }
    if (!FlushFileBuffers(staged)) {
        error = GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_WRITE_FAULT;
        return false;
    }
    if (!ReadZoneIdentifier(staged, stagedPresent, stagedBytes, error)) {
        if (error == ERROR_SUCCESS) error = GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_INVALID_DATA;
        return false;
    }
    if (!stagedPresent || stagedBytes != sourceBytes) { error = ERROR_INVALID_DATA; return false; }
    return true;
}

// ACL allocation size and unused storage are not authorization semantics.
// Keep the revision, ACE order, flags, masks, SID and opaque ACE payloads exact.
bool SameAclEntries(PACL left, PACL right) noexcept {
    if (!left || !right || !IsValidAcl(left) || !IsValidAcl(right) ||
        left->AclRevision != right->AclRevision || left->AceCount != right->AceCount) return false;
    for (DWORD i = 0u; i < left->AceCount; ++i) {
        void* a = nullptr;
        void* b = nullptr;
        if (!GetAce(left, i, &a) || !GetAce(right, i, &b)) return false;
        const auto* ah = static_cast<const ACE_HEADER*>(a);
        const auto* bh = static_cast<const ACE_HEADER*>(b);
        if (ah->AceSize != bh->AceSize || std::memcmp(a, b, ah->AceSize) != 0) return false;
    }
    return true;
}

bool SameOwnerAndDacl(
    HANDLE left,
    HANDLE right,
    DWORD& error,
    const CopySecurityDescriptor* createdCopy = nullptr,
    const wchar_t** detail = nullptr) noexcept {
    error = ERROR_SUCCESS;
    if (detail) *detail = nullptr;
    PSECURITY_DESCRIPTOR leftDescriptor = nullptr;
    PSECURITY_DESCRIPTOR rightDescriptor = nullptr;
    PSID leftOwner = nullptr;
    PSID rightOwner = nullptr;
    PACL leftDacl = nullptr;
    PACL rightDacl = nullptr;

    DWORD status = GetSecurityInfo(
        left, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
        &leftOwner, nullptr, &leftDacl, nullptr, &leftDescriptor);
    if (status != ERROR_SUCCESS) {
        if (detail) *detail = L"无法读取原文件所有者/DACL";
        error = status;
        return false;
    }
    status = GetSecurityInfo(
        right, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
        &rightOwner, nullptr, &rightDacl, nullptr, &rightDescriptor);
    if (status != ERROR_SUCCESS) {
        if (detail) *detail = L"无法读取暂存文件所有者/DACL";
        error = status;
        (void)LocalFree(leftDescriptor);
        return false;
    }

    BOOL leftDaclPresent = FALSE;
    BOOL leftDaclDefaulted = FALSE;
    BOOL rightDaclPresent = FALSE;
    BOOL rightDaclDefaulted = FALSE;
    const bool descriptorShapeValid =
        GetSecurityDescriptorDacl(
            leftDescriptor, &leftDaclPresent, &leftDacl, &leftDaclDefaulted) != FALSE &&
        GetSecurityDescriptorDacl(
            rightDescriptor, &rightDaclPresent, &rightDacl, &rightDaclDefaulted) != FALSE;
    const DWORD descriptorError = descriptorShapeValid ? ERROR_SUCCESS : GetLastError();
    PSID simulatedLeftOwner = nullptr;
    PSID effectiveLeftOwner = leftOwner;
    bool simulatedLeftOwnerValid = true;
    if (leftOwner != nullptr && SimulateUnassignableSourceOwnerForControlledTest()) {
        simulatedLeftOwnerValid =
            AllocateSimulatedUnassignableOwnerSid(simulatedLeftOwner);
        effectiveLeftOwner = simulatedLeftOwner;
    }
    bool ownersEqual = false;
    bool daclEqual = false;
    if (descriptorShapeValid && simulatedLeftOwnerValid) {
        ownersEqual = (effectiveLeftOwner == nullptr || rightOwner == nullptr)
            ? effectiveLeftOwner == rightOwner
            : (EqualSid(effectiveLeftOwner, rightOwner) != FALSE ||
               (createdCopy && createdCopy->usedDefaultOwner &&
                IsCurrentTokenDefaultOwnerSid(rightOwner)));
        if (leftDaclPresent != rightDaclPresent) {
            daclEqual = false;
        } else if (!leftDaclPresent ||
                   (leftDacl == nullptr && rightDacl == nullptr)) {
            daclEqual = true;
        } else {
            daclEqual = SameAclEntries(leftDacl, rightDacl);
        }
    }

    (void)leftDaclDefaulted;
    (void)rightDaclDefaulted;

    if (simulatedLeftOwner) (void)FreeSid(simulatedLeftOwner);
    (void)LocalFree(leftDescriptor);
    (void)LocalFree(rightDescriptor);
    if (!descriptorShapeValid || !ownersEqual || !daclEqual) {
        if (detail) *detail = !descriptorShapeValid ? L"安全描述符不可读取" :
            (!ownersEqual ? L"原文件与暂存文件的所有者不一致" : L"原文件与暂存文件的 DACL 不一致");
        error = descriptorShapeValid ? ERROR_INVALID_DATA : descriptorError;
        if (error == ERROR_SUCCESS) error = ERROR_INVALID_DATA;
        return false;
    }
    return true;
}

bool ValidateReplaceMetadataShape(
    HANDLE original,
    HANDLE staged,
    DWORD& error,
    const wchar_t** detail = nullptr) {
    error = ERROR_SUCCESS;
    if (detail) *detail = nullptr;
    BY_HANDLE_FILE_INFORMATION originalInfo{};
    BY_HANDLE_FILE_INFORMATION stagedInfo{};
    if (!IsRegularFileHandle(original, &originalInfo) ||
        !IsRegularFileHandle(staged, &stagedInfo)) {
        if (detail) *detail = L"原文件或暂存文件不是可安全替换的普通文件";
        const DWORD lastError = GetLastError();
        error = lastError == ERROR_SUCCESS ? ERROR_NOT_SUPPORTED : lastError;
        return false;
    }
    if ((originalInfo.dwFileAttributes & FILE_ATTRIBUTE_ENCRYPTED) != 0u ||
        (stagedInfo.dwFileAttributes & FILE_ATTRIBUTE_ENCRYPTED) != 0u) {
        // The byte-copy path cannot preserve EFS receiver metadata.  Refuse
        // the operation rather than producing an apparently successful
        // plaintext or differently protected object.
        if (detail) *detail = L"原文件或暂存文件使用 EFS 加密";
        error = ERROR_NOT_SUPPORTED;
        return false;
    }
    if ((originalInfo.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0u) {
        if (detail) *detail = L"原文件设置了只读属性";
        error = ERROR_NOT_SUPPORTED;
        return false;
    }
    if (originalInfo.nNumberOfLinks != 1u || stagedInfo.nNumberOfLinks != 1u) {
        if (detail) *detail = L"原文件或暂存文件存在多个硬链接";
        error = ERROR_INVALID_DATA;
        return false;
    }
    bool originalZone = false, stagedZone = false;
    if (!QuerySupportedDataStreams(original, originalZone, error) ||
        !QuerySupportedDataStreams(staged, stagedZone, error)) {
        if (detail) *detail = L"存在不支持或无法读取的附加数据流";
        return false;
    }
    return true;
}

bool ValidateReplaceMetadataBase(
    HANDLE original, HANDLE staged, DWORD& error,
    const CopySecurityDescriptor* createdCopy = nullptr) {
    return ValidateReplaceMetadataShape(original, staged, error) &&
        SameOwnerAndDacl(original, staged, error, createdCopy);
}

// A freshly encoded stage can inherit different folder permissions from an
// older source file. Only the exact creator-identified stage may adopt the
// source DACL. Never modify the source, elevate privileges, or substitute a
// different owner; all original security and stream checks still run before
// publication. A caller without an expected stage retains strict refusal.
bool PrepareOwnedReplacementDacl(HANDLE original, HANDLE staged, DWORD& error,
    const wchar_t** detail) noexcept {
    BY_HANDLE_FILE_INFORMATION sourceInfo{}, stageInfo{};
    if (!GetFileInformationByHandle(original, &sourceInfo) ||
        !GetFileInformationByHandle(staged, &stageInfo)) {
        error = GetLastError();
        if (detail) *detail = L"无法确认文件所在卷";
        return false;
    }
    if (sourceInfo.dwVolumeSerialNumber != stageInfo.dwVolumeSerialNumber) {
        error = ERROR_NOT_SUPPORTED;
        if (detail) *detail = L"暂存文件与原文件不在同一卷";
        return false;
    }
    if (SimulateUnassignableSourceOwnerForControlledTest()) return false;
    PSID sourceOwner = nullptr, stageOwner = nullptr;
    PACL sourceDacl = nullptr;
    PSECURITY_DESCRIPTOR sourceSecurity = nullptr, stageSecurity = nullptr;
    struct FreeDescriptors {
        PSECURITY_DESCRIPTOR& source;
        PSECURITY_DESCRIPTOR& stage;
        ~FreeDescriptors() {
            if (source) (void)LocalFree(source);
            if (stage) (void)LocalFree(stage);
        }
    } cleanup{sourceSecurity, stageSecurity};
    error = GetSecurityInfo(original, SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
        &sourceOwner, nullptr, &sourceDacl, nullptr, &sourceSecurity);
    if (error == ERROR_SUCCESS) error = GetSecurityInfo(staged, SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION, &stageOwner, nullptr, nullptr, nullptr, &stageSecurity);
    if (error != ERROR_SUCCESS) {
        if (detail) *detail = L"无法读取用于安全复制的所有者/DACL";
        return false;
    }
    if (!sourceOwner || !stageOwner || !IsValidSid(sourceOwner) ||
        !IsValidSid(stageOwner) || !EqualSid(sourceOwner, stageOwner)) {
        error = ERROR_INVALID_DATA;
        if (detail) *detail = L"原文件所有者与编码暂存文件不同，无法在不改变所有者的情况下替换；可另存副本";
        return false;
    }
    SECURITY_DESCRIPTOR_CONTROL control{};
    DWORD revision = 0u;
    BOOL present = FALSE, defaulted = FALSE;
    if (!sourceSecurity || !GetSecurityDescriptorControl(sourceSecurity, &control, &revision) ||
        !GetSecurityDescriptorDacl(sourceSecurity, &present, &sourceDacl, &defaulted) ||
        !present || !sourceDacl || !IsValidAcl(sourceDacl)) {
        error = ERROR_INVALID_SECURITY_DESCR;
        if (detail) *detail = L"原文件 DACL 不可安全复制";
        return false;
    }
    // Use the locked stage handle, not a pathname which can be substituted.
    const SECURITY_INFORMATION securityInfo = DACL_SECURITY_INFORMATION |
        ((control & SE_DACL_PROTECTED) ? PROTECTED_DACL_SECURITY_INFORMATION :
            UNPROTECTED_DACL_SECURITY_INFORMATION);
    if (!SetKernelObjectSecurity(staged, securityInfo, sourceSecurity)) {
        error = GetLastError();
        if (detail) *detail = L"无法将原文件 DACL 保留到编码暂存文件";
        return false;
    }
    return SameOwnerAndDacl(original, staged, error, nullptr, detail);
}

bool ValidateReplaceMetadata(HANDLE original, HANDLE staged, DWORD& error,
    const CopySecurityDescriptor* createdCopy = nullptr) {
    if (!ValidateReplaceMetadataBase(original, staged, error, createdCopy)) return false;
    bool originalZone = false, stagedZone = false;
    std::vector<BYTE> originalBytes, stagedBytes;
    if (!ReadZoneIdentifier(original, originalZone, originalBytes, error) ||
        !ReadZoneIdentifier(staged, stagedZone, stagedBytes, error)) return false;
    if (originalZone != stagedZone || originalBytes != stagedBytes) {
        error = ERROR_INVALID_DATA;
        return false;
    }
    return true;
}

// Preserve ordinary metadata on the held, authorized stage. A stage created
// for an independent copy is already on the destination volume. A caller's
// replacement stage must be on the original volume and match its Owner/DACL.
bool PreserveReplacementMetadata(HANDLE original, HANDLE staged,
    bool preserveTimes, DWORD& error, const CopySecurityDescriptor* createdCopy = nullptr) {
    BY_HANDLE_FILE_INFORMATION sourceInfo{}, stageInfo{};
    if (!GetFileInformationByHandle(original, &sourceInfo) ||
        !GetFileInformationByHandle(staged, &stageInfo)) {
        error = GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_INVALID_DATA;
        return false;
    }
    constexpr DWORD unsupported = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY |
        FILE_ATTRIBUTE_ENCRYPTED | FILE_ATTRIBUTE_COMPRESSED | FILE_ATTRIBUTE_READONLY;
    constexpr DWORD ordinary = FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_ARCHIVE |
        FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED |
        FILE_ATTRIBUTE_PINNED | FILE_ATTRIBUTE_UNPINNED;
    if ((sourceInfo.dwFileAttributes & unsupported) != 0u ||
        (stageInfo.dwFileAttributes & unsupported) != 0u ||
        (!createdCopy &&
         sourceInfo.dwVolumeSerialNumber != stageInfo.dwVolumeSerialNumber) ||
        (sourceInfo.dwFileAttributes & ~ordinary) !=
            (stageInfo.dwFileAttributes & ~ordinary)) {
        error = ERROR_NOT_SUPPORTED;
        return false;
    }
    DWORD securityBytes = 0u;
    GetKernelObjectSecurity(original, DACL_SECURITY_INFORMATION, nullptr, 0u, &securityBytes);
    const DWORD sourceQueryError = GetLastError();
    std::vector<BYTE> security(securityBytes);
    SECURITY_DESCRIPTOR_CONTROL sourceControl{};
    DWORD revision = 0u;
    if (security.empty() || !GetKernelObjectSecurity(original, DACL_SECURITY_INFORMATION,
            security.data(), securityBytes, &securityBytes) ||
        !GetSecurityDescriptorControl(security.data(), &sourceControl, &revision)) {
        error = security.empty() ? sourceQueryError : GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_INVALID_SECURITY_DESCR;
        return false;
    }
    DWORD initialBytes = 0u;
    GetKernelObjectSecurity(staged, DACL_SECURITY_INFORMATION, nullptr, 0u, &initialBytes);
    const DWORD stageQueryError = GetLastError();
    std::vector<BYTE> initialSecurity(initialBytes);
    SECURITY_DESCRIPTOR_CONTROL initialControl{};
    if (initialSecurity.empty() || !GetKernelObjectSecurity(staged, DACL_SECURITY_INFORMATION,
            initialSecurity.data(), initialBytes, &initialBytes) ||
        !GetSecurityDescriptorControl(initialSecurity.data(), &initialControl, &revision)) {
        error = initialSecurity.empty() ? stageQueryError : GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_INVALID_SECURITY_DESCR;
        return false;
    }
    const bool protectionChanged = (initialControl & SE_DACL_PROTECTED) !=
        (sourceControl & SE_DACL_PROTECTED);
    FILE_BASIC_INFO attributes{};
    attributes.FileAttributes = sourceInfo.dwFileAttributes & ordinary;
    if (!attributes.FileAttributes) attributes.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    if (!SetFileInformationByHandle(staged, FileBasicInfo, &attributes, sizeof(attributes)) ||
        (protectionChanged && !SetKernelObjectSecurity(staged, DACL_SECURITY_INFORMATION |
            ((sourceControl & SE_DACL_PROTECTED) ? PROTECTED_DACL_SECURITY_INFORMATION :
                UNPROTECTED_DACL_SECURITY_INFORMATION), security.data())) ||
        !SetFileTime(staged, &sourceInfo.ftCreationTime,
            preserveTimes ? &sourceInfo.ftLastAccessTime : nullptr,
            preserveTimes ? &sourceInfo.ftLastWriteTime : nullptr)) {
        error = GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_INVALID_DATA;
        return false;
    }
    DWORD verifiedBytes = 0u;
    GetKernelObjectSecurity(staged, DACL_SECURITY_INFORMATION, nullptr, 0u, &verifiedBytes);
    const DWORD verifyQueryError = GetLastError();
    std::vector<BYTE> verified(verifiedBytes);
    SECURITY_DESCRIPTOR_CONTROL stageControl{};
    if (verified.empty() || !GetKernelObjectSecurity(staged, DACL_SECURITY_INFORMATION,
            verified.data(), verifiedBytes, &verifiedBytes) ||
        !GetSecurityDescriptorControl(verified.data(), &stageControl, &revision)) {
        error = verified.empty() ? verifyQueryError : GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_INVALID_SECURITY_DESCR;
        return false;
    }
    if ((stageControl & SE_DACL_PROTECTED) != (sourceControl & SE_DACL_PROTECTED) ||
        !SameOwnerAndDacl(original, staged, error, createdCopy)) {
        if (error == ERROR_SUCCESS) error = ERROR_INVALID_SECURITY_DESCR;
        return false;
    }
    return true;
}

bool ControlledGuiTestEnabled() noexcept {
    wchar_t controlled[8]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_CONTROLLED_GUI_TEST", controlled,
        static_cast<DWORD>(std::size(controlled)));
    return length == 1u && controlled[0] == L'1';
}

bool FailPublishNewPostIdentityForControlledTest() noexcept {
    if (!ControlledGuiTestEnabled()) return false;
    wchar_t enabled[8]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_TEST_PUBLISH_NEW_POST_IDENTITY_FAILURE", enabled,
        static_cast<DWORD>(std::size(enabled)));
    return length == 1u && enabled[0] == L'1';
}

// Controlled production-route evidence may hold the commit after the original
// object has been moved, so a close request can be observed while the durable
// journal and the transaction lease are both live.  This seam is inert unless
// the existing controlled-GUI marker is set; the named event is created by the
// external test before the worker starts.  It is deliberately bounded so an
// environment value cannot turn a normal commit into an unbounded wait.
void DelayAfterOriginalMovedForControlledTest() noexcept {
    if (!ControlledGuiTestEnabled()) return;

    wchar_t eventName[256]{};
    const DWORD eventLength = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_EVENT", eventName,
        static_cast<DWORD>(std::size(eventName)));
    if (eventLength == 0u || eventLength >= std::size(eventName)) return;
    const HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName);
    if (!event) return;
    SetEvent(event);
    CloseHandle(event);

    wchar_t delayText[32]{};
    const DWORD delayLength = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_DELAY_MS", delayText,
        static_cast<DWORD>(std::size(delayText)));
    if (delayLength == 0u || delayLength >= std::size(delayText)) return;
    wchar_t* end = nullptr;
    const unsigned long delay = std::wcstoul(delayText, &end, 10);
    if (end == delayText || *end != L'\0') return;
    Sleep(static_cast<DWORD>(std::min(delay, 70000ul)));
}

// Copy from the already-open source object.  Callers use this for checkpoints
// so the bytes copied and the identity checked come from the same handle; a
// second pathname open would reintroduce a replacement/reparse race between
// the caller's protection check and the copy.
FileCommitPublishResult CopyHandleToNewSibling(
    HANDLE sourceHandle,
    const FileIdentityRecord& expectedSource,
    const std::wstring& destination,
    const std::function<bool()>& shouldCancel = {},
    std::wstring* failureStage = nullptr) {
    FileCommitPublishResult result;
    const auto stageAt = [&](const wchar_t* name) {
        if (failureStage) *failureStage = name;
    };
    stageAt(L"source-identity");
    if (sourceHandle == INVALID_HANDLE_VALUE || destination.empty() ||
        !HasStableIdentity(expectedSource)) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"撤销备份源句柄或目标路径无效。";
        return result;
    }

    const FileIdentityRecord before = QueryFileHandleIdentity(sourceHandle);
    if (!MatchesStableIdentity(expectedSource, before)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"撤销备份源对象身份或版本已变化。";
        return result;
    }
    stageAt(L"source-seek");
    LARGE_INTEGER offset{};
    if (!SetFilePointerEx(sourceHandle, offset, nullptr, FILE_BEGIN)) {
        result.errorCode = GetLastError();
        result.error = Win32ErrorText(L"无法定位撤销备份源句柄：", result.errorCode);
        return result;
    }

    stageAt(L"source-security");
    CopySecurityDescriptor security;
    const DWORD securityError = security.Read(sourceHandle);
    if (securityError != ERROR_SUCCESS) {
        result.errorCode = securityError;
        result.error = Win32ErrorText(L"无法读取独立副本的源保护信息。Windows 错误代码：", securityError);
        return result;
    }
    stageAt(L"stage-create");
    static std::atomic<std::uint64_t> restoreSequence{0u};
    const std::filesystem::path parent = std::filesystem::path(destination).parent_path();
    ScopedFileHandle stage;
    std::wstring stagingPath;
    DWORD openError = ERROR_ALREADY_EXISTS;
    for (unsigned attempt = 0; attempt < 64u; ++attempt) {
        stagingPath = (parent / (L".qiewer_undo_restore_" +
            std::to_wstring(GetCurrentProcessId()) + L"_" +
            std::to_wstring(GetTickCount64()) + L"_" +
            std::to_wstring(restoreSequence.fetch_add(1u, std::memory_order_relaxed)) +
            L".staging")).wstring();
        stage.reset(CreateFileWithSourceSecurity(
            stagingPath, GENERIC_READ | GENERIC_WRITE | FILE_READ_ATTRIBUTES | READ_CONTROL | DELETE,
            FILE_SHARE_READ, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
            sourceHandle, security, openError));
        if (stage.value != INVALID_HANDLE_VALUE) break;
        if (openError != ERROR_ALREADY_EXISTS && openError != ERROR_FILE_EXISTS) break;
    }
    if (stage.value == INVALID_HANDLE_VALUE) {
        result.errorCode = openError;
        result.error = Win32ErrorText(L"无法创建恢复暂存对象。Windows 错误代码：", openError);
        return result;
    }
    const auto discardOwnedStage = [&]() {
        FILE_DISPOSITION_INFO disposition{};
        disposition.DeleteFile = TRUE;
        SetFileInformationByHandle(
            stage.value, FileDispositionInfo, &disposition, sizeof(disposition));
    };

    DWORD metadataError = ERROR_SUCCESS;
    ScopedFileHandle sourceZone, stageZone;
    const auto metadataStep = [&](const wchar_t* name, const auto& operation) {
        stageAt(name);
        return operation();
    };
    if (!metadataStep(L"source-streams", [&] { return PinZoneIdentifier(sourceHandle, sourceZone, GENERIC_READ, metadataError); }) ||
        !metadataStep(L"stage-metadata", [&] {
            return ValidateReplaceMetadataBase(sourceHandle, stage.value, metadataError, &security);
        }) ||
        !metadataStep(L"zone-copy", [&] { return PreserveZoneIdentifier(sourceHandle, stage.value, metadataError); }) ||
        !metadataStep(L"zone-pin", [&] { return PinZoneIdentifier(stage.value, stageZone, GENERIC_READ | GENERIC_WRITE, metadataError); }) ||
        !metadataStep(L"zone-flush", [&] {
            if (stageZone.value == INVALID_HANDLE_VALUE || FlushFileBuffers(stageZone.value)) return true;
            metadataError = GetLastError();
            return false;
        }) ||
        !metadataStep(L"metadata-verify", [&] {
            return ValidateReplaceMetadata(sourceHandle, stage.value, metadataError, &security);
        })) {
        discardOwnedStage();
        result.errorCode = metadataError == ERROR_SUCCESS ? ERROR_NOT_SUPPORTED : metadataError;
        result.error = L"源文件与独立副本暂存对象的元数据不支持安全复制（只读、加密、硬链接、附加数据流或所有者/DACL 不匹配）。";
        return result;
    }

    // BackupRead may have advanced the default stream while locating the ADS.
    stageAt(L"copy-seek");
    if (!SetFilePointerEx(sourceHandle, offset, nullptr, FILE_BEGIN) ||
        !SetFilePointerEx(stage.value, offset, nullptr, FILE_BEGIN)) {
        result.errorCode = GetLastError();
        discardOwnedStage();
        result.error = L"无法复位独立副本的数据流。";
        return result;
    }

    constexpr DWORD kChunk = 1024u * 1024u;
    std::vector<BYTE> buffer(kChunk);
    std::uint64_t copied = 0u;
    bool ok = true;
    DWORD failure = ERROR_SUCCESS;
    for (;;) {
        bool cancellationRequested = false;
        try {
            cancellationRequested = shouldCancel && shouldCancel();
        } catch (...) {
            cancellationRequested = true;
        }
        if (cancellationRequested) {
            stageAt(L"cancel");
            failure = ERROR_CANCELLED;
            ok = false;
            break;
        }
        DWORD read = 0u;
        stageAt(L"source-read");
        if (!ReadFile(sourceHandle, buffer.data(), kChunk, &read, nullptr)) {
            failure = GetLastError();
            ok = false;
            break;
        }
        if (read == 0u) break;
        DWORD writtenOffset = 0u;
        while (writtenOffset < read) {
            stageAt(L"stage-write");
            DWORD written = 0u;
            if (!WriteFile(stage.value, buffer.data() + writtenOffset,
                    read - writtenOffset, &written, nullptr) || written == 0u) {
                failure = GetLastError();
                if (failure == ERROR_SUCCESS) failure = ERROR_WRITE_FAULT;
                ok = false;
                break;
            }
            writtenOffset += written;
        }
        if (!ok) break;
        copied += read;
    }
    if (ok) {
        stageAt(L"metadata-preserve");
        if (!PreserveReplacementMetadata(sourceHandle, stage.value, true, metadataError, &security)) {
            failure = metadataError;
            ok = false;
        }
    }
    if (ok) stageAt(L"stage-flush");
    if (ok && !FlushFileBuffers(stage.value)) {
        failure = GetLastError();
        ok = false;
    }
    const FileIdentityRecord sourceAfter = QueryFileHandleIdentity(sourceHandle);
    const FileIdentityRecord stageIdentity = QueryFileHandleIdentity(stage.value);
    if (ok) stageAt(L"copy-identity");
    if (ok && (copied != before.fileSize ||
        !MatchesStableIdentity(before, sourceAfter) ||
        !HasStableIdentity(stageIdentity) || stageIdentity.fileSize != copied ||
        SameStableFileObject(before, stageIdentity))) {
        failure = ERROR_INVALID_DATA;
        ok = false;
    }
    if (!ok) {
        discardOwnedStage();
        result.errorCode = failure == ERROR_SUCCESS ? ERROR_INVALID_DATA : failure;
        result.error = Win32ErrorText(L"恢复副本准备或核验失败。Windows 错误代码：", result.errorCode);
        return result;
    }

    stageAt(L"publish");
    DWORD renameError = ERROR_SUCCESS;
    if (!RenameFileHandleWithoutReplacement(stage.value, destination, renameError)) {
        discardOwnedStage();
        result.errorCode = renameError;
        result.error = Win32ErrorText(L"目标已被占用或无法无覆盖恢复。Windows 错误代码：", renameError);
        return result;
    }
    stageAt(L"published-identity");
    const FileIdentityRecord committed = QueryFileHandleIdentity(stage.value);
    if (!SameStableFileObject(stageIdentity, committed)) {
        // Rename may already have committed. Do not delete by either name.
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"恢复文件已发布，但提交对象身份无法确认；备份保留供人工核对。";
        return result;
    }
    result.committed = true;
    result.committedPath = destination;
    result.committedIdentity = committed;
    return result;
}

constexpr std::size_t kMaxRecoveryPathChars = 32768u;
constexpr std::size_t kMaxRecoveryEntries = 1024u;
constexpr std::size_t kMaxRecoveryTextBytes = 1024u * 1024u;

using RecoveryFields = std::vector<std::pair<std::wstring, std::wstring>>;

bool EndsWithInsensitive(
    const std::wstring& value,
    const wchar_t* suffix) noexcept {
    if (!suffix) return false;
    const std::wstring tail(suffix);
    return value.size() >= tail.size() &&
        _wcsicmp(value.c_str() + value.size() - tail.size(), tail.c_str()) == 0;
}

std::wstring FieldValue(
    const RecoveryFields& fields,
    const std::wstring& key) {
    for (const auto& field : fields) {
        if (field.first == key) return field.second;
    }
    return {};
}

bool ParseUnsigned(
    const std::wstring& text,
    std::uint64_t& value) noexcept {
    if (text.empty()) return false;
    wchar_t* end = nullptr;
    const unsigned long long parsed = std::wcstoull(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != L'\0') return false;
    value = static_cast<std::uint64_t>(parsed);
    return true;
}

bool ParseSigned(
    const std::wstring& text,
    std::int64_t& value) noexcept {
    if (text.empty()) return false;
    wchar_t* end = nullptr;
    const long long parsed = std::wcstoll(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != L'\0') return false;
    value = static_cast<std::int64_t>(parsed);
    return true;
}

FileIdentityRecord ParsePersistedIdentity(
    const RecoveryFields& fields,
    const std::wstring& prefix,
    bool allowUnprefixed = false) noexcept {
    FileIdentityRecord identity;
    const auto valueFor = [&](const wchar_t* suffix) {
        std::wstring value = FieldValue(fields, prefix + L"_" + suffix);
        if (value.empty() && allowUnprefixed) value = FieldValue(fields, suffix);
        return value;
    };
    std::uint64_t value = 0u;
    const std::wstring volume = valueFor(L"volume");
    const std::wstring fileId = valueFor(L"fileid");
    if (!ParseUnsigned(volume, value) || value > (std::numeric_limits<DWORD>::max)())
        return identity;
    identity.volumeSerialNumber = static_cast<DWORD>(value);
    if (!ParseUnsigned(fileId, value) || value == 0u) return FileIdentityRecord{};
    identity.fileIndex = value;
    identity.hasStableFileId = true;

    const std::wstring size = valueFor(L"size");
    if (!size.empty() && ParseUnsigned(size, value)) identity.fileSize = value;
    std::uint64_t high = 0u;
    std::uint64_t low = 0u;
    const std::wstring lastWriteHigh = valueFor(L"lastwrite_high");
    const std::wstring lastWriteLow = valueFor(L"lastwrite_low");
    if (!lastWriteHigh.empty() && !lastWriteLow.empty() &&
        ParseUnsigned(lastWriteHigh, high) && ParseUnsigned(lastWriteLow, low) &&
        high <= (std::numeric_limits<DWORD>::max)() &&
        low <= (std::numeric_limits<DWORD>::max)()) {
        identity.lastWrite.dwHighDateTime = static_cast<DWORD>(high);
        identity.lastWrite.dwLowDateTime = static_cast<DWORD>(low);
    }
    const std::wstring change = valueFor(L"change");
    if (!change.empty() && ParseSigned(change, identity.changeTime))
        identity.hasChangeTime = true;
    identity.valid = true;
    return identity;
}

void AppendPersistedIdentity(
    std::wstring& text,
    const std::wstring& prefix,
    const FileIdentityRecord& identity) {
    text += prefix + L"_valid=" + (identity.valid ? L"1" : L"0") + L"\r\n";
    text += prefix + L"_stable=" + (identity.hasStableFileId ? L"1" : L"0") + L"\r\n";
    if (!identity.valid || !identity.hasStableFileId) return;
    text += prefix + L"_volume=" + std::to_wstring(identity.volumeSerialNumber) + L"\r\n";
    text += prefix + L"_fileid=" + std::to_wstring(identity.fileIndex) + L"\r\n";
    text += prefix + L"_size=" + std::to_wstring(identity.fileSize) + L"\r\n";
    text += prefix + L"_lastwrite_high=" +
        std::to_wstring(identity.lastWrite.dwHighDateTime) + L"\r\n";
    text += prefix + L"_lastwrite_low=" +
        std::to_wstring(identity.lastWrite.dwLowDateTime) + L"\r\n";
    if (identity.hasChangeTime)
        text += prefix + L"_change=" + std::to_wstring(identity.changeTime) + L"\r\n";
}

bool WriteFlushedText(
    HANDLE file,
    const std::wstring& text,
    DWORD& error) noexcept {
    error = ERROR_SUCCESS;
    if (file == INVALID_HANDLE_VALUE ||
        text.size() > (std::numeric_limits<DWORD>::max)() / sizeof(wchar_t)) {
        error = ERROR_INVALID_PARAMETER;
        return false;
    }
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN) ||
        !SetEndOfFile(file)) {
        error = GetLastError();
        return false;
    }
    const DWORD bytes = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    DWORD written = 0u;
    if (bytes != 0u && (!WriteFile(file, text.data(), bytes, &written, nullptr) ||
            written != bytes)) {
        error = GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_WRITE_FAULT;
        return false;
    }
    if (!FlushFileBuffers(file)) {
        error = GetLastError();
        return false;
    }
    return true;
}

constexpr wchar_t kJournalFramePrefix[] = L"QIEWER_JOURNAL_FRAME_V1\nlength=";
constexpr wchar_t kJournalFrameSuffix[] = L"\nQIEWER_JOURNAL_FRAME_END_V1\n";

bool AppendFlushedJournalFrame(
    HANDLE file,
    const std::wstring& text,
    DWORD& error) noexcept {
    error = ERROR_SUCCESS;
    if (file == INVALID_HANDLE_VALUE ||
        text.size() > (std::numeric_limits<DWORD>::max)() / sizeof(wchar_t)) {
        error = ERROR_INVALID_PARAMETER;
        return false;
    }
    try {
        const std::wstring frame = std::wstring(kJournalFramePrefix) +
            std::to_wstring(text.size()) + L"\n" + text + kJournalFrameSuffix;
        if (frame.size() > (std::numeric_limits<DWORD>::max)() / sizeof(wchar_t)) {
            error = ERROR_FILE_TOO_LARGE;
            return false;
        }
        LARGE_INTEGER end{};
        if (!SetFilePointerEx(file, end, nullptr, FILE_END)) {
            error = GetLastError();
            return false;
        }
        const BYTE* bytes = reinterpret_cast<const BYTE*>(frame.data());
        DWORD remaining = static_cast<DWORD>(frame.size() * sizeof(wchar_t));
        while (remaining != 0u) {
            DWORD written = 0u;
            if (!WriteFile(file, bytes, remaining, &written, nullptr) || written == 0u) {
                error = GetLastError();
                if (error == ERROR_SUCCESS) error = ERROR_WRITE_FAULT;
                return false;
            }
            bytes += written;
            remaining -= written;
        }
        if (!FlushFileBuffers(file)) {
            error = GetLastError();
            return false;
        }
        return true;
    } catch (...) {
        error = ERROR_NOT_ENOUGH_MEMORY;
        return false;
    }
}

bool CreateFlushedTextFile(
    const std::wstring& path,
    const std::wstring& text,
    FileIdentityRecord& identity,
    DWORD& error,
    HANDLE protectionSource = INVALID_HANDLE_VALUE) noexcept {
    identity = FileIdentityRecord{};
    if (path.empty() || path.size() > kMaxRecoveryPathChars) {
        error = ERROR_FILENAME_EXCED_RANGE;
        return false;
    }
    CopySecurityDescriptor security;
    if (protectionSource != INVALID_HANDLE_VALUE) {
        error = security.Read(protectionSource);
        if (error != ERROR_SUCCESS) return false;
    }
    ScopedFileHandle file(CreateFileWithSourceSecurity(
        path, GENERIC_WRITE | FILE_READ_ATTRIBUTES | READ_CONTROL | DELETE,
        FILE_SHARE_READ, CREATE_NEW,
        FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_WRITE_THROUGH,
        protectionSource, security, error));
    if (file.value == INVALID_HANDLE_VALUE) {
        return false;
    }
    if (protectionSource != INVALID_HANDLE_VALUE &&
        !SameOwnerAndDacl(protectionSource, file.value, error, &security)) return false;
    if (!WriteFlushedText(file.value, text, error)) return false;
    const FileIdentityRecord beforeClose = QueryFileHandleIdentity(file.value);
    if (!HasStableIdentity(beforeClose)) {
        error = ERROR_INVALID_DATA;
        return false;
    }
    // NTFS may finalize LastWrite/ChangeTime when the writer handle closes.
    // Return the post-close identity that discovery will observe, while still
    // rejecting a pathname replacement between close and that observation.
    file.reset();
    identity = QueryFileIdentity(path, false);
    if (!HasStableIdentity(identity) ||
        !SameStableFileObject(beforeClose, identity) ||
        identity.fileSize != text.size() * sizeof(wchar_t)) {
        error = ERROR_INVALID_DATA;
        return false;
    }
    return true;
}

bool ReadBoundedTextFromHandle(
    HANDLE file,
    std::wstring& text,
    DWORD& error,
    bool& tooLarge,
    bool toleratePartialTrailingByte = false) noexcept {
    text.clear();
    tooLarge = false;
    if (file == INVALID_HANDLE_VALUE) {
        error = ERROR_INVALID_HANDLE;
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0) {
        error = GetLastError();
        return false;
    }
    if (static_cast<std::uint64_t>(size.QuadPart) > kMaxRecoveryTextBytes) {
        error = ERROR_FILE_TOO_LARGE;
        tooLarge = true;
        return false;
    }
    try {
        std::vector<BYTE> bytes(static_cast<std::size_t>(size.QuadPart));
        std::size_t offset = 0u;
        LARGE_INTEGER zero{};
        if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN)) {
            error = GetLastError();
            return false;
        }
        while (offset < bytes.size()) {
            const DWORD request = static_cast<DWORD>(std::min<std::size_t>(
                bytes.size() - offset, (std::numeric_limits<DWORD>::max)()));
            DWORD read = 0u;
            if (!ReadFile(file, bytes.data() + offset, request, &read, nullptr)) {
                error = GetLastError();
                return false;
            }
            if (read == 0u) break;
            offset += read;
        }
        if (offset != bytes.size()) {
            error = ERROR_INVALID_DATA;
            return false;
        }
        if ((bytes.size() % sizeof(wchar_t)) != 0u) {
            if (!toleratePartialTrailingByte) {
                error = ERROR_INVALID_DATA;
                return false;
            }
            // A process can be terminated after writing one byte of the next
            // UTF-16 code unit.  The complete frames before that tail remain
            // parseable; discard only the incomplete trailing byte.
            bytes.resize(bytes.size() - (bytes.size() % sizeof(wchar_t)));
        }
        std::size_t start = 0u;
        if (bytes.size() >= sizeof(wchar_t) && bytes[0] == 0xffu && bytes[1] == 0xfeu)
            start = sizeof(wchar_t);
        const std::size_t chars = (bytes.size() - start) / sizeof(wchar_t);
        text.resize(chars);
        if (chars != 0u) std::memcpy(text.data(), bytes.data() + start, chars * sizeof(wchar_t));
        return true;
    } catch (...) {
        error = ERROR_NOT_ENOUGH_MEMORY;
        text.clear();
        tooLarge = false;
        return false;
    }
}

bool ReadBoundedText(
    const std::wstring& path,
    std::wstring& text,
    DWORD& error,
    bool& tooLarge,
    bool toleratePartialTrailingByte = false) noexcept {
    ScopedFileHandle file(CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (file.value == INVALID_HANDLE_VALUE) {
        error = GetLastError();
        text.clear();
        tooLarge = false;
        return false;
    }
    return ReadBoundedTextFromHandle(
        file.value, text, error, tooLarge, toleratePartialTrailingByte);
}

RecoveryFields ParseRecoveryFields(
    const std::wstring& text,
    std::wstring& header) {
    RecoveryFields fields;
    header.clear();
    std::size_t begin = 0u;
    bool first = true;
    while (begin <= text.size()) {
        const std::size_t end = text.find_first_of(L"\r\n", begin);
        std::wstring line = text.substr(begin,
            end == std::wstring::npos ? std::wstring::npos : end - begin);
        if (!line.empty() && first) {
            if (line.size() >= 1u && line[0] == 0xfeff) line.erase(0u, 1u);
        }
        if (!line.empty()) {
            const std::size_t split = line.find(L'=');
            if (split == std::wstring::npos) {
                if (first && header.empty()) header = line;
            } else {
                fields.emplace_back(line.substr(0u, split), line.substr(split + 1u));
            }
        }
        first = false;
        if (end == std::wstring::npos) break;
        begin = end + 1u;
        while (begin < text.size() && (text[begin] == L'\r' || text[begin] == L'\n')) ++begin;
        if (begin == text.size()) break;
    }
    return fields;
}

bool ExtractLatestCompleteJournalFrame(
    const std::wstring& text,
    std::wstring& payload) {
    try {
        payload.clear();
        const std::wstring prefix(kJournalFramePrefix);
        const std::wstring suffix(kJournalFrameSuffix);
        std::size_t cursor = 0u;
        bool found = false;
        while (cursor < text.size()) {
            const std::size_t marker = text.find(prefix, cursor);
            if (marker == std::wstring::npos) break;
            const std::size_t lengthStart = marker + prefix.size();
            const std::size_t lengthEnd = text.find(L'\n', lengthStart);
            if (lengthEnd == std::wstring::npos) break;
            std::uint64_t payloadLength = 0u;
            if (!ParseUnsigned(text.substr(lengthStart, lengthEnd - lengthStart), payloadLength) ||
                payloadLength > kMaxRecoveryTextBytes / sizeof(wchar_t)) {
                cursor = lengthEnd + 1u;
                continue;
            }
            const std::size_t payloadStart = lengthEnd + 1u;
            if (payloadLength > (std::numeric_limits<std::size_t>::max)() - payloadStart) break;
            const std::size_t payloadEnd = payloadStart + static_cast<std::size_t>(payloadLength);
            if (payloadEnd > text.size() ||
                suffix.size() > text.size() - payloadEnd ||
                text.compare(payloadEnd, suffix.size(), suffix) != 0) {
                // This is an incomplete or malformed tail. Continue looking in
                // case a later complete marker exists in a diagnostic fixture, but
                // never use the incomplete payload itself.
                cursor = lengthEnd + 1u;
                continue;
            }
            payload.assign(text, payloadStart, static_cast<std::size_t>(payloadLength));
            found = true;
            cursor = payloadEnd + suffix.size();
        }
        return found;
    } catch (...) {
        payload.clear();
        return false;
    }
}

void AppendDiagnostic(
    FileCommitRecoveryRecord& record,
    const std::wstring& message) {
    if (message.empty()) return;
    if (!record.diagnostic.empty()) record.diagnostic += L"; ";
    record.diagnostic += message;
}

bool SameObjectOrStable(
    const FileIdentityRecord& expected,
    const FileIdentityRecord& actual) noexcept {
    return MatchesStableIdentity(expected, actual);
}

bool IsMissingPath(const std::wstring& path) noexcept {
    if (path.empty()) return true;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) return false;
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

void FinalizeCheckpointRecord(FileCommitRecoveryRecord& record) {
    record.hasMapping = !record.mappingPath.empty();
    if (!record.hasMapping || record.originalPath.empty() || record.recoveryPath.empty()) {
        record.state = FileCommitRecoveryState::Malformed;
        AppendDiagnostic(record, L"checkpoint 映射缺少原路径、恢复路径或映射路径");
        return;
    }
    if (!HasStableIdentity(record.mappingIdentity))
        record.mappingIdentity = QueryFileIdentity(record.mappingPath, false);
    if (!HasStableIdentity(record.mappingIdentity)) {
        record.state = FileCommitRecoveryState::IdentityMismatch;
        AppendDiagnostic(record, L"checkpoint 映射文件身份无法确认");
        return;
    }
    const FileIdentityRecord checkpoint = QueryFileIdentity(record.recoveryPath, false);
    record.recoveryIdentity = checkpoint;
    if (!HasStableIdentity(record.checkpointIdentity) || !HasStableIdentity(checkpoint)) {
        record.state = FileCommitRecoveryState::SourceMissing;
        AppendDiagnostic(record, L"checkpoint 对象不存在或身份无法确认");
        return;
    }
    if (!SameObjectOrStable(record.checkpointIdentity, checkpoint)) {
        record.state = FileCommitRecoveryState::IdentityMismatch;
        AppendDiagnostic(record, L"checkpoint 映射身份与当前对象不一致");
        return;
    }
    const FileIdentityRecord expectedOriginal = record.originalIdentity;
    if (!HasStableIdentity(expectedOriginal)) {
        record.state = FileCommitRecoveryState::IdentityMismatch;
        AppendDiagnostic(record, L"checkpoint 映射缺少稳定的源对象身份");
        return;
    }
    const FileIdentityRecord original = QueryFileIdentity(record.originalPath, false);
    record.sourceIdentity = expectedOriginal;
    if (!HasStableIdentity(original)) {
        record.state = FileCommitRecoveryState::Prepared;
        AppendDiagnostic(record, L"目标路径当前为空，等待显式恢复");
        return;
    }
    if (HasStableIdentity(expectedOriginal) &&
        !SameStableFileObject(expectedOriginal, original)) {
        record.state = FileCommitRecoveryState::TargetOccupied;
        AppendDiagnostic(record, L"目标路径已有不同对象，拒绝覆盖");
        return;
    }
    if (HasStableIdentity(expectedOriginal) &&
        !MatchesStableIdentity(expectedOriginal, original)) {
        record.state = FileCommitRecoveryState::IdentityMismatch;
        AppendDiagnostic(record, L"目标路径对象版本与 checkpoint 映射不一致");
        return;
    }
    record.state = FileCommitRecoveryState::Prepared;
    AppendDiagnostic(record, L"checkpoint 与映射身份相符，等待显式恢复");
}

void FinalizeJournalRecord(
    FileCommitRecoveryRecord& record,
    const std::wstring& stage) {
    record.identity = record.originalIdentity;
    record.sourceIdentity = record.originalIdentity;
    const FileIdentityRecord expectedOriginal = record.originalIdentity;
    const FileIdentityRecord original = QueryFileIdentity(record.originalPath, false);
    record.recoveryIdentity = QueryFileIdentity(record.recoveryPath, false);
    if (record.originalPath.empty() || record.recoveryPath.empty()) {
        record.state = FileCommitRecoveryState::Malformed;
        AppendDiagnostic(record, L"journal 缺少 source 或 recovery 路径");
        return;
    }
    const DWORD originalAttributes = GetFileAttributesW(record.originalPath.c_str());
    const DWORD originalError = originalAttributes == INVALID_FILE_ATTRIBUTES
        ? GetLastError() : ERROR_SUCCESS;
    record.originalPathMissing = originalAttributes == INVALID_FILE_ATTRIBUTES &&
        (originalError == ERROR_FILE_NOT_FOUND || originalError == ERROR_PATH_NOT_FOUND);
    record.sourceIdentity = expectedOriginal;
    if (record.legacy) {
        record.state = FileCommitRecoveryState::Legacy;
        AppendDiagnostic(record, L"legacy journal 仅保留诊断，未自动恢复");
        return;
    }
    const bool originalMatches = HasStableIdentity(expectedOriginal) &&
        HasStableIdentity(original) && MatchesStableVersion(expectedOriginal, original);
    const bool recoveryMatches = HasStableIdentity(expectedOriginal) &&
        HasStableIdentity(record.recoveryIdentity) &&
        MatchesStableVersion(expectedOriginal, record.recoveryIdentity);
    // A replace journal keeps the prepared path separate from the recovery
    // path.  Once the staged object has been renamed to source, the prepared
    // pathname is expected to be absent; the source handle itself is the
    // publication fact.  Recycle journals use the recovery path as their
    // prepared/staging path and must not be classified as published here.
    const bool preparedPublished = record.preparedPath != record.recoveryPath &&
        HasStableIdentity(record.preparedIdentity) &&
        HasStableIdentity(original) &&
        MatchesStableVersion(record.preparedIdentity, original);
    if (stage == L"prepared" || stage == L"original_moved" ||
        stage == L"source_moved" || stage == L"callback_pending") {
        if (!HasStableIdentity(record.preparedIdentity) || record.preparedPath.empty()) {
            record.state = FileCommitRecoveryState::IdentityMismatch;
            AppendDiagnostic(record, L"journal 阶段缺少 prepared identity 或路径");
            return;
        }
        const FileIdentityRecord prepared = QueryFileIdentity(record.preparedPath, false);
        if (!HasStableIdentity(prepared)) {
            if (stage == L"prepared" && originalMatches &&
                IsMissingPath(record.preparedPath) && IsMissingPath(record.recoveryPath)) {
                record.state = FileCommitRecoveryState::Prepared;
                AppendDiagnostic(record, L"prepared intent 的原对象仍在原位，尚未移入 recovery");
                return;
            }
            if (!preparedPublished) {
                record.state = FileCommitRecoveryState::SourceMissing;
                AppendDiagnostic(record, L"prepared 对象不存在或身份无法确认");
                return;
            }
        }
        if (HasStableIdentity(prepared) &&
            !SameStableFileObject(record.preparedIdentity, prepared)) {
            record.state = FileCommitRecoveryState::TargetOccupied;
            AppendDiagnostic(record, L"prepared 路径已有不同对象，未自动处理");
            return;
        }
        if (HasStableIdentity(prepared) &&
            !MatchesStableVersion(record.preparedIdentity, prepared)) {
            record.state = FileCommitRecoveryState::IdentityMismatch;
            AppendDiagnostic(record, L"prepared 对象版本与 journal 不一致");
            return;
        }
    }
    if (stage == L"prepared") {
        if (preparedPublished) {
            record.state = FileCommitRecoveryState::Published;
            AppendDiagnostic(record, L"prepared 对象已发布但 journal 仍停留在 prepared，拒绝重复恢复");
        } else if (recoveryMatches && !HasStableIdentity(original)) {
            record.state = FileCommitRecoveryState::OriginalMoved;
            AppendDiagnostic(record, L"prepared journal 已确认原对象移入 recovery，等待显式恢复");
        } else if (HasStableIdentity(original) && !originalMatches) {
            record.state = FileCommitRecoveryState::TargetOccupied;
            AppendDiagnostic(record, L"prepared 阶段原路径已有不同对象");
        } else {
            record.state = FileCommitRecoveryState::Prepared;
            AppendDiagnostic(record, L"prepared journal 等待事务继续");
        }
        return;
    }
    if (stage == L"original_moved" || stage == L"source_moved" ||
        stage == L"callback_pending") {
        if (preparedPublished) {
            record.state = FileCommitRecoveryState::Published;
            AppendDiagnostic(record, L"prepared 对象已发布但 journal 末标记缺失，拒绝重复恢复");
        } else if (HasStableIdentity(original) && !originalMatches) {
            record.state = FileCommitRecoveryState::TargetOccupied;
            AppendDiagnostic(record, L"恢复目标已有不同对象，拒绝覆盖");
        } else if (recoveryMatches) {
            record.state = FileCommitRecoveryState::OriginalMoved;
            AppendDiagnostic(record, L"原对象仍在恢复路径，等待显式处理");
        } else {
            record.state = FileCommitRecoveryState::IdentityMismatch;
            AppendDiagnostic(record, L"journal 路径与原对象身份不相符");
        }
        return;
    }
    if (stage == L"published") {
        if (HasStableIdentity(original) && HasStableIdentity(record.preparedIdentity) &&
            MatchesStableVersion(record.preparedIdentity, original)) {
            record.state = FileCommitRecoveryState::Published;
            AppendDiagnostic(record, L"prepared 对象已发布，等待清理登记");
        } else if (HasStableIdentity(original) && !originalMatches) {
            record.state = FileCommitRecoveryState::TargetOccupied;
            AppendDiagnostic(record, L"published 阶段目标对象身份不符");
        } else {
            record.state = FileCommitRecoveryState::IdentityMismatch;
            AppendDiagnostic(record, L"published 阶段缺少可验证的提交身份");
        }
        return;
    }
    if (stage == L"recycled") {
        record.state = FileCommitRecoveryState::Recycled;
        AppendDiagnostic(record, L"recycle 已标记完成，journal 保留供诊断");
        return;
    }
    if (stage == L"recovered") {
        record.state = FileCommitRecoveryState::Recovered;
        AppendDiagnostic(record, L"暂存对象已恢复，journal 保留供诊断");
        return;
    }
    record.state = FileCommitRecoveryState::Unknown;
    AppendDiagnostic(record, L"未知 journal 阶段，未自动处理");
}

FileCommitRecoveryRecord ParseCheckpointMappingText(
    const std::wstring& path,
    const std::wstring& text,
    const FileIdentityRecord* protectedMappingIdentity = nullptr) {
    FileCommitRecoveryRecord record;
    record.mappingPath = path;
    record.hasMapping = true;
    if (protectedMappingIdentity) record.mappingIdentity = *protectedMappingIdentity;
    std::wstring header;
    const RecoveryFields fields = ParseRecoveryFields(text, header);
    if (header != L"QIEWER_CHECKPOINT_MAP_V2") {
        record.state = FileCommitRecoveryState::Legacy;
        record.legacy = true;
        AppendDiagnostic(record, L"未知或 legacy checkpoint 映射，原文件保留");
        return record;
    }
    record.version = 2u;
    record.originalPath = FieldValue(fields, L"original");
    record.recoveryPath = FieldValue(fields, L"checkpoint");
    record.originalIdentity = ParsePersistedIdentity(fields, L"source");
    record.sourceIdentity = record.originalIdentity;
    record.checkpointIdentity = ParsePersistedIdentity(fields, L"checkpoint");
    record.identity = record.checkpointIdentity;
    FinalizeCheckpointRecord(record);
    return record;
}

FileCommitRecoveryRecord ParseCheckpointMapping(
    const std::wstring& path) {
    DWORD error = ERROR_SUCCESS;
    bool tooLarge = false;
    std::wstring text;
    if (!ReadBoundedText(path, text, error, tooLarge)) {
        FileCommitRecoveryRecord record;
        record.mappingPath = path;
        record.hasMapping = true;
        record.state = tooLarge ? FileCommitRecoveryState::Malformed : FileCommitRecoveryState::Unknown;
        AppendDiagnostic(record, tooLarge ? L"checkpoint 映射超过长度上限，原文件保留" :
            Win32ErrorText(L"无法读取 checkpoint 映射，原文件保留：", error));
        return record;
    }
    return ParseCheckpointMappingText(path, text, nullptr);
}

FileCommitRecoveryRecord ParseJournal(
    const std::wstring& path);

FileCommitRecoveryRecord ParseJournalText(
    const std::wstring& path,
    const std::wstring& text,
    const FileIdentityRecord* protectedJournalIdentity = nullptr) {
    FileCommitRecoveryRecord record;
    record.journalPath = path;
    record.hasJournal = true;
    if (protectedJournalIdentity) record.journalIdentity = *protectedJournalIdentity;
    std::wstring framedText;
    const std::wstring& parsedText = ExtractLatestCompleteJournalFrame(text, framedText)
        ? framedText : text;
    std::wstring header;
    const RecoveryFields fields = ParseRecoveryFields(parsedText, header);
    const bool replace = header == L"QIEWER_REPLACE_V2" || header == L"QIEWER_REPLACE_V1";
    const bool recycle = header == L"QIEWER_RECYCLE_V2" || header == L"QIEWER_RECYCLE_V1";
    if (!replace && !recycle) {
        record.state = FileCommitRecoveryState::Legacy;
        record.legacy = true;
        AppendDiagnostic(record, L"未知或 legacy journal，原文件保留");
        return record;
    }
    record.legacy = header == L"QIEWER_REPLACE_V1" || header == L"QIEWER_RECYCLE_V1";
    const std::wstring version = FieldValue(fields, L"version");
    // A V2 header without an explicit version is still legacy/diagnostic.
    // The recovery API must never infer a writable format from a truncated
    // or partially flushed record.
    record.version = 0u;
    if (!version.empty()) {
        std::uint64_t parsed = 0u;
        if (!ParseUnsigned(version, parsed) || parsed > 255u) {
            record.state = FileCommitRecoveryState::Malformed;
            AppendDiagnostic(record, L"journal version 无效，原文件保留");
            return record;
        }
        record.version = static_cast<std::uint32_t>(parsed);
    }
    record.stage = FieldValue(fields, L"stage");
    record.originalPath = FieldValue(fields, L"source");
    record.recoveryPath = replace ? FieldValue(fields, L"recovery") :
        FieldValue(fields, L"staging");
    record.preparedPath = replace ? FieldValue(fields, L"prepared") :
        FieldValue(fields, L"staging");
    if (record.preparedPath.empty() && replace) record.preparedPath = FieldValue(fields, L"stage");
    record.originalIdentity = ParsePersistedIdentity(fields, L"original", true);
    if (!HasStableIdentity(record.originalIdentity))
        record.originalIdentity = ParsePersistedIdentity(fields, L"source", true);
    record.preparedIdentity = replace
        ? ParsePersistedIdentity(fields, L"prepared")
        : ParsePersistedIdentity(fields, L"staged");
    if (!HasStableIdentity(record.preparedIdentity))
        record.preparedIdentity = ParsePersistedIdentity(fields, L"prepared");
    record.identity = record.originalIdentity;
    record.sourceIdentity = record.originalIdentity;
    if (record.version < 2u || record.stage.empty()) record.legacy = true;
    if (!record.legacy && record.stage.empty()) record.stage = L"unknown";
    FinalizeJournalRecord(record, record.stage);
    return record;
}

FileCommitRecoveryRecord ParseJournal(
    const std::wstring& path) {
    FileCommitRecoveryRecord record;
    record.journalPath = path;
    record.hasJournal = true;
    DWORD error = ERROR_SUCCESS;
    bool tooLarge = false;
    std::wstring text;
    if (!ReadBoundedText(path, text, error, tooLarge, true)) {
        record.state = tooLarge ? FileCommitRecoveryState::Malformed : FileCommitRecoveryState::Unknown;
        AppendDiagnostic(record, tooLarge ? L"journal 超过长度上限，原文件保留" :
            Win32ErrorText(L"无法读取 journal，原文件保留：", error));
        return record;
    }
    record.journalIdentity = QueryFileIdentity(path, false);
    return ParseJournalText(path, text, &record.journalIdentity);
}

void MergeRecoveryRecord(
    std::vector<FileCommitRecoveryRecord>& records,
    FileCommitRecoveryRecord&& incoming) {
    for (auto& existing : records) {
        if (existing.originalPath.empty() || incoming.originalPath.empty() ||
            existing.recoveryPath.empty() || incoming.recoveryPath.empty() ||
            existing.originalPath != incoming.originalPath ||
            existing.recoveryPath != incoming.recoveryPath) continue;
        if (existing.journalPath.empty()) existing.journalPath = incoming.journalPath;
        if (existing.mappingPath.empty()) existing.mappingPath = incoming.mappingPath;
        if (existing.preparedPath.empty()) existing.preparedPath = incoming.preparedPath;
        existing.hasJournal = existing.hasJournal || incoming.hasJournal;
        existing.hasMapping = existing.hasMapping || incoming.hasMapping;
        if (incoming.hasJournal) existing.originalPathMissing = incoming.originalPathMissing;
        if (HasStableIdentity(incoming.journalIdentity)) existing.journalIdentity = incoming.journalIdentity;
        if (HasStableIdentity(incoming.originalIdentity)) existing.originalIdentity = incoming.originalIdentity;
        if (HasStableIdentity(incoming.preparedIdentity)) existing.preparedIdentity = incoming.preparedIdentity;
        if (HasStableIdentity(incoming.checkpointIdentity)) existing.checkpointIdentity = incoming.checkpointIdentity;
        if (HasStableIdentity(incoming.mappingIdentity)) existing.mappingIdentity = incoming.mappingIdentity;
        if (incoming.version != 0u) existing.version = incoming.version;
        if (!incoming.stage.empty()) existing.stage = incoming.stage;
        // A merged record is writable only when every contributing artifact
        // is a recognized non-legacy record.  Do not let a valid-looking map
        // hide a legacy journal that describes the same paths.
        existing.legacy = existing.legacy || incoming.legacy;
        if (existing.state == FileCommitRecoveryState::Unknown ||
            existing.state == FileCommitRecoveryState::Legacy)
            existing.state = incoming.state;
        AppendDiagnostic(existing, incoming.diagnostic);
        return;
    }
    records.push_back(std::move(incoming));
}

bool IsRecoveryArtifact(const std::wstring& leaf) noexcept {
    return EndsWithInsensitive(leaf, L".journal") || EndsWithInsensitive(leaf, L".map");
}

void AddScanDiagnostic(
    std::vector<FileCommitRecoveryRecord>& records,
    const std::wstring& path,
    const std::wstring& diagnostic) {
    FileCommitRecoveryRecord record;
    record.journalPath = path;
    record.state = FileCommitRecoveryState::Malformed;
    record.diagnostic = diagnostic;
    records.push_back(std::move(record));
}

void ScanRecoveryDirectory(
    const std::wstring& directory,
    bool includeUndoChild,
    std::vector<FileCommitRecoveryRecord>& records,
    std::size_t& entryCount) {
    if (directory.empty() || directory.size() > kMaxRecoveryPathChars) {
        AddScanDiagnostic(records, directory, L"recovery 扫描路径超过长度上限");
        return;
    }
    const DWORD attributes = GetFileAttributesW(directory.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        // The optional fallback Undo directory does not exist until a first
        // checkpoint is created. There is no recovery artifact to announce in
        // an absent directory. Preserve diagnostics for access/I/O failures.
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            AddScanDiagnostic(records, directory, Win32ErrorText(L"recovery 目录无法读取：", error));
        return;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
        AddScanDiagnostic(records, directory, L"recovery 目录不存在或是 reparse point，未递归");
        return;
    }
    // Bound recovery candidates, not unrelated photos in the entered folder.
    // Filter enumeration also prevents thousands of ordinary files from hiding
    // a real recovery record beyond the old directory-entry cutoff.
    const auto enumerate = [&](const wchar_t* wildcard) {
        const auto pattern = (std::filesystem::path(directory) / wildcard).wstring();
        WIN32_FIND_DATAW data{};
        const HANDLE find = FindFirstFileW(pattern.c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
                AddScanDiagnostic(records, directory, Win32ErrorText(L"recovery 目录枚举失败：", error));
            return true;
        }
        struct FindGuard {
            HANDLE handle;
            ~FindGuard() { FindClose(handle); }
        } findGuard{find};
        for (;;) {
            const std::wstring leaf = data.cFileName;
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0u && IsRecoveryArtifact(leaf)) {
                if (entryCount >= kMaxRecoveryEntries) {
                    AddScanDiagnostic(records, directory, L"recovery 目录条目超过上限，剩余条目保留");
                    return false;
                }
                ++entryCount;
                const std::wstring child = (std::filesystem::path(directory) / leaf).wstring();
                if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
                    // Preserve the existing no-follow rule for artifacts too.
                } else if (child.size() > kMaxRecoveryPathChars) {
                    AddScanDiagnostic(records, child, L"recovery 文件路径超过长度上限，原文件保留");
                } else if (EndsWithInsensitive(leaf, L".map")) {
                    MergeRecoveryRecord(records, ParseCheckpointMapping(child));
                } else {
                    MergeRecoveryRecord(records, ParseJournal(child));
                }
            }
            if (!FindNextFileW(find, &data)) {
                const DWORD error = GetLastError();
                if (error != ERROR_NO_MORE_FILES)
                    AddScanDiagnostic(records, directory, Win32ErrorText(L"recovery 目录枚举失败：", error));
                return true;
            }
        }
    };
    if (!enumerate(L"*.journal") || !enumerate(L"*.map")) return;
    if (includeUndoChild)
        ScanRecoveryDirectory((std::filesystem::path(directory) / L".qiewer_undo").wstring(),
            false, records, entryCount);
}

bool ProtectJournalRecovery(
    const FileCommitRecoveryRecord& record,
    const FileIdentityRecord& expectedRecovery,
    ScopedFileHandle& journal,
    FileCommitPublishResult& result) {
    const bool recoverableStage = record.stage == L"prepared" ||
        record.stage == L"original_moved" ||
        record.stage == L"source_moved" || record.stage == L"callback_pending";
    if (!record.hasJournal || record.journalPath.empty() ||
        record.originalPath.empty() || record.recoveryPath.empty() ||
        record.legacy || record.version < 2u || !recoverableStage ||
        !HasStableIdentity(expectedRecovery) ||
        !HasStableIdentity(record.recoveryIdentity) ||
        !MatchesStableIdentity(record.recoveryIdentity, expectedRecovery) ||
        record.state != FileCommitRecoveryState::OriginalMoved ||
        record.state == FileCommitRecoveryState::TargetOccupied ||
        record.state == FileCommitRecoveryState::Malformed ||
        record.state == FileCommitRecoveryState::Legacy) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"恢复记录缺少可验证的 V2 journal 或处于拒绝恢复状态。";
        return false;
    }
    if (!HasStableIdentity(record.journalIdentity)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"journal 身份无法确认，未执行恢复。";
        return false;
    }

    // Keep the exact journal object open with write/delete sharing denied.
    // Every parsed byte and the eventual cleanup decision must refer to this
    // same object; reopening by path after discovery would accept a replaced
    // journal or mapping.
    journal.reset(CreateFileW(
        record.journalPath.c_str(), GENERIC_READ | FILE_READ_ATTRIBUTES | DELETE,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (journal.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.error = Win32ErrorText(L"无法保护恢复 journal，未执行恢复：", result.errorCode);
        return false;
    }
    const FileIdentityRecord currentJournal = QueryFileHandleIdentity(journal.value);
    if (!MatchesStableIdentity(record.journalIdentity, currentJournal)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"恢复 journal 身份已变化，未执行恢复。";
        return false;
    }

    DWORD journalReadError = ERROR_SUCCESS;
    bool journalTooLarge = false;
    std::wstring journalText;
    if (!ReadBoundedTextFromHandle(
            journal.value, journalText, journalReadError, journalTooLarge, true)) {
        result.errorCode = journalReadError;
        result.error = journalTooLarge
            ? L"恢复 journal 超过长度上限，未执行恢复。"
            : Win32ErrorText(L"无法读取恢复 journal，未执行恢复：", journalReadError);
        return false;
    }
    const FileCommitRecoveryRecord parsed = ParseJournalText(
        record.journalPath, journalText, &currentJournal);
    if (parsed.legacy || parsed.version < 2u ||
        parsed.stage != record.stage ||
        parsed.originalPath != record.originalPath ||
        parsed.recoveryPath != record.recoveryPath ||
        !HasStableIdentity(parsed.originalIdentity) ||
        !HasStableIdentity(parsed.preparedIdentity) ||
        !HasStableIdentity(parsed.recoveryIdentity) ||
        !MatchesStableVersion(parsed.originalIdentity, record.originalIdentity) ||
        !MatchesStableIdentity(parsed.journalIdentity, record.journalIdentity) ||
        !MatchesStableVersion(parsed.originalIdentity, parsed.recoveryIdentity) ||
        parsed.state != FileCommitRecoveryState::OriginalMoved) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"恢复 journal 内容、阶段或对象版本无法与发现记录相符，未执行恢复。";
        return false;
    }
    const FileIdentityRecord currentRecovery = QueryFileIdentity(record.recoveryPath, false);
    if (!MatchesStableIdentity(expectedRecovery, currentRecovery) ||
        !MatchesStableVersion(parsed.originalIdentity, currentRecovery)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"恢复对象身份或版本已变化，未执行恢复。";
        return false;
    }

    return true;
}

FileCommitPublishResult RestoreJournalRecovery(
    const FileCommitRecoveryRecord& record,
    const FileIdentityRecord& expectedRecovery) {
    FileCommitPublishResult result;
    result.recoveryPath = record.recoveryPath;
    ScopedFileHandle journal;
    if (!ProtectJournalRecovery(record, expectedRecovery, journal, result)) return result;

    const DWORD targetAttributes = GetFileAttributesW(record.originalPath.c_str());
    if (targetAttributes != INVALID_FILE_ATTRIBUTES) {
        result.errorCode = ERROR_FILE_EXISTS;
        result.error = L"恢复目标已有占位对象，拒绝覆盖。";
        return result;
    }
    const DWORD targetError = GetLastError();
    if (targetError != ERROR_FILE_NOT_FOUND && targetError != ERROR_PATH_NOT_FOUND) {
        result.errorCode = targetError;
        result.error = Win32ErrorText(L"恢复目标状态无法确认，未执行恢复：", targetError);
        return result;
    }

    result = FileCommitTransaction::RestoreCheckpointNew(
        record.recoveryPath, record.originalPath, expectedRecovery);
    result.recoveryPath = record.recoveryPath;
    if (!result.committed) return result;

    // Publishing the copy does not consume the recovery object.  Only the
    // exact journal object that authorized this recovery is cleaned up.
    if (!DeleteHandleObject(journal.value, record.journalIdentity)) {
        result.error = L"恢复副本已发布，但自身 journal 清理失败，journal 已保留。";
    }
    return result;
}

} // namespace

FileCommitBackupResult FileCommitTransaction::CreateUndoCheckpoint(
    const std::wstring& source,
    const std::wstring& fallbackUndoRoot,
    const FileIdentityRecord* expectedIdentity,
    const std::function<bool()>& shouldCancel) {
    FileCommitBackupResult result;
    bool fallbackAttempt = false;
    const auto fail = [&](const wchar_t* stage, DWORD code, std::wstring error) {
        result.stage = stage;
        result.errorCode = code == ERROR_SUCCESS ? ERROR_INVALID_DATA : code;
        result.error = std::move(error);
        result.attempts.push_back({fallbackAttempt, result.stage, result.errorCode, result.error});
    };
    if (source.empty()) {
        fail(L"source-path", ERROR_INVALID_PARAMETER, L"源文件路径无效，未建立撤销备份。");
        return result;
    }
    if (CancellationRequested(shouldCancel)) {
        fail(L"cancel", ERROR_CANCELLED, L"撤销备份已取消。");
        return result;
    }

    // Deny write and delete sharing for the lifetime of the physical copy.
    // Any already-open writer makes this open fail rather than producing a
    // mutable or torn Undo checkpoint. The read lease also pins the pathname.
    ScopedFileHandle sourceHandle(CreateFileW(
        source.c_str(), GENERIC_READ | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr));
    if (sourceHandle.value == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        fail(L"source-open", error, Win32ErrorText(
            L"无法独占读取源文件（可能正在被其他程序编辑），未建立撤销备份。Windows 错误代码：",
            error));
        return result;
    }
    if (!IsRegularFileHandle(sourceHandle.value)) {
        const DWORD error = GetLastError();
        fail(L"source-type", error, L"撤销备份源不是普通文件或是 reparse 对象，未建立撤销备份。");
        return result;
    }
    const FileIdentityRecord identity = QueryFileHandleIdentity(sourceHandle.value);
    if (!identity.valid || !identity.hasStableFileId ||
        (expectedIdentity && expectedIdentity->valid &&
         !SameFileIdentity(*expectedIdentity, identity))) {
        fail(L"source-identity", ERROR_INVALID_DATA, L"无法确认未变化的源文件身份，未建立撤销备份。");
        return result;
    }

    bool cancellationRequested = false;
    const auto tryIndependentCopy = [&](const std::filesystem::path& directory) {
        // Keep space available for unrelated user/system writes. This is only
        // a preflight reserve, not a substitute for handling ERROR_DISK_FULL.
        constexpr std::uint64_t kFreeSpaceReserve = 128ull * 1024ull * 1024ull;
        ULARGE_INTEGER freeBytes{};
        if (!GetDiskFreeSpaceExW(directory.c_str(), &freeBytes, nullptr, nullptr)) {
            const DWORD error = GetLastError();
            fail(L"space-query", error, Win32ErrorText(L"无法查询撤销目录可用空间：", error));
            return false;
        }
        if (identity.fileSize > (std::numeric_limits<std::uint64_t>::max)() - kFreeSpaceReserve ||
            freeBytes.QuadPart < identity.fileSize + kFreeSpaceReserve) {
            fail(L"space-reserve", ERROR_DISK_FULL, L"磁盘可用空间不足以安全创建独立撤销副本（需为其他写入预留空间）。");
            return false;
        }
        const std::wstring ready = (directory / UniqueBackupLeaf()).wstring();
        // Reuse the protected source handle held by CreateUndoCheckpoint.  The
        // copy must not reopen `source` by pathname after this identity check.
        std::wstring copyStage;
        const FileCommitPublishResult published = CopyHandleToNewSibling(
            sourceHandle.value, identity, ready, shouldCancel, &copyStage);
        if (!published.committed) {
            cancellationRequested = published.errorCode == ERROR_CANCELLED;
            fail(copyStage.c_str(), published.errorCode, published.error.empty()
                ? L"无法创建独立撤销副本。" : published.error);
            return false;
        }
        const FileIdentityRecord sourceAfter = QueryFileHandleIdentity(sourceHandle.value);
        const FileIdentityRecord pathAfter = QueryFileIdentity(source);
        const FileIdentityRecord& copyIdentity = published.committedIdentity;
        const bool valid = copyIdentity.valid && copyIdentity.hasStableFileId &&
            copyIdentity.fileSize == identity.fileSize &&
            !SameStableFileObject(copyIdentity, identity) &&
            SameFileIdentity(identity, sourceAfter) &&
            SameFileIdentity(identity, pathAfter);
        if (!valid) {
            // Only delete the actual checkpoint we just created, never a
            // third-party object that may occupy its pathname.
            DeleteOwnedFile(ready, copyIdentity);
            fail(L"checkpoint-identity", ERROR_INVALID_DATA, L"复制期间源文件或撤销副本身份无法验证，未建立撤销备份。");
            return false;
        }
        const std::wstring mappingPath = ready + L".map";
        std::wstring mapping = L"QIEWER_CHECKPOINT_MAP_V2\r\nversion=2\r\noriginal=" +
            source + L"\r\ncheckpoint=" + ready + L"\r\n";
        AppendPersistedIdentity(mapping, L"source", sourceAfter);
        AppendPersistedIdentity(mapping, L"checkpoint", copyIdentity);
        FileIdentityRecord mappingIdentity;
        DWORD mappingError = ERROR_SUCCESS;
        if (!CreateFlushedTextFile(
                mappingPath, mapping, mappingIdentity, mappingError, sourceHandle.value)) {
            // The mapping is part of the durable checkpoint contract.  Keep
            // both objects for read-only discovery when its write/flush is
            // uncertain; a caller must not treat this failed result as an
            // owned, restorable checkpoint or delete either path by name.
            result.backupPath = ready;
            result.mappingPath = mappingPath;
            result.sourceIdentity = sourceAfter;
            result.checkpointIdentity = copyIdentity;
            result.mappingIdentity = mappingIdentity;
            fail(L"mapping", mappingError, Win32ErrorText(
                L"撤销备份映射未能持久化，checkpoint 与映射已保留供只读发现：", mappingError));
            return false;
        }
        result.backupPath = ready;
        result.mappingPath = mappingPath;
        result.sourceIdentity = sourceAfter;
        result.checkpointIdentity = copyIdentity;
        result.mappingIdentity = mappingIdentity;
        result.stage.clear();
        result.errorCode = ERROR_SUCCESS;
        result.error.clear();
        return true;
    };

    const std::filesystem::path sourceFolder = std::filesystem::path(source).parent_path();
    const std::filesystem::path siblingRoot = sourceFolder / L".qiewer_undo";
    std::error_code directoryError;
    const bool createdSiblingRoot = std::filesystem::create_directory(siblingRoot, directoryError);
    if (directoryError) {
        fail(L"sibling-directory", static_cast<DWORD>(directoryError.value()), L"无法创建源目录内的撤销目录。");
    }
    directoryError.clear();
    if (std::filesystem::is_directory(siblingRoot, directoryError) && !directoryError) {
        if (createdSiblingRoot) {
            const DWORD attributes = GetFileAttributesW(siblingRoot.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN) == 0u) {
                SetFileAttributesW(siblingRoot.c_str(), attributes | FILE_ATTRIBUTE_HIDDEN);
            }
        }
        if (tryIndependentCopy(siblingRoot)) return result;
        if (createdSiblingRoot) {
            // Failed/cancelled preparation may leave only the directory we
            // created. Remove it only if empty; retained evidence wins.
            std::error_code emptyError;
            std::filesystem::remove(siblingRoot, emptyError);
        }
        // A failed durable mapping already owns recovery evidence. Do not
        // overwrite its receipt with another attempt or report fallback success.
        if (cancellationRequested || !result.backupPath.empty()) return result;
    } else if (result.error.empty()) {
        fail(L"sibling-directory", directoryError ? static_cast<DWORD>(directoryError.value()) : ERROR_DIRECTORY,
            L"源目录内的撤销路径不是可用目录。");
    }

    // A fallback root may be on another volume. Its backup is still a real
    // copy, never a hard link. The exclusive source lease remains held.
    if (!fallbackUndoRoot.empty()) {
        fallbackAttempt = true;
        const std::filesystem::path fallbackRoot(fallbackUndoRoot);
        std::error_code fallbackError;
        std::filesystem::create_directories(fallbackRoot, fallbackError);
        if (fallbackError) fail(L"fallback-directory", static_cast<DWORD>(fallbackError.value()), L"无法创建备用撤销目录。");
        if (!fallbackError && tryIndependentCopy(fallbackRoot)) return result;
        if (cancellationRequested) return result;
    }
    if (result.error.empty()) result.error = L"无法为当前文件建立独立撤销备份。";
    return result;
}

static bool DeleteUndoCheckpointImpl(
    const std::wstring& backup,
    const FileIdentityRecord& expectedCheckpoint,
    bool requireMapping) noexcept {
    try {
        if (backup.empty() || !HasStableIdentity(expectedCheckpoint)) return false;
        // Protect and validate the private mapping before consuming the
        // checkpoint.  A foreign file placed at the derived .map name must
        // never become deletion authority merely because the checkpoint path
        // itself still matches.
        const std::wstring mappingPath = backup + L".map";
        ScopedFileHandle mapping(CreateFileW(
            mappingPath.c_str(), GENERIC_READ | FILE_READ_ATTRIBUTES | DELETE,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_HIDDEN, nullptr));
        if (mapping.value != INVALID_HANDLE_VALUE) {
            const FileIdentityRecord mappingIdentity = QueryFileHandleIdentity(mapping.value);
            if (!HasStableIdentity(mappingIdentity)) return false;
            DWORD readError = ERROR_SUCCESS;
            bool tooLarge = false;
            std::wstring mappingText;
            if (!ReadBoundedTextFromHandle(
                    mapping.value, mappingText, readError, tooLarge)) return false;
            const FileCommitRecoveryRecord mapped = ParseCheckpointMappingText(
                mappingPath, mappingText, &mappingIdentity);
            if (mapped.legacy || mapped.state == FileCommitRecoveryState::Malformed ||
                mapped.recoveryPath != backup ||
                !HasStableIdentity(mapped.checkpointIdentity) ||
                !MatchesStableIdentity(mapped.checkpointIdentity, expectedCheckpoint)) {
                return false;
            }
            if (!FileCommitTransaction::DeleteOwnedFile(backup, expectedCheckpoint)) return false;
            if (!DeleteHandleObject(mapping.value, mappingIdentity)) return false;
            mapping.reset(); // Complete delete-pending before removing the empty directory.
        } else {
            if (requireMapping) return false;
            const DWORD mappingError = GetLastError();
            if (mappingError != ERROR_FILE_NOT_FOUND && mappingError != ERROR_PATH_NOT_FOUND)
                return false;
            if (!FileCommitTransaction::DeleteOwnedFile(backup, expectedCheckpoint)) return false;
        }
        const std::filesystem::path parent = std::filesystem::path(backup).parent_path();
        if (_wcsicmp(parent.filename().c_str(), L".qiewer_undo") == 0) {
            std::error_code error;
            std::filesystem::remove(parent, error);
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool FileCommitTransaction::DeleteUndoCheckpoint(
    const std::wstring& backup,
    const FileIdentityRecord& expectedCheckpoint) noexcept {
    return DeleteUndoCheckpointImpl(backup, expectedCheckpoint, false);
}

bool FileCommitTransaction::RetireCommittedUndoCheckpoint(
    const std::wstring& backup,
    const FileIdentityRecord& expectedCheckpoint,
    const std::wstring& committedPath,
    const FileIdentityRecord& expectedCommitted) noexcept {
    try {
        return RetireCommittedUndoCheckpoint(backup, expectedCheckpoint,
            std::vector<std::pair<std::wstring, FileIdentityRecord>>{{committedPath, expectedCommitted}});
    } catch (...) { return false; }
}

bool FileCommitTransaction::RetireCommittedUndoCheckpoint(
    const std::wstring& backup,
    const FileIdentityRecord& expectedCheckpoint,
    const std::vector<std::pair<std::wstring, FileIdentityRecord>>& committedOutputs) noexcept {
    if (committedOutputs.empty()) return false;
    try {
        struct ProtectedOutputs {
            std::vector<HANDLE> handles;
            ~ProtectedOutputs() { for (HANDLE file : handles) CloseHandle(file); }
        } outputs;
        outputs.handles.reserve(committedOutputs.size());
        for (const auto& expected : committedOutputs) {
            if (expected.first.empty() || !HasStableIdentity(expected.second)) return false;
            HANDLE file = CreateFileW(expected.first.c_str(), GENERIC_READ | FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;
            outputs.handles.push_back(file);
            if (!IsRegularFileHandle(file) ||
                !SameFileIdentity(expected.second, QueryFileHandleIdentity(file))) return false;
        }
        return DeleteUndoCheckpointImpl(backup, expectedCheckpoint, true);
    } catch (...) { return false; }
}

bool FileCommitTransaction::DeleteOwnedFile(
    const std::wstring& path,
    const FileIdentityRecord& expectedIdentity) noexcept {
    if (path.empty() || !expectedIdentity.valid || !expectedIdentity.hasStableFileId) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return false;
    }
    ScopedFileHandle file(OpenExclusiveDeleteHandle(path));
    if (file.value == INVALID_HANDLE_VALUE) return false;
    return DeleteHandleObject(file.value, expectedIdentity);
}

FileCommitPublishResult FileCommitTransaction::RestoreCheckpointNew(
    const std::wstring& checkpoint,
    const std::wstring& destination,
    const FileIdentityRecord& expectedCheckpoint) {
    FileCommitPublishResult result;
    if (checkpoint.empty() || destination.empty() ||
        !HasStableIdentity(expectedCheckpoint)) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"撤销备份、身份或目标路径无效。";
        return result;
    }
    // This handle is the source of every ReadFile. Never reopen checkpoint
    // by pathname for the data copy (rename/alias races).
    ScopedFileHandle source(CreateFileW(
        checkpoint.c_str(), GENERIC_READ | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr));
    if (source.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.error = Win32ErrorText(L"无法保护撤销备份。Windows 错误代码：", result.errorCode);
        return result;
    }
    if (!IsRegularFileHandle(source.value)) {
        result.errorCode = ERROR_NOT_SUPPORTED;
        result.error = L"撤销备份不是普通文件或是 reparse 对象，拒绝恢复。";
        return result;
    }
    const FileIdentityRecord before = QueryFileHandleIdentity(source.value);
    if (!before.valid || !before.hasStableFileId) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"撤销备份缺少稳定文件身份。";
        return result;
    }
    if (!MatchesStableIdentity(expectedCheckpoint, before)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"撤销备份对象身份或内容版本已变化，拒绝恢复。";
        return result;
    }
    return CopyHandleToNewSibling(source.value, before, destination);
}

std::vector<FileCommitRecoveryRecord> FileCommitTransaction::DiscoverRecovery(
    const std::wstring& directory) {
    std::vector<FileCommitRecoveryRecord> records;
    try {
        std::size_t entryCount = 0u;
        ScanRecoveryDirectory(directory, true, records, entryCount);
    } catch (...) {
        AddScanDiagnostic(records, directory, L"recovery 发现过程发生异常，未知文件保留");
    }
    return records;
}

FileCommitPublishResult FileCommitTransaction::RestoreRecoveredCheckpoint(
    const FileCommitRecoveryRecord& record,
    const FileIdentityRecord& expectedCheckpoint) {
    if (!record.hasMapping && record.hasJournal) {
        return RestoreJournalRecovery(record, expectedCheckpoint);
    }
    FileCommitPublishResult result;
    result.recoveryPath = record.recoveryPath;
    if (!record.hasMapping || record.mappingPath.empty() ||
        record.mappingPath != record.recoveryPath + L".map" ||
        record.originalPath.empty() || record.recoveryPath.empty() ||
        !HasStableIdentity(expectedCheckpoint) || record.legacy ||
        record.state == FileCommitRecoveryState::TargetOccupied ||
        record.state == FileCommitRecoveryState::Malformed ||
        record.state == FileCommitRecoveryState::Legacy) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"恢复记录缺少可验证的 checkpoint 映射或处于拒绝恢复状态。";
        return result;
    }
    if (HasStableIdentity(record.checkpointIdentity) &&
        !MatchesStableIdentity(record.checkpointIdentity, expectedCheckpoint)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"调用方提供的 checkpoint 身份与发现记录不一致。";
        return result;
    }

    // Hold the mapping object with write/delete sharing denied.  Every byte
    // parsed below and the later cleanup decision then refer to this same
    // object; a second pathname open could otherwise accept an attacker or a
    // concurrent writer's replacement between validation and publication.
    ScopedFileHandle mapping(CreateFileW(
        record.mappingPath.c_str(), GENERIC_READ | FILE_READ_ATTRIBUTES | DELETE,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_HIDDEN, nullptr));
    if (mapping.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.error = Win32ErrorText(L"无法保护 checkpoint 映射，未执行恢复：", result.errorCode);
        return result;
    }
    const FileIdentityRecord currentMapping = QueryFileHandleIdentity(mapping.value);
    if (!HasStableIdentity(record.mappingIdentity) ||
        !MatchesStableIdentity(record.mappingIdentity, currentMapping)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"checkpoint 映射身份已变化，未执行恢复。";
        return result;
    }
    DWORD mappingReadError = ERROR_SUCCESS;
    bool mappingTooLarge = false;
    std::wstring mappingText;
    if (!ReadBoundedTextFromHandle(
            mapping.value, mappingText, mappingReadError, mappingTooLarge)) {
        result.errorCode = mappingReadError;
        result.error = mappingTooLarge
            ? L"checkpoint 映射超过长度上限，未执行恢复。"
            : Win32ErrorText(L"无法读取 checkpoint 映射，未执行恢复：", mappingReadError);
        return result;
    }
    const FileCommitRecoveryRecord mapped = ParseCheckpointMappingText(
        record.mappingPath, mappingText, &currentMapping);
    if (mapped.state == FileCommitRecoveryState::Malformed || mapped.legacy ||
        mapped.originalPath != record.originalPath ||
        mapped.recoveryPath != record.recoveryPath ||
        !HasStableIdentity(mapped.sourceIdentity) ||
        !HasStableIdentity(mapped.checkpointIdentity) ||
        !MatchesStableIdentity(mapped.checkpointIdentity, expectedCheckpoint)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"checkpoint 映射内容与期望身份或路径不一致，未执行恢复。";
        return result;
    }

    ScopedFileHandle journal;
    if (record.hasJournal) {
        if (!MatchesStableVersion(mapped.sourceIdentity, record.originalIdentity) ||
            !ProtectJournalRecovery(record, expectedCheckpoint, journal, result)) {
            if (result.error.empty()) {
                result.errorCode = ERROR_INVALID_DATA;
                result.error = L"checkpoint 映射与 journal 的原对象版本不一致，未执行恢复。";
            }
            return result;
        }
    }

    const DWORD targetAttributes = GetFileAttributesW(record.originalPath.c_str());
    if (targetAttributes != INVALID_FILE_ATTRIBUTES) {
        result.errorCode = ERROR_FILE_EXISTS;
        result.error = L"恢复目标已有占位对象，拒绝覆盖。";
        return result;
    }
    const DWORD targetError = GetLastError();
    if (targetError != ERROR_FILE_NOT_FOUND && targetError != ERROR_PATH_NOT_FOUND) {
        result.errorCode = targetError;
        result.error = Win32ErrorText(L"恢复目标状态无法确认，未执行恢复：", targetError);
        return result;
    }

    result = RestoreCheckpointNew(
        record.recoveryPath, record.originalPath, expectedCheckpoint);
    result.recoveryPath = record.recoveryPath;
    if (!result.committed) return result;

    // Publication succeeded while the validated mapping handle remained
    // protected.  Delete only that original object through the same handle;
    // the checkpoint itself is deliberately retained for a later explicit
    // identity-bound cleanup.
    if (record.hasJournal && !DeleteHandleObject(journal.value, record.journalIdentity))
        result.error = L"恢复已发布，但自身 journal 清理失败，journal 已保留。";
    if (!DeleteHandleObject(mapping.value, record.mappingIdentity)) {
        if (!result.error.empty()) result.error += L"；";
        result.error += L"恢复已发布，但自身 checkpoint 映射清理失败，映射已保留。";
    }
    return result;
}

FileCommitPublishResult FileCommitTransaction::ReplaceSource(
    const std::wstring& source,
    const std::wstring& stagedPath,
    const FileIdentityRecord* expectedIdentity,
    bool preserveTimes,
    const FileIdentityRecord* expectedStaged) {
    FileCommitPublishResult result;
    if (!stagedPath.empty()) RetainStagePathNoThrow(result, stagedPath);
    if (source.empty() || stagedPath.empty() || !expectedIdentity ||
        !expectedIdentity->valid || !expectedIdentity->hasStableFileId) {
        result.stage = L"source-identity";
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"原位保存缺少源文件稳定版本身份，未覆盖任何文件。";
        return result;
    }

    // Both open handles reject external write/delete sharing while the
    // transaction moves the exact objects, not pathnames checked earlier.
    ScopedFileHandle original(OpenExclusiveDeleteHandle(source, GENERIC_READ));
    if (original.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.stage = L"source-open";
        result.error = Win32ErrorText(L"无法锁定原始文件对象：", result.errorCode);
        return result;
    }
    const FileIdentityRecord before = QueryFileHandleIdentity(original.value);
    if (!SameStableFileObject(*expectedIdentity, before) ||
        !SameFileIdentity(*expectedIdentity, before)) {
        result.stage = L"source-version";
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"源文件的实际对象或版本已变更，拒绝覆盖。";
        return result;
    }

    ScopedFileHandle stage(CreateFileW(
        stagedPath.c_str(),
        GENERIC_READ | GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | READ_CONTROL | WRITE_DAC,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (stage.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.stage = L"stage-open";
        result.error = Win32ErrorText(L"无法保护暂存对象：", result.errorCode);
        return result;
    }
    FileIdentityRecord prepared = QueryFileHandleIdentity(stage.value);
    if (!prepared.valid || !prepared.hasStableFileId ||
        SameStableFileObject(before, prepared) ||
        (expectedStaged && (!expectedStaged->valid || !expectedStaged->hasStableFileId ||
            !SameFileIdentity(*expectedStaged, prepared)))) {
        result.stage = L"stage-identity";
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"暂存对象身份不可用或与原文件共享对象，拒绝覆盖。";
        return result;
    }

    DWORD metadataError = ERROR_SUCCESS;
    const wchar_t* metadataDetail = nullptr;
    ScopedFileHandle originalZone, stagedZone;
    const auto metadataStep = [&](const wchar_t* name, const auto& operation) {
        result.stage = name;
        return operation();
    };
    const bool metadataReady =
        metadataStep(L"source-streams", [&] {
            return PinZoneIdentifier(original.value, originalZone, GENERIC_READ, metadataError);
        }) &&
        metadataStep(L"stage-metadata", [&] {
            if (!ValidateReplaceMetadataShape(original.value, stage.value, metadataError, &metadataDetail))
                return false;
            if (SameOwnerAndDacl(original.value, stage.value, metadataError, nullptr, &metadataDetail))
                return true;
            if (!expectedStaged || metadataError != ERROR_INVALID_DATA) return false;
            return PrepareOwnedReplacementDacl(original.value, stage.value, metadataError, &metadataDetail);
        }) &&
        metadataStep(L"metadata-preserve", [&] {
            return PreserveReplacementMetadata(original.value, stage.value, preserveTimes, metadataError);
        }) &&
        metadataStep(L"zone-copy", [&] {
            return PreserveZoneIdentifier(original.value, stage.value, metadataError);
        }) &&
        metadataStep(L"zone-pin", [&] {
            return PinZoneIdentifier(stage.value, stagedZone, GENERIC_READ | GENERIC_WRITE, metadataError);
        }) &&
        metadataStep(L"zone-flush", [&] {
            if (stagedZone.value == INVALID_HANDLE_VALUE || FlushFileBuffers(stagedZone.value)) return true;
            metadataError = GetLastError();
            if (metadataError == ERROR_SUCCESS) metadataError = ERROR_WRITE_FAULT;
            return false;
        }) &&
        metadataStep(L"metadata-verify", [&] {
            return ValidateReplaceMetadata(original.value, stage.value, metadataError);
        });
    const DWORD capturedMetadataError = metadataError;
    const auto metadataStage = QueryFileHandleIdentity(stage.value);
    if (SameStableFileObject(prepared, metadataStage)) result.retainedStagedIdentity = metadataStage;
    if (!metadataReady) {
        result.errorCode = capturedMetadataError == ERROR_SUCCESS ? ERROR_INVALID_DATA : capturedMetadataError;
        result.error = L"原文件与暂存对象的只读、硬链接、附加数据流或所有者/DACL 元数据不满足安全替换条件（阶段：" +
            result.stage + L"，错误代码：" + std::to_wstring(result.errorCode) + L"）。";
        if (metadataDetail) result.error += std::wstring(L"\n具体原因：") + metadataDetail + L"。";
        return result;
    }

    const auto preparedAfterMetadata = QueryFileHandleIdentity(stage.value);
    if (!SameStableFileObject(prepared, preparedAfterMetadata) ||
        prepared.fileSize != preparedAfterMetadata.fileSize) {
        result.stage = L"stage-after-metadata";
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"保留来源信息后的暂存对象身份或大小发生变化。";
        return result;
    }
    prepared = preparedAfterMetadata;

    if (!MatchesStableIdentity(before, QueryFileHandleIdentity(original.value))) {
        result.stage = L"source-after-metadata";
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"元数据准备期间源文件版本发生变化，未覆盖原文件。";
        return result;
    }

    // Persist recovery intent BEFORE moving the original. A crash between
    // these two handle renames leaves the original object in the recorded
    // recovery path. Do not infer success from the destination pathname.
    static std::atomic<std::uint64_t> transactionSequence{0u};
    const std::filesystem::path parent = std::filesystem::path(source).parent_path();
    std::wstring recoveryPath, journalPath;
    ScopedFileHandle journal;
    for (unsigned attempt = 0u; attempt < 64u; ++attempt) {
        const std::wstring token = std::to_wstring(GetCurrentProcessId()) + L"_" +
            std::to_wstring(GetTickCount64()) + L"_" +
            std::to_wstring(transactionSequence.fetch_add(1u, std::memory_order_relaxed));
        recoveryPath = (parent / (L".qiewer_replace_" + token + L".recovery")).wstring();
        journalPath = (parent / (L".qiewer_replace_" + token + L".journal")).wstring();
        journal.reset(CreateFileW(journalPath.c_str(), GENERIC_WRITE | DELETE,
            FILE_SHARE_READ, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr));
        if (journal.value != INVALID_HANDLE_VALUE) break;
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) {
            result.stage = L"journal-create";
            result.errorCode = error;
            result.error = Win32ErrorText(L"无法建立恢复责任记录：", error);
            return result;
        }
    }
    if (journal.value == INVALID_HANDLE_VALUE) {
        result.stage = L"journal-create";
        result.errorCode = ERROR_ALREADY_EXISTS;
        result.error = L"无法取得唯一恢复事务记录名。";
        return result;
    }
    const auto disposition = [](HANDLE object) {
        FILE_DISPOSITION_INFO info{};
        info.DeleteFile = TRUE;
        return SetFileInformationByHandle(object, FileDispositionInfo,
            &info, sizeof(info)) != FALSE;
    };
    const auto clearJournal = [&]() { return disposition(journal.value); };
    const auto journalText = [&](const wchar_t* stage,
        const FileIdentityRecord* committed) {
        std::wstring text = L"QIEWER_REPLACE_V2\r\nversion=2\r\nstage=" +
            std::wstring(stage ? stage : L"unknown") + L"\r\nsource=" + source +
            L"\r\nrecovery=" + recoveryPath + L"\r\nprepared=" + stagedPath + L"\r\n";
        AppendPersistedIdentity(text, L"original", before);
        AppendPersistedIdentity(text, L"prepared", prepared);
        if (committed) AppendPersistedIdentity(text, L"committed", *committed);
        return text;
    };
    DWORD journalError = ERROR_SUCCESS;
    if (!AppendFlushedJournalFrame(
            journal.value, journalText(L"prepared", nullptr), journalError)) {
        result.stage = L"journal-prepared";
        result.errorCode = journalError == ERROR_SUCCESS ? ERROR_WRITE_FAULT : journalError;
        result.error = L"持久恢复记录写入失败，未移动或覆盖原文件。";
        clearJournal();
        return result;
    }
    bool journalUpdateFailed = false;

    DWORD renameError = ERROR_SUCCESS;
    if (!RenameFileHandleWithoutReplacement(original.value, recoveryPath, renameError)) {
        result.stage = L"original-move";
        result.errorCode = renameError;
        result.error = Win32ErrorText(L"无法安全移动原件，原路径未提交：", renameError);
        clearJournal();
        return result;
    }
    if (!AppendFlushedJournalFrame(
            journal.value, journalText(L"original_moved", nullptr), journalError)) {
        journalUpdateFailed = true;
    }
    if (!journalUpdateFailed) DelayAfterOriginalMovedForControlledTest();
    if (!RenameFileHandleWithoutReplacement(stage.value, source, renameError)) {
        // A competing file may have occupied source. NEVER use replace-existing
        // for rollback or publication, and never delete the competing object.
        DWORD restoreError = ERROR_SUCCESS;
        const bool restored = RenameFileHandleWithoutReplacement(
            original.value, source, restoreError);
        if (restored) {
            const bool journalCleared = clearJournal();
            result.errorCode = renameError;
            result.error = Win32ErrorText(L"目标被占用或发布失败，原件已无覆盖恢复：", renameError);
            if (!journalCleared) result.error += L"；自身事务记录清理失败，记录已保留：" + journalPath;
        } else {
            result.errorCode = restoreError;
            result.recoveryPath = recoveryPath;
            result.error = L"发布失败且原路径被占用；原文件和持久事务记录保留于：" +
                recoveryPath + L"；" + journalPath;
        }
        result.stage = L"stage-publish";
        return result;
    }

    const FileIdentityRecord committed = QueryFileHandleIdentity(stage.value);
    if (!SameStableFileObject(prepared, committed)) {
        result.stage = L"commit-identity";
        result.errorCode = ERROR_INVALID_DATA;
        result.recoveryPath = recoveryPath;
        result.error = L"发布结果无法确认，未销毁原文件恢复件：" + recoveryPath +
            L"；事务记录：" + journalPath;
        return result;
    }

    result.committed = true;
    result.stage.clear();
    result.committedPath = source;
    result.committedIdentity = committed;
    result.stagedPath.clear();
    if (!AppendFlushedJournalFrame(
            journal.value, journalText(L"published", &committed), journalError)) {
        journalUpdateFailed = true;
    }
    if (disposition(original.value)) {
        if (journalUpdateFailed) {
            result.error = L"提交已完成，但恢复事务记录阶段刷新失败，记录已保留：" + journalPath;
        } else if (!clearJournal()) {
            result.error = L"提交已完成，但恢复事务记录清理失败：" + journalPath;
        }
    } else {
        // Source is safely committed, but its predecessor remains an owned
        // recovery object until a separate, identity-checked cleanup.
        result.recoveryPath = recoveryPath;
        result.error = L"提交成功，但旧源恢复件和事务记录仍需检查：" +
            recoveryPath + L"；" + journalPath;
        if (journalUpdateFailed) result.error += L"；事务记录阶段刷新失败";
    }
    return result;
}

FileCommitPublishResult FileCommitTransaction::PublishNew(
    const std::wstring& stagedPath,
    const std::wstring& destination,
    const FileIdentityRecord* expectedStaged) {
    FileCommitPublishResult result;
    if (!stagedPath.empty()) RetainStagePathNoThrow(result, stagedPath);
    if (stagedPath.empty() || destination.empty()) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"提交路径无效。";
        return result;
    }
    ScopedFileHandle stage(OpenExclusiveDeleteHandle(stagedPath));
    if (stage.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.error = Win32ErrorText(L"无法取得暂存文件句柄：", result.errorCode);
        return result;
    }
    const FileIdentityRecord before = QueryFileHandleIdentity(stage.value);
    if (!before.valid || !before.hasStableFileId ||
        (expectedStaged && (!expectedStaged->valid || !expectedStaged->hasStableFileId ||
            !SameFileIdentity(*expectedStaged, before)))) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"暂存文件没有稳定对象身份。";
        return result;
    }
    DWORD error = ERROR_SUCCESS;
    if (!RenameFileHandleWithoutReplacement(stage.value, destination, error)) {
        FILE_DISPOSITION_INFO cleanup{};
        cleanup.DeleteFile = TRUE;
        if (SetFileInformationByHandle(stage.value, FileDispositionInfo, &cleanup, sizeof(cleanup)))
            result.stagedPath.clear();
        result.errorCode = error;
        result.error = Win32ErrorText(L"目标无法无覆盖发布：", error);
        return result;
    }
    // The destination has become the published name as soon as the handle
    // rename succeeds. Preserve it before the confirmation query so callers
    // can explain where to inspect an ambiguous result without treating it as
    // a recovery object or cleanup authority.
    result.committedPath = destination;
    if (FailPublishNewPostIdentityForControlledTest()) {
        result.publicationUnknown = true;
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"发布操作已经返回，但提交对象身份未确认；最终路径：" + destination;
        return result;
    }
    const FileIdentityRecord committed = QueryFileHandleIdentity(stage.value);
    if (!SameStableFileObject(before, committed)) {
        result.publicationUnknown = true;
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"发布操作已经返回，但提交对象身份未确认；最终路径：" + destination;
        return result;
    }
    result.committed = true;
    result.committedPath = destination;
    result.committedIdentity = committed;
    result.stagedPath.clear();
    return result;
}

FileCommitRecycleResult FileCommitTransaction::RecycleSource(
    const std::wstring& source,
    const FileIdentityRecord* expectedIdentity,
    const RecoverableRecycleCallback& recoverableRecycleCallback) {
    FileCommitRecycleResult result;
    if (source.empty() || !expectedIdentity || !expectedIdentity->valid ||
        !expectedIdentity->hasStableFileId || !recoverableRecycleCallback) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"回收源文件前无法确认稳定的源文件身份。";
        return result;
    }

    ScopedFileHandle sourceHandle(OpenExclusiveDeleteHandle(source));
    if (sourceHandle.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.error = Win32ErrorText(L"无法以独占删除权限打开源文件。Windows 错误代码：", result.errorCode);
        return result;
    }

    const FileIdentityRecord openedIdentity = QueryFileHandleIdentity(sourceHandle.value);
    if (!SameFileIdentity(*expectedIdentity, openedIdentity)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"源文件身份已变化或缺少稳定文件编号，未执行回收。";
        return result;
    }

    static std::atomic<std::uint64_t> stagingSequence{0u};
    std::wstring stagingPath;
    std::wstring journalPath;
    FileIdentityRecord stagedIdentity{};
    DWORD renameError = ERROR_SUCCESS;
    bool renamed = false;
    bool journalUpdateFailed = false;
    ScopedFileHandle journal;
    const auto clearJournal = [&]() {
        if (journal.value == INVALID_HANDLE_VALUE) return false;
        FILE_DISPOSITION_INFO dispose{};
        dispose.DeleteFile = TRUE;
        return SetFileInformationByHandle(
            journal.value, FileDispositionInfo, &dispose, sizeof(dispose)) != FALSE;
    };
    const auto journalText = [&](const wchar_t* stage,
        const FileIdentityRecord* staged) {
        std::wstring text = L"QIEWER_RECYCLE_V2\r\nversion=2\r\nstage=" +
            std::wstring(stage ? stage : L"unknown") + L"\r\nsource=" + source +
            L"\r\nstaging=" + stagingPath + L"\r\n";
        AppendPersistedIdentity(text, L"original", openedIdentity);
        AppendPersistedIdentity(text, L"prepared", openedIdentity);
        if (staged) AppendPersistedIdentity(text, L"staged", *staged);
        return text;
    };
    DWORD journalWriteError = ERROR_SUCCESS;
    try {
        for (unsigned int attempt = 0u; attempt < 64u; ++attempt) {
            stagingPath = RecycleStagingPath(
                source, stagingSequence.fetch_add(1u, std::memory_order_relaxed));
            journalPath = stagingPath + L".journal";
            result.recoveryPath = stagingPath;
            // Durable intent MUST precede the source-to-stage rename. An
            // interrupted process cannot rely on a transient in-memory path.
            journal.reset(CreateFileW(journalPath.c_str(),
                GENERIC_WRITE | DELETE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr));
            if (journal.value == INVALID_HANDLE_VALUE) {
                renameError = GetLastError();
                if (renameError == ERROR_ALREADY_EXISTS || renameError == ERROR_FILE_EXISTS)
                    continue;
                break;
            }
            if (!AppendFlushedJournalFrame(
                    journal.value, journalText(L"prepared", nullptr), journalWriteError)) {
                renameError = journalWriteError == ERROR_SUCCESS
                    ? ERROR_WRITE_FAULT : journalWriteError;
                clearJournal();
                break;
            }
            if (RenameFileHandleWithoutReplacement(sourceHandle.value, stagingPath, renameError)) {
                renamed = true;
                stagedIdentity = QueryFileHandleIdentity(sourceHandle.value);
                if (!AppendFlushedJournalFrame(
                        journal.value, journalText(L"source_moved", &stagedIdentity), journalWriteError)) {
                    journalUpdateFailed = true;
                }
                break;
            }
            clearJournal();
            journal.reset();
            if (renameError != ERROR_ALREADY_EXISTS && renameError != ERROR_FILE_EXISTS) break;
        }
        if (!renamed) {
            sourceHandle.reset();
            result.recoveryPath.clear();
            result.errorCode = renameError == ERROR_SUCCESS ? ERROR_FUNCTION_FAILED : renameError;
            result.error = Win32ErrorText(L"无法将源文件移入私有回收暂存路径。Windows 错误代码：", result.errorCode);
            return result;
        }

        stagedIdentity = QueryFileHandleIdentity(sourceHandle.value);
        if (!SameStableFileObject(openedIdentity, stagedIdentity)) {
            DWORD restoreError = ERROR_SUCCESS;
            const bool restored = RenameFileHandleWithoutReplacement(sourceHandle.value, source, restoreError);
            if (restored) {
                renamed = false;
                result.recoveryPath.clear();
                if (!clearJournal())
                    result.error = L"源文件已恢复，但自身事务记录清理失败，记录已保留：" + journalPath;
            }
            sourceHandle.reset();
            result.errorCode = restored ? ERROR_INVALID_DATA : restoreError;
            const std::wstring cleanupDiagnostic = result.error;
            result.error = restored
                ? L"回收暂存对象身份无法确认，源文件已恢复。"
                : Win32ErrorText(L"回收暂存对象身份无法确认且源文件无法恢复，暂存路径已保留。Windows 错误代码：", restoreError);
            if (!cleanupDiagnostic.empty()) result.error += L"；" + cleanupDiagnostic;
            return result;
        }
        sourceHandle.reset();
    } catch (...) {
        sourceHandle.reset();
        result.errorCode = ERROR_FUNCTION_FAILED;
        result.error = L"回收暂存过程发生异常。";
        if (!renamed) {
            result.recoveryPath.clear();
            return result;
        }
        // The path was captured before the rename. Recovery uses the same
        // staged object and never overwrites a newly-created source path.
        try {
            if (RecoverStagedObject(source, stagingPath, stagedIdentity, result)) {
                result.recoveryPath.clear();
                if (!clearJournal()) result.error += L"；自身事务记录清理失败，记录已保留：" + journalPath;
            }
        } catch (...) {
            result.recoveryPath = stagingPath;
            result.error = L"回收暂存过程发生异常，暂存路径已保留。";
        }
        return result;
    }

    if (!AppendFlushedJournalFrame(
            journal.value, journalText(L"callback_pending", &stagedIdentity), journalWriteError)) {
        journalUpdateFailed = true;
    }
    bool callbackSucceeded = false;
    try {
        callbackSucceeded = recoverableRecycleCallback(stagingPath);
    } catch (...) {
        result.errorCode = ERROR_FUNCTION_FAILED;
        result.error = L"回收适配器发生异常。";
    }

    const StagedObjectState stagedState = InspectStagedObject(stagingPath, stagedIdentity);
    if (stagedState == StagedObjectState::Missing) {
        result.recoveryPath.clear();
        if (callbackSucceeded) {
            result.recycled = true;
            result.errorCode = ERROR_SUCCESS;
            if (!AppendFlushedJournalFrame(
                    journal.value, journalText(L"recycled", &stagedIdentity), journalWriteError)) {
                journalUpdateFailed = true;
            }
            if (journalUpdateFailed) {
                result.error = L"回收已完成，但持久事务记录阶段刷新失败，记录已保留：" + journalPath;
            } else {
                result.error.clear();
                clearJournal();
            }
            return result;
        }
        if (result.errorCode == ERROR_SUCCESS) result.errorCode = ERROR_FUNCTION_FAILED;
        result.error = L"回收适配器失败且暂存对象已失踪；持久事务记录保留：" + journalPath;
        return result;
    }

    if (stagedState == StagedObjectState::DifferentObject) {
        result.errorCode = ERROR_INVALID_DATA;
        result.recoveryPath.clear();
        result.error = L"回收暂存路径上的对象身份已变化，未删除或覆盖第三方文件。";
        return result;
    }
    if (stagedState == StagedObjectState::Unknown) {
        result.errorCode = ERROR_INVALID_DATA;
        result.recoveryPath = stagingPath;
        result.error = L"无法确认回收暂存对象是否已离开，暂存路径已保留。";
        return result;
    }

    if (result.errorCode == ERROR_SUCCESS) {
        result.errorCode = callbackSucceeded ? ERROR_FUNCTION_FAILED : ERROR_OPERATION_ABORTED;
    }
    if (result.error.empty()) {
        result.error = callbackSucceeded
            ? L"回收适配器未移走暂存对象，源文件正在恢复。"
            : L"回收操作已取消，源文件正在恢复。";
    }
    if (RecoverStagedObject(source, stagingPath, stagedIdentity, result)) {
        result.recoveryPath.clear();
        if (!AppendFlushedJournalFrame(
                journal.value, journalText(L"recovered", &stagedIdentity), journalWriteError)) {
            journalUpdateFailed = true;
        }
        if (!clearJournal()) result.error += L"；自身事务记录清理失败，记录已保留：" + journalPath;
    } else {
        result.error += L"; persistent recovery journal=" + journalPath;
    }
    return result;
}

FileCommitRecycleResult RecycleNativeSourceOnThread(
    const std::wstring& source,
    const FileIdentityRecord* expectedIdentity,
    HWND owner,
    const std::function<bool()>& shouldCancel) {
    FileCommitRecycleResult result;
    try {
    if (source.empty() || !expectedIdentity ||
        !HasStableIdentity(*expectedIdentity)) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"原生回收源路径或授权身份无效。";
        return result;
    }
    // Existing controlled GUI/worker tests are allowed to exercise the
    // ordinary transaction path, but must never reach a real Shell recycle
    // operation.  The explicit native probe does not set this marker; there
    // is intentionally no environment escape hatch for the controlled path.
    if (ControlledGuiTestEnabled()) {
        result.errorCode = ERROR_NOT_SUPPORTED;
        result.error = L"受控测试上下文禁止执行原生 Shell 回收，源文件保留。";
        return result;
    }
    if (CancellationRequested(shouldCancel)) {
        result.errorCode = ERROR_CANCELLED;
        result.error = L"原生回收在执行前已取消，源文件保留。";
        return result;
    }

    // This is an admission check only.  Do not retain the DELETE handle while
    // calling Shell: that would turn the existing source-sharing policy into
    // a Shell sharing violation.  The PreDeleteItem callback repeats the
    // identity/version check immediately before the Shell mutation.
    ScopedFileHandle sourceHandle(OpenExclusiveDeleteHandle(source));
    if (sourceHandle.value == INVALID_HANDLE_VALUE) {
        result.errorCode = GetLastError();
        result.error = Win32ErrorText(
            L"无法在原生回收前核验源文件身份。Windows 错误代码：", result.errorCode);
        return result;
    }
    const FileIdentityRecord openedIdentity = QueryFileHandleIdentity(sourceHandle.value);
    if (!MatchesStableIdentity(*expectedIdentity, openedIdentity) ||
        !SameFileIdentity(*expectedIdentity, openedIdentity)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"源文件自授权后已修改或被替换，未执行原生回收。";
        return result;
    }
    sourceHandle.reset();
    if (CancellationRequested(shouldCancel)) {
        result.errorCode = ERROR_CANCELLED;
        result.error = L"原生回收在 Shell 调用前已取消，源文件保留。";
        return result;
    }

    // Confirm that the authorized version is still at the original pathname
    // after releasing the admission handle.  This is deliberately only a
    // preflight; PreDeleteItem is the final callback-side check before the
    // Shell operation is allowed to proceed.
    const FileIdentityRecord pathIdentity = QueryFileIdentity(source, false);
    if (!MatchesStableIdentity(*expectedIdentity, pathIdentity) ||
        !SameFileIdentity(*expectedIdentity, pathIdentity)) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = L"原路径上的文件版本已变化，未执行原生回收。";
        return result;
    }

    ScopedComApartment apartment;
    if (FAILED(apartment.result)) {
        result.errorCode = static_cast<unsigned long>(apartment.result);
        result.error = HresultText(
            L"无法在当前线程初始化 STA COM，未执行原生回收：", apartment.result);
        return result;
    }

    IFileOperation* operation = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&operation));
    if (FAILED(hr) || !operation) {
        result.errorCode = static_cast<unsigned long>(FAILED(hr) ? hr : E_NOINTERFACE);
        result.error = HresultText(L"无法创建 Windows Shell 文件操作：", hr);
        return result;
    }

    if (owner) {
        hr = operation->SetOwnerWindow(owner);
        if (FAILED(hr)) {
            result.errorCode = static_cast<unsigned long>(hr);
            result.error = HresultText(L"无法设置 Shell 操作宿主窗口：", hr);
            operation->Release();
            return result;
        }
    }

    constexpr DWORD flags = FOF_SILENT | FOF_NOCONFIRMATION |
        FOF_NOCONFIRMMKDIR | FOF_NOERRORUI | FOF_NO_CONNECTED_ELEMENTS |
        FOF_ALLOWUNDO |
        FOFX_ADDUNDORECORD | FOFX_EARLYFAILURE | FOFX_RECYCLEONDELETE;
    hr = operation->SetOperationFlags(flags);
    if (FAILED(hr)) {
        result.errorCode = static_cast<unsigned long>(hr);
        result.error = HresultText(L"无法配置原生回收 Shell 标志：", hr);
        operation->Release();
        return result;
    }

    NativeRecycleProgressSink* sink =
        new (std::nothrow) NativeRecycleProgressSink(
            source, *expectedIdentity, shouldCancel);
    if (!sink) {
        result.errorCode = ERROR_OUTOFMEMORY;
        result.error = L"无法创建原生回收进度回调，源文件保留。";
        operation->Release();
        return result;
    }

    DWORD adviseCookie = 0u;
    const HRESULT adviseHr = operation->Advise(sink, &adviseCookie);
    if (FAILED(adviseHr)) {
        result.errorCode = static_cast<unsigned long>(adviseHr);
        result.error = HresultText(L"无法安装原生回收进度回调：", adviseHr);
        sink->Release();
        operation->Release();
        return result;
    }

    IShellItem* item = nullptr;
    hr = SHCreateItemFromParsingName(
        source.c_str(), nullptr, IID_PPV_ARGS(&item));
    if (SUCCEEDED(hr)) {
        if (item) {
            hr = operation->DeleteItem(item, nullptr);
        } else {
            hr = E_NOINTERFACE;
        }
    }
    if (SUCCEEDED(hr)) {
        result.nativePerformOperationsHr = static_cast<unsigned long>(
            operation->PerformOperations());
        BOOL aborted = FALSE;
        const HRESULT abortedHr = operation->GetAnyOperationsAborted(&aborted);
        result.nativeOperationsAborted = aborted != FALSE;
        if (FAILED(abortedHr) &&
            result.nativePerformOperationsHr == static_cast<unsigned long>(S_OK)) {
            result.nativePerformOperationsHr = static_cast<unsigned long>(abortedHr);
        }
    }

    if (item) item->Release();
    const HRESULT unadviseHr = operation->Unadvise(adviseCookie);

    result.nativePostDeleteCalled = sink->postDeleteCalled();
    result.nativeNewlyCreated = sink->newlyCreated();
    result.nativePostDeleteHr = static_cast<unsigned long>(sink->postDeleteHr());
    try {
        result.nativeRecycleItemDisplayName = sink->displayName();
    } catch (...) {
        result.nativeRecycleItemDisplayName.clear();
    }
    try {
        result.nativeRecycleItemIdList = sink->idList();
    } catch (...) {
        result.nativeRecycleItemIdList.clear();
    }
    try {
        result.nativeRecycleFilePath = sink->retainedPath();
        result.nativeRecycleFileIdentity = sink->retainedIdentity();
    } catch (...) {
        result.nativeRecycleFilePath.clear();
        result.nativeRecycleFileIdentity = {};
    }
    const bool cancelled = sink->cancelled() || CancellationRequested(shouldCancel);
    const bool identityMismatch = sink->identityMismatch();
    const bool permanentDeleteBranch = sink->permanentDeleteBranch();
    const HRESULT postDeleteHr = sink->postDeleteHr();
    const bool postDeleteSucceeded = sink->postDeleteCalled() &&
        SUCCEEDED(postDeleteHr) && sink->newlyCreated();
    sink->Release();
    operation->Release();

    // Once PostDeleteItem has supplied a successful result and a newly
    // created Shell item, the physical effect is evidenced even if a later
    // transport/cleanup observation reports cancellation, abort, or another
    // error.  Never turn that evidence back into "not recycled".
    result.recycled = postDeleteSucceeded;

    if (cancelled) {
        result.errorCode = ERROR_CANCELLED;
        result.error = postDeleteSucceeded
            ? L"回收项已由 PostDeleteItem 确认，但取消信号在回收后到达；请按返回项处理 Undo。"
            : L"原生回收已取消；未确认回收项，源文件状态需由调用者处理。";
        return result;
    }
    if (identityMismatch) {
        result.errorCode = ERROR_INVALID_DATA;
        result.error = postDeleteSucceeded
            ? L"回收项已由 PostDeleteItem 确认，但回调后身份复核报告变化；请保留返回项并由调用者处理 Undo。"
            : L"PreDeleteItem 发现源文件身份或版本已变化，未执行原生回收。";
        return result;
    }
    if (permanentDeleteBranch) {
        result.errorCode = ERROR_NOT_SUPPORTED;
        result.error = postDeleteSucceeded
            ? L"回收项已由 PostDeleteItem 确认，但 Shell 回调未带回收标志；请按返回项处理 Undo。"
            : L"Shell 回调未带 TSF_DELETE_RECYCLE_IF_POSSIBLE，拒绝永久删除分支。";
        return result;
    }
    if (FAILED(hr)) {
        result.errorCode = static_cast<unsigned long>(hr);
        result.error = postDeleteSucceeded
            ? L"回收项已由 PostDeleteItem 确认，但 Shell 操作返回后续错误；请按返回项处理 Undo。"
            : HresultText(L"Shell 原生回收操作失败：", hr);
        return result;
    }
    if (result.nativePerformOperationsHr == 0x8000FFFFul) {
        result.errorCode = ERROR_FUNCTION_FAILED;
        result.error = postDeleteSucceeded
            ? L"回收项已由 PostDeleteItem 确认，但未取得 PerformOperations 结果；请按返回项处理 Undo。"
            : L"Shell 未执行完整原生回收操作，源文件状态需由调用者处理。";
        return result;
    }
    const HRESULT performHr = static_cast<HRESULT>(result.nativePerformOperationsHr);
    if (FAILED(performHr) || result.nativeOperationsAborted) {
        result.errorCode = FAILED(performHr)
            ? static_cast<unsigned long>(performHr) : ERROR_OPERATION_ABORTED;
        result.error = postDeleteSucceeded
            ? L"回收项已由 PostDeleteItem 确认，但 PerformOperations 随后报告失败或中止；请按返回项处理 Undo。"
            : (FAILED(performHr)
                ? HresultText(L"Shell PerformOperations 失败：", performHr)
                : L"Shell 原生回收被中止，源文件状态需由调用者处理。");
        return result;
    }
    if (!postDeleteSucceeded) {
        result.errorCode = FAILED(postDeleteHr)
            ? static_cast<unsigned long>(postDeleteHr) : ERROR_INVALID_DATA;
        result.error = FAILED(postDeleteHr)
            ? HresultText(L"PostDeleteItem 报告失败，未确认回收项：", postDeleteHr)
            : L"PostDeleteItem 未返回成功的回收项，源路径状态不足以证明已回收。";
        return result;
    }
    if (FAILED(unadviseHr)) {
        // The physical Shell effect is already evidenced.  Preserve the
        // success bit but surface callback finalization as a diagnostic so
        // callers do not mistake it for a clean transport completion.
        result.recycled = true;
        result.errorCode = static_cast<unsigned long>(unadviseHr);
        result.error = HresultText(L"回收已完成，但 Shell 回调解除失败：", unadviseHr);
        return result;
    }
    result.recycled = true;
    result.errorCode = ERROR_SUCCESS;
    result.error.clear();
    return result;
    } catch (...) {
        result.errorCode = ERROR_FUNCTION_FAILED;
        try {
            result.error = result.recycled
                ? L"回收结果已由 PostDeleteItem 确认，但诊断收尾发生异常；请按返回项处理 Undo。"
                : L"原生回收发生异常，源文件状态需由调用者处理。";
        } catch (...) {
            result.error.clear();
        }
        return result;
    }
}

FileCommitRecycleResult FileCommitTransaction::RecycleNativeSource(
    const std::wstring& source,
    const FileIdentityRecord* expectedIdentity,
    HWND owner,
    const std::function<bool()>& shouldCancel) {
    FileCommitRecycleResult result;
    if (source.empty() || !expectedIdentity ||
        !HasStableIdentity(*expectedIdentity)) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"原生回收源路径或授权身份无效。";
        return result;
    }
    // Keep the existing controlled GUI/worker tests unable to reach a real
    // Shell mutation.  This guard is intentionally before COM probing and
    // before the STA fallback; the explicit native probe does not set it.
    if (ControlledGuiTestEnabled()) {
        result.errorCode = ERROR_NOT_SUPPORTED;
        result.error = L"受控测试上下文禁止执行原生 Shell 回收，源文件保留。";
        return result;
    }

    if (CancellationRequested(shouldCancel)) {
        result.errorCode = ERROR_CANCELLED;
        result.error = L"原生回收在执行前已取消，源文件保留。";
        return result;
    }

    // An MTA (common in recipe/WIC workers) cannot be changed into an STA.
    // In that case run the exact same execution helper on one short-lived,
    // joined STA thread.  No COM uninitialization is attempted on the caller
    // thread after RPC_E_CHANGED_MODE, and no thread/service owner persists.
    ScopedComApartment apartmentProbe;
    if (apartmentProbe.result == RPC_E_CHANGED_MODE) {
        try {
            std::thread sta([&]() {
                try {
                    result = RecycleNativeSourceOnThread(
                        source, expectedIdentity, owner, shouldCancel);
                } catch (...) {
                    result.recycled = false;
                    result.errorCode = ERROR_FUNCTION_FAILED;
                    try {
                        result.error = L"专用 STA 回收线程发生未处理异常，结果未确认；请保留 Undo 并核对实际回收项。";
                    } catch (...) {
                        result.error.clear();
                    }
                }
            });
            sta.join();
        } catch (...) {
            result.recycled = false;
            result.errorCode = ERROR_FUNCTION_FAILED;
            try {
                result.error = L"无法创建专用 STA 回收线程，源文件保留。";
            } catch (...) {
                result.error.clear();
            }
        }
        return result;
    }
    if (FAILED(apartmentProbe.result)) {
        result.errorCode = static_cast<unsigned long>(apartmentProbe.result);
        result.error = HresultText(
            L"无法在当前线程初始化 STA COM，未执行原生回收：", apartmentProbe.result);
        return result;
    }
    return RecycleNativeSourceOnThread(
        source, expectedIdentity, owner, shouldCancel);
}

namespace {

template <typename T>
struct ScopedComInterface {
    T* ptr = nullptr;

    ScopedComInterface() = default;
    ~ScopedComInterface() { reset(); }
    ScopedComInterface(const ScopedComInterface&) = delete;
    ScopedComInterface& operator=(const ScopedComInterface&) = delete;

    void reset(T* replacement = nullptr) noexcept {
        if (ptr) ptr->Release();
        ptr = replacement;
    }

    T** put() noexcept {
        reset();
        return &ptr;
    }

    T* get() const noexcept { return ptr; }
    T* operator->() const noexcept { return ptr; }
    explicit operator bool() const noexcept { return ptr != nullptr; }
};

struct ScopedCoTaskMem {
    void* ptr = nullptr;

    ScopedCoTaskMem() = default;
    ~ScopedCoTaskMem() { reset(); }
    ScopedCoTaskMem(const ScopedCoTaskMem&) = delete;
    ScopedCoTaskMem& operator=(const ScopedCoTaskMem&) = delete;

    void reset(void* replacement = nullptr) noexcept {
        if (ptr) CoTaskMemFree(ptr);
        ptr = replacement;
    }
};

struct ScopedPopupMenu {
    HMENU handle = nullptr;

    ScopedPopupMenu() = default;
    explicit ScopedPopupMenu(HMENU h) noexcept : handle(h) {}
    ~ScopedPopupMenu() {
        if (handle) DestroyMenu(handle);
    }
    ScopedPopupMenu(const ScopedPopupMenu&) = delete;
    ScopedPopupMenu& operator=(const ScopedPopupMenu&) = delete;
};

bool SameNormalizedFilePath(
    const std::wstring& left,
    const std::wstring& right) noexcept {
    if (left.empty() || right.empty()) return false;
    auto normalize = [](const std::wstring& input) -> std::wstring {
        try {
            std::wstring normalized =
                std::filesystem::path(input).lexically_normal().wstring();
            std::replace(normalized.begin(), normalized.end(), L'/', L'\\');
            if (normalized.rfind(L"\\\\?\\", 0) == 0 && normalized.size() > 4u &&
                normalized.rfind(L"\\\\?\\UNC\\", 0) != 0) {
                normalized.erase(0u, 4u);
            }
            return normalized;
        } catch (...) {
            return input;
        }
    };
    const std::wstring normLeft = normalize(left);
    const std::wstring normRight = normalize(right);
    return CompareStringOrdinal(
        normLeft.c_str(), static_cast<int>(normLeft.size()),
        normRight.c_str(), static_cast<int>(normRight.size()), TRUE) == CSTR_EQUAL;
}

DWORD Win32CodeFromHresult(HRESULT hr) noexcept {
    if (SUCCEEDED(hr)) return ERROR_SUCCESS;
    if (HRESULT_FACILITY(hr) == FACILITY_WIN32) {
        const DWORD code = static_cast<DWORD>(HRESULT_CODE(hr));
        return code == ERROR_SUCCESS ? ERROR_FUNCTION_FAILED : code;
    }
    return static_cast<DWORD>(hr);
}

bool ValidateRestoreParentDirectory(
    const std::wstring& originalPath,
    unsigned long& errorCode,
    std::wstring& errorText) {
    try {
        const std::filesystem::path parent =
            std::filesystem::path(originalPath).parent_path();
        if (parent.empty()) return true;
        SetLastError(ERROR_SUCCESS);
        const DWORD parentAttrs = GetFileAttributesW(parent.c_str());
        if (parentAttrs == INVALID_FILE_ATTRIBUTES) {
            const DWORD lastError = GetLastError();
            errorCode = (lastError == ERROR_FILE_NOT_FOUND || lastError == ERROR_PATH_NOT_FOUND)
                ? ERROR_PATH_NOT_FOUND : lastError;
            errorText = errorCode == ERROR_PATH_NOT_FOUND
                ? L"原路径所在文件夹已不存在，无法恢复。"
                : Win32ErrorText(L"无法访问原路径所在文件夹。Windows 错误代码：", errorCode);
            return false;
        }
        if ((parentAttrs & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
            errorCode = ERROR_PATH_NOT_FOUND;
            errorText = L"原路径所在父位置不是文件夹，无法恢复。";
            return false;
        }
        return true;
    } catch (...) {
        errorCode = ERROR_PATH_NOT_FOUND;
        errorText = L"解析原路径所在文件夹时发生异常，未执行恢复。";
        return false;
    }
}

bool VerifyOriginalSlotAvailable(
    const std::wstring& originalPath,
    unsigned long& errorCode,
    std::wstring& errorText) {
    SetLastError(ERROR_SUCCESS);
    const DWORD attrs = GetFileAttributesW(originalPath.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        errorCode = ERROR_ALREADY_EXISTS;
        errorText = L"原路径已被其他文件占用，拒绝覆盖恢复。";
        return false;
    }
    const DWORD lastError = GetLastError();
    if (lastError == ERROR_FILE_NOT_FOUND || lastError == ERROR_PATH_NOT_FOUND) {
        return true;
    }
    errorCode = lastError == ERROR_SUCCESS ? ERROR_ACCESS_DENIED : lastError;
    errorText = Win32ErrorText(L"无法检查原路径是否可用。Windows 错误代码：", errorCode);
    return false;
}

bool VerifyRecycleTargetObject(
    const std::wstring& recyclePath,
    const FileIdentityRecord& expectedIdentity,
    unsigned long& errorCode,
    std::wstring& errorText) {
    if (recyclePath.empty()) {
        errorCode = ERROR_FILE_NOT_FOUND;
        errorText = L"缺少可核验的回收站对象路径，无法恢复。";
        return false;
    }
    SetLastError(ERROR_SUCCESS);
    const DWORD attrs = GetFileAttributesW(recyclePath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        const DWORD lastError = GetLastError();
        if (lastError == ERROR_FILE_NOT_FOUND || lastError == ERROR_PATH_NOT_FOUND) {
            errorCode = ERROR_FILE_NOT_FOUND;
            errorText = L"回收站中的文件已不存在，无法撤销删除。";
        } else {
            errorCode = lastError == ERROR_SUCCESS ? ERROR_ACCESS_DENIED : lastError;
            errorText = Win32ErrorText(
                L"无法读取回收站中的目标文件。Windows 错误代码：", errorCode);
        }
        return false;
    }
    if ((attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
        errorCode = ERROR_INVALID_DATA;
        errorText = L"回收站目标不是受支持的常规文件，已拒绝恢复。";
        return false;
    }
    const FileIdentityRecord actualIdentity = QueryFileIdentity(recyclePath, false);
    if (!SameFileIdentityIgnoringChangeTime(expectedIdentity, actualIdentity)) {
        errorCode = ERROR_INVALID_DATA;
        errorText = L"回收站目标文件身份已变化或与删除记录不一致，已拒绝恢复。";
        return false;
    }
    return true;
}

bool ResolveRecyclePathFromIdListOnComThread(
    const std::vector<unsigned char>& idList,
    std::wstring& resolvedPathOut,
    unsigned long& errorCode,
    std::wstring& errorText) {
    resolvedPathOut.clear();
    if (idList.size() < sizeof(USHORT)) {
        errorCode = ERROR_INVALID_PARAMETER;
        errorText = L"回收站对象 PIDL 无效，无法恢复。";
        return false;
    }
    const auto* pidl = reinterpret_cast<PCIDLIST_ABSOLUTE>(idList.data());
    if (ILGetSize(pidl) == 0u || ILGetSize(pidl) > idList.size()) {
        errorCode = ERROR_INVALID_PARAMETER;
        errorText = L"回收站对象 PIDL 大小校验失败，无法恢复。";
        return false;
    }
    ScopedComInterface<IShellItem> shellItem;
    const HRESULT hr = SHCreateItemFromIDList(pidl, IID_PPV_ARGS(shellItem.put()));
    if (FAILED(hr) || !shellItem) {
        errorCode = ERROR_FILE_NOT_FOUND;
        errorText = HresultText(L"回收站对象 PIDL 已失效或不可访问：", hr);
        return false;
    }
    PWSTR fsPath = nullptr;
    const HRESULT pathHr = shellItem->GetDisplayName(SIGDN_FILESYSPATH, &fsPath);
    ScopedCoTaskMem fsPathOwner;
    fsPathOwner.reset(fsPath);
    if (FAILED(pathHr) || !fsPath || fsPath[0] == L'\0') {
        errorCode = ERROR_FILE_NOT_FOUND;
        errorText = HresultText(L"无法从回收站 PIDL 获取文件路径：", pathHr);
        return false;
    }
    resolvedPathOut = fsPath;
    return true;
}

unsigned long InvokeRecycleBinUndeleteOnComThread(
    const std::wstring& recyclePath,
    const std::wstring& originalPath,
    const FileIdentityRecord& expectedRecycleIdentity,
    HWND owner,
    const std::function<bool()>& shouldCancel,
    std::wstring& errorText) {
    PIDLIST_ABSOLUTE binIdRaw = nullptr;
    HRESULT hr = SHGetKnownFolderIDList(
        FOLDERID_RecycleBinFolder, 0u, nullptr, &binIdRaw);
    ScopedCoTaskMem binIdOwner;
    binIdOwner.reset(binIdRaw);
    if (FAILED(hr) || !binIdRaw) {
        errorText = HresultText(L"无法定位 Windows 回收站命名空间：", hr);
        return Win32CodeFromHresult(hr);
    }

    ScopedComInterface<IShellFolder> binFolder;
    hr = SHBindToObject(
        nullptr, binIdRaw, nullptr, IID_PPV_ARGS(binFolder.put()));
    if (FAILED(hr) || !binFolder) {
        errorText = HresultText(L"无法绑定 Windows 回收站目录对象：", hr);
        return Win32CodeFromHresult(hr);
    }

    std::wstring parsingName = recyclePath;
    PIDLIST_RELATIVE relativeRaw = nullptr;
    hr = binFolder->ParseDisplayName(
        owner, nullptr, parsingName.data(), nullptr, &relativeRaw, nullptr);
    ScopedCoTaskMem relativeOwner;
    relativeOwner.reset(relativeRaw);
    if (FAILED(hr) || !relativeRaw) {
        const DWORD mapped = Win32CodeFromHresult(hr);
        if (mapped == ERROR_FILE_NOT_FOUND || mapped == ERROR_PATH_NOT_FOUND ||
            hr == E_INVALIDARG) {
            errorText = L"回收站中的指定对象已不存在，无法恢复。";
            return ERROR_FILE_NOT_FOUND;
        }
        errorText = HresultText(L"无法在回收站命名空间中解析目标对象：", hr);
        return mapped;
    }

    const auto* child = ILFindLastID(relativeRaw);
    if (!child || child->mkid.cb == 0u ||
        static_cast<const void*>(child) != static_cast<const void*>(relativeRaw)) {
        errorText = L"回收站命名空间返回了多级无效对象，已拒绝恢复。";
        return ERROR_INVALID_DATA;
    }

    ScopedComInterface<IShellItem> shellItem;
    hr = SHCreateItemWithParent(
        binIdRaw, binFolder.get(), child, IID_PPV_ARGS(shellItem.put()));
    if (FAILED(hr) || !shellItem) {
        errorText = HresultText(L"无法创建回收站目标 IShellItem：", hr);
        return Win32CodeFromHresult(hr);
    }

    const auto matchesName = [&](SIGDN nameKind, const std::wstring& expectedPath) {
        PWSTR value = nullptr;
        const HRESULT nameHr = shellItem->GetDisplayName(nameKind, &value);
        ScopedCoTaskMem valueOwner;
        valueOwner.reset(value);
        return SUCCEEDED(nameHr) && value && SameNormalizedFilePath(value, expectedPath);
    };
    if (!matchesName(SIGDN_FILESYSPATH, recyclePath) ||
        !matchesName(SIGDN_NORMALDISPLAY, originalPath)) {
        errorText = L"回收站目标的原始路径或存储路径校验不一致，已拒绝恢复。";
        return ERROR_INVALID_DATA;
    }

    ScopedComInterface<IContextMenu> contextMenu;
    hr = binFolder->GetUIObjectOf(
        owner, 1u, &child, IID_IContextMenu, nullptr,
        reinterpret_cast<void**>(contextMenu.put()));
    if (FAILED(hr) || !contextMenu) {
        errorText = HresultText(L"无法获取回收站对象的恢复菜单接口：", hr);
        return Win32CodeFromHresult(hr);
    }

    ScopedPopupMenu menu(CreatePopupMenu());
    if (!menu.handle) {
        const DWORD lastError = GetLastError();
        errorText = Win32ErrorText(L"无法创建回收站恢复命令菜单。Windows 错误代码：", lastError);
        return lastError == ERROR_SUCCESS ? ERROR_OUTOFMEMORY : lastError;
    }

    hr = contextMenu->QueryContextMenu(menu.handle, 0u, 1u, 0x1000u, CMF_NORMAL);
    if (FAILED(hr)) {
        errorText = HresultText(L"无法查询回收站对象恢复菜单：", hr);
        return Win32CodeFromHresult(hr);
    }

    UINT restoreOffset = 0u;
    bool found = false;
    const UINT count = LOWORD(hr);
    for (UINT offset = 0u; offset < count; ++offset) {
        wchar_t wideVerb[256]{};
        char ansiVerb[256]{};
        const bool wideMatch = SUCCEEDED(contextMenu->GetCommandString(
            offset, GCS_VERBW, nullptr,
            reinterpret_cast<char*>(wideVerb),
            static_cast<UINT>(std::size(wideVerb)))) &&
            std::wcscmp(wideVerb, L"undelete") == 0;
        if (wideMatch || (SUCCEEDED(contextMenu->GetCommandString(
                offset, GCS_VERBA, nullptr,
                ansiVerb, static_cast<UINT>(std::size(ansiVerb)))) &&
            std::strcmp(ansiVerb, "undelete") == 0)) {
            restoreOffset = offset;
            found = true;
            break;
        }
    }
    if (!found) {
        errorText = L"回收站对象未提供原生恢复命令（undelete）。";
        return ERROR_NOT_SUPPORTED;
    }

    if (CancellationRequested(shouldCancel)) {
        errorText = L"原生恢复在执行前已取消，回收站对象保留。";
        return ERROR_CANCELLED;
    }

    unsigned long preInvokeCode = ERROR_SUCCESS;
    if (!VerifyRecycleTargetObject(
            recyclePath, expectedRecycleIdentity, preInvokeCode, errorText)) {
        return preInvokeCode;
    }
    if (!ValidateRestoreParentDirectory(originalPath, preInvokeCode, errorText) ||
        !VerifyOriginalSlotAvailable(originalPath, preInvokeCode, errorText)) {
        return preInvokeCode;
    }

    CMINVOKECOMMANDINFOEX invoke{};
    invoke.cbSize = sizeof(invoke);
    invoke.fMask = CMIC_MASK_UNICODE | CMIC_MASK_FLAG_NO_UI;
    invoke.hwnd = owner;
    invoke.lpVerb = MAKEINTRESOURCEA(restoreOffset);
    invoke.lpVerbW = MAKEINTRESOURCEW(restoreOffset);
    invoke.nShow = SW_HIDE;
    hr = contextMenu->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&invoke));
    if (FAILED(hr)) {
        errorText = HresultText(L"调用 Windows 回收站原生恢复失败：", hr);
        return Win32CodeFromHresult(hr);
    }
    return ERROR_SUCCESS;
}

FileCommitNativeRestoreResult RestoreNativeRecycledSourceCore(
    const FileCommitNativeRecycleItem& item,
    const std::function<unsigned long(
        const std::wstring& resolvedRecyclePath,
        const FileIdentityRecord& expectedRecycleIdentity,
        std::wstring& invokeError)>& invokeCallback,
    const std::function<bool()>& shouldCancel) {
    FileCommitNativeRestoreResult result;
    if (item.originalPath.empty() || !HasStableIdentity(item.originalIdentity) ||
        (item.recycleFilePath.empty() && item.recycleItemIdList.empty())) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"原生恢复请求的原路径、身份或回收站对象信息无效。";
        return result;
    }

    FileIdentityRecord expectedRecycleIdentity = item.originalIdentity;
    if (HasStableIdentity(item.recycleIdentity)) {
        if (!SameFileIdentityIgnoringChangeTime(
                item.originalIdentity, item.recycleIdentity)) {
            result.errorCode = ERROR_INVALID_DATA;
            result.error = L"回收站记录身份与原始文件身份不一致，未执行恢复。";
            return result;
        }
        expectedRecycleIdentity = item.recycleIdentity;
    }

    if (CancellationRequested(shouldCancel)) {
        result.cancelled = true;
        result.errorCode = ERROR_CANCELLED;
        result.error = L"原生恢复在执行前已取消，回收站对象保留。";
        return result;
    }

    if (!ValidateRestoreParentDirectory(
            item.originalPath, result.errorCode, result.error) ||
        !VerifyOriginalSlotAvailable(
            item.originalPath, result.errorCode, result.error)) {
        return result;
    }

    std::wstring resolvedRecyclePath = item.recycleFilePath;
    if (resolvedRecyclePath.empty()) {
        if (!ResolveRecyclePathFromIdListOnComThread(
                item.recycleItemIdList, resolvedRecyclePath,
                result.errorCode, result.error)) {
            return result;
        }
    }

    if (!VerifyRecycleTargetObject(
            resolvedRecyclePath, expectedRecycleIdentity,
            result.errorCode, result.error)) {
        return result;
    }

    std::wstring invokeError;
    const unsigned long invokeCode =
        invokeCallback(resolvedRecyclePath, expectedRecycleIdentity, invokeError);
    if (invokeCode != ERROR_SUCCESS) {
        result.errorCode = invokeCode;
        result.cancelled = invokeCode == ERROR_CANCELLED;
        result.error = invokeError;
        return result;
    }

    constexpr ULONGLONG kRestorePollTimeoutMs = 15000ull;
    const ULONGLONG deadline = GetTickCount64() + kRestorePollTimeoutMs;
    for (;;) {
        SetLastError(ERROR_SUCCESS);
        const DWORD restoredAttrs = GetFileAttributesW(item.originalPath.c_str());
        if (restoredAttrs != INVALID_FILE_ATTRIBUTES) {
            if ((restoredAttrs &
                 (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
                result.errorCode = ERROR_ALREADY_EXISTS;
                result.error = L"恢复期间原路径出现非常规文件占用，未确认完成。";
                return result;
            }
            const FileIdentityRecord restoredIdentity =
                QueryFileIdentity(item.originalPath, false);
            if (!SameFileIdentityIgnoringChangeTime(
                    item.originalIdentity, restoredIdentity)) {
                result.errorCode = ERROR_ALREADY_EXISTS;
                result.error = L"恢复后原路径上的文件身份与被删除文件不一致。";
                return result;
            }
            result.restored = true;
            result.errorCode = ERROR_SUCCESS;
            result.restoredPath = item.originalPath;
            result.restoredIdentity = restoredIdentity;
            result.error.clear();
            return result;
        }

        const DWORD probeError = GetLastError();
        if (probeError != ERROR_FILE_NOT_FOUND && probeError != ERROR_PATH_NOT_FOUND) {
            result.unconfirmed = true;
            result.errorCode = probeError == ERROR_SUCCESS ? ERROR_ACCESS_DENIED : probeError;
            result.error = Win32ErrorText(
                L"恢复命令已发送，但读取恢复结果失败。Windows 错误代码：", result.errorCode);
            return result;
        }

        if (CancellationRequested(shouldCancel)) {
            result.cancelled = true;
            result.unconfirmed = true;
            result.errorCode = ERROR_CANCELLED;
            result.error = L"等待回收站恢复完成时操作被取消，请检查原路径与回收站状态。";
            return result;
        }
        if (GetTickCount64() >= deadline) {
            result.unconfirmed = true;
            result.errorCode = ERROR_TIMEOUT;
            result.error = L"恢复命令已发送，但原路径在超时窗口内未确认出现目标文件。";
            return result;
        }
        Sleep(20u);
    }
}

FileCommitNativeRestoreResult RestoreNativeRecycledSourceOnThread(
    const FileCommitNativeRecycleItem& item,
    HWND owner,
    const std::function<bool()>& shouldCancel) {
    FileCommitNativeRestoreResult result;
    try {
        ScopedComApartment apartment;
        if (FAILED(apartment.result)) {
            result.errorCode = static_cast<unsigned long>(apartment.result);
            result.error = HresultText(
                L"无法在当前线程初始化 STA COM，未执行原生恢复：", apartment.result);
            return result;
        }
        return RestoreNativeRecycledSourceCore(
            item,
            [&](const std::wstring& resolvedRecyclePath,
                const FileIdentityRecord& expectedRecycleIdentity,
                std::wstring& invokeError) {
                return InvokeRecycleBinUndeleteOnComThread(
                    resolvedRecyclePath, item.originalPath,
                    expectedRecycleIdentity, owner, shouldCancel, invokeError);
            },
            shouldCancel);
    } catch (...) {
        result.restored = false;
        result.unconfirmed = true;
        result.errorCode = ERROR_FUNCTION_FAILED;
        try {
            result.error = L"原生恢复发生未处理异常，结果未确认。";
        } catch (...) {
            result.error.clear();
        }
        return result;
    }
}

} // namespace

FileCommitNativeRestoreResult FileCommitTransaction::RestoreNativeRecycledSource(
    const FileCommitNativeRecycleItem& item,
    HWND owner,
    const std::function<bool()>& shouldCancel) {
    FileCommitNativeRestoreResult result;
    if (item.originalPath.empty() || !HasStableIdentity(item.originalIdentity) ||
        (item.recycleFilePath.empty() && item.recycleItemIdList.empty())) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"原生恢复请求的原路径、身份或回收站对象信息无效。";
        return result;
    }
    if (ControlledGuiTestEnabled()) {
        result.errorCode = ERROR_NOT_SUPPORTED;
        result.error = L"受控测试上下文禁止执行原生 Shell 恢复，回收站对象保留。";
        return result;
    }
    if (CancellationRequested(shouldCancel)) {
        result.cancelled = true;
        result.errorCode = ERROR_CANCELLED;
        result.error = L"原生恢复在执行前已取消，回收站对象保留。";
        return result;
    }

    ScopedComApartment apartmentProbe;
    if (apartmentProbe.result == RPC_E_CHANGED_MODE) {
        try {
            std::thread sta([&]() {
                try {
                    result = RestoreNativeRecycledSourceOnThread(
                        item, owner, shouldCancel);
                } catch (...) {
                    result.restored = false;
                    result.unconfirmed = true;
                    result.errorCode = ERROR_FUNCTION_FAILED;
                    try {
                        result.error = L"专用 STA 恢复线程发生未处理异常，结果未确认。";
                    } catch (...) {
                        result.error.clear();
                    }
                }
            });
            sta.join();
        } catch (...) {
            result.restored = false;
            result.unconfirmed = true;
            result.errorCode = ERROR_FUNCTION_FAILED;
            try {
                result.error = L"无法创建专用 STA 恢复线程，回收站对象保留。";
            } catch (...) {
                result.error.clear();
            }
        }
        return result;
    }
    if (FAILED(apartmentProbe.result)) {
        result.errorCode = static_cast<unsigned long>(apartmentProbe.result);
        result.error = HresultText(
            L"无法在当前线程初始化 STA COM，未执行原生恢复：", apartmentProbe.result);
        return result;
    }
    return RestoreNativeRecycledSourceOnThread(item, owner, shouldCancel);
}

FileCommitNativeRestoreResult
FileCommitTransaction::RestoreNativeRecycledSourceForControlledTest(
    const FileCommitNativeRecycleItem& item,
    const ControlledRestoreInvokeHook& controlledInvokeHook,
    const std::function<bool()>& shouldCancel) {
    FileCommitNativeRestoreResult result;
    if (!ControlledGuiTestEnabled()) {
        result.errorCode = ERROR_NOT_SUPPORTED;
        result.error = L"非受控测试上下文禁止调用受控恢复测试入口。";
        return result;
    }
    if (!controlledInvokeHook) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.error = L"受控恢复测试缺少模拟回调。";
        return result;
    }
    return RestoreNativeRecycledSourceCore(
        item,
        [&](const std::wstring& resolvedRecyclePath,
            const FileIdentityRecord& expectedRecycleIdentity,
            std::wstring& invokeError) {
            unsigned long checkCode = ERROR_SUCCESS;
            if (!VerifyRecycleTargetObject(
                    resolvedRecyclePath, expectedRecycleIdentity,
                    checkCode, invokeError)) {
                return checkCode;
            }
            if (!ValidateRestoreParentDirectory(
                    item.originalPath, checkCode, invokeError) ||
                !VerifyOriginalSlotAvailable(
                    item.originalPath, checkCode, invokeError)) {
                return checkCode;
            }
            const unsigned long hookCode = controlledInvokeHook(item, shouldCancel);
            if (hookCode != ERROR_SUCCESS && invokeError.empty()) {
                invokeError = hookCode == ERROR_CANCELLED
                    ? L"受控恢复在执行中已取消。"
                    : Win32ErrorText(L"受控恢复模拟失败。错误代码：", hookCode);
            }
            return hookCode;
        },
        shouldCancel);
}

} // namespace fasticc
