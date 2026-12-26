#include "test_hooks.h"
#include "settings_persistence.h"
#include "atomic_file_writer.h"
#include "file_associations.h"
#include "file_commit_transaction.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cwctype>
#include <dpapi.h>
#include <filesystem>
#include <limits>
#include <shlobj.h>

namespace fasticc {
namespace {

constexpr std::uint32_t kWindowStateMagic = 0x444E5751u; // "QWND"
constexpr std::uint32_t kWindowStateVersion = 1u;
constexpr DWORD kSettingsLoadLockWaitMs = 250u;
constexpr DWORD kSettingsSaveLockWaitMs = 0u;

// The profile APIs open the temporary path themselves.  Keep this creator
// handle open to deny delete/rename, but do not request DELETE access on it:
// profile APIs are allowed to open the same file with their normal read/write
// sharing contract.  Any cleanup after closing is still identity-bound.
class SettingsOwnedTemporaryFile final {
public:
    SettingsOwnedTemporaryFile() noexcept = default;
    ~SettingsOwnedTemporaryFile() noexcept { (void)Abandon(); }

    SettingsOwnedTemporaryFile(const SettingsOwnedTemporaryFile&) = delete;
    SettingsOwnedTemporaryFile& operator=(const SettingsOwnedTemporaryFile&) = delete;

    static bool CreateAt(const std::wstring& path, SettingsOwnedTemporaryFile& result) noexcept {
        if (!result.path_.empty() || result.handle_ != INVALID_HANDLE_VALUE || path.empty()) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return false;
        }
        HANDLE handle = CreateFileW(path.c_str(),
            GENERIC_READ | GENERIC_WRITE | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return false;
        const FileIdentityRecord identity = QueryFileHandleIdentity(handle);
        if (!identity.valid || !identity.hasStableFileId) {
            const DWORD errorCode = GetLastError() ? GetLastError() : ERROR_INVALID_DATA;
            CloseHandle(handle);
            SetLastError(errorCode);
            return false;
        }
        try {
            result.path_ = path;
            result.identity_ = identity;
        } catch (...) {
            CloseHandle(handle);
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return false;
        }
        result.handle_ = handle;
        return true;
    }

    HANDLE handle() const noexcept { return handle_; }

    bool CaptureIdentity(FileIdentityRecord* captured = nullptr) noexcept {
        if (handle_ == INVALID_HANDLE_VALUE) {
            SetLastError(ERROR_INVALID_HANDLE);
            return false;
        }
        const FileIdentityRecord identity = QueryFileHandleIdentity(handle_);
        if (!identity.valid || !identity.hasStableFileId) {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }
        try {
            identity_ = identity;
            if (captured) *captured = identity;
        } catch (...) {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return false;
        }
        return true;
    }

    bool CloseForExternalCommit() noexcept {
        if (handle_ != INVALID_HANDLE_VALUE) {
            if (!CloseHandle(handle_)) return false;
            handle_ = INVALID_HANDLE_VALUE;
        }
        externalCommit_ = true;
        return true;
    }

    bool Abandon() noexcept {
        if (externalCommit_ && handle_ == INVALID_HANDLE_VALUE) return true;
        if (handle_ != INVALID_HANDLE_VALUE) {
            const FileIdentityRecord current = QueryFileHandleIdentity(handle_);
            if (current.valid && current.hasStableFileId) {
                try {
                    identity_ = current;
                } catch (...) {
                    // Keep the creation/final identity already retained.  A
                    // mismatch below fails closed rather than deleting by path.
                }
            }
            if (!CloseForExternalCommit()) return false;
        }
        if (path_.empty() || !identity_.valid || !identity_.hasStableFileId) {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }
        return FileCommitTransaction::DeleteOwnedFile(path_, identity_);
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    std::wstring path_;
    FileIdentityRecord identity_{};
    bool externalCommit_ = false;
};

std::wstring NormalizeIniToken(std::wstring_view text) {
    std::wstring result(text);
    std::transform(result.begin(), result.end(), result.begin(), [](wchar_t value) {
        return static_cast<wchar_t>(std::towlower(value));
    });
    return result;
}

std::wstring Trim(std::wstring_view value) {
    std::size_t first = 0;
    while (first < value.size() && std::iswspace(value[first])) ++first;
    std::size_t last = value.size();
    while (last > first && std::iswspace(value[last - 1u])) --last;
    return std::wstring(value.substr(first, last - first));
}

std::wstring Unquote(std::wstring value) {
    if (value.size() >= 2u &&
        ((value.front() == L'\"' && value.back() == L'\"') ||
            (value.front() == L'\'' && value.back() == L'\''))) {
        return value.substr(1u, value.size() - 2u);
    }
    return value;
}

int ClampInt(const SettingsIniDocument& document, const wchar_t* section, const wchar_t* key,
    int fallback, int lower, int upper) {
    return std::clamp(document.GetInt(section, key, fallback), lower, upper);
}

std::uint16_t DecodeShortcutBinding(const SettingsIniDocument& document,
    const ShortcutDefinition& definition, std::uint16_t fallback, bool& malformed, bool& present) {
    // A missing key is an ordinary first-run/older-version case.  A present but
    // malformed or reserved value is different: it invalidates the complete
    // effective shortcut group below, so one bad field cannot silently create a
    // new collision with another user value.
    constexpr wchar_t kMissing[] = L"\x01QIEWER_SHORTCUT_MISSING";
    const std::wstring rawText = document.Get(L"Shortcuts", definition.iniKey, kMissing);
    present = rawText != kMissing;
    if (!present) return fallback;
    const std::wstring value = Trim(rawText);
    if (value.empty()) {
        malformed = true;
        return fallback;
    }
    wchar_t* end = nullptr;
    const unsigned long parsed = std::wcstoul(value.c_str(), &end, 10);
    if (!end || end == value.c_str() || *end != L'\0' || parsed > 0xfffful) {
        malformed = true;
        return fallback;
    }
    const auto binding = static_cast<std::uint16_t>(parsed);
    if (binding == 0u && definition.optional) return binding;
    if (ValidateShortcutBinding(binding) != ShortcutBindingStatus::Valid) {
        malformed = true;
        return fallback;
    }
    return binding;
}

void RestoreDefaultShortcutGroup(AppSettings& settings) {
    const AppSettings defaults;
    for (const auto& definition : kShortcutDefinitions) settings.*definition.member = defaults.*definition.member;
}

bool ShortcutGroupChanged(const AppSettings& current, const AppSettings* baseline) noexcept {
    if (!baseline) return true;
    return std::any_of(kShortcutDefinitions.begin(), kShortcutDefinitions.end(),
        [&](const auto& definition) { return current.*definition.member != baseline->*definition.member; });
}

std::wstring FormatAutoHideSeconds(double value) {
    wchar_t text[32]{};
    swprintf_s(text, L"%.2f", std::clamp(value, 0.1, 10.0));
    std::wstring result(text);
    while (result.size() > 1u && result.back() == L'0') result.pop_back();
    if (!result.empty() && result.back() == L'.') result.pop_back();
    return result;
}

void StoreLe32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    for (std::size_t index = 0; index < 4u; ++index) {
        bytes[offset + index] = static_cast<std::uint8_t>((value >> (index * 8u)) & 0xffu);
    }
}

std::uint32_t LoadLe32(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    std::uint32_t value = 0u;
    for (std::size_t index = 0; index < 4u; ++index) {
        value |= static_cast<std::uint32_t>(bytes[offset + index]) << (index * 8u);
    }
    return value;
}

std::uint32_t WindowStateChecksum(const std::vector<std::uint8_t>& bytes) noexcept {
    std::uint32_t hash = 2166136261u;
    for (std::size_t index = 0; index < 28u; ++index) {
        hash ^= bytes[index];
        hash *= 16777619u;
    }
    return hash;
}

#define QIEWER_MERGE_FIELD(field) \
    do { if (!baseline || current.field != baseline->field) merged.field = current.field; } while (false)

constexpr std::array<const wchar_t*, 11> kIniSections = {
    L"Playback", L"Editing", L"General", L"Viewing", L"Interaction", L"Performance",
    L"Session", L"OCR", L"Compression", L"Window", L"Shortcuts"};

std::wstring KnownFolderLocalAppData() {
    PWSTR path = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &path)) && path) {
        result = path;
    }
    CoTaskMemFree(path);
    return result.empty() ? L"." : result;
}

