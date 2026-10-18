#pragma once
#include "../../../src/file_commit_transaction.h"
#include <atomic>
#include <filesystem>
#include <stdexcept>

namespace qiewer::psdedit::detail {

// An execution resource of the existing native PSD save/export caller. It
// never owns document/history decisions or deletes a published destination.
class PsdOutputStage final {
public:
    explicit PsdOutputStage(const std::filesystem::path& target) {
        static std::atomic<std::uint64_t> sequence{0u};
        const auto parent = std::filesystem::absolute(target).parent_path();
        for (unsigned int attempt = 0u; attempt < 64u; ++attempt) {
            path_ = parent / (L".qiewer-psd-" + std::to_wstring(GetCurrentProcessId()) +
                L"-" + std::to_wstring(GetTickCount64()) + L"-" +
                std::to_wstring(sequence.fetch_add(1u)) + target.extension().wstring());
            // WIC/ofstream can write while this metadata guard excludes rename
            // and deletion from stage creation through encoder close.
            guard_ = CreateFileW(path_.c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_NEW,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            if (guard_ != INVALID_HANDLE_VALUE) break;
            const DWORD error = GetLastError();
            if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS)
                throw std::runtime_error("Cannot create an exclusive PSD output stage.");
        }
        if (guard_ == INVALID_HANDLE_VALUE)
            throw std::runtime_error("Cannot allocate a unique PSD output stage.");
        identity_ = fasticc::QueryFileHandleIdentity(guard_);
        if (!identity_.valid || !identity_.hasStableFileId) {
            CloseGuard();
            throw std::runtime_error("Cannot identify the PSD stage; retained without deleting it.");
        }
    }
    PsdOutputStage(const PsdOutputStage&) = delete;
    PsdOutputStage& operator=(const PsdOutputStage&) = delete;
    ~PsdOutputStage() {
        CloseGuard();
        if (published_) return;
        HANDLE file = CreateFileW(path_.c_str(), DELETE | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
        const auto current = fasticc::QueryFileHandleIdentity(file);
        if (current.valid && identity_.valid && current.hasStableFileId &&
            current.volumeSerialNumber == identity_.volumeSerialNumber && current.fileIndex == identity_.fileIndex) {
            FILE_DISPOSITION_INFO disposition{TRUE};
            SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition));
        }
        CloseHandle(file);
    }
    const std::filesystem::path& Path() const noexcept { return path_; }
    fasticc::FileCommitPublishResult Publish(
        const std::filesystem::path& target,
        const fasticc::FileIdentityRecord* expectedTarget) {
        HANDLE output = CreateFileW(path_.c_str(), GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (output == INVALID_HANDLE_VALUE)
            throw std::runtime_error("Cannot flush the completed PSD output stage.");
        const bool flushed = FlushFileBuffers(output) != FALSE;
        const bool closed = CloseHandle(output) != FALSE;
        if (!flushed || !closed)
            throw std::runtime_error("Cannot flush or close the completed PSD output stage.");
        const auto encoded = fasticc::QueryFileHandleIdentity(guard_);
        if (!encoded.valid || !encoded.hasStableFileId)
            throw std::runtime_error("Cannot identify completed PSD output stage.");
        identity_ = encoded;
        CloseGuard();
        auto result = expectedTarget
            ? fasticc::FileCommitTransaction::ReplaceSource(target.wstring(), path_.wstring(), expectedTarget, false, &identity_)
            : fasticc::FileCommitTransaction::PublishNew(path_.wstring(), target.wstring(), &identity_);
        published_ = result.committed;
        return result;
    }
private:
    void CloseGuard() noexcept {
        if (guard_ != INVALID_HANDLE_VALUE) CloseHandle(guard_);
        guard_ = INVALID_HANDLE_VALUE;
    }
    std::filesystem::path path_;
    fasticc::FileIdentityRecord identity_{};
    HANDLE guard_ = INVALID_HANDLE_VALUE;
    bool published_ = false;
};

inline std::filesystem::path NormalizePreviewExportPath(std::filesystem::path path, unsigned int filterIndex) {
    const auto extension = path.extension().wstring();
    if (filterIndex == 2u && _wcsicmp(extension.c_str(), L".jpg") != 0 && _wcsicmp(extension.c_str(), L".jpeg") != 0)
        path.replace_extension(L".jpg");
    else if (filterIndex == 3u && _wcsicmp(extension.c_str(), L".tif") != 0 && _wcsicmp(extension.c_str(), L".tiff") != 0)
        path.replace_extension(L".tif");
    else if (filterIndex == 1u && _wcsicmp(extension.c_str(), L".png") != 0)
        path.replace_extension(L".png");
    return path;
}
} // namespace qiewer::psdedit::detail
