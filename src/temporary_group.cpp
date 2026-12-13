#include "test_hooks.h"
#include "temporary_group.h"
#include "file_identity.h"
#include "atomic_file_writer.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <cwchar>
#include <cwctype>
#include <limits>
#include <iterator>
#include <string>
#include <vector>

namespace fasticc {

bool CopyTemporaryGroupFileCancelable(
    const std::wstring& source, const std::wstring& target,
    const std::atomic_bool& cancelled) noexcept {
    const auto progress = [](LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER,
        DWORD, DWORD, HANDLE, HANDLE, LPVOID context) noexcept -> DWORD {
        const auto* flag = static_cast<const std::atomic_bool*>(context);
        return flag->load(std::memory_order_acquire) ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
    };
    return CopyFileExW(source.c_str(), target.c_str(), progress,
        const_cast<std::atomic_bool*>(&cancelled), nullptr, COPY_FILE_FAIL_IF_EXISTS) != FALSE;
}

namespace {

constexpr wchar_t kTemporaryGroupMutexName[] = L"Local\\Qiewer.TemporaryGroupStore.v1";
constexpr wchar_t kTemporaryGroupThumbnailCacheMutexName[] =
    L"Local\\Qiewer.TemporaryGroupThumbnailCache.v1";
constexpr char kTemporaryGroupHeader[] = "QIEWER_TEMP_GROUP_V1\n";
constexpr char kTemporaryGroupThumbnailHeader[] = "QIEWER_TEMP_THUMB_V1\n";

bool IsControlledGuiTestEnvironment() noexcept {
    return ::qiewer::test_hooks::ReadEnvironmentVariable(L"QIEWER_CONTROLLED_GUI_TEST", nullptr, 0u) > 0u &&
        ::qiewer::test_hooks::ReadEnvironmentVariable(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", nullptr, 0u) > 0u;
}

class ScopedNamedMutex final {
public:
    explicit ScopedNamedMutex(const TemporaryGroupStoreOptions& options) {
        const bool controlled = IsControlledGuiTestEnvironment();
        const std::wstring testName = std::wstring(kTemporaryGroupMutexName) + L".controlled." +
            std::to_wstring(GetCurrentProcessId());
        const wchar_t* mutexName = options.mutexName.empty()
            ? (controlled ? testName.c_str() : kTemporaryGroupMutexName) : options.mutexName.c_str();
        handle_ = CreateMutexW(nullptr, FALSE, mutexName);
        if (!handle_) return;
        // The temporary group is convenience state, never a reason to stall the UI.
        // Cross-process contention therefore gets only a tiny try-lock window; the
        // caller keeps its last known state and a later activation/update retries.
        const DWORD wait = WaitForSingleObject(handle_, static_cast<DWORD>(options.lockTimeoutMs));
        acquired_ = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
    }

    ~ScopedNamedMutex() {
        if (acquired_ && handle_) ReleaseMutex(handle_);
        if (handle_) CloseHandle(handle_);
    }

    bool acquired() const noexcept { return acquired_; }

private:
    HANDLE handle_ = nullptr;
    bool acquired_ = false;
};

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int bytes = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
        nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string result(static_cast<std::size_t>(bytes), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
            result.data(), bytes, nullptr, nullptr) != bytes) {
        return {};
    }
    return result;
}

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int chars = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (chars <= 0) return {};
    std::wstring result(static_cast<std::size_t>(chars), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
            result.data(), chars) != chars) {
        return {};
    }
    return result;
}

std::wstring CanonicalPathForCache(const std::wstring& sourcePath) {
    if (sourcePath.empty()) return {};
    const DWORD required = GetFullPathNameW(sourcePath.c_str(), 0u, nullptr, nullptr);
    std::wstring full;
    if (required > 0u) {
        full.resize(static_cast<std::size_t>(required));
        const DWORD written = GetFullPathNameW(sourcePath.c_str(), required, full.data(), nullptr);
        if (written > 0u && written < required) full.resize(static_cast<std::size_t>(written));
        else full.clear();
    }
    if (full.empty()) full = sourcePath;
    for (wchar_t& ch : full) {
        if (ch == L'/') ch = L'\\';
    }
    return full;
}