std::wstring ControlledGuiTestRoot() {
    constexpr wchar_t variable[] = L"QIEWER_CONTROLLED_GUI_TEST_ROOT";
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(variable, nullptr, 0u);
    if (length == 0u) return {};
    std::vector<wchar_t> buffer(static_cast<std::size_t>(length), L'\0');
    const DWORD copied = ::qiewer::test_hooks::ReadEnvironmentVariable(variable, buffer.data(), length);
    return copied == 0u || copied >= length ? std::wstring{} : std::wstring(buffer.data(), copied);
}

std::uint32_t StablePathHash(std::wstring_view path) noexcept {
    std::uint32_t hash = 2166136261u;
    for (wchar_t character : path) {
        const wchar_t normalized = static_cast<wchar_t>(std::towlower(character));
        hash ^= static_cast<std::uint8_t>(normalized & 0xffu);
        hash *= 16777619u;
        hash ^= static_cast<std::uint8_t>((static_cast<unsigned int>(normalized) >> 8u) & 0xffu);
        hash *= 16777619u;
    }
    return hash;
}

enum class SettingsIniFileStatus { Missing, Valid, Invalid, IoError };

// Validate the original on a read handle that denies concurrent writes and
// rename. Capture its identity here, not after parsing or making a backup.
SettingsIniFileStatus InspectSettingsIni(const std::wstring& path, FileIdentityRecord& identity) {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND
            ? SettingsIniFileStatus::Missing : SettingsIniFileStatus::IoError;
    }
    struct HandleGuard { HANDLE value; ~HandleGuard() { CloseHandle(value); } } guard{handle};
    BY_HANDLE_FILE_INFORMATION info{};
    identity = QueryFileHandleIdentity(handle);
    if (!GetFileInformationByHandle(handle, &info) || !identity.valid || !identity.hasStableFileId ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        return SettingsIniFileStatus::IoError;
    }
    const auto size = identity.fileSize;
    if (size < 2u || size % 2u != 0u) return SettingsIniFileStatus::Invalid;
    // An unexpectedly huge file is not safe to parse or overwrite.
    constexpr std::uint64_t maximumIniBytes = 32u * 1024u * 1024u;
    if (size > maximumIniBytes) return SettingsIniFileStatus::IoError;
    std::wstring text(static_cast<std::size_t>(size / 2u), L'\0');
    DWORD read = 0;
    if (!ReadFile(handle, text.data(), static_cast<DWORD>(size), &read, nullptr) || read != size)
        return SettingsIniFileStatus::IoError;
    if (text.front() != L'\uFEFF') return SettingsIniFileStatus::Invalid;
    // Reject embedded NUL, a second BOM, and incomplete surrogate pairs.
    for (std::size_t i = 1u; i < text.size(); ++i) {
        const auto ch = static_cast<unsigned>(text[i]);
        if (ch == 0u || ch == 0xFEFFu || ch == 0xFFFEu) return SettingsIniFileStatus::Invalid;
        if (ch >= 0xD800u && ch <= 0xDBFFu) {
            if (++i >= text.size() || text[i] < 0xDC00u || text[i] > 0xDFFFu)
                return SettingsIniFileStatus::Invalid;
        } else if (ch >= 0xDC00u && ch <= 0xDFFFu) return SettingsIniFileStatus::Invalid;
    }
    bool inSection = false;
    bool foundSection = false;
    std::size_t cursor = 1u;
    while (cursor < text.size()) {
        const auto end = text.find_first_of(L"\r\n", cursor);
        const std::wstring line = Trim(std::wstring_view(text).substr(cursor,
            end == std::wstring::npos ? text.size() - cursor : end - cursor));
        if (!line.empty() && line.front() != L';' && line.front() != L'#') {
            if (line.front() == L'[') {
                if (line.size() < 3u || line.back() != L']' ||
                    Trim(std::wstring_view(line).substr(1u, line.size() - 2u)).empty())
                    return SettingsIniFileStatus::Invalid;
                inSection = foundSection = true;
            } else {
                const auto equals = line.find(L'=');
                if (!inSection || equals == std::wstring::npos ||
                    Trim(std::wstring_view(line).substr(0, equals)).empty())
                    return SettingsIniFileStatus::Invalid;
            }
        }
        if (end == std::wstring::npos) break;
        cursor = end + 1u;
    }
    return foundSection ? SettingsIniFileStatus::Valid : SettingsIniFileStatus::Invalid;
}

SettingsIniDocument ReadProfileDocument(const std::wstring& path) {
    SettingsIniDocument document;
    std::vector<wchar_t> buffer(4096u, L'\0');
    for (const wchar_t* section : kIniSections) {
        for (;;) {
            std::fill(buffer.begin(), buffer.end(), L'\0');
            const DWORD copied = GetPrivateProfileSectionW(section, buffer.data(),
                static_cast<DWORD>(buffer.size()), path.c_str());
            if (copied < buffer.size() - 2u || buffer.size() >= 65536u) break;
            buffer.resize((std::min)(std::size_t{65536u}, buffer.size() * 2u), L'\0');
        }
        const wchar_t* item = buffer.data();
        while (*item != L'\0') {
            const wchar_t* equals = std::wcschr(item, L'=');
            if (equals && equals != item) {
                std::wstring value(equals + 1);
                document.Set(section, std::wstring(item, equals), Unquote(std::move(value)));
            }
            item += std::wcslen(item) + 1u;
        }
    }
    return document;
}

int HexValue(wchar_t value) noexcept {
    if (value >= L'0' && value <= L'9') return value - L'0';
    if (value >= L'a' && value <= L'f') return value - L'a' + 10;
    if (value >= L'A' && value <= L'F') return value - L'A' + 10;
    return -1;
}

bool ProtectSecretForStorage(const std::wstring& secret, std::wstring& stored) {
    stored.clear();
    if (secret.empty()) return true;
    DATA_BLOB input{};
    input.pbData = reinterpret_cast<BYTE*>(const_cast<wchar_t*>(secret.data()));
    input.cbData = static_cast<DWORD>(secret.size() * sizeof(wchar_t));
    DATA_BLOB output{};
    if (!CryptProtectData(&input, L"Qiewer OCR SecretKey", nullptr, nullptr, nullptr,
            CRYPTPROTECT_UI_FORBIDDEN, &output)) return false;
    static constexpr wchar_t hex[] = L"0123456789ABCDEF";
    stored.assign(L"DPAPI:");
    stored.reserve(stored.size() + static_cast<std::size_t>(output.cbData) * 2u);
    for (DWORD index = 0; index < output.cbData; ++index) {
        stored.push_back(hex[output.pbData[index] >> 4u]);
        stored.push_back(hex[output.pbData[index] & 0x0fu]);
    }
    LocalFree(output.pbData);
    return true;
}

std::wstring UnprotectSecretFromStorage(const std::wstring& stored, bool* legacyPlaintext,
    bool* decodeFailed) {
    if (legacyPlaintext) *legacyPlaintext = false;
    if (decodeFailed) *decodeFailed = false;
    if (stored.empty()) return {};
    constexpr std::wstring_view prefix = L"DPAPI:";
    if (stored.compare(0u, prefix.size(), prefix) != 0) {
        if (legacyPlaintext) *legacyPlaintext = true;
        return stored;
    }
    const auto failed = [&]() {
        if (decodeFailed) *decodeFailed = true;
        return std::wstring{};
    };
    const std::wstring_view hex(stored.c_str() + prefix.size(), stored.size() - prefix.size());
    if (hex.empty() || (hex.size() & 1u) != 0u) return failed();
    std::vector<BYTE> encrypted(hex.size() / 2u);
    for (std::size_t index = 0; index < encrypted.size(); ++index) {
        const int high = HexValue(hex[index * 2u]);
        const int low = HexValue(hex[index * 2u + 1u]);
        if (high < 0 || low < 0) return failed();
        encrypted[index] = static_cast<BYTE>((high << 4) | low);
    }
    DATA_BLOB input{};
    input.pbData = encrypted.data(); input.cbData = static_cast<DWORD>(encrypted.size());
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
            CRYPTPROTECT_UI_FORBIDDEN, &output)) return failed();
    std::wstring secret;
    if (output.cbData % sizeof(wchar_t) != 0u || (output.cbData != 0u && !output.pbData)) {
        if (output.pbData && output.cbData) SecureZeroMemory(output.pbData, output.cbData);
        LocalFree(output.pbData);
        return failed();
    }
    if (output.pbData && output.cbData) {
        secret.assign(reinterpret_cast<const wchar_t*>(output.pbData), output.cbData / sizeof(wchar_t));
    }
    if (output.pbData && output.cbData) SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return secret;
}

