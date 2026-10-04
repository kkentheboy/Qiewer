#pragma once

#include <initializer_list>
#include <functional>
#include <string>
#include <string_view>

namespace fasticc {

enum class PathCasePolicy { Unknown, Sensitive, Insensitive };

// Process-local logical index, never a physical file identity or an open path.
// DisplayPath is retained solely for file operations/diagnostics at the boundary.
class LogicalPathKey {
public:
    LogicalPathKey() = default;
    bool empty() const noexcept { return value_.empty(); }
    void clear() { *this = {}; }
    static LogicalPathKey PresentationToken(std::wstring token) {
        LogicalPathKey key;
        key.displayPath_ = std::move(token);
        key.value_ = L"presentation:" + key.displayPath_;
        return key;
    }
    const std::wstring& DisplayPath() const noexcept { return displayPath_; }
    const std::wstring& Value() const noexcept { return value_; }
    PathCasePolicy CasePolicy() const noexcept { return policy_; }
    bool CaseFolded() const noexcept { return folded_; }
    bool operator==(const LogicalPathKey& other) const noexcept {
        return value_ == other.value_ && folded_ == other.folded_;
    }
    bool operator!=(const LogicalPathKey& other) const noexcept { return !(*this == other); }
private:
    friend LogicalPathKey MakeLogicalPathKey(const std::wstring&, const std::wstring&, PathCasePolicy);
    std::wstring value_;
    std::wstring displayPath_;
    PathCasePolicy policy_ = PathCasePolicy::Unknown;
    bool folded_ = false;
};

// Pure lexical operation. Relative inputs use only the supplied captured cwd.
// Unsupported/ambiguous Win32 spellings return an empty key. Extended/device
// namespaces retain their literal spelling and never alias ordinary Win32 keys.
LogicalPathKey MakeLogicalPathKey(const std::wstring& path,
    const std::wstring& capturedCwd, PathCasePolicy policy = PathCasePolicy::Unknown);
// Background ingest only: inspect every ancestor so an insensitive leaf folder
// under a sensitive ancestor cannot make two different parent paths alias.
PathCasePolicy QueryFolderPathCasePolicy(const std::wstring& directory) noexcept;

std::wstring ToLower(std::wstring value);
std::wstring FullPath(const std::wstring& input);
bool SamePath(const std::wstring& left, const std::wstring& right);
std::wstring_view ExtensionView(std::wstring_view path) noexcept;

bool HasExtension(
    std::wstring_view path,
    std::initializer_list<const wchar_t*> extensions) noexcept;

}  // namespace fasticc

namespace std {
template <> struct hash<fasticc::LogicalPathKey> {
    size_t operator()(const fasticc::LogicalPathKey& key) const noexcept {
        return hash<wstring>{}(key.Value()) ^
            (key.CaseFolded() ? size_t{1} : size_t{0});
    }
};
}
