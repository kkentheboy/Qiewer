#include "jpeg_preview_metadata.h"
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


void Write32(BYTE* bytes, std::uint32_t value, bool littleEndian) {
    for (unsigned int index = 0u; index < 4u; ++index) {
        bytes[littleEndian ? index : 3u - index] = static_cast<BYTE>((value >> (index * 8u)) & 0xFFu);
    }
}
bool ReadExifIfd(const BYTE* tiff, std::size_t tiffBytes, bool littleEndian,
    std::uint32_t offset, std::uint16_t& count, std::size_t& nextPointerOffset) noexcept {
    if (!tiff || offset < 8u || offset > tiffBytes) return false;
    const std::size_t start = static_cast<std::size_t>(offset);
    if (tiffBytes - start < 2u) return false;
    count = Read16(tiff + start, littleEndian);
    const std::size_t entriesBytes = static_cast<std::size_t>(count) * 12u;
    if (entriesBytes > tiffBytes - start - 2u) return false;
    nextPointerOffset = start + 2u + entriesBytes;
    return tiffBytes - nextPointerOffset >= 4u;
}
BYTE* FindExifEntry(BYTE* tiff, std::size_t tiffBytes, bool littleEndian,
    std::uint32_t ifdOffset, std::uint16_t wantedTag) noexcept {
    std::uint16_t count = 0u;
    std::size_t nextPointerOffset = 0u;
    if (!ReadExifIfd(tiff, tiffBytes, littleEndian, ifdOffset, count, nextPointerOffset)) return nullptr;
    const std::size_t start = static_cast<std::size_t>(ifdOffset) + 2u;
    for (std::uint16_t index = 0u; index < count; ++index) {
        BYTE* entry = tiff + start + static_cast<std::size_t>(index) * 12u;
        if (Read16(entry, littleEndian) == wantedTag) return entry;
    }
    return nullptr;
}
bool ReadExifLongScalar(const BYTE* entry, bool littleEndian, std::uint32_t& value) noexcept {
    if (!entry || Read16(entry + 2u, littleEndian) != 4u || Read32(entry + 4u, littleEndian) != 1u) return false;
    value = Read32(entry + 8u, littleEndian);
    return true;
}
bool RemoveExifThumbnailFromTiff(BYTE* tiff, std::size_t tiffBytes) noexcept {
    if (!tiff || tiffBytes < 8u) return false;
    const bool littleEndian = tiff[0] == 'I' && tiff[1] == 'I';
    if (!littleEndian && !(tiff[0] == 'M' && tiff[1] == 'M')) return false;
    if (Read16(tiff + 2u, littleEndian) != 42u) return false;
    const std::uint32_t ifd0Offset = Read32(tiff + 4u, littleEndian);
    std::uint16_t ifd0Count = 0u;
    std::size_t ifd0NextPointerOffset = 0u;
    if (!ReadExifIfd(tiff, tiffBytes, littleEndian, ifd0Offset, ifd0Count, ifd0NextPointerOffset)) return false;
    BYTE* nextIfdPointer = tiff + ifd0NextPointerOffset;
    const std::uint32_t ifd1Offset = Read32(nextIfdPointer, littleEndian);
    if (ifd1Offset == 0u) return true;
    std::uint16_t ifd1Count = 0u;
    std::size_t ifd1NextPointerOffset = 0u;
    if (static_cast<std::uint64_t>(ifd1Offset) < static_cast<std::uint64_t>(ifd0NextPointerOffset) + 4u ||
        !ReadExifIfd(tiff, tiffBytes, littleEndian, ifd1Offset, ifd1Count, ifd1NextPointerOffset) ||
        Read32(tiff + ifd1NextPointerOffset, littleEndian) != 0u) return false;
    if (FindExifEntry(tiff, tiffBytes, littleEndian, ifd1Offset, 0x0111u) ||
        FindExifEntry(tiff, tiffBytes, littleEndian, ifd1Offset, 0x0117u) ||
        FindExifEntry(tiff, tiffBytes, littleEndian, ifd1Offset, 0x0144u) ||
        FindExifEntry(tiff, tiffBytes, littleEndian, ifd1Offset, 0x0145u)) return false;
    const BYTE* offsetEntry = FindExifEntry(tiff, tiffBytes, littleEndian, ifd1Offset, 0x0201u);
    const BYTE* lengthEntry = FindExifEntry(tiff, tiffBytes, littleEndian, ifd1Offset, 0x0202u);
    if ((offsetEntry == nullptr) != (lengthEntry == nullptr)) return false;
    if (offsetEntry) {
        std::uint32_t thumbnailOffset = 0u, thumbnailLength = 0u;
        const std::size_t directoryEnd = ifd1NextPointerOffset + 4u;
        if (!ReadExifLongScalar(offsetEntry, littleEndian, thumbnailOffset) ||
            !ReadExifLongScalar(lengthEntry, littleEndian, thumbnailLength) ||
            thumbnailOffset < directoryEnd || thumbnailOffset > tiffBytes ||
            thumbnailLength < 4u || thumbnailLength > tiffBytes - thumbnailOffset ||
            tiff[thumbnailOffset] != 0xffu || tiff[thumbnailOffset + 1u] != 0xd8u) return false;
        BYTE* previewEnd = tiff + thumbnailOffset + thumbnailLength;
        bool sawEoi = false;
        for (const BYTE* cursor = tiff + thumbnailOffset + 2u; cursor + 1u < previewEnd; ++cursor) {
            if (cursor[0] == 0xffu && cursor[1] == 0xd9u) { sawEoi = true; break; }
        }
        if (!sawEoi) return false;
        std::fill(tiff + thumbnailOffset, previewEnd, static_cast<BYTE>(0));
    }
    std::fill(tiff + ifd1Offset, tiff + ifd1NextPointerOffset + 4u, static_cast<BYTE>(0));
    std::fill(nextIfdPointer, nextIfdPointer + 4u, static_cast<BYTE>(0));
    return true;
}
void ClearJfifThumbnail(BYTE* payload, std::size_t payloadBytes) noexcept {
    if (!payload || payloadBytes < 14u || std::memcmp(payload, "JFIF\0", 5u) != 0) return;
    payload[12u] = 0u; payload[13u] = 0u;
    std::fill(payload + 14u, payload + payloadBytes, static_cast<BYTE>(0));
}
bool IsJpegMultiPictureIndex(BYTE marker, const BYTE* payload, std::size_t size) noexcept {
    return marker == 0xe2u && size >= 4u && std::memcmp(payload, "MPF\0", 4u) == 0;
}