bool ReadWindowStateFile(const std::wstring& path, AppSettings& settings) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    std::vector<std::uint8_t> bytes(kWindowPlacementRecordSize);
    DWORD read = 0;
    const BOOL ok = ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
    CloseHandle(file);
    return ok && read == bytes.size() && DecodeWindowPlacement(bytes, settings);
}

bool WriteWindowStateFile(const std::wstring& path, const AppSettings& settings, unsigned long sequence) {
    (void)sequence;
    const std::vector<std::uint8_t> bytes = EncodeWindowPlacement(settings);
    if (bytes.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
    if (error) return false;
    AtomicWriteOptions options;
    options.shareMode = FILE_SHARE_READ;
    options.fileAttributes = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH;
    options.moveFlags = MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH;
    options.flushFileBuffers = true;
    return WriteFileAtomically(path, bytes, options);
}

}  // namespace

std::wstring SettingsIniDocument::Get(std::wstring_view section, std::wstring_view key,
    std::wstring_view fallback) const {
    const auto foundSection = sections_.find(NormalizeIniToken(section));
    if (foundSection == sections_.end()) return std::wstring(fallback);
    const auto foundValue = foundSection->second.find(NormalizeIniToken(key));
    return foundValue == foundSection->second.end() ? std::wstring(fallback) : foundValue->second;
}

int SettingsIniDocument::GetInt(std::wstring_view section, std::wstring_view key, int fallback) const {
    const std::wstring value = Get(section, key);
    if (value.empty()) return fallback;
    wchar_t* end = nullptr;
    errno = 0;
    const long parsed = std::wcstol(value.c_str(), &end, 10);
    while (end && *end && std::iswspace(*end)) ++end;
    if (errno == ERANGE || !end || end == value.c_str() || *end != L'\0' ||
        parsed < std::numeric_limits<int>::min() ||
        parsed > std::numeric_limits<int>::max()) {
        return fallback;
    }
    return static_cast<int>(parsed);
}

void SettingsIniDocument::Set(std::wstring_view section, std::wstring_view key, std::wstring value) {
    sections_[NormalizeIniToken(section)][NormalizeIniToken(key)] = std::move(value);
}

SettingsIniDocument ParseSettingsIni(std::wstring_view text) {
    SettingsIniDocument document;
    std::wstring section;
    std::size_t cursor = 0;
    while (cursor <= text.size()) {
        const std::size_t end = text.find_first_of(L"\r\n", cursor);
        const std::wstring line = Trim(text.substr(cursor, end == std::wstring_view::npos ?
            text.size() - cursor : end - cursor));
        if (!line.empty() && line.front() != L';' && line.front() != L'#') {
            if (line.front() == L'[' && line.back() == L']' && line.size() >= 3u) {
                section = Trim(std::wstring_view(line).substr(1u, line.size() - 2u));
            } else if (!section.empty()) {
                const std::size_t equals = line.find(L'=');
                if (equals != std::wstring::npos && equals != 0u) {
                    const std::wstring key = Trim(std::wstring_view(line).substr(0u, equals));
                    if (!key.empty()) {
                        document.Set(section, key, Unquote(Trim(std::wstring_view(line).substr(equals + 1u))));
                    }
                }
            }
        }
        if (end == std::wstring_view::npos) break;
        cursor = end + 1u;
        if (text[end] == L'\r' && cursor < text.size() && text[cursor] == L'\n') ++cursor;
    }
    return document;
}

std::wstring SerializeSettingsIni(const SettingsIniDocument& document) {
    std::wstring result;
    for (const auto& [section, values] : document.sections_) {
        result += L"[" + section + L"]\r\n";
        for (const auto& [key, value] : values) result += key + L"=" + value + L"\r\n";
        result += L"\r\n";
    }
    return result;
}

