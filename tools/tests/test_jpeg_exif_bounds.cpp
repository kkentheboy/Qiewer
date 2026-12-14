#include "../../src/jpeg_fast_decoder.h"
#include "../../src/jpeg_transform.h"

#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace {

void Check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::cerr << "CHECK failed: " << expression << " at line " << line << '\n';
        std::exit(EXIT_FAILURE);
    }
}

#define CHECK(expression) Check(static_cast<bool>(expression), #expression, __LINE__)

enum class ByteOrder {
    Little,
    Big,
};

bool IsLittle(ByteOrder order) noexcept {
    return order == ByteOrder::Little;
}

void Append16(std::vector<BYTE>& bytes, std::uint16_t value, ByteOrder order) {
    if (IsLittle(order)) {
        bytes.push_back(static_cast<BYTE>(value & 0xffu));
        bytes.push_back(static_cast<BYTE>(value >> 8u));
    } else {
        bytes.push_back(static_cast<BYTE>(value >> 8u));
        bytes.push_back(static_cast<BYTE>(value & 0xffu));
    }
}

void Append32(std::vector<BYTE>& bytes, std::uint32_t value, ByteOrder order) {
    if (IsLittle(order)) {
        bytes.push_back(static_cast<BYTE>(value & 0xffu));
        bytes.push_back(static_cast<BYTE>((value >> 8u) & 0xffu));
        bytes.push_back(static_cast<BYTE>((value >> 16u) & 0xffu));
        bytes.push_back(static_cast<BYTE>(value >> 24u));
    } else {
        bytes.push_back(static_cast<BYTE>(value >> 24u));
        bytes.push_back(static_cast<BYTE>((value >> 16u) & 0xffu));
        bytes.push_back(static_cast<BYTE>((value >> 8u) & 0xffu));
        bytes.push_back(static_cast<BYTE>(value & 0xffu));
    }
}

std::uint16_t Read16(const BYTE* bytes, ByteOrder order) {
    return IsLittle(order)
        ? static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8u))
        : static_cast<std::uint16_t>((bytes[0] << 8u) | bytes[1]);
}