std::uint64_t HashPathCaseInsensitive(const std::wstring& sourcePath) {
    constexpr std::uint64_t offset = 1469598103934665603ull;
    constexpr std::uint64_t prime = 1099511628211ull;
    std::uint64_t hash = offset;
    const std::wstring canonical = CanonicalPathForCache(sourcePath);
    for (const wchar_t value : canonical) {
        const std::uint32_t lowered = static_cast<std::uint32_t>(std::towlower(value));
        for (unsigned int shift = 0u; shift < sizeof(wchar_t) * 8u; shift += 8u) {
            hash ^= static_cast<std::uint8_t>((lowered >> shift) & 0xffu);
            hash *= prime;
        }
    }
    return hash;
}

std::wstring HexHash(std::uint64_t value) {
    wchar_t buffer[17]{};
    std::swprintf(buffer, std::size(buffer), L"%016llx", static_cast<unsigned long long>(value));
    return buffer;
}

std::string QuerySourceFingerprint(const std::wstring& sourcePath) {
    // Preserve the temporary-group store's old "handle query only" semantics:
    // failure on a virtual/network file must not silently turn into a weaker
    // persistent fingerprint.
    return FileIdentityFingerprintString(QueryFileIdentity(sourcePath, false));
}

bool ReadSmallFile(const std::wstring& path, std::string& bytes, std::size_t maximumBytes = 64u * 1024u) {
    bytes.clear();
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 ||
        static_cast<unsigned long long>(size.QuadPart) > maximumBytes) {
        CloseHandle(file);
        return false;
    }
    bytes.resize(static_cast<std::size_t>(size.QuadPart));
    DWORD read = 0u;
    const BOOL ok = ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
    CloseHandle(file);
    return ok && static_cast<std::size_t>(read) == bytes.size();
}

bool WriteSmallFileAtomically(const std::wstring& path, const std::string& bytes) {
    AtomicWriteOptions options;
    options.fileAttributes = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH;
    options.moveFlags = MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH;
    options.flushFileBuffers = true;
    return WriteFileAtomically(path, std::string_view(bytes), options);
}

std::wstring StateDirectoryPath() {
    if (::qiewer::test_hooks::ReadEnvironmentVariable(L"QIEWER_CONTROLLED_GUI_TEST", nullptr, 0u) > 0u) {
        wchar_t testRoot[32768]{};
        const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", testRoot,
            static_cast<DWORD>(std::size(testRoot)));
        if (length > 0u && length < std::size(testRoot))
            return (std::filesystem::path(testRoot) / L"temporary-group").wstring();
    }
    PWSTR localAppData = nullptr;
    std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData)) &&
        localAppData) {
        path = (std::filesystem::path(localAppData) / L"Qiewer").wstring();
    }
    if (localAppData) CoTaskMemFree(localAppData);
    if (path.empty()) {
        wchar_t buffer[MAX_PATH]{};
        const DWORD count = ::qiewer::test_hooks::ReadEnvironmentVariable(L"LOCALAPPDATA", buffer, MAX_PATH);
        if (count > 0u && count < MAX_PATH) {
            path = (std::filesystem::path(buffer) / L"Qiewer").wstring();
        }
    }
    return path;
}

std::wstring ThumbnailCacheDirectoryPath() {
    const std::wstring root = StateDirectoryPath();
    if (root.empty()) return {};
    return (std::filesystem::path(root) / L"temporary-group-thumbs").wstring();
}

std::wstring ThumbnailCacheMutexName() {
    std::wstring name(kTemporaryGroupThumbnailCacheMutexName);
    if (!IsControlledGuiTestEnvironment()) return name;
    const std::wstring controlledRoot = StateDirectoryPath();
    if (controlledRoot.empty()) return name;
    // Reuse the existing path hash only to isolate controlled fixture roots.
    // The cache identity remains the source-path hash and has no new manifest.
    return name + L".controlled." + HexHash(HashPathCaseInsensitive(controlledRoot));
}

TemporaryGroupStoreOptions ThumbnailCacheMutexOptions() {
    TemporaryGroupStoreOptions options;
    options.mutexName = ThumbnailCacheMutexName();
    return options;
}