AppSettings DecodeSettingsIni(const SettingsIniDocument& document, bool* shortcutGroupFallback) {
    if (shortcutGroupFallback) *shortcutGroupFallback = false;
    AppSettings settings;
    settings.lastSequenceFps = ClampInt(document, L"Playback", L"DefaultFps", 30, 1, 240);
    settings.cropJpegQuality = ClampInt(document, L"Editing", L"CropJpegQuality", 95, 60, 100);
    settings.quickJpegQuality = ClampInt(document, L"Compression", L"QuickJpegQuality", 90, 1, 100);
    settings.quickPngQuality = ClampInt(document, L"Compression", L"QuickPngQuality", 90, 1, 100);
    settings.sequenceAutoLoop = document.GetInt(L"Playback", L"AutoLoop", 1) != 0;
    settings.preferRasterCompanion = document.GetInt(L"General", L"PreferRasterCompanion", 1) != 0;
    settings.openPreferredRawJpegMember = document.GetInt(L"General", L"OpenPreferredRawJpegMember", 1) != 0;
    settings.rawJpegPreviewNoticeShown = document.GetInt(L"General", L"RawJpegPreviewNoticeShown", 0) != 0;
    {
        const auto parseUint32 = [&](const wchar_t* key) -> std::uint32_t {
            const std::wstring raw = Trim(document.Get(L"General", key));
            if (raw.empty()) return 0u;
            wchar_t* end = nullptr;
            const unsigned long parsed = std::wcstoul(raw.c_str(), &end, 10);
            if (!end || end == raw.c_str() || *end != L'\0') return 0u;
            return static_cast<std::uint32_t>(parsed);
        };
        settings.onboardingWelcomeVersion = parseUint32(L"OnboardingWelcomeVersion");
        settings.onboardingModeTipsMask = parseUint32(L"OnboardingModeTipsMask");
    }
    const int defaultsRevision = document.GetInt(L"General", L"DefaultsRevision", 0);
    // Migrate the old opt-in default once. Later explicit opt-outs are retained.
    settings.rawJpegGroupBrowse = defaultsRevision < 540 ||
        document.GetInt(L"General", L"RawJpegGroupBrowse", 1) != 0;
    settings.overwriteOriginal = document.GetInt(L"Editing", L"OverwriteOriginal", 0) != 0;
    settings.saveOpaqueAsJpeg = document.GetInt(L"Editing", L"SaveOpaqueAsJpeg", 1) != 0;
    settings.lastSaveCopyDirectory = document.Get(L"Editing", L"LastSaveCopyDirectory");
    settings.editDefaultSaveFormat = ClampInt(document, L"Editing", L"EditDefaultSaveFormat", 0, 0, 5);
    settings.rotateAutoSave = defaultsRevision >= 470 && document.GetInt(L"Editing", L"RotateAutoSave", 0) != 0;
    settings.autoFit = document.GetInt(L"Viewing", L"AutoFit", 1) != 0;
    settings.fileDetailsHidden = document.GetInt(L"Viewing", L"FileDetailsHidden", 0) != 0;
    settings.thumbnailSidebarExpanded = document.GetInt(L"Viewing", L"ThumbnailSidebarExpanded", settings.fileDetailsHidden ? 0 : 1) != 0;
    settings.thumbnailSidebarWidth = ClampInt(document, L"Viewing", L"ThumbnailSidebarWidth", 280, 240, 340);
    settings.thumbnailSortMode = ClampInt(document, L"Viewing", L"ThumbnailSortMode", 0, 0, 18);
    settings.thumbnailSizeMode = ClampInt(document, L"Viewing", L"ThumbnailSizeMode", 1, 0, 2);
    {
        const int customCellDip = document.GetInt(L"Viewing", L"ThumbnailCustomCellDip", 0);
        settings.thumbnailCustomCellDip = customCellDip > 0 ? std::clamp(customCellDip, 84, 520) : 0;
    }
    settings.thumbnailRecentFolders = document.Get(L"Viewing", L"ThumbnailRecentFolders");
    settings.thumbnailFrequentFolders = document.Get(L"Viewing", L"ThumbnailFrequentFolders");
    settings.thumbnailFavoriteFolders = document.Get(L"Viewing", L"ThumbnailFavoriteFolders");
    settings.toolbarShowOnStartup =
        document.GetInt(L"Viewing", L"ToolbarShowOnStartup", settings.toolbarShowOnStartup) != 0;
    settings.toolbarAutoHideEnabled = document.GetInt(L"Viewing", L"ToolbarAutoHideEnabled", 1) != 0;
    const std::wstring autoHide = document.Get(L"Viewing", L"ToolbarAutoHideSeconds");
    wchar_t* end = nullptr;
    const double parsedAutoHide = std::wcstod(autoHide.c_str(), &end);
    if (end != autoHide.c_str() && std::isfinite(parsedAutoHide)) {
        settings.toolbarAutoHideSeconds = std::clamp(std::round(parsedAutoHide * 100.0) / 100.0, 0.1, 10.0);
    }
    settings.rightMouseGestures = document.GetInt(L"Interaction", L"RightMouseGestures", 1) != 0;
    settings.showGestureResultHint = document.GetInt(L"Interaction", L"ShowGestureResultHint", 1) != 0;
    settings.preserveTemporaryGroup = document.GetInt(L"Interaction", L"PreserveTemporaryGroup", 1) != 0;
    settings.compareDefaultSync = document.GetInt(L"Interaction", L"CompareDefaultSync", 1) != 0;
    settings.rememberZoomMode = document.GetInt(L"Viewing", L"RememberZoomMode", 0) != 0;
    settings.confirmDelete = document.GetInt(L"Interaction", L"ConfirmDelete", settings.confirmDelete) != 0;
    settings.autoRefreshExternalChanges = document.GetInt(L"Interaction", L"AutoRefreshExternalChanges", 1) != 0;
    settings.uiAnimations = document.GetInt(L"Viewing", L"UiAnimations", 1) != 0;
    settings.showModeHelpButton = document.GetInt(L"Viewing", L"ShowModeHelpButton", 1) != 0;
    bool malformedShortcutGroup = false;
    std::array<bool, kShortcutDefinitions.size()> storedShortcuts{};
    for (std::size_t index = 0u; index < kShortcutDefinitions.size(); ++index) {
        const auto& definition = kShortcutDefinitions[index];
        settings.*definition.member = DecodeShortcutBinding(document, definition,
            settings.*definition.member, malformedShortcutGroup, storedShortcuts[index]);
        if (defaultsRevision < 550 && storedShortcuts[index] && settings.*definition.member == 0u &&
            (definition.action == ShortcutAction::RotateLeft || definition.action == ShortcutAction::RotateRight)) {
            settings.*definition.member = AppSettings{}.*definition.member;
            storedShortcuts[index] = false;
        }
    }
    for (std::size_t index = 0u; index < kShortcutDefinitions.size(); ++index) {
        const auto& definition = kShortcutDefinitions[index];
        auto& binding = settings.*definition.member;
        if (storedShortcuts[index] || !definition.optional || binding == 0u) continue;
        // An upgrade must keep the user's previously saved combination when a
        // newly introduced action would otherwise take the same default key.
        for (std::size_t existing = 0u; existing < kShortcutDefinitions.size(); ++existing) {
            if (!storedShortcuts[existing] ||
                (definition.scopeMask & kShortcutDefinitions[existing].scopeMask) == 0u ||
                ShortcutBindingAt(settings, existing) != binding) continue;
            binding = 0u;
            break;
        }
    }
    if (!ValidateShortcutSet(settings).valid) malformedShortcutGroup = true;
    if (malformedShortcutGroup) {
        RestoreDefaultShortcutGroup(settings);
        if (shortcutGroupFallback) *shortcutGroupFallback = true;
    }
    settings.startMaximized = document.GetInt(L"Window", L"StartMaximized", 1) != 0;
    settings.openLastSessionOnStartup = document.GetInt(L"Session", L"OpenLastOnStartup", 0) != 0;
    settings.autoSaveEdits = document.GetInt(L"Editing", L"AutoSaveEdits", 0) != 0;
    settings.replaceSourceAfterFormatChange = document.GetInt(L"Editing", L"ReplaceSourceAfterFormatChange", 0) != 0;
    settings.chromaLastCombineMode = ClampInt(document, L"Editing", L"ChromaLastCombineMode", 0, 0, 2);
    settings.wheelBehavior = ClampInt(document, L"Interaction", L"WheelBehavior", 0, 0, 2);
    settings.staticImageEditorExecutable = document.Get(L"Editing", L"StaticEditorExecutable",
        document.Get(L"Editing", L"EditorExecutable"));
    settings.rawEditorExecutable = document.Get(L"Editing", L"RawEditorExecutable");
    settings.psdEditorExecutable = document.Get(L"Editing", L"PsdEditorExecutable");
    settings.aiEditorExecutable = document.Get(L"Editing", L"AiEditorExecutable");
    settings.lastViewedPath = document.Get(L"Session", L"LastViewedPath");
    settings.normalWindowPlacementValid = document.GetInt(L"Window", L"NormalPlacementValid", 0) != 0;
    settings.normalWindowLeft = document.GetInt(L"Window", L"NormalLeft", 0);
    settings.normalWindowTop = document.GetInt(L"Window", L"NormalTop", 0);
    settings.normalWindowWidth = ClampInt(document, L"Window", L"NormalWidth", 1280, 320, 32767);
    settings.normalWindowHeight = ClampInt(document, L"Window", L"NormalHeight", 820, 240, 32767);
    settings.normalWindowDpi = ClampInt(document, L"Window", L"NormalDpi", 96, 48, 768);
    settings.ocrEngine = ClampInt(document, L"OCR", L"Engine", 0, 0, 1);
    settings.ocrSecretId = document.Get(L"OCR", L"SecretId");
    settings.ocrSecretKey = document.Get(L"OCR", L"SecretKey");
    const std::wstring mask = document.Get(L"General", L"AssociationExtensionMask");
    wchar_t* maskEnd = nullptr;
    const unsigned long long parsedMask = std::wcstoull(mask.c_str(), &maskEnd, 10);
    if (maskEnd && maskEnd != mask.c_str() && *maskEnd == L'\0') {
        settings.associationExtensionMask = static_cast<std::uint64_t>(parsedMask) & AllAssociationExtensionMask();
    }
    if (defaultsRevision < 490) settings.associationExtensionMask &=
        ~((std::uint64_t{1} << 19) | (std::uint64_t{1} << 20) | (std::uint64_t{1} << 51));
    settings.editorAutoDetectionCompleted = document.GetInt(L"Editing", L"EditorAutoDetectionCompleted", 0) != 0;
    return settings;
}

