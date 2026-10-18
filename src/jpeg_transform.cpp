#include "jpeg_transform.h"

// GDI+ declarations use COM stream and property metadata types. With
// WIN32_LEAN_AND_MEAN those are not pulled in by windows.h, so include them
// explicitly before gdiplus.h.
#include <objidl.h>
#include <propidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#pragma comment(lib, "gdiplus.lib")

namespace fasticc {
namespace {

bool FindEncoder(const wchar_t* mime, CLSID& clsid) {
    UINT count = 0;
    UINT bytes = 0;
    if (Gdiplus::GetImageEncodersSize(&count, &bytes) != Gdiplus::Ok || bytes == 0) {
        return false;
    }
    std::vector<BYTE> storage(bytes);
    auto* encoders = reinterpret_cast<Gdiplus::ImageCodecInfo*>(storage.data());
    if (Gdiplus::GetImageEncoders(count, bytes, encoders) != Gdiplus::Ok) {
        return false;
    }
    for (UINT index = 0; index < count; ++index) {
        if (encoders[index].MimeType && _wcsicmp(encoders[index].MimeType, mime) == 0) {
            clsid = encoders[index].Clsid;
            return true;
        }
    }
    return false;
}

std::uint16_t Read16(const BYTE* bytes, bool littleEndian) {
    return littleEndian
        ? static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8u))
        : static_cast<std::uint16_t>((bytes[0] << 8u) | bytes[1]);
}

std::uint32_t Read32(const BYTE* bytes, bool littleEndian) {
    if (littleEndian) {
        return static_cast<std::uint32_t>(bytes[0]) |
            (static_cast<std::uint32_t>(bytes[1]) << 8u) |
            (static_cast<std::uint32_t>(bytes[2]) << 16u) |
            (static_cast<std::uint32_t>(bytes[3]) << 24u);
    }
    return (static_cast<std::uint32_t>(bytes[0]) << 24u) |
        (static_cast<std::uint32_t>(bytes[1]) << 16u) |
        (static_cast<std::uint32_t>(bytes[2]) << 8u) |
        static_cast<std::uint32_t>(bytes[3]);
}

void Write16(BYTE* bytes, std::uint16_t value, bool littleEndian) {
    if (littleEndian) {
        bytes[0] = static_cast<BYTE>(value & 0xFFu);
        bytes[1] = static_cast<BYTE>((value >> 8u) & 0xFFu);
    } else {
        bytes[0] = static_cast<BYTE>((value >> 8u) & 0xFFu);
        bytes[1] = static_cast<BYTE>(value & 0xFFu);
    }
}

std::uint16_t RotatedOrientation(std::uint16_t orientation, bool clockwise) {
    static constexpr std::uint16_t clockwiseMap[9] = {0, 6, 7, 8, 5, 2, 3, 4, 1};
    static constexpr std::uint16_t counterClockwiseMap[9] = {0, 8, 5, 6, 7, 4, 1, 2, 3};
    orientation = std::clamp<std::uint16_t>(orientation, 1, 8);
    return clockwise ? clockwiseMap[orientation] : counterClockwiseMap[orientation];
}