std::wstring ThumbnailCacheImagePathInternal(const std::wstring& sourcePath) {
    const std::wstring directory = ThumbnailCacheDirectoryPath();
    if (directory.empty() || sourcePath.empty()) return {};
    return (std::filesystem::path(directory) /
        (HexHash(HashPathCaseInsensitive(sourcePath)) + L".jpg")).wstring();
}

std::wstring ThumbnailCacheMetaPathInternal(const std::wstring& sourcePath) {
    const std::wstring image = ThumbnailCacheImagePathInternal(sourcePath);
    return image.empty() ? std::wstring{} : image + L".meta";
}

void NormalizeState(TemporaryGroupState& state) {
    if (state.paths.size() > kTemporaryGroupMaximumItems) {
        state.paths.resize(kTemporaryGroupMaximumItems);
    }
    std::vector<std::wstring> unique;
    unique.reserve(state.paths.size());
    for (const std::wstring& path : state.paths) {
        if (path.empty()) continue;
        const auto duplicate = std::find_if(
            unique.begin(), unique.end(),
            [&](const std::wstring& candidate) {
                return _wcsicmp(candidate.c_str(), path.c_str()) == 0;
            });
        if (duplicate == unique.end()) unique.push_back(path);
    }
    state.paths = std::move(unique);
    if (!state.open) state.collapsed = false;
}

TemporaryGroupLoadResult MakeLoadResult(
    TemporaryGroupLoadStatus status, TemporaryGroupState state = {}) {
    TemporaryGroupLoadResult result;
    result.status = status;
    result.state = std::move(state);
    return result;
}

bool ParseUint64(std::string_view text, std::uint64_t& value) {
    if (text.empty()) return false;
    std::uint64_t parsed = 0u;
    for (const char digit : text) {
        if (digit < '0' || digit > '9') return false;
        const std::uint64_t numeric = static_cast<std::uint64_t>(digit - '0');
        if (parsed > (std::numeric_limits<std::uint64_t>::max() - numeric) / 10u) return false;
        parsed = parsed * 10u + numeric;
    }
    value = parsed;
    return true;
}

bool HasUnsupportedVersionHeader(const std::string& bytes) {
    constexpr std::string_view prefix = "QIEWER_TEMP_GROUP_V";
    if (bytes.rfind(prefix, 0u) != 0u) return false;
    const std::size_t end = bytes.find('\n', prefix.size());
    if (end == std::string::npos || end == prefix.size()) return false;
    std::uint64_t version = 0u;
    return ParseUint64(std::string_view(bytes).substr(prefix.size(), end - prefix.size()), version) &&
        version != 1u;
}

TemporaryGroupLoadResult ParseState(const std::string& bytes) {
    if (bytes.rfind(kTemporaryGroupHeader, 0u) != 0u) {
        return MakeLoadResult(HasUnsupportedVersionHeader(bytes)
                ? TemporaryGroupLoadStatus::Unsupported
                : TemporaryGroupLoadStatus::Corrupt);
    }
    TemporaryGroupState state;
    bool hasRevision = false;
    bool hasOpen = false;
    bool hasCollapsed = false;
    std::size_t cursor = sizeof(kTemporaryGroupHeader) - 1u;
    while (cursor < bytes.size()) {
        const std::size_t end = bytes.find('\n', cursor);
        const std::size_t length = (end == std::string::npos ? bytes.size() : end) - cursor;
        std::string line = bytes.substr(cursor, length);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) {
            // A trailing newline is produced by SerializeState. Ignore blank
            // lines so a hand-edited file can still be read without changing
            // the on-disk format.
        } else if (line.rfind("revision=", 0u) == 0u) {
            if (hasRevision || !ParseUint64(std::string_view(line).substr(9u), state.revision)) {
                return MakeLoadResult(TemporaryGroupLoadStatus::Corrupt);
            }
            hasRevision = true;
        } else if (line == "open=1" || line == "open=0") {
            if (hasOpen) return MakeLoadResult(TemporaryGroupLoadStatus::Corrupt);
            state.open = line.back() == '1';
            hasOpen = true;
        } else if (line == "collapsed=1" || line == "collapsed=0") {
            if (hasCollapsed) return MakeLoadResult(TemporaryGroupLoadStatus::Corrupt);
            state.collapsed = line.back() == '1';
            hasCollapsed = true;
        } else if (line.rfind("path=", 0u) == 0u) {
            const std::string encoded = line.substr(5u);
            const std::wstring path = Utf8ToWide(encoded);
            if (encoded.empty() || path.empty() || state.paths.size() >= kTemporaryGroupMaximumItems) {
                return MakeLoadResult(TemporaryGroupLoadStatus::Corrupt);
            }
            const auto duplicate = std::find_if(
                state.paths.begin(), state.paths.end(),
                [&](const std::wstring& candidate) {
                    return _wcsicmp(candidate.c_str(), path.c_str()) == 0;
                });
            if (duplicate != state.paths.end()) return MakeLoadResult(TemporaryGroupLoadStatus::Corrupt);
            state.paths.push_back(path);
        } else {
            return MakeLoadResult(TemporaryGroupLoadStatus::Corrupt);
        }
        if (end == std::string::npos) break;
        cursor = end + 1u;
    }
    if (!hasRevision || !hasOpen || !hasCollapsed) {
        return MakeLoadResult(TemporaryGroupLoadStatus::Corrupt);
    }
    NormalizeState(state);
    return MakeLoadResult(TemporaryGroupLoadStatus::Loaded, std::move(state));
}

