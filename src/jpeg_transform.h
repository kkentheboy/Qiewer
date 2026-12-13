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

// Sanitizes a WIC-encoded edited JPEG after metadata block copy: removes IFD1
// preview bytes and normalizes final dimensions, orientation and density.
HRESULT NormalizeEditedJpegMetadata(
    const std::wstring& path, UINT outputWidth, UINT outputHeight,
    unsigned int densityDpi = 0u, bool allowJfifSourceDensity = false);

HRESULT RotateJpegLosslessly(
    const std::wstring& sourcePath,
    const std::wstring& destinationPath,
    bool clockwise,
    FileIdentityRecord* outIdentity = nullptr);

}  // namespace fasticc