SettingsIniDocument EncodeSettingsIni(const AppSettings& settings) {
    SettingsIniDocument document;
#define QIEWER_STORE(section, key, field) document.Set(section, key, std::to_wstring(settings.field))
    QIEWER_STORE(L"Playback", L"DefaultFps", lastSequenceFps);
    document.Set(L"Playback", L"AutoLoop", settings.sequenceAutoLoop ? L"1" : L"0");
    QIEWER_STORE(L"Editing", L"CropJpegQuality", cropJpegQuality);
    QIEWER_STORE(L"Compression", L"QuickJpegQuality", quickJpegQuality);
    QIEWER_STORE(L"Compression", L"QuickPngQuality", quickPngQuality);
    document.Set(L"Editing", L"OverwriteOriginal", settings.overwriteOriginal ? L"1" : L"0");
    document.Set(L"Editing", L"SaveOpaqueAsJpeg", settings.saveOpaqueAsJpeg ? L"1" : L"0");
    QIEWER_STORE(L"Editing", L"EditDefaultSaveFormat", editDefaultSaveFormat);
    document.Set(L"Editing", L"LastSaveCopyDirectory", settings.lastSaveCopyDirectory);
    document.Set(L"Editing", L"RotateAutoSave", settings.rotateAutoSave ? L"1" : L"0");
    document.Set(L"Viewing", L"AutoFit", settings.autoFit ? L"1" : L"0");
    document.Set(L"Viewing", L"FileDetailsHidden", settings.fileDetailsHidden ? L"1" : L"0");
    document.Set(L"Viewing", L"ThumbnailSidebarExpanded", settings.thumbnailSidebarExpanded ? L"1" : L"0");
    QIEWER_STORE(L"Viewing", L"ThumbnailSidebarWidth", thumbnailSidebarWidth);
    QIEWER_STORE(L"Viewing", L"ThumbnailSortMode", thumbnailSortMode);
    QIEWER_STORE(L"Viewing", L"ThumbnailSizeMode", thumbnailSizeMode);
    QIEWER_STORE(L"Viewing", L"ThumbnailCustomCellDip", thumbnailCustomCellDip);
    document.Set(L"Viewing", L"ThumbnailRecentFolders", settings.thumbnailRecentFolders);
    document.Set(L"Viewing", L"ThumbnailFrequentFolders", settings.thumbnailFrequentFolders);
    document.Set(L"Viewing", L"ThumbnailFavoriteFolders", settings.thumbnailFavoriteFolders);
    document.Set(L"Viewing", L"ToolbarShowOnStartup", settings.toolbarShowOnStartup ? L"1" : L"0");
    document.Set(L"Viewing", L"ToolbarAutoHideEnabled", settings.toolbarAutoHideEnabled ? L"1" : L"0");
    document.Set(L"Viewing", L"ToolbarAutoHideSeconds", FormatAutoHideSeconds(settings.toolbarAutoHideSeconds));
    QIEWER_STORE(L"Interaction", L"WheelBehavior", wheelBehavior);
    document.Set(L"Interaction", L"RightMouseGestures", settings.rightMouseGestures ? L"1" : L"0");
    document.Set(L"Interaction", L"ShowGestureResultHint", settings.showGestureResultHint ? L"1" : L"0");
    document.Set(L"Interaction", L"PreserveTemporaryGroup", settings.preserveTemporaryGroup ? L"1" : L"0");
    document.Set(L"Interaction", L"CompareDefaultSync", settings.compareDefaultSync ? L"1" : L"0");
    document.Set(L"Viewing", L"RememberZoomMode", settings.rememberZoomMode ? L"1" : L"0");
    document.Set(L"Interaction", L"ConfirmDelete", settings.confirmDelete ? L"1" : L"0");
    document.Set(L"Interaction", L"AutoRefreshExternalChanges", settings.autoRefreshExternalChanges ? L"1" : L"0");
    document.Set(L"Viewing", L"UiAnimations", settings.uiAnimations ? L"1" : L"0");
    document.Set(L"Viewing", L"ShowModeHelpButton", settings.showModeHelpButton ? L"1" : L"0");
    for (const auto& definition : kShortcutDefinitions) {
        document.Set(L"Shortcuts", definition.iniKey, std::to_wstring(settings.*definition.member));
    }
    document.Set(L"Window", L"StartMaximized", settings.startMaximized ? L"1" : L"0");
    document.Set(L"Session", L"OpenLastOnStartup", settings.openLastSessionOnStartup ? L"1" : L"0");
    document.Set(L"Editing", L"AutoSaveEdits", settings.autoSaveEdits ? L"1" : L"0");
    document.Set(L"Editing", L"ReplaceSourceAfterFormatChange", settings.replaceSourceAfterFormatChange ? L"1" : L"0");
    QIEWER_STORE(L"Editing", L"ChromaLastCombineMode", chromaLastCombineMode);
    document.Set(L"Editing", L"StaticEditorExecutable", settings.staticImageEditorExecutable);
    document.Set(L"Editing", L"RawEditorExecutable", settings.rawEditorExecutable);
    document.Set(L"Editing", L"PsdEditorExecutable", settings.psdEditorExecutable);
    document.Set(L"Editing", L"AiEditorExecutable", settings.aiEditorExecutable);
    document.Set(L"Editing", L"EditorAutoDetectionCompleted", settings.editorAutoDetectionCompleted ? L"1" : L"0");
    document.Set(L"Session", L"LastViewedPath", settings.lastViewedPath);
    document.Set(L"Window", L"NormalPlacementValid", settings.normalWindowPlacementValid ? L"1" : L"0");
    QIEWER_STORE(L"Window", L"NormalLeft", normalWindowLeft);
    QIEWER_STORE(L"Window", L"NormalTop", normalWindowTop);
    QIEWER_STORE(L"Window", L"NormalWidth", normalWindowWidth);
    QIEWER_STORE(L"Window", L"NormalHeight", normalWindowHeight);
    QIEWER_STORE(L"Window", L"NormalDpi", normalWindowDpi);
    QIEWER_STORE(L"OCR", L"Engine", ocrEngine);
    document.Set(L"OCR", L"SecretId", settings.ocrSecretId);
    document.Set(L"OCR", L"SecretKey", settings.ocrSecretKey);
    document.Set(L"General", L"PreferRasterCompanion", settings.preferRasterCompanion ? L"1" : L"0");
    document.Set(L"General", L"RawJpegGroupBrowse", settings.rawJpegGroupBrowse ? L"1" : L"0");
    document.Set(L"General", L"OpenPreferredRawJpegMember", settings.openPreferredRawJpegMember ? L"1" : L"0");
    document.Set(L"General", L"RawJpegPreviewNoticeShown", settings.rawJpegPreviewNoticeShown ? L"1" : L"0");
    document.Set(L"General", L"OnboardingWelcomeVersion", std::to_wstring(settings.onboardingWelcomeVersion));
    document.Set(L"General", L"OnboardingModeTipsMask", std::to_wstring(settings.onboardingModeTipsMask));
    document.Set(L"General", L"DefaultsRevision", L"550");
    document.Set(L"General", L"AssociationExtensionMask", std::to_wstring(settings.associationExtensionMask & AllAssociationExtensionMask()));
#undef QIEWER_STORE
    return document;
}

