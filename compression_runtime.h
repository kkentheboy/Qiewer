#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

namespace fasticc {

struct CompressionBasicIdentity {
    std::uint64_t fileSize = 0u;
    FILETIME lastWrite{};
    bool valid = false;
};

struct CompressionSourceIdentity {
    CompressionBasicIdentity basic{};
    DWORD volumeSerialNumber = 0u;
    std::uint64_t fileIndex = 0u;
    std::int64_t changeTime = 0;
    bool hasStableFileId = false;
    bool hasChangeTime = false;

    bool IsValid() const noexcept { return basic.valid; }
};

struct CompressionTransaction {
    bool busy = false;
    std::wstring sourcePath;
    std::wstring temporaryPath;
    std::wstring finalPath;
    std::uint64_t sourceBytes = 0u;
    CompressionSourceIdentity sourceIdentity{};
    std::uint64_t candidateBytes = 0u;
    int jpegQuality = 0;
    int pngQuality = 0;
    unsigned int pngColorCount = 0u;
    UINT outputWidth = 0u;
    UINT outputHeight = 0u;
    bool custom = false;

    void Clear() noexcept;
};

CompressionSourceIdentity QueryCompressionSourceIdentity(const std::wstring& path) noexcept;
bool SameCompressionSourceIdentity(
    const CompressionSourceIdentity& left,
    const CompressionSourceIdentity& right) noexcept;

} // namespace fasticc