std::string SerializeState(TemporaryGroupState state) {
    NormalizeState(state);
    std::string bytes(kTemporaryGroupHeader);
    bytes += "revision=" + std::to_string(state.revision) + "\n";
    bytes += state.open ? "open=1\n" : "open=0\n";
    bytes += state.collapsed ? "collapsed=1\n" : "collapsed=0\n";
    for (const std::wstring& path : state.paths) {
        const std::string encoded = WideToUtf8(path);
        if (!encoded.empty()) bytes += "path=" + encoded + "\n";
    }
    return bytes;
}

TemporaryGroupLoadResult LoadUnlocked(const std::wstring& path) {
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return MakeLoadResult(error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND
                ? TemporaryGroupLoadStatus::NotFound
                : TemporaryGroupLoadStatus::ReadError);
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) {
        CloseHandle(file);
        return MakeLoadResult(TemporaryGroupLoadStatus::ReadError);
    }
    if (size.QuadPart <= 0 || size.QuadPart > 256 * 1024) {
        CloseHandle(file);
        return MakeLoadResult(TemporaryGroupLoadStatus::Corrupt);
    }
    std::string bytes(static_cast<std::size_t>(size.QuadPart), '\0');
    DWORD read = 0u;
    const BOOL ok = ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
    CloseHandle(file);
    if (!ok || static_cast<std::size_t>(read) != bytes.size()) {
        return MakeLoadResult(TemporaryGroupLoadStatus::ReadError);
    }
    return ParseState(bytes);
}

bool SaveUnlocked(const std::wstring& path, const TemporaryGroupState& state) {
    const std::filesystem::path target(path);
    std::error_code error;
    std::filesystem::create_directories(target.parent_path(), error);
    if (error) return false;
    const std::string bytes = SerializeState(state);
    AtomicWriteOptions options;
    options.fileAttributes = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH;
    options.moveFlags = MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH;
    options.flushFileBuffers = true;
    return WriteFileAtomically(path, std::string_view(bytes), options);
}

}  // namespace

std::wstring TemporaryGroupStateFilePath() {
    return TemporaryGroupStateFilePath(TemporaryGroupStoreOptions{});
}

std::wstring TemporaryGroupStateFilePath(const TemporaryGroupStoreOptions& options) {
    if (!options.statePath.empty()) return options.statePath;
    const std::wstring directory = StateDirectoryPath();
    if (directory.empty()) return {};
    return (std::filesystem::path(directory) / L"temporary_group.dat").wstring();
}

TemporaryGroupLoadResult LoadTemporaryGroupStateResult(const TemporaryGroupStoreOptions& options) {
    const std::wstring path = TemporaryGroupStateFilePath(options);
    if (path.empty()) return MakeLoadResult(TemporaryGroupLoadStatus::ReadError);
    ScopedNamedMutex lock(options);
    if (!lock.acquired()) return MakeLoadResult(TemporaryGroupLoadStatus::Busy);
    return LoadUnlocked(path);
}