AppSettings MergeSettings(const AppSettings& current, const AppSettings* baseline, const AppSettings& disk) {
    AppSettings merged = baseline ? disk : current;
    QIEWER_MERGE_FIELD(openPreferredRawJpegMember);
    merged.rawJpegPreviewNoticeShown = current.rawJpegPreviewNoticeShown || disk.rawJpegPreviewNoticeShown;
    // A stale window must not restore values cleared by another window. Only
    // additions relative to this store's loaded snapshot are local changes.
    if (baseline) {
        merged.onboardingWelcomeVersion = current.onboardingWelcomeVersion > baseline->onboardingWelcomeVersion
            ? (std::max)(current.onboardingWelcomeVersion, disk.onboardingWelcomeVersion)
            : disk.onboardingWelcomeVersion;
        merged.onboardingModeTipsMask = disk.onboardingModeTipsMask |
            (current.onboardingModeTipsMask & ~baseline->onboardingModeTipsMask);
    } else {
        merged.onboardingWelcomeVersion = (std::max)(current.onboardingWelcomeVersion, disk.onboardingWelcomeVersion);
        merged.onboardingModeTipsMask = current.onboardingModeTipsMask | disk.onboardingModeTipsMask;
    }
    QIEWER_MERGE_FIELD(lastSequenceFps); QIEWER_MERGE_FIELD(cropJpegQuality); QIEWER_MERGE_FIELD(quickJpegQuality);
    QIEWER_MERGE_FIELD(quickPngQuality); QIEWER_MERGE_FIELD(chromaLastCombineMode); QIEWER_MERGE_FIELD(wheelBehavior); QIEWER_MERGE_FIELD(sequenceAutoLoop);
    QIEWER_MERGE_FIELD(lastSaveCopyDirectory);
    QIEWER_MERGE_FIELD(preferRasterCompanion); QIEWER_MERGE_FIELD(rawJpegGroupBrowse); QIEWER_MERGE_FIELD(overwriteOriginal); QIEWER_MERGE_FIELD(saveOpaqueAsJpeg); QIEWER_MERGE_FIELD(editDefaultSaveFormat); QIEWER_MERGE_FIELD(rotateAutoSave);
    QIEWER_MERGE_FIELD(autoFit); QIEWER_MERGE_FIELD(fileDetailsHidden); QIEWER_MERGE_FIELD(thumbnailSidebarExpanded); QIEWER_MERGE_FIELD(thumbnailSidebarWidth); QIEWER_MERGE_FIELD(thumbnailSortMode); QIEWER_MERGE_FIELD(thumbnailSizeMode); QIEWER_MERGE_FIELD(thumbnailCustomCellDip);
    QIEWER_MERGE_FIELD(thumbnailRecentFolders); QIEWER_MERGE_FIELD(thumbnailFrequentFolders); QIEWER_MERGE_FIELD(thumbnailFavoriteFolders); QIEWER_MERGE_FIELD(toolbarShowOnStartup); QIEWER_MERGE_FIELD(toolbarAutoHideEnabled);
    QIEWER_MERGE_FIELD(toolbarAutoHideSeconds); QIEWER_MERGE_FIELD(rightMouseGestures); QIEWER_MERGE_FIELD(showGestureResultHint);
    QIEWER_MERGE_FIELD(preserveTemporaryGroup); QIEWER_MERGE_FIELD(compareDefaultSync); QIEWER_MERGE_FIELD(rememberZoomMode);
    QIEWER_MERGE_FIELD(confirmDelete); QIEWER_MERGE_FIELD(autoRefreshExternalChanges); QIEWER_MERGE_FIELD(uiAnimations);
    QIEWER_MERGE_FIELD(showModeHelpButton);
    // Shortcuts are one validated group: fieldwise concurrent merges could
    // create a duplicate even when both independently edited groups were valid.
    const bool shortcutsChanged = ShortcutGroupChanged(current, baseline);
    if (shortcutsChanged) {
        for (const auto& definition : kShortcutDefinitions) merged.*definition.member = current.*definition.member;
    }
    QIEWER_MERGE_FIELD(startMaximized); QIEWER_MERGE_FIELD(openLastSessionOnStartup); QIEWER_MERGE_FIELD(autoSaveEdits);
    QIEWER_MERGE_FIELD(replaceSourceAfterFormatChange); QIEWER_MERGE_FIELD(editorAutoDetectionCompleted); QIEWER_MERGE_FIELD(associationExtensionMask);
    QIEWER_MERGE_FIELD(staticImageEditorExecutable); QIEWER_MERGE_FIELD(rawEditorExecutable); QIEWER_MERGE_FIELD(psdEditorExecutable);
    QIEWER_MERGE_FIELD(aiEditorExecutable); QIEWER_MERGE_FIELD(lastViewedPath);
    const bool placementChanged = !baseline || current.normalWindowPlacementValid != baseline->normalWindowPlacementValid ||
        current.normalWindowLeft != baseline->normalWindowLeft || current.normalWindowTop != baseline->normalWindowTop ||
        current.normalWindowWidth != baseline->normalWindowWidth || current.normalWindowHeight != baseline->normalWindowHeight ||
        current.normalWindowDpi != baseline->normalWindowDpi;
    if (placementChanged) {
        merged.normalWindowPlacementValid = current.normalWindowPlacementValid; merged.normalWindowLeft = current.normalWindowLeft;
        merged.normalWindowTop = current.normalWindowTop; merged.normalWindowWidth = current.normalWindowWidth;
        merged.normalWindowHeight = current.normalWindowHeight; merged.normalWindowDpi = current.normalWindowDpi;
    }
    QIEWER_MERGE_FIELD(ocrEngine); QIEWER_MERGE_FIELD(ocrSecretId); QIEWER_MERGE_FIELD(ocrSecretKey);
    return merged;
}

bool ValidateWindowPlacement(const AppSettings& settings) noexcept {
    return settings.normalWindowPlacementValid && settings.normalWindowWidth >= 320 &&
        settings.normalWindowWidth <= 32767 && settings.normalWindowHeight >= 240 &&
        settings.normalWindowHeight <= 32767 && settings.normalWindowDpi >= 48 && settings.normalWindowDpi <= 768;
}

std::vector<std::uint8_t> EncodeWindowPlacement(const AppSettings& settings) {
    if (!ValidateWindowPlacement(settings)) return {};
    std::vector<std::uint8_t> bytes(kWindowPlacementRecordSize, 0u);
    StoreLe32(bytes, 0u, kWindowStateMagic); StoreLe32(bytes, 4u, kWindowStateVersion);
    StoreLe32(bytes, 8u, static_cast<std::uint32_t>(settings.normalWindowLeft));
    StoreLe32(bytes, 12u, static_cast<std::uint32_t>(settings.normalWindowTop));
    StoreLe32(bytes, 16u, static_cast<std::uint32_t>(settings.normalWindowWidth));
    StoreLe32(bytes, 20u, static_cast<std::uint32_t>(settings.normalWindowHeight));
    StoreLe32(bytes, 24u, static_cast<std::uint32_t>(settings.normalWindowDpi));
    StoreLe32(bytes, 28u, WindowStateChecksum(bytes));
    return bytes;
}

bool DecodeWindowPlacement(const std::vector<std::uint8_t>& bytes, AppSettings& settings) {
    if (bytes.size() != kWindowPlacementRecordSize || LoadLe32(bytes, 0u) != kWindowStateMagic ||
        LoadLe32(bytes, 4u) != kWindowStateVersion || LoadLe32(bytes, 28u) != WindowStateChecksum(bytes)) return false;
    AppSettings candidate = settings;
    candidate.normalWindowPlacementValid = true;
    candidate.normalWindowLeft = static_cast<std::int32_t>(LoadLe32(bytes, 8u));
    candidate.normalWindowTop = static_cast<std::int32_t>(LoadLe32(bytes, 12u));
    candidate.normalWindowWidth = static_cast<std::int32_t>(LoadLe32(bytes, 16u));
    candidate.normalWindowHeight = static_cast<std::int32_t>(LoadLe32(bytes, 20u));
    candidate.normalWindowDpi = static_cast<std::int32_t>(LoadLe32(bytes, 24u));
    if (!ValidateWindowPlacement(candidate)) return false;
    settings = candidate;
    return true;
}

SettingsPersistenceStore::SettingsPersistenceStore(SettingsPersistenceOptions options)
    : options_(std::move(options)) {
    const bool useControlledGuiRoot = options_.settingsPath.empty() && options_.legacySettingsPath.empty() &&
        options_.windowStatePath.empty() && options_.mutexName.empty() && options_.migrateLegacySettings;
    const std::wstring controlledRoot = useControlledGuiRoot ? ControlledGuiTestRoot() : std::wstring{};
    if (!controlledRoot.empty()) {
        const std::filesystem::path root(controlledRoot);
        options_.settingsPath = (root / L"settings.ini").wstring();
        options_.windowStatePath = (root / L"window_state.bin").wstring();
        options_.legacySettingsPath.clear();
        options_.migrateLegacySettings = false;
        options_.mutexName = L"Local\\Qiewer.SettingsWrite.Controlled." +
            std::to_wstring(StablePathHash(options_.settingsPath));
        return;
    }
    const std::wstring root = KnownFolderLocalAppData();
    if (options_.settingsPath.empty()) options_.settingsPath =
        (std::filesystem::path(root) / L"Qiewer" / L"settings.ini").wstring();
    if (options_.legacySettingsPath.empty()) options_.legacySettingsPath =
        (std::filesystem::path(root) / L"FastICCView" / L"settings.ini").wstring();
    if (options_.windowStatePath.empty()) options_.windowStatePath =
        (std::filesystem::path(options_.settingsPath).parent_path() / L"window_state.bin").wstring();
    if (options_.mutexName.empty()) options_.mutexName = L"Local\\Qiewer.SettingsWrite";
}

