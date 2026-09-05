#include "embedded_preview_decode.h"
#include "jpeg_icc_profile.h"

#include <cstdlib>
#include <iostream>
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

void AppendU32(std::vector<BYTE>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<BYTE>(value >> 24u));
    bytes.push_back(static_cast<BYTE>(value >> 16u));
    bytes.push_back(static_cast<BYTE>(value >> 8u));
    bytes.push_back(static_cast<BYTE>(value));
}

std::vector<BYTE> MakePsdWithThumbnail() {
    std::vector<BYTE> bytes(26u, 0u);
    bytes[0] = '8'; bytes[1] = 'B'; bytes[2] = 'P'; bytes[3] = 'S';
    bytes[5] = 1u;
    bytes[17] = 2u;
    bytes[21] = 3u;
    AppendU32(bytes, 0u);
    const std::size_t resourceLengthOffset = bytes.size();
    AppendU32(bytes, 0u);
    const std::size_t resourceStart = bytes.size();
    bytes.insert(bytes.end(), {'8', 'B', 'I', 'M', 0x04u, 0x09u, 0u, 0u});
    std::vector<BYTE> jpeg(32u, 0x11u);
    jpeg.front() = 0xFFu; jpeg[1] = 0xD8u; jpeg[jpeg.size() - 2u] = 0xFFu; jpeg.back() = 0xD9u;
    AppendU32(bytes, static_cast<std::uint32_t>(28u + jpeg.size()));
    bytes.insert(bytes.end(), 28u, 0u);
    bytes[bytes.size() - 25u] = 1u;
    bytes[bytes.size() - 8u] = static_cast<BYTE>(jpeg.size());
    bytes.insert(bytes.end(), jpeg.begin(), jpeg.end());
    const std::uint32_t resourcesLength = static_cast<std::uint32_t>(bytes.size() - resourceStart);
    bytes[resourceLengthOffset] = static_cast<BYTE>(resourcesLength >> 24u);
    bytes[resourceLengthOffset + 1u] = static_cast<BYTE>(resourcesLength >> 16u);
    bytes[resourceLengthOffset + 2u] = static_cast<BYTE>(resourcesLength >> 8u);
    bytes[resourceLengthOffset + 3u] = static_cast<BYTE>(resourcesLength);
    return bytes;
}

std::vector<BYTE> MakeProfile(char c0, char c1, char c2, char c3) {
    std::vector<BYTE> bytes(132u, 0u);
    bytes[3] = 132u;
    bytes[16] = static_cast<BYTE>(c0); bytes[17] = static_cast<BYTE>(c1);
    bytes[18] = static_cast<BYTE>(c2); bytes[19] = static_cast<BYTE>(c3);
    bytes[20] = 'X'; bytes[21] = 'Y'; bytes[22] = 'Z'; bytes[23] = ' ';
    bytes[36] = 'a'; bytes[37] = 'c'; bytes[38] = 's'; bytes[39] = 'p';
    return bytes;
}

std::vector<BYTE> MakeJpegWithIcc(
    const std::vector<BYTE>& profile,
    BYTE sequence = 1u,
    BYTE count = 1u) {
    std::vector<BYTE> jpeg = {0xFFu, 0xD8u, 0xFFu, 0xE2u};
    const std::size_t payloadBytes = 14u + profile.size();
    const std::size_t segmentLength = payloadBytes + 2u;
    jpeg.push_back(static_cast<BYTE>(segmentLength >> 8u));
    jpeg.push_back(static_cast<BYTE>(segmentLength));
    const char signature[] = "ICC_PROFILE";
    jpeg.insert(jpeg.end(), signature, signature + 11u);
    jpeg.push_back(0u);
    jpeg.push_back(sequence);
    jpeg.push_back(count);
    jpeg.insert(jpeg.end(), profile.begin(), profile.end());
    jpeg.insert(jpeg.end(), {0xFFu, 0xDAu, 0x00u, 0x02u, 0x55u, 0xFFu, 0xD9u});
    return jpeg;
}

}  // namespace

