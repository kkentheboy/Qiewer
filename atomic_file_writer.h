#pragma once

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
