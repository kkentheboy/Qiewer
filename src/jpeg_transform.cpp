#include "jpeg_transform.h"
#include "file_handle_stream.h"

// GDI+ declarations use COM stream and property metadata types. With
// WIN32_LEAN_AND_MEAN those are not pulled in by windows.h, so include them
// explicitly before gdiplus.h.
#include <objidl.h>
#include <propidl.h>
#include <shlwapi.h>
#include <gdiplus.h>
#include <algorithm>
#include <atomic>
#include <new>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "shlwapi.lib")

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

std::uint16_t RotatedOrientation(std::uint16_t orientation, int quarterTurns) {
    static constexpr std::uint16_t clockwiseMap[9] = {0, 6, 7, 8, 5, 2, 3, 4, 1};
    orientation = std::clamp<std::uint16_t>(orientation, 1, 8);
    const int normalizedTurns = ((quarterTurns % 4) + 4) % 4;
    for (int step = 0; step < normalizedTurns; ++step) {
        orientation = clockwiseMap[orientation];
    }
    return orientation;
}

struct CreatedJpegOutput {
    HANDLE handle = INVALID_HANDLE_VALUE;
};

bool MarkCreatedJpegForDeletion(HANDLE handle) noexcept {
    if (handle == INVALID_HANDLE_VALUE) return false;
    FILE_DISPOSITION_INFO disposition{};
    disposition.DeleteFile = TRUE;
    return SetFileInformationByHandle(
        handle, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
}

bool CreateJpegOutput(
    const std::wstring& destinationPath,
    CreatedJpegOutput& output,
    FileIdentityRecord* identity) noexcept {
    output.handle = CreateFileW(
        destinationPath.c_str(),
        GENERIC_READ | GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (output.handle == INVALID_HANDLE_VALUE) return false;

    const FileIdentityRecord created = QueryFileHandleIdentity(output.handle);
    if (!created.valid || !created.hasStableFileId) {
        MarkCreatedJpegForDeletion(output.handle);
        CloseHandle(output.handle);
        output.handle = INVALID_HANDLE_VALUE;
        SetLastError(ERROR_INVALID_DATA);
        return false;
    }
    if (identity) *identity = created;
    return true;
}

void AbandonJpegOutput(CreatedJpegOutput& output) noexcept {
    if (output.handle == INVALID_HANDLE_VALUE) return;
    MarkCreatedJpegForDeletion(output.handle);
    CloseHandle(output.handle);
    output.handle = INVALID_HANDLE_VALUE;
}

bool CommitJpegOutput(
    CreatedJpegOutput& output,
    FileIdentityRecord* identity) noexcept {
    if (output.handle == INVALID_HANDLE_VALUE) return false;
    bool valid = FlushFileBuffers(output.handle) != FALSE;
    FileIdentityRecord committed{};
    if (valid) {
        committed = QueryFileHandleIdentity(output.handle);
        valid = committed.valid && committed.hasStableFileId;
    }
    if (valid && identity) *identity = committed;
    if (!valid) {
        AbandonJpegOutput(output);
        return false;
    }
    CloseHandle(output.handle);
    output.handle = INVALID_HANDLE_VALUE;
    return true;
}

bool CopySourceToCreatedJpeg(
    HANDLE source,
    HANDLE destination,
    std::uint64_t sourceBytes) noexcept {
    if (source == INVALID_HANDLE_VALUE || destination == INVALID_HANDLE_VALUE) return false;
    if (sourceBytes > static_cast<std::uint64_t>(std::numeric_limits<LONGLONG>::max())) {
        return false;
    }
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(source, zero, nullptr, FILE_BEGIN) ||
        !SetFilePointerEx(destination, zero, nullptr, FILE_BEGIN)) {
        return false;
    }
    std::array<BYTE, 64u * 1024u> buffer{};
    std::uint64_t remaining = sourceBytes;
    while (remaining != 0u) {
        const DWORD request = static_cast<DWORD>(std::min<std::uint64_t>(
            remaining, static_cast<std::uint64_t>(buffer.size())));
        DWORD read = 0u;
        if (!ReadFile(source, buffer.data(), request, &read, nullptr) || read != request) {
            return false;
        }
        DWORD written = 0u;
        if (!WriteFile(destination, buffer.data(), read, &written, nullptr) ||
            written != read) {
            return false;
        }
        remaining -= read;
    }
    return FlushFileBuffers(destination) != FALSE;
}

// Copies the JPEG byte-for-byte and changes only EXIF Orientation. This is the
// fastest path and preserves ICC, EXIF, GPS, thumbnails and the compressed scan.
bool CopyAndPatchExifOrientation(
    const std::wstring& sourcePath,
    const std::wstring& destinationPath,
    int quarterTurns,
    FileIdentityRecord* outIdentity) {
    const int normalizedTurns = ((quarterTurns % 4) + 4) % 4;
    if (normalizedTurns == 0) return false;
    CreatedJpegOutput output{};
    if (!CreateJpegOutput(destinationPath, output, nullptr)) return false;

    HANDLE source = CreateFileW(
        sourcePath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);
    if (source == INVALID_HANDLE_VALUE) {
        AbandonJpegOutput(output);
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(source, &size) || size.QuadPart < 4 ||
        static_cast<ULONGLONG>(size.QuadPart) > static_cast<ULONGLONG>(SIZE_MAX) ||
        !CopySourceToCreatedJpeg(source, output.handle,
            static_cast<std::uint64_t>(size.QuadPart))) {
        CloseHandle(source);
        AbandonJpegOutput(output);
        return false;
    }
    CloseHandle(source);

    HANDLE mapping = CreateFileMappingW(output.handle, nullptr, PAGE_READWRITE, 0, 0, nullptr);
    if (!mapping) {
        AbandonJpegOutput(output);
        return false;
    }
    BYTE* data = static_cast<BYTE*>(MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0));
    if (!data) {
        CloseHandle(mapping);
        AbandonJpegOutput(output);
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
                                            Write16(entry + 8, RotatedOrientation(oldOrientation, normalizedTurns), little);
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
        patched = FlushViewOfFile(data, 0) != FALSE;
    }
    UnmapViewOfFile(data);
    CloseHandle(mapping);
    if (!patched) {
        AbandonJpegOutput(output);
        return false;
    }
    if (!CommitJpegOutput(output, outIdentity)) return false;
    return true;
}

}  // namespace