int main() {
    UINT width = 0u;
    UINT height = 0u;
    const auto psd = MakePsdWithThumbnail();
    CHECK(fasticc::ReadPsdDimensionsFromBytes(psd, width, height));
    CHECK(width == 3u && height == 2u);
    std::vector<BYTE> thumbnail;
    CHECK(fasticc::ExtractPsdThumbnailJpeg(psd, thumbnail));
    CHECK(thumbnail.size() == 32u && thumbnail[0] == 0xFFu && thumbnail[1] == 0xD8u);

    std::vector<BYTE> row;
    CHECK(fasticc::DecodePackBitsRow({2u, 'a', 'b', 'c', 0xFEu, 'z'}, 6u, row));
    CHECK(row == std::vector<BYTE>({'a', 'b', 'c', 'z', 'z', 'z'}));
    CHECK(!fasticc::DecodePackBitsRow({3u, 'a'}, 4u, row));

    std::vector<BYTE> embedded(64u, 0u);
    const std::size_t start = embedded.size();
    embedded.resize(start + 32768u, 0x33u);
    embedded[start] = 0xFFu; embedded[start + 1u] = 0xD8u;
    embedded.back() = 0xD9u; embedded[embedded.size() - 2u] = 0xFFu;
    std::vector<BYTE> largest;
    CHECK(fasticc::ExtractLargestEmbeddedJpeg(embedded, largest));
    CHECK(largest.size() == 32768u);

    const std::vector<BYTE> withIcc = {
        0xFFu, 0xD8u, 0xFFu, 0xE2u, 0x00u, 0x10u,
        'I','C','C','_','P','R','O','F','I','L','E',0u, 1u, 1u,
        0xFFu, 0xDAu, 0x00u, 0x02u, 0x55u, 0xFFu, 0xD9u};
    std::vector<BYTE> stripped;
    CHECK(fasticc::StripAllJpegIccBlocks(withIcc, stripped));
    CHECK(stripped.size() < withIcc.size());
    CHECK(!fasticc::StripAllJpegIccBlocks({0xFFu, 0xD8u, 0xFFu, 0xD9u}, stripped));

    const auto rgbProfile = MakeProfile('R', 'G', 'B', ' ');
    std::vector<BYTE> extractedIcc;
    CHECK(fasticc::ExtractJpegIccProfileBytes(MakeJpegWithIcc(rgbProfile), extractedIcc));
    CHECK(extractedIcc == rgbProfile);
    CHECK(!fasticc::ExtractJpegIccProfileBytes(
        {0xFFu, 0xD8u, 0xFFu, 0xDAu, 0x00u, 0x02u, 0xFFu, 0xD9u}, extractedIcc));
    CHECK(extractedIcc.empty());
    CHECK(!fasticc::ExtractJpegIccProfileBytes(MakeJpegWithIcc(rgbProfile, 1u, 2u), extractedIcc));
    CHECK(extractedIcc.empty());

    const std::string aiXmp =
        "%PDF-1.7\n<x:xmpmeta><xmpGImg:image>"
        "/9gRERERERERERERERERERERERERERERERERERER/9k="
        "</xmpGImg:image></x:xmpmeta>";
    std::vector<BYTE> aiBytes(aiXmp.begin(), aiXmp.end());
    std::vector<BYTE> aiPreview;
    CHECK(fasticc::ExtractAiXmpThumbnail(aiBytes, aiPreview));
    CHECK(aiPreview.size() == 32u);
    CHECK(aiPreview[0] == 0xFFu && aiPreview[1] == 0xD8u &&
        aiPreview[30] == 0xFFu && aiPreview[31] == 0xD9u);

    std::cout << "embedded preview decode tests passed\n";
    return 0;
}
