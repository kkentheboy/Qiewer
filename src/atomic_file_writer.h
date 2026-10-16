#pragma once

#include "file_identity.h"

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace fasticc {

struct AtomicWriteOptions {
    DWORD shareMode = 0u;
    DWORD fileAttributes = FILE_ATTRIBUTE_NORMAL;
    DWORD moveFlags = MOVEFILE_REPLACE_EXISTING;
    bool flushFileBuffers = false;
};

// Owns a CREATE_NEW sibling until the caller either publishes it by handle
// rename or explicitly hands it to an identity-bound transaction.  The path
// is never used as cleanup authority while the creator handle is live.
class OwnedTemporaryFile final {
public:
    OwnedTemporaryFile() noexcept = default;
    ~OwnedTemporaryFile() noexcept;

    OwnedTemporaryFile(const OwnedTemporaryFile&) = delete;
    OwnedTemporaryFile& operator=(const OwnedTemporaryFile&) = delete;

    OwnedTemporaryFile(OwnedTemporaryFile&& other) noexcept;
    OwnedTemporaryFile& operator=(OwnedTemporaryFile&& other) noexcept;

    // Creates exactly `path` with CREATE_NEW.  It never removes an existing
    // object at that path.  Use CreateSibling when a generated stage name is
    // acceptable and collisions should be retried.
    static bool CreateAt(
        const std::wstring& path,
        DWORD shareMode,
        DWORD fileAttributes,
        OwnedTemporaryFile& result) noexcept;

    // Creates a unique sibling in the destination directory.  The sibling
    // remains on the same volume so handle rename is the only publication
    // operation required by WriteFileAtomically.
    static bool CreateSibling(
        const std::wstring& destination,
        DWORD shareMode,
        DWORD fileAttributes,
        OwnedTemporaryFile& result) noexcept;

    HANDLE handle() const noexcept { return handle_; }
    const std::wstring& path() const noexcept { return path_; }
    const FileIdentityRecord& createdIdentity() const noexcept { return createdIdentity_; }

    // Refreshes identity from the still-owned handle.  A stable file id is
    // required because the result may later authorize transaction cleanup.
    bool CaptureIdentity(FileIdentityRecord* captured = nullptr) noexcept;

    // Deletes exactly the object represented by the held creator handle and
    // then closes it.  It never falls back to DeleteFileW(path).
    bool Abandon() noexcept;

    // Closes the creator handle without deleting the stage.  The caller must
    // retain the captured identity and use an identity-bound transaction for
    // any later cleanup or publication.
    bool CloseForExternalCommit() noexcept;

    // Publishes the held object with SetFileInformationByHandle.  The creator
    // handle remains the identity authority through the rename and is closed
    // only by the destructor.  `replaceExisting` is the explicit final-target
    // coverage choice of the caller.
    bool RenameTo(
        const std::wstring& destination,
        bool replaceExisting,
        FileIdentityRecord* committedIdentity = nullptr) noexcept;

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    std::wstring path_;
    FileIdentityRecord createdIdentity_{};
    bool published_ = false;
};

bool WriteFileBytes(
    const std::wstring& path,
    const void* data,
    std::size_t size,
    DWORD shareMode = 0u,
    DWORD fileAttributes = FILE_ATTRIBUTE_NORMAL,
    bool flushFileBuffers = false) noexcept;

bool WriteFileAtomically(
    const std::wstring& path,
    const void* data,
    std::size_t size,
    const AtomicWriteOptions& options = {}) noexcept;

inline bool WriteFileAtomically(
    const std::wstring& path,
    std::string_view bytes,
    const AtomicWriteOptions& options = {}) noexcept {
    return WriteFileAtomically(path, bytes.data(), bytes.size(), options);
}

inline bool WriteFileAtomically(
    const std::wstring& path,
    const std::vector<std::uint8_t>& bytes,
    const AtomicWriteOptions& options = {}) noexcept {
    return WriteFileAtomically(path, bytes.data(), bytes.size(), options);
}

} // namespace fasticc
