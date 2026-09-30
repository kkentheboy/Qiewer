#include "icc_color.h"

#include <cstdio>
#include <vector>

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "CHECK failed at line %d\n", __LINE__); return __LINE__; \
} } while (false)

namespace {

void AppendU16(std::vector<std::uint8_t>& bytes, std::uint16_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value >> 8u));
    bytes.push_back(static_cast<std::uint8_t>(value));
}

void AppendU32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value >> 24u));
    bytes.push_back(static_cast<std::uint8_t>(value >> 16u));
    bytes.push_back(static_cast<std::uint8_t>(value >> 8u));
    bytes.push_back(static_cast<std::uint8_t>(value));
}

void WriteU32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value >> 24u);
    bytes[offset + 1u] = static_cast<std::uint8_t>(value >> 16u);
    bytes[offset + 2u] = static_cast<std::uint8_t>(value >> 8u);
    bytes[offset + 3u] = static_cast<std::uint8_t>(value);
}

std::vector<std::uint8_t> ValidProfile(char c0, char c1, char c2, char c3) {
    std::vector<std::uint8_t> bytes(132u, 0u);
    bytes[0] = 0u; bytes[1] = 0u; bytes[2] = 0u; bytes[3] = 132u;
    bytes[16] = static_cast<std::uint8_t>(c0); bytes[17] = static_cast<std::uint8_t>(c1);
    bytes[18] = static_cast<std::uint8_t>(c2); bytes[19] = static_cast<std::uint8_t>(c3);
    bytes[20] = 'X'; bytes[21] = 'Y'; bytes[22] = 'Z'; bytes[23] = ' ';
    bytes[36] = 'a'; bytes[37] = 'c'; bytes[38] = 's'; bytes[39] = 'p';
    return bytes;
}

std::vector<std::uint8_t> PsdWithIcc(
    const std::vector<std::uint8_t>& profile,
    std::uint16_t version = 1u,
    std::uint16_t resourceId = 1039u) {
    std::vector<std::uint8_t> bytes(26u, 0u);
    bytes[0] = '8'; bytes[1] = 'B'; bytes[2] = 'P'; bytes[3] = 'S';
    bytes[4] = static_cast<std::uint8_t>(version >> 8u);
    bytes[5] = static_cast<std::uint8_t>(version);
    AppendU32(bytes, 0u);
    const std::size_t resourceLengthOffset = bytes.size();
    AppendU32(bytes, 0u);
    const std::size_t resourceStart = bytes.size();
    bytes.insert(bytes.end(), {'8', 'B', 'I', 'M'});
    AppendU16(bytes, resourceId);
    bytes.push_back(0u);
    bytes.push_back(0u);
    AppendU32(bytes, static_cast<std::uint32_t>(profile.size()));
    bytes.insert(bytes.end(), profile.begin(), profile.end());
    if ((profile.size() & 1u) != 0u) bytes.push_back(0u);
    WriteU32(bytes, resourceLengthOffset,
        static_cast<std::uint32_t>(bytes.size() - resourceStart));
    return bytes;
}

}  // namespace

int main() {
    using namespace fasticc;
    const auto rgb = ValidProfile('R', 'G', 'B', ' ');
    CHECK(ValidateIccProfileBytes(rgb));
    CHECK(ClassifyIccProfileColorSpace(rgb) == IccProfileColorSpace::Rgb);
    CHECK(IsIccProfileRgb(rgb) && !IsIccProfileCmyk(rgb));

    const auto cmyk = ValidProfile('C', 'M', 'Y', 'K');
    CHECK(IsIccProfileCmyk(cmyk));

    auto invalid = rgb;
    invalid[39] = 'x';
    CHECK(!ValidateIccProfileBytes(invalid));
    invalid = rgb;
    invalid[3] = 255u;
    CHECK(!ValidateIccProfileBytes(invalid));
    invalid = rgb;
    invalid[128] = 0u; invalid[129] = 0u; invalid[130] = 0x10u; invalid[131] = 1u;
    CHECK(!ValidateIccProfileBytes(invalid));
    CHECK(ReadIccBigEndian32(rgb.data()) == 132u);

    std::vector<std::uint8_t> extracted;
    CHECK(ExtractPsdDocumentIccProfile(PsdWithIcc(rgb), extracted));
    CHECK(extracted == rgb);
    CHECK(ExtractPsdDocumentIccProfile(PsdWithIcc(cmyk), extracted));
    CHECK(extracted == cmyk);
    CHECK(ExtractPsdDocumentIccProfile(PsdWithIcc(rgb, 2u), extracted));
    CHECK(extracted == rgb);

    auto malformedProfile = rgb;
    malformedProfile[36] = 'x';
    CHECK(!ExtractPsdDocumentIccProfile(PsdWithIcc(malformedProfile), extracted));
    CHECK(extracted.empty());
    CHECK(!ExtractPsdDocumentIccProfile(PsdWithIcc(rgb, 1u, 1036u), extracted));
    CHECK(extracted.empty());

    const std::vector<std::uint8_t> cmykPixels = {
        0u, 0u, 0u, 0u,
        0u, 255u, 255u, 0u,
        0u, 0u, 0u, 255u};
    std::vector<std::uint8_t> bgra;
    CHECK(ConvertCmykToSrgbFallback(3u, 1u, cmykPixels, bgra) == S_OK);
    CHECK(bgra == std::vector<std::uint8_t>({255u, 255u, 255u, 255u, 0u, 0u, 255u, 255u, 0u, 0u, 0u, 255u}));
    CHECK(ConvertCmykToSrgbFallback(0u, 1u, cmykPixels, bgra) == E_INVALIDARG);
    CHECK(ConvertCmykToSrgbFallback(1u, 1u, {}, bgra) == E_INVALIDARG);
    CHECK(ConvertCmykToSrgbFallback(1u, 1u, {0u, 0u, 0u, 0u}, bgra, [] { return true; }) ==
        HRESULT_FROM_WIN32(ERROR_CANCELLED));
    CHECK(bgra.empty());

    bgra = {100u, 200u, 250u, 255u, 1u, 2u, 3u, 4u};
    ApplyAlphaPlaneToPbgra({128u, 0u}, bgra);
    CHECK(bgra == std::vector<std::uint8_t>({50u, 100u, 125u, 128u, 0u, 0u, 0u, 0u}));
    return 0;
}