AppSettings SettingsPersistenceStore::Load() {
    std::unique_lock<std::mutex> lock(mutex_);
    HANDLE namedMutex = CreateMutexW(nullptr, FALSE, options_.mutexName.c_str());
    bool acquired = false;
    if (namedMutex) {
        const DWORD result = WaitForSingleObject(namedMutex, kSettingsLoadLockWaitMs);
        acquired = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
    }
    const std::filesystem::path settingsPath(options_.settingsPath);
    std::error_code error;
    if (options_.migrateLegacySettings && !std::filesystem::exists(settingsPath, error)) {
        error.clear();
        const std::filesystem::path legacyPath(options_.legacySettingsPath);
        if (std::filesystem::exists(legacyPath, error)) {
            error.clear();
            std::filesystem::create_directories(settingsPath.parent_path(), error);
            if (!error) std::filesystem::copy_file(legacyPath, settingsPath,
                std::filesystem::copy_options::skip_existing, error);
        }
    }
    const SettingsIniDocument document = ReadProfileDocument(options_.settingsPath);
    AppSettings settings = DecodeSettingsIni(document,
        &shortcutGroupFallbackOnLastLoad_);
    bool legacyPlaintext = false;
    settings.ocrSecretKey = UnprotectSecretFromStorage(
        document.Get(L"OCR", L"SecretKey"), &legacyPlaintext, nullptr);
    ReadWindowStateFile(options_.windowStatePath, settings);
    baseline_ = settings;
    if (acquired && legacyPlaintext && !settings.ocrSecretKey.empty()) {
        // Save performs the same DPAPI migration as the existing implementation.
        AppSettings migration = settings;
        // Keep the effective loaded snapshot as the merge baseline.  DPAPI
        // migration is an internal persistence repair, not an explicit
        // shortcut-group edit; an invalid raw shortcut group must remain
        // untouched until the user changes that group.
        if (namedMutex) ReleaseMutex(namedMutex);
        if (namedMutex) CloseHandle(namedMutex);
        lock.unlock();
        Save(migration);
        return migration;
    }
    if (acquired && namedMutex) ReleaseMutex(namedMutex);
    if (namedMutex) CloseHandle(namedMutex);
    return settings;
}

bool SettingsPersistenceStore::Save(AppSettings& settings, bool ocrSecretExplicitlyEdited) {
    return SaveImpl(settings, ocrSecretExplicitlyEdited, nullptr, false);
}

bool SettingsPersistenceStore::ClaimRawJpegPreviewNotice(AppSettings& settings) {
    bool claimed = false;
    return SaveImpl(settings, false, &claimed, false) && claimed;
}

bool SettingsPersistenceStore::PersistOnboardingWelcomeVersion(AppSettings& settings, std::uint32_t version) {
    return SaveImpl(settings, false, nullptr, false, version);
}

bool SettingsPersistenceStore::PersistOnboardingModeTipRead(AppSettings& settings, std::uint32_t bitMask) {
    return SaveImpl(settings, false, nullptr, false, std::nullopt, bitMask);
}

bool SettingsPersistenceStore::ResetOnboardingState(AppSettings& settings) {
    return SaveImpl(settings, false, nullptr, true);
}