bool UpdateTemporaryGroupState(
    const std::function<void(TemporaryGroupState&)>& mutation,
    TemporaryGroupState& updatedState,
    const TemporaryGroupStoreOptions& options) {
    const std::wstring path = TemporaryGroupStateFilePath(options);
    if (path.empty() || !mutation) return false;
    ScopedNamedMutex lock(options);
    if (!lock.acquired()) return false;
    const TemporaryGroupLoadResult loaded = LoadUnlocked(path);
    if (!loaded.canMutate()) return false;
    TemporaryGroupState state = loaded.state;
    const std::uint64_t previousRevision = state.revision;
    mutation(state);
    NormalizeState(state);
    state.revision = previousRevision == std::numeric_limits<std::uint64_t>::max() ? 1u : previousRevision + 1u;
    if (!SaveUnlocked(path, state)) return false;
    updatedState = std::move(state);
    return true;
}

bool UpdateTemporaryGroupState(
    const std::function<void(TemporaryGroupState&)>& mutation,
    TemporaryGroupState& updatedState) {
    return UpdateTemporaryGroupState(mutation, updatedState, TemporaryGroupStoreOptions{});
}


std::wstring TemporaryGroupThumbnailCacheTemporaryPath(const std::wstring& sourcePath) {
    const std::wstring directory = ThumbnailCacheDirectoryPath();
    if (directory.empty()) return {};
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) return {};
    const std::wstring image = ThumbnailCacheImagePathInternal(sourcePath);
    if (image.empty()) return {};
    return image + L".write." + std::to_wstring(GetCurrentProcessId()) + L"." +
        std::to_wstring(GetTickCount64()) + L".jpg";
}

bool ResolveTemporaryGroupThumbnailCache(
    const std::wstring& sourcePath,
    std::wstring& cachedImagePath,
    std::string* sourceFingerprint) {
    cachedImagePath.clear();
    if (sourceFingerprint) sourceFingerprint->clear();
    const std::wstring canonical = CanonicalPathForCache(sourcePath);
    if (canonical.empty()) return false;
    ScopedNamedMutex cacheLock(ThumbnailCacheMutexOptions());
    if (!cacheLock.acquired()) return false;
    const std::string currentFingerprint = QuerySourceFingerprint(canonical);
    if (sourceFingerprint) *sourceFingerprint = currentFingerprint;
    const std::wstring imagePath = ThumbnailCacheImagePathInternal(canonical);
    const std::wstring metaPath = ThumbnailCacheMetaPathInternal(canonical);
    if (imagePath.empty() || metaPath.empty() ||
        GetFileAttributesW(imagePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    const std::string currentImageFingerprint = FileIdentityFingerprintString(
        QueryFileIdentity(imagePath, false));
    if (currentImageFingerprint.empty()) return false;
    std::string meta;
    if (!ReadSmallFile(metaPath, meta) || meta.rfind(kTemporaryGroupThumbnailHeader, 0u) != 0u) {
        return false;
    }
    std::string encodedPath;
    std::string storedFingerprint;
    std::string storedImageFingerprint;
    std::size_t cursor = sizeof(kTemporaryGroupThumbnailHeader) - 1u;
    while (cursor < meta.size()) {
        const std::size_t end = meta.find('\n', cursor);
        const std::size_t length = (end == std::string::npos ? meta.size() : end) - cursor;
        std::string line = meta.substr(cursor, length);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("path=", 0u) == 0u) encodedPath = line.substr(5u);
        else if (line.rfind("fingerprint=", 0u) == 0u) storedFingerprint = line.substr(12u);
        else if (line.rfind("image_fingerprint=", 0u) == 0u)
            storedImageFingerprint = line.substr(18u);
        if (end == std::string::npos) break;
        cursor = end + 1u;
    }
    const std::wstring storedPath = Utf8ToWide(encodedPath);
    if (storedPath.empty() || _wcsicmp(storedPath.c_str(), canonical.c_str()) != 0 ||
        storedFingerprint.empty() || storedImageFingerprint.empty()) {
        return false;
    }

    if (storedImageFingerprint != currentImageFingerprint ||
        (!currentFingerprint.empty() && storedFingerprint != currentFingerprint)) {
        DeleteFileW(imagePath.c_str());
        DeleteFileW(metaPath.c_str());
        return false;
    }
    // When the source is temporarily unavailable (detached drive/network path),
    // keep the last known fallback thumbnail, provided both fingerprints still
    // describe a complete pair. The UI overlays the missing-file state but does
    // not turn the cell blank. The mutex covers this validation only; returning
    // the path does not provide a read lease for a later consumer.
    cachedImagePath = imagePath;
    return true;
}

bool CommitTemporaryGroupThumbnailCache(
    const std::wstring& sourcePath,
    std::string_view expectedFingerprint,
    const std::wstring& temporaryImagePath) {
    const std::wstring canonical = CanonicalPathForCache(sourcePath);
    if (canonical.empty() || expectedFingerprint.empty() || temporaryImagePath.empty()) return false;
    ScopedNamedMutex cacheLock(ThumbnailCacheMutexOptions());
    if (!cacheLock.acquired()) {
        DeleteFileW(temporaryImagePath.c_str());
        return false;
    }
    const std::string currentFingerprint = QuerySourceFingerprint(canonical);
    if (currentFingerprint.empty() || std::string_view(currentFingerprint) != expectedFingerprint) {
        DeleteFileW(temporaryImagePath.c_str());
        return false;
    }
    const std::wstring imagePath = ThumbnailCacheImagePathInternal(canonical);
    const std::wstring metaPath = ThumbnailCacheMetaPathInternal(canonical);
    const std::wstring directory = ThumbnailCacheDirectoryPath();
    if (imagePath.empty() || metaPath.empty() || directory.empty()) {
        DeleteFileW(temporaryImagePath.c_str());
        return false;
    }
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error || !MoveFileExW(
            temporaryImagePath.c_str(), imagePath.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporaryImagePath.c_str());
        return false;
    }
    const std::string imageFingerprint = FileIdentityFingerprintString(
        QueryFileIdentity(imagePath, false));
    if (imageFingerprint.empty()) {
        DeleteFileW(imagePath.c_str());
        DeleteFileW(metaPath.c_str());
        return false;
    }
    std::string meta(kTemporaryGroupThumbnailHeader);
    meta += "path=" + WideToUtf8(canonical) + "\n";
    meta += "fingerprint=" + currentFingerprint + "\n";
    meta += "image_fingerprint=" + imageFingerprint + "\n";
    if (!WriteSmallFileAtomically(metaPath, meta)) {
        DeleteFileW(imagePath.c_str());
        DeleteFileW(metaPath.c_str());
        return false;
    }
    return true;
}

