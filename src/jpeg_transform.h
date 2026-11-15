#pragma once

#include "file_identity.h"

#include <windows.h>
#include <string>

namespace fasticc {

// Uses EXIF orientation patching first, then the JPEG coefficient-transform
// encoder path. S_OK means the destination was produced without a normal
// quality-based decode/re-encode cycle. Other HRESULTs request pixel fallback.
HRESULT RotateJpegLosslesslyQuarterTurns(
    const std::wstring& sourcePath,
    const std::wstring& destinationPath,
    int quarterTurns,
    FileIdentityRecord* outIdentity = nullptr);

HRESULT RotateJpegLosslessly(
    const std::wstring& sourcePath,
    const std::wstring& destinationPath,
    bool clockwise,
    FileIdentityRecord* outIdentity = nullptr);

}  // namespace fasticc