bool SettingsPersistenceStore::SaveImpl(AppSettings& settings, bool ocrSecretExplicitlyEdited, bool* noticeClaimed,
    bool resetOnboarding, std::optional<std::uint32_t> welcomeVersion, std::optional<std::uint32_t> tipMask) {
    std::lock_guard<std::mutex> lock(mutex_);
    lastError_ = ERROR_SUCCESS;
    saveCanRetry_ = true;
    inspectionPath_.clear();
    HANDLE namedMutex = CreateMutexW(nullptr, FALSE, options_.mutexName.c_str());
    if (!namedMutex) { lastError_ = GetLastError(); return false; }
    const DWORD wait = WaitForSingleObject(namedMutex, kSettingsSaveLockWaitMs);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        lastError_ = wait == WAIT_FAILED ? GetLastError() : ERROR_LOCK_VIOLATION;
        CloseHandle(namedMutex); return false;
    }
    const auto release = [&] { ReleaseMutex(namedMutex); CloseHandle(namedMutex); };
    FileIdentityRecord expectedSettings{};
    const auto iniStatus = InspectSettingsIni(options_.settingsPath, expectedSettings);
    if (iniStatus == SettingsIniFileStatus::IoError) {
        lastError_ = ERROR_INVALID_DATA; release(); return false;
    }
    const bool settingsFileExists = iniStatus != SettingsIniFileStatus::Missing;
    const bool recoverInvalidIni = iniStatus == SettingsIniFileStatus::Invalid;
    const SettingsIniDocument diskDocument = iniStatus == SettingsIniFileStatus::Valid
        ? ReadProfileDocument(options_.settingsPath) : SettingsIniDocument{};
    if (iniStatus == SettingsIniFileStatus::Valid &&
        !SameFileIdentity(expectedSettings, QueryFileIdentity(
            options_.settingsPath, FileIdentityQuerySite::WriteBoundary, false))) {
        lastError_ = ERROR_INVALID_DATA; release(); return false;
    }
    AppSettings disk = DecodeSettingsIni(diskDocument);
    if (noticeClaimed && (disk.rawJpegPreviewNoticeShown || settings.rawJpegPreviewNoticeShown)) {
        settings.rawJpegPreviewNoticeShown = true;
        release();
        return true;
    }
    const std::wstring rawDiskSecret = diskDocument.Get(L"OCR", L"SecretKey");
    bool diskSecretDecodeFailed = false;
    disk.ocrSecretKey = UnprotectSecretFromStorage(
        rawDiskSecret, nullptr, &diskSecretDecodeFailed);
    AppSettings merged = recoverInvalidIni ? settings :
        MergeSettings(settings, baseline_ ? &*baseline_ : nullptr, disk);
    if (noticeClaimed) merged.rawJpegPreviewNoticeShown = true;
    if (welcomeVersion || tipMask) {
        // Explicit acknowledgements apply only the supplied intent to disk.
        // The caller's snapshot may still contain values from before a reset.
        merged.onboardingWelcomeVersion = disk.onboardingWelcomeVersion;
        merged.onboardingModeTipsMask = disk.onboardingModeTipsMask;
        if (welcomeVersion) merged.onboardingWelcomeVersion = (std::max)(disk.onboardingWelcomeVersion, *welcomeVersion);
        if (tipMask) merged.onboardingModeTipsMask |= *tipMask;
    } else if (resetOnboarding) {
        merged.onboardingWelcomeVersion = 0u;
        merged.onboardingModeTipsMask = 0u;
    }
    if (ocrSecretExplicitlyEdited) merged.ocrSecretKey = settings.ocrSecretKey;
    std::wstring protectedSecret;
    const bool secretUnchanged = baseline_
        ? settings.ocrSecretKey == baseline_->ocrSecretKey
        : settings.ocrSecretKey.empty();
    const bool preserveUndecodableSecret = !ocrSecretExplicitlyEdited &&
        diskSecretDecodeFailed && secretUnchanged;
    if (preserveUndecodableSecret) {
        protectedSecret = rawDiskSecret;
    } else if (!ProtectSecretForStorage(merged.ocrSecretKey, protectedSecret)) {
        lastError_ = GetLastError(); release(); return false;
    }
    SettingsIniDocument document = EncodeSettingsIni(merged);
    document.Set(L"OCR", L"SecretKey", protectedSecret);
    const std::filesystem::path path(options_.settingsPath);
    const bool shortcutGroupChanged = ShortcutGroupChanged(settings,
        baseline_ ? &*baseline_ : nullptr);
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) { lastError_ = ERROR_PATH_NOT_FOUND; release(); return false; }
    // Preserve the exact damaged object before admitting a replacement. The
    // existing transaction copies from an identity-bound protected handle,
    // flushes, and publishes a unique sibling without overwriting evidence.
    if (recoverInvalidIni) {
        const std::wstring backup = options_.settingsPath + L".corrupt." +
            std::to_wstring(GetCurrentProcessId()) + L"." +
            std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(tempSequence_++) + L".bak";
        const auto preserved = FileCommitTransaction::RestoreCheckpointNew(
            options_.settingsPath, backup, expectedSettings);
        if (!preserved.committed) {
            lastError_ = preserved.errorCode ? preserved.errorCode : ERROR_WRITE_FAULT;
            inspectionPath_ = preserved.recoveryPath;
            release(); return false;
        }
        inspectionPath_ = backup;
    }
    bool commitAttempted = false;
    bool commitDiagnostic = false;
    const auto writeOnce = [&]() {
        const std::wstring temporary = (path.parent_path() /
            (L"settings." + std::to_wstring(GetCurrentProcessId()) + L"." +
                std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(tempSequence_++) + L".ini")).wstring();
        if (settingsFileExists &&
            !SameFileIdentity(expectedSettings, QueryFileIdentity(
                options_.settingsPath, FileIdentityQuerySite::WriteBoundary, false))) {
            lastError_ = ERROR_INVALID_DATA;
            return false;
        }
        SettingsOwnedTemporaryFile temporaryFile;
        // The profile APIs open the path themselves, so keep the creator handle
        // shared for read/write while denying delete/rename.  The handle still
        // owns the stage object until the final flushed identity is captured.
        if (!SettingsOwnedTemporaryFile::CreateAt(temporary, temporaryFile)) {
            lastError_ = GetLastError();
            return false;
        }
        if (settingsFileExists && !recoverInvalidIni) {
            HANDLE original = CreateFileW(options_.settingsPath.c_str(), GENERIC_READ | FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            const bool sameOriginal = original != INVALID_HANDLE_VALUE &&
                SameFileIdentity(expectedSettings, QueryFileHandleIdentity(original));
            const bool copied = sameOriginal &&
                CopyFileW(options_.settingsPath.c_str(), temporary.c_str(), FALSE);
            const DWORD copyError = copied ? ERROR_SUCCESS : (sameOriginal ? GetLastError() : ERROR_INVALID_DATA);
            if (original != INVALID_HANDLE_VALUE) CloseHandle(original);
            if (!copied) {
                const DWORD errorCode = copyError;
                (void)temporaryFile.Abandon();
                lastError_ = errorCode;
                return false;
            }
        } else {
            constexpr std::array<std::uint8_t, 2> utf16LeBom = {0xffu, 0xfeu};
            DWORD written = 0;
            const BOOL initialized = WriteFile(temporaryFile.handle(), utf16LeBom.data(),
                static_cast<DWORD>(utf16LeBom.size()), &written, nullptr);
            if (!initialized || written != utf16LeBom.size()) {
                const DWORD errorCode = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
                (void)temporaryFile.Abandon();
                lastError_ = errorCode;
                return false;
            }
        }
        // EncodeSettingsIni is the single source for the fields owned by this
        // store.  Keep the existing file as the base so keys owned by newer or
        // older versions survive, then overwrite each encoded field in place.
        // Shortcuts remain a validated group: when the caller did not edit that
        // group, leave even a malformed on-disk group untouched for diagnosis
        // and an explicit repair.
        const std::wstring encoded = SerializeSettingsIni(document);
        std::wstring section;
        bool ok = true;
        std::size_t cursor = 0u;
        while (ok && cursor <= encoded.size()) {
            const std::size_t end = encoded.find_first_of(L"\r\n", cursor);
            const std::wstring line = Trim(std::wstring_view(encoded).substr(cursor,
                end == std::wstring::npos ? encoded.size() - cursor : end - cursor));
            if (!line.empty() && line.front() == L'[' && line.back() == L']' && line.size() >= 3u) {
                section = Trim(std::wstring_view(line).substr(1u, line.size() - 2u));
            } else if (!line.empty() && !section.empty()) {
                const std::size_t equals = line.find(L'=');
                if (equals != std::wstring::npos && equals != 0u) {
                    const std::wstring key = Trim(std::wstring_view(line).substr(0u, equals));
                    if (!key.empty() && NormalizeIniToken(section) != L"shortcuts") {
                        const std::wstring value = line.substr(equals + 1u);
                        if (!WritePrivateProfileStringW(section.c_str(), key.c_str(), value.c_str(),
                                temporary.c_str())) {
                            lastError_ = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
                            ok = false;
                            break;
                        }
                    }
                }
            }
            if (end == std::wstring::npos) break;
            cursor = end + 1u;
            if (encoded[end] == L'\r' && cursor < encoded.size() && encoded[cursor] == L'\n') ++cursor;
        }
        if (ok && (shortcutGroupChanged || !settingsFileExists || recoverInvalidIni)) {
            for (const auto& definition : kShortcutDefinitions) {
                const std::wstring value = document.Get(L"Shortcuts", definition.iniKey);
                if (!WritePrivateProfileStringW(L"Shortcuts", definition.iniKey, value.c_str(), temporary.c_str())) {
                    lastError_ = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
                    ok = false;
                    break;
                }
            }
        }
        // Some Windows profile-API mappings report ERROR_FILE_NOT_FOUND for the
        // explicit cache-flush form even after every field write succeeded. The
        // temporary file is still flushed below with FlushFileBuffers, which is
        // the durability boundary of this atomic writer.
        if (ok) (void)WritePrivateProfileStringW(nullptr, nullptr, nullptr, temporary.c_str());
        if (ok && !FlushFileBuffers(temporaryFile.handle())) {
            lastError_ = GetLastError();
            ok = false;
        }
        FileIdentityRecord expectedTemporary{};
        if (ok && !temporaryFile.CaptureIdentity(&expectedTemporary)) {
            lastError_ = GetLastError();
            ok = false;
        }
        if (!ok) {
            const DWORD errorCode = lastError_ == ERROR_SUCCESS ? ERROR_WRITE_FAULT : lastError_;
            (void)temporaryFile.Abandon();
            lastError_ = errorCode;
            return false;
        }

        // FileCommitTransaction reopens the stage only after the creator handle
        // is closed and verifies expectedTemporary.  This preserves the
        // existing ReplaceFileW-style target replacement while preventing a
        // pathname occupant from becoming the published object.
        if (!temporaryFile.CloseForExternalCommit()) {
            const DWORD errorCode = GetLastError();
            (void)FileCommitTransaction::DeleteOwnedFile(temporary, expectedTemporary);
            lastError_ = errorCode;
            return false;
        }
        commitAttempted = true;
        const FileCommitPublishResult committed = settingsFileExists
            ? FileCommitTransaction::ReplaceSource(
                options_.settingsPath, temporary, &expectedSettings, false, &expectedTemporary)
            : FileCommitTransaction::PublishNew(
                temporary, options_.settingsPath, &expectedTemporary);
        if (!committed.committed && !committed.publicationUnknown && committed.recoveryPath.empty()) {
            const FileIdentityRecord& cleanupIdentity = committed.retainedStagedIdentity.valid
                ? committed.retainedStagedIdentity : expectedTemporary;
            (void)FileCommitTransaction::DeleteOwnedFile(temporary, cleanupIdentity);
        }
        if (!committed.committed) {
            // Once the transaction has been handed the closed stage, a false
            // result is never an automatic retry. Publication ambiguity uses
            // the final destination as an inspection path; a durable
            // transaction failure exposes its recovery object instead.
            saveCanRetry_ = false;
            if (committed.publicationUnknown) {
                inspectionPath_ = committed.committedPath;
            } else if (!committed.recoveryPath.empty()) {
                inspectionPath_ = committed.recoveryPath;
            }
            lastError_ = committed.errorCode != ERROR_SUCCESS
                ? committed.errorCode : ERROR_WRITE_FAULT;
        } else if (!committed.error.empty() || !committed.recoveryPath.empty()) {
            // A published target with an uncleared recovery object is still a
            // successful save, but retain a diagnostic through lastError_ so
            // the caller does not mistake cleanup uncertainty for a clean run.
            commitDiagnostic = true;
            lastError_ = committed.errorCode != ERROR_SUCCESS
                ? committed.errorCode : ERROR_IO_PENDING;
        }
        return committed.committed;
    };
    bool saved = writeOnce();
    if (!saved && !commitAttempted) { Sleep(10u); saved = writeOnce(); }
    if (saved) {
        if (noticeClaimed) *noticeClaimed = true;
        settings = merged;
        baseline_ = merged;
        if (!commitDiagnostic) lastError_ = ERROR_SUCCESS;
    }
    release();
    return saved;
}

bool SettingsPersistenceStore::SaveWindowPlacement(const AppSettings& settings) {
    std::lock_guard<std::mutex> lock(mutex_);
    return WriteWindowStateFile(options_.windowStatePath, settings, tempSequence_++);
}

}  // namespace fasticc