void RemoveTemporaryGroupThumbnailCache(const std::wstring& sourcePath) {
    ScopedNamedMutex cacheLock(ThumbnailCacheMutexOptions());
    if (!cacheLock.acquired()) return;
    const std::wstring imagePath = ThumbnailCacheImagePathInternal(sourcePath);
    const std::wstring metaPath = ThumbnailCacheMetaPathInternal(sourcePath);
    if (!imagePath.empty()) DeleteFileW(imagePath.c_str());
    if (!metaPath.empty()) DeleteFileW(metaPath.c_str());
}

void ClearTemporaryGroupThumbnailCache() {
    const std::wstring directory = ThumbnailCacheDirectoryPath();
    if (directory.empty()) return;
    ScopedNamedMutex cacheLock(ThumbnailCacheMutexOptions());
    if (!cacheLock.acquired()) return;
    std::error_code error;
    std::filesystem::remove_all(directory, error);
}

void CleanupTemporaryGroupThumbnailCacheArtifacts() {
    const std::wstring directory = ThumbnailCacheDirectoryPath();
    if (directory.empty()) return;
    std::error_code error;
    if (!std::filesystem::exists(directory, error) || error) return;
    const auto now = std::filesystem::file_time_type::clock::now();
    constexpr auto maximumAge = std::chrono::hours(24);
    for (std::filesystem::directory_iterator it(directory, error), finish;
         !error && it != finish; it.increment(error)) {
        if (!it->is_regular_file(error) || error) { error.clear(); continue; }
        const std::wstring name = it->path().filename().wstring();
        if (name.find(L".write.") == std::wstring::npos &&
            name.find(L".tmp.") == std::wstring::npos) continue;
        const auto modified = it->last_write_time(error);
        if (error) { error.clear(); continue; }
        if (now - modified < maximumAge) continue;
        std::filesystem::remove(it->path(), error);
        error.clear();
    }
}


}  // namespace fasticc
