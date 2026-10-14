#pragma once

#include "file_identity.h"

#include <windows.h>

#include <cstdint>
#include <string>

namespace fasticc {

struct CompressionTransaction {
    bool busy = false;
    std::wstring sourcePath;
    std::wstring temporaryPath;
    std::wstring finalPath;
    std::uint64_t sourceBytes = 0u;
    FileIdentityRecord sourceIdentity{};
    FileIdentityRecord stagedIdentity{};
    std::uint64_t candidateBytes = 0u;
    int jpegQuality = 0;
    int pngQuality = 0;
    unsigned int pngColorCount = 0u;
    UINT outputWidth = 0u;
    UINT outputHeight = 0u;
    bool custom = false;

    void Clear() noexcept;
};

} // namespace fasticc