HRESULT RotateJpegLosslesslyQuarterTurns(
    const std::wstring& sourcePath,
    const std::wstring& destinationPath,
    int quarterTurns,
    FileIdentityRecord* outIdentity) {
    if (outIdentity) *outIdentity = {};
    const int normalizedTurns = ((quarterTurns % 4) + 4) % 4;
    if (normalizedTurns == 0) {
        return E_INVALIDARG;
    }
    if (CopyAndPatchExifOrientation(sourcePath, destinationPath, normalizedTurns, outIdentity)) {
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
    // The encoder can report success while ignoring the transform for an
    // indexed (including grayscale) JPEG. Let the caller render these pixels.
    if (Gdiplus::IsIndexedPixelFormat(image.GetPixelFormat())) return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    CLSID jpegEncoder{};
    if (!FindEncoder(L"image/jpeg", jpegEncoder)) {
        return E_NOINTERFACE;
    }

    ULONG transform = Gdiplus::EncoderValueTransformRotate90;
    if (normalizedTurns == 2) {
        transform = Gdiplus::EncoderValueTransformRotate180;
    } else if (normalizedTurns == 3) {
        transform = Gdiplus::EncoderValueTransformRotate270;
    }
    Gdiplus::EncoderParameters parameters{};
    parameters.Count = 1;
    parameters.Parameter[0].Guid = Gdiplus::EncoderTransformation;
    parameters.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
    parameters.Parameter[0].NumberOfValues = 1;
    parameters.Parameter[0].Value = &transform;

    CreatedJpegOutput output{};
    if (!CreateJpegOutput(destinationPath, output, nullptr)) return E_FAIL;
    IStream* stream = new (std::nothrow) FileHandleStream(output.handle);
    HRESULT streamHr = stream ? S_OK : E_OUTOFMEMORY;
    if (FAILED(streamHr) || !stream) {
        AbandonJpegOutput(output);
        return E_FAIL;
    }
    const Gdiplus::Status status = image.Save(stream, &jpegEncoder, &parameters);
    if (status == Gdiplus::Ok) {
        streamHr = stream->Commit(STGC_DEFAULT);
    }
    stream->Release();
    if (status != Gdiplus::Ok || FAILED(streamHr) ||
        !CommitJpegOutput(output, outIdentity)) {
        AbandonJpegOutput(output);
        return E_FAIL;
    }
    return S_OK;
}

HRESULT RotateJpegLosslessly(
    const std::wstring& sourcePath,
    const std::wstring& destinationPath,
    bool clockwise,
    FileIdentityRecord* outIdentity) {
    return RotateJpegLosslesslyQuarterTurns(
        sourcePath, destinationPath, clockwise ? 1 : 3, outIdentity);
}

}  // namespace fasticc