// Copies the JPEG byte-for-byte and changes only EXIF Orientation. This is the
// fastest path and preserves ICC, EXIF, GPS, thumbnails and the compressed scan.
bool CopyAndPatchExifOrientation(
    const std::wstring& sourcePath,
    const std::wstring& destinationPath,
    bool clockwise) {
    DeleteFileW(destinationPath.c_str());
    if (!CopyFileW(sourcePath.c_str(), destinationPath.c_str(), FALSE)) {
        return false;
    }

    HANDLE file = CreateFileW(
        destinationPath.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        DeleteFileW(destinationPath.c_str());
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 4 || size.QuadPart > SIZE_MAX) {
        CloseHandle(file);
        DeleteFileW(destinationPath.c_str());
        return false;
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, 0, nullptr);
    if (!mapping) {
        CloseHandle(file);
        DeleteFileW(destinationPath.c_str());
        return false;
    }
    BYTE* data = static_cast<BYTE*>(MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0));
    if (!data) {
        CloseHandle(mapping);
        CloseHandle(file);
        DeleteFileW(destinationPath.c_str());
        return false;
    }

    const std::size_t length = static_cast<std::size_t>(size.QuadPart);
    bool patched = false;
    if (data[0] == 0xFF && data[1] == 0xD8) {
        std::size_t position = 2;
        while (position + 4 <= length) {
            if (data[position] != 0xFF) break;
            while (position < length && data[position] == 0xFF) ++position;
            if (position >= length) break;
            const BYTE marker = data[position++];
            if (marker == 0xDA || marker == 0xD9) break;
            if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) continue;
            if (position + 2 > length) break;
            const std::size_t segmentLength =
                (static_cast<std::size_t>(data[position]) << 8u) | data[position + 1];
            if (segmentLength < 2 || position + segmentLength > length) break;
            const std::size_t payload = position + 2;
            const std::size_t payloadBytes = segmentLength - 2;
            if (marker == 0xE1 && payloadBytes >= 14 &&
                memcmp(data + payload, "Exif\0\0", 6) == 0) {
                BYTE* tiff = data + payload + 6;
                const std::size_t tiffBytes = payloadBytes - 6;
                if (tiffBytes >= 8) {
                    const bool little = tiff[0] == 'I' && tiff[1] == 'I';
                    const bool big = tiff[0] == 'M' && tiff[1] == 'M';
                    if ((little || big) && Read16(tiff + 2, little) == 42) {
                        const std::uint32_t ifdOffset = Read32(tiff + 4, little);
                        const std::size_t ifdOffsetSize = static_cast<std::size_t>(ifdOffset);
                        if (ifdOffsetSize <= tiffBytes) {
                            const std::size_t ifdRemaining = tiffBytes - ifdOffsetSize;
                            if (ifdRemaining >= 2u) {
                                BYTE* ifd = tiff + ifdOffsetSize;
                                const std::uint16_t count = Read16(ifd, little);
                                const std::size_t entryBytes = static_cast<std::size_t>(count) * 12u;
                                if (entryBytes <= ifdRemaining - 2u) {
                                    for (std::uint16_t index = 0; index < count; ++index) {
                                        BYTE* entry = ifd + 2u + static_cast<std::size_t>(index) * 12u;
                                        const std::uint16_t tag = Read16(entry, little);
                                        const std::uint16_t type = Read16(entry + 2, little);
                                        const std::uint32_t itemCount = Read32(entry + 4, little);
                                        if (tag == 0x0112 && type == 3 && itemCount >= 1) {
                                            const std::uint16_t oldOrientation = Read16(entry + 8, little);
                                            Write16(entry + 8, RotatedOrientation(oldOrientation, clockwise), little);
                                            patched = true;
                                            break;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (patched) break;
            position += segmentLength;
        }
    }

    if (patched) {
        FlushViewOfFile(data, 0);
        FlushFileBuffers(file);
    }
    UnmapViewOfFile(data);
    CloseHandle(mapping);
    CloseHandle(file);
    if (!patched) {
        DeleteFileW(destinationPath.c_str());
    }
    return patched;
}

}  // namespace

HRESULT RotateJpegLosslessly(
    const std::wstring& sourcePath,
    const std::wstring& destinationPath,
    bool clockwise) {
    if (CopyAndPatchExifOrientation(sourcePath, destinationPath, clockwise)) {
        return S_OK;
    }

    // JPEG without an EXIF orientation tag: ask the JPEG encoder to transform
    // the compressed coefficients instead of doing a normal quality-based save.
    Gdiplus::Image image(sourcePath.c_str(), FALSE);
    GUID rawFormat{};
    if (image.GetLastStatus() != Gdiplus::Ok || image.GetRawFormat(&rawFormat) != Gdiplus::Ok ||
        !IsEqualGUID(rawFormat, Gdiplus::ImageFormatJPEG)) {
        return E_FAIL;
    }
    CLSID jpegEncoder{};
    if (!FindEncoder(L"image/jpeg", jpegEncoder)) {
        return E_NOINTERFACE;
    }

    ULONG transform = clockwise
        ? Gdiplus::EncoderValueTransformRotate90
        : Gdiplus::EncoderValueTransformRotate270;
    Gdiplus::EncoderParameters parameters{};
    parameters.Count = 1;
    parameters.Parameter[0].Guid = Gdiplus::EncoderTransformation;
    parameters.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
    parameters.Parameter[0].NumberOfValues = 1;
    parameters.Parameter[0].Value = &transform;

    DeleteFileW(destinationPath.c_str());
    const Gdiplus::Status status = image.Save(destinationPath.c_str(), &jpegEncoder, &parameters);
    return status == Gdiplus::Ok ? S_OK : E_FAIL;
}

}  // namespace fasticc