std::uint32_t Read32(const BYTE* bytes, ByteOrder order) {
    if (IsLittle(order)) {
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

std::vector<BYTE> MakeExifPayload(
    ByteOrder order,
    std::uint32_t ifdOffset,
    std::uint16_t count,
    bool includeOrientation) {
    std::vector<BYTE> payload{'E', 'x', 'i', 'f', 0u, 0u};
    payload.push_back(IsLittle(order) ? 'I' : 'M');
    payload.push_back(IsLittle(order) ? 'I' : 'M');
    Append16(payload, 42u, order);
    Append32(payload, ifdOffset, order);
    if (ifdOffset == 8u) {
        Append16(payload, count, order);
        if (includeOrientation) {
            Append16(payload, 0x0112u, order);
            Append16(payload, 3u, order);
            Append32(payload, 1u, order);
            Append16(payload, 6u, order);
            Append16(payload, 0u, order);
            Append32(payload, 0u, order);  // complete IFD0 next-directory link
        }
    }
    return payload;
}

std::vector<BYTE> AddExifApp1(
    const std::vector<BYTE>& jpeg,
    const std::vector<BYTE>& exifPayload) {
    CHECK(jpeg.size() >= 2u);
    CHECK(jpeg[0] == 0xffu && jpeg[1] == 0xd8u);
    CHECK(exifPayload.size() <= 65533u);
    const std::size_t segmentLength = exifPayload.size() + 2u;
    CHECK(segmentLength <= 65535u);

    std::vector<BYTE> result;
    result.reserve(jpeg.size() + exifPayload.size() + 4u);
    result.insert(result.end(), jpeg.begin(), jpeg.begin() + 2);
    result.push_back(0xffu);
    result.push_back(0xe1u);
    result.push_back(static_cast<BYTE>(segmentLength >> 8u));
    result.push_back(static_cast<BYTE>(segmentLength));
    result.insert(result.end(), exifPayload.begin(), exifPayload.end());
    result.insert(result.end(), jpeg.begin() + 2, jpeg.end());
    return result;
}

std::vector<BYTE> AddJfifThumbnailApp0(const std::vector<BYTE>& jpeg) {
    const std::vector<BYTE> payload{
        // JFIF says inch units but zero density; EXIF below supplies 350 DPI.
        'J', 'F', 'I', 'F', 0u, 1u, 2u, 1u, 0u, 0u, 0u, 0u,
        1u, 1u, 0x11u, 0x22u, 0x33u};
    std::vector<BYTE> result;
    result.reserve(jpeg.size() + payload.size() + 4u);
    result.insert(result.end(), jpeg.begin(), jpeg.begin() + 2);
    result.push_back(0xffu);
    result.push_back(0xe0u);
    Append16(result, static_cast<std::uint16_t>(payload.size() + 2u), ByteOrder::Big);
    result.insert(result.end(), payload.begin(), payload.end());
    result.insert(result.end(), jpeg.begin() + 2, jpeg.end());
    return result;
}

std::vector<BYTE> AddStaleMultiPictureIndex(const std::vector<BYTE>& jpeg) {
    const BYTE index[] = {0xffu, 0xe2u, 0u, 14u, 'M', 'P', 'F', 0u,
        'M', 'M', 0u, 42u, 0u, 0u, 0u, 8u};
    const BYTE otherApp2[] = {0xffu, 0xe2u, 0u, 9u, 'Q', 'i', 'e', 'w', 'e', 'r', 0u};
    auto result = jpeg;
    result.insert(result.begin() + 2, std::begin(index), std::end(index));
    result.insert(result.begin() + 2, std::begin(otherApp2), std::end(otherApp2));
    return result;
}

bool HasMultiPictureIndex(const std::vector<BYTE>& jpeg) {
    const BYTE signature[] = {'M', 'P', 'F', 0u};
    return std::search(jpeg.begin(), jpeg.end(), std::begin(signature), std::end(signature)) != jpeg.end();
}

bool JfifThumbnailsCleared(const std::vector<BYTE>& jpeg) {
    const BYTE signature[] = {'J', 'F', 'I', 'F', 0u};
    auto cursor = jpeg.begin();
    while (cursor != jpeg.end()) {
        const auto found = std::search(cursor, jpeg.end(), std::begin(signature), std::end(signature));
        if (found == jpeg.end()) break;
        const auto offset = static_cast<std::size_t>(found - jpeg.begin());
        if (offset < 4u) return false;
        const std::uint16_t segmentLength = Read16(&jpeg[offset - 2u], ByteOrder::Big);
        if (segmentLength < 16u || segmentLength - 2u > jpeg.size() - offset) return false;
        const std::size_t payloadBytes = segmentLength - 2u;
        if (*(found + 12) != 0u || *(found + 13) != 0u) return false;
        if (!std::all_of(found + 14, found + static_cast<std::ptrdiff_t>(payloadBytes),
                [](BYTE value) { return value == 0u; })) return false;
        cursor = found + static_cast<std::ptrdiff_t>(payloadBytes);
    }
    return true;
}

std::filesystem::path SourceRoot() {
    const std::filesystem::path sourceFile = std::filesystem::absolute(__FILE__);
    return sourceFile.parent_path().parent_path().parent_path();
}

std::filesystem::path FindJpegFixture() {
    wchar_t configured[32768]{};
    const DWORD configuredLength = GetEnvironmentVariableW(L"QIEWER_JPEG_FIXTURE", configured, 32768u);
    if (configuredLength > 0u) {
        if (configuredLength >= 32768u) return {};
        const std::filesystem::path path(configured);
        return std::filesystem::is_regular_file(path) ? path : std::filesystem::path{};
    }
    const auto fixture = SourceRoot() / "tools" / "test_assets" / "jpeg_exif" / "left01.jpg";
    return std::filesystem::is_regular_file(fixture) ? fixture : std::filesystem::path{};
}

std::vector<BYTE> ReadBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    CHECK(input.good());
    return std::vector<BYTE>(
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void WriteBytes(const std::filesystem::path& path, const std::vector<BYTE>& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    CHECK(output.good());
    output.write(reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
    CHECK(output.good());
}

std::optional<std::uint16_t> FindOrientation(const std::vector<BYTE>& jpeg) {
    static constexpr BYTE kExif[] = {'E', 'x', 'i', 'f', 0u, 0u};
    for (std::size_t index = 0u; index + sizeof(kExif) + 8u <= jpeg.size(); ++index) {
        if (std::memcmp(jpeg.data() + index, kExif, sizeof(kExif)) != 0) continue;
        const std::size_t tiffStart = index + sizeof(kExif);
        const bool little = jpeg[tiffStart] == 'I' && jpeg[tiffStart + 1u] == 'I';
        const bool big = jpeg[tiffStart] == 'M' && jpeg[tiffStart + 1u] == 'M';
        if (!little && !big) continue;
        const ByteOrder order = little ? ByteOrder::Little : ByteOrder::Big;
        if (Read16(jpeg.data() + tiffStart + 2u, order) != 42u) continue;
        const std::size_t tiffBytes = jpeg.size() - tiffStart;
        const std::uint32_t rawOffset = Read32(jpeg.data() + tiffStart + 4u, order);
        const std::size_t ifdOffset = static_cast<std::size_t>(rawOffset);
        if (ifdOffset > tiffBytes || tiffBytes - ifdOffset < 2u) continue;
        const std::size_t ifdRemaining = tiffBytes - ifdOffset;
        const std::size_t ifdStart = tiffStart + ifdOffset;
        const std::uint16_t count = Read16(jpeg.data() + ifdStart, order);
        const std::size_t entryBytes = static_cast<std::size_t>(count) * 12u;
        if (entryBytes > ifdRemaining - 2u) continue;
        for (std::uint16_t entryIndex = 0u; entryIndex < count; ++entryIndex) {
            const std::size_t entryStart = ifdStart + 2u +
                static_cast<std::size_t>(entryIndex) * 12u;
            if (Read16(jpeg.data() + entryStart, order) != 0x0112u ||
                Read16(jpeg.data() + entryStart + 2u, order) != 3u ||
                Read32(jpeg.data() + entryStart + 4u, order) < 1u) {
                continue;
            }
            return Read16(jpeg.data() + entryStart + 8u, order);
        }
    }
    return std::nullopt;
}

fasticc::DecodedImage MakeImage() {
    fasticc::DecodedImage image;
    image.width = 2u;
    image.height = 2u;
    image.sourceWidth = image.width;
    image.sourceHeight = image.height;
    image.srgbPixels = {
        0u, 0u, 0u, 255u,
        255u, 0u, 0u, 255u,
        0u, 255u, 0u, 255u,
        0u, 0u, 255u, 255u,
    };
    return image;
}

void CheckFastEncode(
    const std::filesystem::path& fixture,
    const std::filesystem::path& root,
    const std::string& name,
    ByteOrder order,
    std::uint32_t ifdOffset,
    std::uint16_t count,
    bool includeOrientation,
    std::optional<std::uint16_t> expectedOrientation) {
    const auto source = root / (name + "_source.jpg");
    const auto output = root / (name + "_encoded.jpg");
    const auto jpeg = AddExifApp1(ReadBytes(fixture),
        MakeExifPayload(order, ifdOffset, count, includeOrientation));
    WriteBytes(source, jpeg);

    fasticc::FastJpegEncodeOptions options;
    options.metadataSource = source.wstring();
    std::wstring error;
    CHECK(fasticc::EncodeJpegFast(output.wstring(), MakeImage(), options, {}, &error));
    CHECK(error.empty());
    CHECK(std::filesystem::is_regular_file(output));
    if (expectedOrientation) {
        const auto orientation = FindOrientation(ReadBytes(output));
        CHECK(orientation.has_value());
        CHECK(orientation.value() == expectedOrientation.value());
    }
}

void CheckLosslessRotate(
    const std::filesystem::path& fixture,
    const std::filesystem::path& root,
    const std::string& name,
    ByteOrder order,
    std::uint32_t ifdOffset,
    std::uint16_t count,
    bool includeOrientation,
    bool validOrientation) {
    const auto source = root / (name + "_rotate_source.jpg");
    const auto output = root / (name + "_rotated.jpg");
    WriteBytes(source, AddExifApp1(ReadBytes(fixture),
        MakeExifPayload(order, ifdOffset, count, includeOrientation)));

    const HRESULT result = fasticc::RotateJpegLosslessly(
        source.wstring(), output.wstring(), true);
    if (!validOrientation) {
        // Malformed metadata may still be accepted by the fallback encoder;
        // the regression is that the production path returns without a fault.
        return;
    }
    CHECK(result == S_OK);
    CHECK(std::filesystem::is_regular_file(output));
    const auto orientation = FindOrientation(ReadBytes(output));
    CHECK(orientation.has_value());
    CHECK(orientation.value() == 3u);  // clockwise map: EXIF 6 -> 3
}

std::vector<BYTE> AddAppSegment(
    const std::vector<BYTE>& jpeg,
    BYTE marker,
    const std::vector<BYTE>& payload) {
    CHECK(jpeg.size() >= 2u && jpeg[0] == 0xffu && jpeg[1] == 0xd8u);
    const std::size_t segmentLength = payload.size() + 2u;
    CHECK(segmentLength <= 65535u);
    std::vector<BYTE> result;
    result.reserve(jpeg.size() + payload.size() + 4u);
    result.insert(result.end(), jpeg.begin(), jpeg.begin() + 2);
    result.push_back(0xffu);
    result.push_back(marker);
    result.push_back(static_cast<BYTE>(segmentLength >> 8u));
    result.push_back(static_cast<BYTE>(segmentLength));
    result.insert(result.end(), payload.begin(), payload.end());
    result.insert(result.end(), jpeg.begin() + 2, jpeg.end());
    return result;
}

bool ContainsMarkerPayload(
    const std::vector<BYTE>& jpeg,
    BYTE marker,
    const std::vector<BYTE>& prefix) {
    for (std::size_t i = 0u; i + 4u + prefix.size() <= jpeg.size(); ++i) {
        if (jpeg[i] == 0xffu && jpeg[i + 1u] == marker &&
            std::memcmp(jpeg.data() + i + 4u, prefix.data(), prefix.size()) == 0) {
            return true;
        }
    }
    return false;
}

void CheckLosslessRotateQuarterTurnsAndMetadata(
    const std::filesystem::path& fixture,
    const std::filesystem::path& root) {
    const std::vector<BYTE> iccPayload = {
        'I', 'C', 'C', '_', 'P', 'R', 'O', 'F', 'I', 'L', 'E', 0u, 1u, 1u,
        0x11u, 0x22u, 0x33u, 0x44u};
    const auto baseJpeg = AddAppSegment(
        AddExifApp1(ReadBytes(fixture), MakeExifPayload(ByteOrder::Little, 8u, 1u, true)),
        0xe2u, iccPayload);
    const auto source = root / "quarter_turns_source.jpg";
    WriteBytes(source, baseJpeg);

    struct TurnExpectation {
        int turns;
        std::uint16_t expectedOrientation;
    };
    // Initial orientation in MakeExifPayload(..., includeOrientation=true) is 6.
    const TurnExpectation cases[] = {
        {1, 3u},   // +90 deg
        {2, 8u},   // +180 deg
        {3, 1u},   // +270 deg
        {-1, 1u},  // -90 deg == +270 deg
    };
    for (std::size_t i = 0u; i < std::size(cases); ++i) {
        const auto output = root / ("quarter_turn_" + std::to_string(i) + ".jpg");
        fasticc::FileIdentityRecord outIdentity{};
        const HRESULT hr = fasticc::RotateJpegLosslesslyQuarterTurns(
            source.wstring(), output.wstring(), cases[i].turns, &outIdentity);
        CHECK(hr == S_OK);
        CHECK(outIdentity.valid);
        const auto bytes = ReadBytes(output);
        const auto orientation = FindOrientation(bytes);
        CHECK(orientation.has_value());
        CHECK(orientation.value() == cases[i].expectedOrientation);
        CHECK(ContainsMarkerPayload(bytes, 0xe2u, iccPayload));
    }
    const auto noopOutput = root / "quarter_turn_noop.jpg";
    CHECK(fasticc::RotateJpegLosslesslyQuarterTurns(
        source.wstring(), noopOutput.wstring(), 4) == E_INVALIDARG);

    // Sequential 4 x 90-degree rotations return to orientation 6 with ICC intact.
    std::filesystem::path stepInput = source;
    for (int step = 0; step < 4; ++step) {
        const auto stepOutput = root / ("quarter_seq_" + std::to_string(step) + ".jpg");
        CHECK(fasticc::RotateJpegLosslesslyQuarterTurns(
            stepInput.wstring(), stepOutput.wstring(), 1) == S_OK);
        stepInput = stepOutput;
    }
    const auto finalBytes = ReadBytes(stepInput);
    const auto finalOrientation = FindOrientation(finalBytes);
    CHECK(finalOrientation.has_value() && finalOrientation.value() == 6u);
    CHECK(ContainsMarkerPayload(finalBytes, 0xe2u, iccPayload));

    // Invalid/corrupt source triggers clean failure so caller can fall back before commit.
    const auto corruptSource = root / "corrupt_source.jpg";
    WriteBytes(corruptSource, {0x00u, 0x01u, 0x02u, 0x03u});
    const auto corruptOutput = root / "corrupt_output.jpg";
    CHECK(FAILED(fasticc::RotateJpegLosslesslyQuarterTurns(
        corruptSource.wstring(), corruptOutput.wstring(), 1)));
}

void CheckStreamingMetadataAcrossChunkBoundaryAndBatchedDecode(
    const std::filesystem::path& fixture,
    const std::filesystem::path& root) {
    // Build a valid JPEG whose APP13 + COM + EXIF headers span well past the
    // 64 KiB streaming chunk size so ReadMetadataPrefix must read multiple chunks
    // and still stop at SOS while preserving every metadata marker identically.
    std::vector<BYTE> largeCom1(40000u, static_cast<BYTE>('A'));
    std::vector<BYTE> largeCom2(35000u, static_cast<BYTE>('B'));
    const std::vector<BYTE> markerSig = {'Q', 'I', 'E', 'W', 'E', 'R', '_', 'P', '1', '6'};
    std::copy(markerSig.begin(), markerSig.end(), largeCom2.begin());

    auto sourceBytes = AddExifApp1(
        ReadBytes(fixture), MakeExifPayload(ByteOrder::Little, 8u, 1u, true));
    sourceBytes = AddAppSegment(sourceBytes, 0xfeu, largeCom2);
    sourceBytes = AddAppSegment(sourceBytes, 0xfeu, largeCom1);
    const auto source = root / "streaming_metadata_large_header_source.jpg";
    const auto output = root / "streaming_metadata_large_header_encoded.jpg";
    WriteBytes(source, sourceBytes);

    // Decode the fixture with orientation=6 (non-direct) and re-encode with
    // streaming metadata preservation.
    fasticc::FastJpegDecodeResult decoded{};
    std::wstring error;
    CHECK(fasticc::DecodeJpegFast(source.wstring(), 0u, {}, decoded, &error));
    CHECK(decoded.usedLibjpeg && !decoded.bgraPixels.empty());
    CHECK(decoded.orientation == 6u);
    CHECK(decoded.width > 0u && decoded.height > 0u);

    fasticc::DecodedImage reencodeInput;
    reencodeInput.width = decoded.width;
    reencodeInput.height = decoded.height;
    reencodeInput.sourceWidth = decoded.width;
    reencodeInput.sourceHeight = decoded.height;
    reencodeInput.srgbPixels = decoded.bgraPixels;

    fasticc::FastJpegEncodeOptions options;
    options.metadataSource = source.wstring();
    options.quality = 92;
    CHECK(fasticc::EncodeJpegFast(output.wstring(), reencodeInput, options, {}, &error));
    const auto encodedBytes = ReadBytes(output);
    const auto orientation = FindOrientation(encodedBytes);
    CHECK(orientation.has_value() && orientation.value() == 1u);
    CHECK(ContainsMarkerPayload(encodedBytes, 0xfeu, markerSig));

    // Also decode the orientation=1 output (direct path) via batched scanlines.
    fasticc::FastJpegDecodeResult roundtrip{};
    CHECK(fasticc::DecodeJpegFast(output.wstring(), 0u, {}, roundtrip, &error));
    CHECK(roundtrip.usedLibjpeg && roundtrip.width == decoded.width &&
        roundtrip.height == decoded.height &&
        roundtrip.bgraPixels.size() == decoded.bgraPixels.size());
}

std::vector<BYTE> MakeExifWithColorSpacePayload(
    ByteOrder order,
    std::uint16_t orientationValue,
    std::uint16_t colorSpaceValue,
    bool corruptExifPointer = false) {
    std::vector<BYTE> payload{'E', 'x', 'i', 'f', 0u, 0u};
    payload.push_back(IsLittle(order) ? 'I' : 'M');
    payload.push_back(IsLittle(order) ? 'I' : 'M');
    Append16(payload, 42u, order);
    Append32(payload, 8u, order);  // IFD0 offset

    // IFD0: 2 entries (Orientation 0x0112, ExifIFDPointer 0x8769) + next IFD (4 bytes)
    // IFD0 starts at TIFF offset 8: 2 + 2*12 + 4 = 30 -> ExifIFD starts at TIFF offset 38.
    const std::uint32_t exifIfdOffset = corruptExifPointer ? 0xffffffffu : 38u;
    Append16(payload, 2u, order);
    // Entry 0: Orientation (0x0112, SHORT=3, count=1)
    Append16(payload, 0x0112u, order);
    Append16(payload, 3u, order);
    Append32(payload, 1u, order);
    Append16(payload, orientationValue, order);
    Append16(payload, 0u, order);
    // Entry 1: ExifIFDPointer (0x8769, LONG=4, count=1)
    Append16(payload, 0x8769u, order);
    Append16(payload, 4u, order);
    Append32(payload, 1u, order);
    Append32(payload, exifIfdOffset, order);
    // Next IFD offset = 0
    Append32(payload, 0u, order);

    if (!corruptExifPointer) {
        // Exif SubIFD at TIFF offset 38: 1 entry (ColorSpace 0xA001, SHORT=3, count=1)
        Append16(payload, 1u, order);
        Append16(payload, 0xa001u, order);
        Append16(payload, 3u, order);
        Append32(payload, 1u, order);
        Append16(payload, colorSpaceValue, order);
        Append16(payload, 0u, order);
        Append32(payload, 0u, order);
    }
    return payload;
}

std::optional<std::uint16_t> FindExifColorSpace(const std::vector<BYTE>& jpeg) {
    static constexpr BYTE kExif[] = {'E', 'x', 'i', 'f', 0u, 0u};
    for (std::size_t index = 0u; index + sizeof(kExif) + 8u <= jpeg.size(); ++index) {
        if (std::memcmp(jpeg.data() + index, kExif, sizeof(kExif)) != 0) continue;
        const std::size_t tiffStart = index + sizeof(kExif);
        const bool little = jpeg[tiffStart] == 'I' && jpeg[tiffStart + 1u] == 'I';
        const bool big = jpeg[tiffStart] == 'M' && jpeg[tiffStart + 1u] == 'M';
        if (!little && !big) continue;
        const ByteOrder order = little ? ByteOrder::Little : ByteOrder::Big;
        if (Read16(jpeg.data() + tiffStart + 2u, order) != 42u) continue;
        const std::size_t tiffBytes = jpeg.size() - tiffStart;
        const std::size_t ifdOffset = static_cast<std::size_t>(Read32(jpeg.data() + tiffStart + 4u, order));
        if (ifdOffset > tiffBytes || tiffBytes - ifdOffset < 2u) continue;
        const std::size_t ifdStart = tiffStart + ifdOffset;
        const std::uint16_t count = Read16(jpeg.data() + ifdStart, order);
        if (static_cast<std::size_t>(count) * 12u > (tiffBytes - ifdOffset) - 2u) continue;
        for (std::uint16_t i = 0u; i < count; ++i) {
            const std::size_t entry = ifdStart + 2u + static_cast<std::size_t>(i) * 12u;
            if (Read16(jpeg.data() + entry, order) != 0x8769u ||
                Read16(jpeg.data() + entry + 2u, order) != 4u ||
                Read32(jpeg.data() + entry + 4u, order) != 1u) {
                continue;
            }
            const std::size_t exifOff = static_cast<std::size_t>(Read32(jpeg.data() + entry + 8u, order));
            if (exifOff > tiffBytes || tiffBytes - exifOff < 2u) continue;
            const std::size_t exifStart = tiffStart + exifOff;
            const std::uint16_t exifCount = Read16(jpeg.data() + exifStart, order);
            if (static_cast<std::size_t>(exifCount) * 12u > (tiffBytes - exifOff) - 2u) continue;
            for (std::uint16_t j = 0u; j < exifCount; ++j) {
                const std::size_t sub = exifStart + 2u + static_cast<std::size_t>(j) * 12u;
                if (Read16(jpeg.data() + sub, order) == 0xa001u &&
                    Read16(jpeg.data() + sub + 2u, order) == 3u &&
                    Read32(jpeg.data() + sub + 4u, order) >= 1u) {
                    return Read16(jpeg.data() + sub + 8u, order);
                }
            }
        }
    }
    return std::nullopt;
}

void CheckFastMemoryEncodeNormalizesExifColorSpace(
    const std::filesystem::path& fixture,
    const std::filesystem::path& root) {
    const auto fixtureBytes = ReadBytes(fixture);
    for (const ByteOrder order : {ByteOrder::Little, ByteOrder::Big}) {
        const std::string suffix = IsLittle(order) ? "le" : "be";
        const auto source = root / ("exif_colorspace2_" + suffix + ".jpg");
        WriteBytes(source, AddExifApp1(
            fixtureBytes, MakeExifWithColorSpacePayload(order, 6u, 2u, false)));

        fasticc::FastJpegEncodeOptions options{};
        options.quality = 90;
        options.metadataSource = source.wstring();
        std::vector<BYTE> encoded;
        std::wstring error;
        CHECK(fasticc::EncodeJpegFastMemory(MakeImage(), options, encoded, {}, &error));
        CHECK(error.empty() && !encoded.empty());

        const auto orientation = FindOrientation(encoded);
        const auto colorSpace = FindExifColorSpace(encoded);
        CHECK(orientation.has_value() && orientation.value() == 1u);
        CHECK(colorSpace.has_value() && colorSpace.value() == 1u);

        // Corrupt ExifIFDPointer must fail-safe without out-of-bounds access.
        const auto corruptSource = root / ("exif_corrupt_subifd_" + suffix + ".jpg");
        WriteBytes(corruptSource, AddExifApp1(
            fixtureBytes, MakeExifWithColorSpacePayload(order, 6u, 2u, true)));
        options.metadataSource = corruptSource.wstring();
        encoded.clear();
        CHECK(fasticc::EncodeJpegFastMemory(MakeImage(), options, encoded, {}, &error));
        CHECK(error.empty() && !encoded.empty());
        const auto corruptOrient = FindOrientation(encoded);
        CHECK(corruptOrient.has_value() && corruptOrient.value() == 1u);
    }
}

void CheckEditedExportMetadata(const std::filesystem::path& fixture,
    const std::filesystem::path& root) {
    // Build a genuine embedded JPEG from a distinct source raster. Both
    // endian layouts contain shooting metadata and stale source dimensions.
    std::vector<BYTE> thumbnail;
    CHECK(fasticc::EncodeJpegFastMemory(MakeImage(), {}, thumbnail, {}, nullptr));
    for (const auto order : {ByteOrder::Little, ByteOrder::Big}) {
        const auto suffix = IsLittle(order) ? "le" : "be";
        std::vector<BYTE> payload{'E', 'x', 'i', 'f', 0u, 0u};
        payload.push_back(IsLittle(order) ? 'I' : 'M');
        payload.push_back(IsLittle(order) ? 'I' : 'M');
        Append16(payload, 42u, order);
        Append32(payload, 8u, order);
        auto entry = [&](std::uint16_t tag, std::uint16_t type, std::uint32_t value) {
            Append16(payload, tag, order);
            Append16(payload, type, order);
            Append32(payload, 1u, order);
            if (type == 3u) {
                Append16(payload, static_cast<std::uint16_t>(value), order);
                Append16(payload, 0u, order);
            } else {
                Append32(payload, value, order);
            }
        };
        // TIFF-relative layout: IFD0 at 8 (5 entries, end 74),
        // X/Y RATIONAL at 74/82, Exif IFD at 90 (3 entries, end 132),
        // IFD1 at 132 (2 entries, end 162), JPEG at 162.
        Append16(payload, 5u, order);
        entry(0x0112u, 3u, 6u);
        entry(0x011au, 5u, 74u);
        entry(0x011bu, 5u, 82u);
        entry(0x0128u, 3u, 2u);
        entry(0x8769u, 4u, 90u);
        Append32(payload, 132u, order);
        Append32(payload, 350u, order); Append32(payload, 1u, order);
        Append32(payload, 350u, order); Append32(payload, 1u, order);
        Append16(payload, 3u, order);
        entry(0x8827u, 3u, 100u); // ISO must survive
        entry(0xa002u, 4u, 6000u);
        entry(0xa003u, 3u, 4000u);
        Append32(payload, 0u, order);
        Append16(payload, 2u, order);
        entry(0x0201u, 4u, 162u);
        entry(0x0202u, 4u, static_cast<std::uint32_t>(thumbnail.size()));
        Append32(payload, 0u, order);
        CHECK(payload.size() == 168u);
        payload.insert(payload.end(), thumbnail.begin(), thumbnail.end());
        const auto source = root / (std::string("edit_metadata_source_") + suffix + ".jpg");
        const auto output = root / (std::string("edit_metadata_output_") + suffix + ".jpg");
        const auto baseNoMpf = AddJfifThumbnailApp0(AddExifApp1(ReadBytes(fixture), payload));
        WriteBytes(source, AddStaleMultiPictureIndex(baseNoMpf));

        fasticc::FastJpegEncodeOptions options{};
        options.metadataSource = source.wstring();
        auto image = MakeImage();
        // Different output pixels, while using the old source metadata.
        std::fill(image.srgbPixels.begin(), image.srgbPixels.end(), static_cast<std::uint8_t>(255u));
        const auto verify = [&](const std::vector<BYTE>& encoded, unsigned int dpi) {
            const BYTE exif[] = {'E','x','i','f',0u,0u};
            const BYTE jfif[] = {'J','F','I','F',0u};
            const auto e = std::search(encoded.begin(), encoded.end(), std::begin(exif), std::end(exif));
            const auto j = std::search(encoded.begin(), encoded.end(), std::begin(jfif), std::end(jfif));
            CHECK(e != encoded.end() && j != encoded.end());
            CHECK(static_cast<std::size_t>(encoded.end() - e) >= payload.size());
            CHECK(encoded.end() - j >= 12);
            const auto* tiff = &*e + 6u;
            CHECK(Read32(tiff + 70u, order) == 0u); // IFD1 disconnected
            CHECK(std::all_of(tiff + 132u, tiff + 162u + thumbnail.size(),
                [](BYTE b) { return b == 0u; })); // old preview physically removed
            CHECK(Read16(tiff + 18u, order) == 1u); // orientation
            CHECK(Read16(tiff + 100u, order) == 100u); // ISO
            CHECK(Read32(tiff + 112u, order) == image.width);
            CHECK(Read16(tiff + 124u, order) == image.height);
            CHECK(Read32(tiff + 74u, order) == dpi && Read32(tiff + 78u, order) == 1u);
            CHECK(Read32(tiff + 82u, order) == dpi && Read32(tiff + 86u, order) == 1u);
            CHECK(Read16(tiff + 54u, order) == 2u);
            CHECK(*(j + 7u) == 1u);
            CHECK(Read16(&*(j + 8u), ByteOrder::Big) == dpi);
            CHECK(Read16(&*(j + 10u), ByteOrder::Big) == dpi);
            CHECK(JfifThumbnailsCleared(encoded));
            CHECK(!HasMultiPictureIndex(encoded));
        };
        const auto wicOutput = root / (std::string("edit_metadata_wic_output_") + suffix + ".jpg");
        WriteBytes(wicOutput, ReadBytes(source));
        CHECK(fasticc::NormalizeEditedJpegMetadata(
            wicOutput.wstring(), image.width, image.height, 240u) == S_OK);
        const auto wicBytes = ReadBytes(wicOutput);
        verify(wicBytes, 240u);
        const BYTE otherApp2[] = {0xffu, 0xe2u, 0u, 9u, 'Q', 'i', 'e', 'w', 'e', 'r', 0u};
        CHECK(std::search(wicBytes.begin(), wicBytes.end(), std::begin(otherApp2), std::end(otherApp2)) != wicBytes.end());

        // A multi-picture index must make lossless rotation refuse so callers fall back
        // to rendering a single frame; a non-MPF source still wipes embedded previews.
        const auto mpfLosslessOutput = root / (std::string("edit_metadata_mpf_lossless_") + suffix + ".jpg");
        CHECK(fasticc::RotateJpegLosslesslyQuarterTurns(
            source.wstring(), mpfLosslessOutput.wstring(), 1) != S_OK);
        CHECK(!std::filesystem::exists(mpfLosslessOutput));
        const auto losslessSource = root / (std::string("edit_metadata_lossless_source_") + suffix + ".jpg");
        WriteBytes(losslessSource, baseNoMpf);
        const auto losslessOutput = root / (std::string("edit_metadata_lossless_") + suffix + ".jpg");
        CHECK(fasticc::RotateJpegLosslesslyQuarterTurns(
            losslessSource.wstring(), losslessOutput.wstring(), 1) == S_OK);
        const auto losslessBytes = ReadBytes(losslessOutput);
        const BYTE losslessExifSignature[] = {'E','x','i','f',0u,0u};
        const auto losslessExif = std::search(losslessBytes.begin(), losslessBytes.end(),
            std::begin(losslessExifSignature), std::end(losslessExifSignature));
        CHECK(losslessExif != losslessBytes.end());
        if (losslessExif != losslessBytes.end()) {
            const auto* tiff = &*losslessExif + 6u;
            CHECK(Read32(tiff + 70u, order) == 0u);
            CHECK(std::all_of(tiff + 132u, tiff + 162u + thumbnail.size(),
                [](BYTE b) { return b == 0u; }));
            CHECK(Read16(tiff + 18u, order) == 3u);
        }
        CHECK(JfifThumbnailsCleared(losslessBytes));

        std::wstring error;
        CHECK(fasticc::EncodeJpegFast(output.wstring(), image, options, {}, &error));
        verify(ReadBytes(output), 350u);
        options.densityDpi = 240u;
        std::vector<BYTE> encoded;
        CHECK(fasticc::EncodeJpegFastMemory(image, options, encoded, {}, &error));
        verify(encoded, 240u);
    }
}

}  // namespace

int main() {
#if !defined(FASTICC_HAVE_LIBJPEG)
    std::cout << "[SKIP] JPEG EXIF bounds requires libjpeg\n";
    return 0;
#else
    const auto fixture = FindJpegFixture();
    CHECK(!fixture.empty());
    const auto fixtureBytes = ReadBytes(fixture);
    CHECK(fixtureBytes.size() >= 2u);
    CHECK(fixtureBytes[0] == 0xffu && fixtureBytes[1] == 0xd8u);

    const auto root = SourceRoot() / "test_artifacts" /
        (L"jpeg_exif_bounds_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
            std::to_wstring(GetTickCount64()));
    std::error_code error;
    const bool created = std::filesystem::create_directory(root, error);
    CHECK(created && !error);

    for (const ByteOrder order : {ByteOrder::Little, ByteOrder::Big}) {
        const std::string suffix = IsLittle(order) ? "le" : "be";
        CheckFastEncode(fixture, root, "max_offset_" + suffix, order,
            0xffffffffu, 0u, false, std::nullopt);
        CheckFastEncode(fixture, root, "truncated_ifd_" + suffix, order,
            8u, 1u, false, std::nullopt);
        CheckFastEncode(fixture, root, "large_count_" + suffix, order,
            8u, 6000u, false, std::nullopt);
        CheckFastEncode(fixture, root, "valid_orientation_" + suffix, order,
            8u, 1u, true, std::uint16_t{1u});

        CheckLosslessRotate(fixture, root, "max_offset_" + suffix, order,
            0xffffffffu, 0u, false, false);
        CheckLosslessRotate(fixture, root, "truncated_ifd_" + suffix, order,
            8u, 1u, false, false);
        CheckLosslessRotate(fixture, root, "large_count_" + suffix, order,
            8u, 6000u, false, false);
        CheckLosslessRotate(fixture, root, "valid_orientation_" + suffix, order,
            8u, 1u, true, true);
    }

    CheckLosslessRotateQuarterTurnsAndMetadata(fixture, root);
    CheckStreamingMetadataAcrossChunkBoundaryAndBatchedDecode(fixture, root);
    CheckFastMemoryEncodeNormalizesExifColorSpace(fixture, root);
    CheckEditedExportMetadata(fixture, root);

    std::cout << "[PASS] JPEG EXIF bounds and endian regression\n";
    return 0;
#endif
}