void ClearJpegMetadataSegment(BYTE& marker, BYTE* payload, std::size_t size) noexcept {
    marker = 0xfeu; // Use a zeroed COM segment to retain all following offsets.
    std::fill(payload, payload + size, static_cast<BYTE>(0));
}

bool SanitizeJpegBufferXmp(BYTE* data,std::size_t length,UINT width,UINT height) noexcept {
    try {
        std::vector<JpegXmpMarker> packets;
        std::vector<BYTE*> markerBytes;
        if(!VisitJpegSegments(data,length,[&](BYTE& marker,BYTE* payload,std::size_t size) {
            if(IsJpegXmpMarker(marker,payload,size)) {packets.push_back({payload,size});markerBytes.push_back(&marker);}
            return true;
        })) return false;
        SanitizeJpegXmpGroup(packets,width,height);
        for(std::size_t i=0;i<packets.size();++i) if(packets[i].discard)
            ClearJpegMetadataSegment(*markerBytes[i],packets[i].data,packets[i].size);
        return true;
    } catch (...) {return false;}
}
bool SetExifScalarIfPresent(BYTE* tiff, std::size_t tiffBytes, bool littleEndian,
    std::uint32_t ifdOffset, std::uint16_t tag, std::uint32_t value) noexcept;
bool RemoveExifThumbnailsFromJpegBuffer(BYTE* data, std::size_t length,
    std::uint16_t orientation = 0u) noexcept {
    if (!SanitizeJpegBufferXmp(data,length,0u,0u)) return false;
    try {
        const auto nestedExif=[orientation](BYTE* payload,std::size_t size) {
            if(size>=6u && std::memcmp(payload,"Exif\0\0",6u)==0) {payload+=6u;size-=6u;}
            if (!RemoveExifThumbnailFromTiff(payload,size)) return false;
            if (!orientation) return true;
            if (size < 8u) return false;
            const bool little = payload[0]=='I' && payload[1]=='I';
            return SetExifScalarIfPresent(payload,size,little,Read32(payload+4u,little),0x0112u,orientation);
        };
        std::size_t end=0;
        if(!VisitJpegSegments(data,length,[&](BYTE& marker,BYTE* payload,std::size_t size) {
            if(DiscardOrSanitizeJpegPreviewMarker(marker,payload,size,0u,0u,true,nestedExif))
                ClearJpegMetadataSegment(marker,payload,size);
            else if(marker==0xe0u) ClearJfifThumbnail(payload,size);
            else if(marker==0xe1u && size>=6u && std::memcmp(payload,"Exif\0\0",6u)==0 && !nestedExif(payload+6u,size-6u)) return false;
            // A lossless copy with a multi-picture index may retain additional
            // source frames. Refuse it and let the caller render a single frame.
            else if(IsJpegMultiPictureIndex(marker,payload,size)) return false;
            return true;
        },&end)) return false;
        // Reject non-padding trailing data rather than copying an opaque image.
        return std::all_of(data+end,data+length,[](BYTE b){return b==0u || b==0xffu;});
    } catch (...) {return false;}
}
bool RemoveExifThumbnailsFromJpegHandle(HANDLE handle) noexcept {
    if (handle == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(handle, &size) || size.QuadPart < 4 ||
        static_cast<ULONGLONG>(size.QuadPart) > static_cast<ULONGLONG>(SIZE_MAX)) return false;
    HANDLE mapping = CreateFileMappingW(handle, nullptr, PAGE_READWRITE, 0, 0, nullptr);
    if (!mapping) return false;
    BYTE* data = static_cast<BYTE*>(MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0));
    if (!data) { CloseHandle(mapping); return false; }
    const bool sanitized = RemoveExifThumbnailsFromJpegBuffer(data, static_cast<std::size_t>(size.QuadPart));
    const bool flushed = sanitized && FlushViewOfFile(data, 0) != FALSE;
    UnmapViewOfFile(data); CloseHandle(mapping);
    return flushed;
}
struct JpegOutputDensity { unsigned int x = 1u; unsigned int y = 1u; bool physical = false; };
BYTE* ExifRationalValue(BYTE* tiff, std::size_t tiffBytes, bool littleEndian, const BYTE* entry) noexcept {
    if (!entry || Read16(entry + 2u, littleEndian) != 5u || Read32(entry + 4u, littleEndian) != 1u) return nullptr;
    const std::uint32_t offset = Read32(entry + 8u, littleEndian);
    if (offset < 8u || offset > tiffBytes || tiffBytes - offset < 8u) return nullptr;
    return tiff + offset;
}
bool ReadExifDensityFromTiff(BYTE* tiff, std::size_t tiffBytes, JpegOutputDensity& density) noexcept {
    if (!tiff || tiffBytes < 8u) return false;
    const bool littleEndian = tiff[0] == 'I' && tiff[1] == 'I';
    if (!littleEndian && !(tiff[0] == 'M' && tiff[1] == 'M')) return false;
    if (Read16(tiff + 2u, littleEndian) != 42u) return false;
    const std::uint32_t ifd0Offset = Read32(tiff + 4u, littleEndian);
    std::uint16_t count = 0u; std::size_t next = 0u;
    if (!ReadExifIfd(tiff, tiffBytes, littleEndian, ifd0Offset, count, next)) return false;
    const BYTE* unitEntry = FindExifEntry(tiff, tiffBytes, littleEndian, ifd0Offset, 0x0128u);
    const BYTE* xEntry = FindExifEntry(tiff, tiffBytes, littleEndian, ifd0Offset, 0x011au);
    const BYTE* yEntry = FindExifEntry(tiff, tiffBytes, littleEndian, ifd0Offset, 0x011bu);
    if (!unitEntry || Read16(unitEntry + 2u, littleEndian) != 3u || Read32(unitEntry + 4u, littleEndian) != 1u) return false;
    const std::uint16_t unit = Read16(unitEntry + 8u, littleEndian);
    if (unit != 2u && unit != 3u) return false;
    BYTE* x = ExifRationalValue(tiff, tiffBytes, littleEndian, xEntry);
    BYTE* y = ExifRationalValue(tiff, tiffBytes, littleEndian, yEntry);
    if (!x || !y) return false;
    const std::uint32_t xd = Read32(x + 4u, littleEndian), yd = Read32(y + 4u, littleEndian);
    if (!xd || !yd) return false;
    const double conversion = unit == 3u ? 2.54 : 1.0;
    const double xDpi = static_cast<double>(Read32(x, littleEndian)) / xd * conversion;
    const double yDpi = static_cast<double>(Read32(y, littleEndian)) / yd * conversion;
    if (xDpi < 0.5 || yDpi < 0.5 || xDpi >= 65535.5 || yDpi >= 65535.5) return false;
    density.x = static_cast<unsigned int>(xDpi + 0.5);
    density.y = static_cast<unsigned int>(yDpi + 0.5);
    density.physical = density.x > 0u && density.y > 0u;
    return density.physical;
}
JpegOutputDensity ReadJpegOutputDensity(BYTE* data, std::size_t length, bool allowJfifSourceDensity) noexcept {
    JpegOutputDensity exifDensity{}, jfifDensity{};
    if (!data || length < 4u || data[0] != 0xffu || data[1] != 0xd8u) return {};
    std::size_t position = 2u;
    while (position + 2u <= length) {
        if (data[position] != 0xffu) break;
        while (position < length && data[position] == 0xffu) ++position;
        if (position >= length) break;
        const BYTE marker = data[position++];
        if (marker == 0xdau || marker == 0xd9u) break;
        if (marker == 0x01u || (marker >= 0xd0u && marker <= 0xd7u)) continue;
        if (position + 2u > length) break;
        const std::size_t segmentLength = (static_cast<std::size_t>(data[position]) << 8u) | data[position + 1u];
        if (segmentLength < 2u || segmentLength > length - position) break;
        const std::size_t payload = position + 2u, payloadBytes = segmentLength - 2u;
        if (marker == 0xe1u && payloadBytes >= 14u && std::memcmp(data + payload, "Exif\0\0", 6u) == 0 && !exifDensity.physical) {
            ReadExifDensityFromTiff(data + payload + 6u, payloadBytes - 6u, exifDensity);
        } else if (marker == 0xe0u && payloadBytes >= 12u && std::memcmp(data + payload, "JFIF\0", 5u) == 0) {
            const BYTE unit = data[payload + 7u];
            const unsigned int x = Read16(data + payload + 8u, false), y = Read16(data + payload + 10u, false);
            if ((unit == 1u || unit == 2u) && x && y) {
                const double conversion = unit == 2u ? 2.54 : 1.0;
                const double xd = static_cast<double>(x) * conversion, yd = static_cast<double>(y) * conversion;
                if (xd < 65535.5 && yd < 65535.5) jfifDensity = {static_cast<unsigned int>(xd + 0.5), static_cast<unsigned int>(yd + 0.5), true};
            }
        }
        position += segmentLength;
    }
    return exifDensity.physical ? exifDensity : (allowJfifSourceDensity ? jfifDensity : JpegOutputDensity{});
}
bool SetExifScalarIfPresent(BYTE* tiff, std::size_t tiffBytes, bool littleEndian,
    std::uint32_t ifdOffset, std::uint16_t tag, std::uint32_t value) noexcept {
    BYTE* entry = FindExifEntry(tiff, tiffBytes, littleEndian, ifdOffset, tag);
    if (!entry) return true;
    if (Read32(entry + 4u, littleEndian) != 1u) return false;
    const std::uint16_t type = Read16(entry + 2u, littleEndian);
    if (type == 3u && value <= 65535u) {
        Write16(entry + 8u, static_cast<std::uint16_t>(value), littleEndian);
        Write16(entry + 10u, 0u, littleEndian);
        return true;
    }
    if (type == 4u) { Write32(entry + 8u, value, littleEndian); return true; }
    return false;
}
bool SetExifRationalIfPresent(BYTE* tiff, std::size_t tiffBytes, bool littleEndian,
    std::uint32_t ifdOffset, std::uint16_t tag, std::uint32_t numerator) noexcept {
    BYTE* entry = FindExifEntry(tiff, tiffBytes, littleEndian, ifdOffset, tag);
    if (!entry) return true;
    BYTE* rational = ExifRationalValue(tiff, tiffBytes, littleEndian, entry);
    if (!rational) return false;
    Write32(rational, numerator, littleEndian); Write32(rational + 4u, 1u, littleEndian);
    return true;
}
bool NormalizeExifTiffForEditedJpeg(BYTE* tiff, std::size_t tiffBytes, UINT outputWidth, UINT outputHeight,
    const JpegOutputDensity& density) noexcept {
    if (!RemoveExifThumbnailFromTiff(tiff, tiffBytes)) return false;
    const bool littleEndian = tiff[0] == 'I' && tiff[1] == 'I';
    const std::uint32_t ifd0Offset = Read32(tiff + 4u, littleEndian);
    std::uint16_t ifd0Count = 0u; std::size_t ifd0Next = 0u;
    if (!ReadExifIfd(tiff, tiffBytes, littleEndian, ifd0Offset, ifd0Count, ifd0Next)) return false;
    if (!SetExifScalarIfPresent(tiff, tiffBytes, littleEndian, ifd0Offset, 0x0112u, 1u) ||
        !SetExifScalarIfPresent(tiff, tiffBytes, littleEndian, ifd0Offset, 0x0100u, outputWidth) ||
        !SetExifScalarIfPresent(tiff, tiffBytes, littleEndian, ifd0Offset, 0x0101u, outputHeight)) return false;
    BYTE* exifPointer = FindExifEntry(tiff, tiffBytes, littleEndian, ifd0Offset, 0x8769u);
    if (exifPointer) {
        std::uint32_t exifIfdOffset = 0u; std::uint16_t exifCount = 0u; std::size_t exifNext = 0u;
        if (!ReadExifLongScalar(exifPointer, littleEndian, exifIfdOffset) ||
            !ReadExifIfd(tiff, tiffBytes, littleEndian, exifIfdOffset, exifCount, exifNext) ||
            !SetExifScalarIfPresent(tiff, tiffBytes, littleEndian, exifIfdOffset, 0xa002u, outputWidth) ||
            !SetExifScalarIfPresent(tiff, tiffBytes, littleEndian, exifIfdOffset, 0xa003u, outputHeight)) return false;
    }
    BYTE* xResolution = FindExifEntry(tiff, tiffBytes, littleEndian, ifd0Offset, 0x011au);
    BYTE* yResolution = FindExifEntry(tiff, tiffBytes, littleEndian, ifd0Offset, 0x011bu);
    if (xResolution && yResolution) {
        if (!SetExifRationalIfPresent(tiff, tiffBytes, littleEndian, ifd0Offset, 0x011au, density.physical ? density.x : 1u) ||
            !SetExifRationalIfPresent(tiff, tiffBytes, littleEndian, ifd0Offset, 0x011bu, density.physical ? density.y : 1u)) return false;
    } else {
        if (xResolution && !SetExifRationalIfPresent(tiff, tiffBytes, littleEndian, ifd0Offset, 0x011au, 1u)) return false;
        if (yResolution && !SetExifRationalIfPresent(tiff, tiffBytes, littleEndian, ifd0Offset, 0x011bu, 1u)) return false;
    }
    return SetExifScalarIfPresent(tiff, tiffBytes, littleEndian, ifd0Offset, 0x0128u,
        density.physical && xResolution && yResolution ? 2u : 1u);
}
bool NormalizeEditedJpegMetadataBuffer(BYTE* data, std::size_t length, UINT outputWidth, UINT outputHeight,
    unsigned int requestedDpi, bool allowJfifSourceDensity) noexcept {
    if (!data || length < 4u || data[0] != 0xffu || data[1] != 0xd8u ||
        outputWidth == 0u || outputHeight == 0u || outputWidth > 65535u || outputHeight > 65535u) return false;
    JpegOutputDensity density = requestedDpi
        ? JpegOutputDensity{std::clamp(requestedDpi, 1u, 65535u), std::clamp(requestedDpi, 1u, 65535u), true}
        : ReadJpegOutputDensity(data, length, allowJfifSourceDensity);
    if (!density.physical) density = {};
    if (!SanitizeJpegBufferXmp(data,length,outputWidth,outputHeight)) return false;
    try {
        const auto nestedExif=[&](BYTE* payload,std::size_t size) {
            if(size>=6u && std::memcmp(payload,"Exif\0\0",6u)==0) {payload+=6u;size-=6u;}
            return NormalizeExifTiffForEditedJpeg(payload,size,outputWidth,outputHeight,density);
        };
        std::size_t end=0;
        if(!VisitJpegSegments(data,length,[&](BYTE& marker,BYTE* payload,std::size_t size) {
            if(DiscardOrSanitizeJpegPreviewMarker(marker,payload,size,outputWidth,outputHeight,true,nestedExif) ||
                IsJpegMultiPictureIndex(marker,payload,size)) ClearJpegMetadataSegment(marker,payload,size);
            else if(marker==0xe0u && size>=12u && std::memcmp(payload,"JFIF\0",5u)==0) {
                ClearJfifThumbnail(payload,size);
                payload[7u]=density.physical ? 1u : 0u;
                Write16(payload+8u,static_cast<std::uint16_t>(density.x),false);
                Write16(payload+10u,static_cast<std::uint16_t>(density.y),false);
            } else if(marker==0xe1u && size>=6u && std::memcmp(payload,"Exif\0\0",6u)==0 &&
                !NormalizeExifTiffForEditedJpeg(payload+6u,size-6u,outputWidth,outputHeight,density))
                ClearJpegMetadataSegment(marker,payload,size);
            return true;
        },&end)) return false;
        // Edited output is a single image. Zero trailing bytes in the temporary
        // output so no secondary frame survives publication.
        std::fill(data+end,data+length,static_cast<BYTE>(0));
        return true;
    } catch (...) {return false;}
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
    std::uint16_t patchedOrientation = 0u;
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
                                        if (tag == 0x0112 && type == 3 && itemCount == 1u) {
                                            const std::uint16_t oldOrientation = Read16(entry + 8, little);
                                            patchedOrientation = RotatedOrientation(oldOrientation, normalizedTurns);
                                            Write16(entry + 8, patchedOrientation, little);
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

    if (patched) patched = RemoveExifThumbnailsFromJpegBuffer(data, length, patchedOrientation);
    if (patched) patched = FlushViewOfFile(data, 0) != FALSE;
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


HRESULT NormalizeEditedJpegMetadata(
    const std::wstring& path, UINT outputWidth, UINT outputHeight,
    unsigned int densityDpi, bool allowJfifSourceDensity) {
    if (path.empty() || outputWidth == 0u || outputHeight == 0u ||
        outputWidth > 65535u || outputHeight > 65535u) return E_INVALIDARG;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) {
        const DWORD error = GetLastError(); CloseHandle(file); return HRESULT_FROM_WIN32(error);
    }
    if (size.QuadPart < 4 || static_cast<ULONGLONG>(size.QuadPart) > static_cast<ULONGLONG>(SIZE_MAX)) {
        CloseHandle(file); return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, 0, nullptr);
    if (!mapping) {
        const DWORD error = GetLastError(); CloseHandle(file); return HRESULT_FROM_WIN32(error);
    }
    BYTE* data = static_cast<BYTE*>(MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0));
    if (!data) {
        const DWORD error = GetLastError(); CloseHandle(mapping); CloseHandle(file); return HRESULT_FROM_WIN32(error);
    }
    const bool normalized = NormalizeEditedJpegMetadataBuffer(data, static_cast<std::size_t>(size.QuadPart),
        outputWidth, outputHeight, densityDpi, allowJfifSourceDensity);
    DWORD error = normalized ? ERROR_SUCCESS : ERROR_INVALID_DATA;
    if (normalized && !FlushViewOfFile(data, 0)) error = GetLastError();
    UnmapViewOfFile(data); CloseHandle(mapping);
    if (error == ERROR_SUCCESS && !FlushFileBuffers(file)) error = GetLastError();
    CloseHandle(file);
    return error == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(error);
}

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
        !RemoveExifThumbnailsFromJpegHandle(output.handle) ||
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
