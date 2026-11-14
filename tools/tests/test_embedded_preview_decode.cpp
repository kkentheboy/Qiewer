#include "embedded_preview_decode.h"
#include "jpeg_icc_profile.h"
#include "thumbnail_stream_format.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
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

std::vector<BYTE> MakePbgra(UINT width, UINT height, BYTE value, BYTE alpha = 255u) {
    std::vector<BYTE> pixels(static_cast<std::size_t>(width) * height * 4u, 0u);
    for (std::size_t index = 0u; index < pixels.size(); index += 4u) {
        pixels[index] = value;
        pixels[index + 1u] = value;
        pixels[index + 2u] = value;
        pixels[index + 3u] = alpha;
    }
    return pixels;
}

void PaintBlackRows(std::vector<BYTE>& pixels, UINT width, UINT first, UINT last) {
    for (UINT y = first; y < last; ++y) {
        for (UINT x = 0u; x < width; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4u;
            pixels[offset] = 0u;
            pixels[offset + 1u] = 0u;
            pixels[offset + 2u] = 0u;
            pixels[offset + 3u] = 255u;
        }
    }
}

void PaintBlackColumns(std::vector<BYTE>& pixels, UINT width, UINT height, UINT first, UINT last) {
    for (UINT y = 0u; y < height; ++y) {
        for (UINT x = first; x < last; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4u;
            pixels[offset] = 0u;
            pixels[offset + 1u] = 0u;
            pixels[offset + 2u] = 0u;
            pixels[offset + 3u] = 255u;
        }
    }
}

void PaintTransparentRows(std::vector<BYTE>& pixels, UINT width, UINT first, UINT last) {
    for (UINT y = first; y < last; ++y) {
        for (UINT x = 0u; x < width; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4u;
            pixels[offset] = 0u;
            pixels[offset + 1u] = 0u;
            pixels[offset + 2u] = 0u;
            pixels[offset + 3u] = 0u;
        }
    }
}

void CheckNoEmbeddedPreviewCrop(
    const std::vector<BYTE>& pixels,
    UINT width,
    UINT height,
    UINT sourceWidth,
    UINT sourceHeight) {
    const auto crop = fasticc::DetectEmbeddedPreviewCrop(
        pixels, width, height, sourceWidth, sourceHeight);
    CHECK(!crop.cropped);
    CHECK(crop.left == 0u && crop.top == 0u && crop.right == width && crop.bottom == height);
}

class MemoryStream final : public IStream {
public:
    explicit MemoryStream(std::vector<BYTE> bytes) : bytes_(std::move(bytes)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** object) override {
        if (object) *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1u; }
    ULONG STDMETHODCALLTYPE Release() override { return 1u; }
    HRESULT STDMETHODCALLTYPE Read(void* data, ULONG count, ULONG* read) override {
        if (!data) return STG_E_INVALIDPOINTER;
        const std::size_t remaining = position_ < bytes_.size() ? bytes_.size() - position_ : 0u;
        const std::size_t actual = std::min<std::size_t>(remaining, count);
        if (actual != 0u) std::memcpy(data, bytes_.data() + position_, actual);
        position_ += actual;
        if (read) *read = static_cast<ULONG>(actual);
        return actual == count ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Write(const void*, ULONG, ULONG*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER* newPosition) override {
        LONGLONG base = 0;
        if (origin == STREAM_SEEK_SET) base = 0;
        else if (origin == STREAM_SEEK_CUR) base = static_cast<LONGLONG>(position_);
        else if (origin == STREAM_SEEK_END) base = static_cast<LONGLONG>(bytes_.size());
        else return STG_E_INVALIDFUNCTION;
        const LONGLONG next = base + move.QuadPart;
        if (next < 0) return STG_E_INVALIDFUNCTION;
        position_ = static_cast<std::size_t>(next);
        if (newPosition) newPosition->QuadPart = static_cast<ULONGLONG>(position_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Revert() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG*, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Clone(IStream**) override { return E_NOTIMPL; }

    std::size_t position() const noexcept { return position_; }

private:
    std::vector<BYTE> bytes_;
    std::size_t position_ = 0u;
};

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

    using fasticc::ThumbnailStreamFormat;
    CHECK(fasticc::DetectThumbnailFormatFromPrefix(
        {'8','B','P','S',0u,1u}) == ThumbnailStreamFormat::Psd);
    CHECK(fasticc::DetectThumbnailFormatFromPrefix(
        {'8','B','P','S',0u,2u}) == ThumbnailStreamFormat::Psb);
    const std::string anonymousAi =
        "%PDF-1.7\n<rdf:Description xmlns:illustrator=\"http://ns.adobe.com/illustrator/1.0/\">Adobe Illustrator</rdf:Description>";
    CHECK(fasticc::DetectThumbnailFormatFromPrefix(
        std::vector<BYTE>(anonymousAi.begin(), anonymousAi.end())) == ThumbnailStreamFormat::Ai);
    const std::string anonymousPdf = "%PDF-1.7\n1 0 obj << /Type /Catalog >> endobj";
    CHECK(fasticc::DetectThumbnailFormatFromPrefix(
        std::vector<BYTE>(anonymousPdf.begin(), anonymousPdf.end())) == ThumbnailStreamFormat::Pdf);
    CHECK(fasticc::DetectThumbnailFormatFromPrefix({'N','O','P','E'}) == ThumbnailStreamFormat::Unknown);

    MemoryStream stream({'8','B','P','S',0u,2u,0u,0u,0u,0u});
    LARGE_INTEGER initial{};
    initial.QuadPart = 7;
    CHECK(stream.Seek(initial, STREAM_SEEK_SET, nullptr) == S_OK);
    CHECK(stream.position() == 7u);
    CHECK(fasticc::SniffThumbnailStreamFormat(&stream) == ThumbnailStreamFormat::Psb);
    CHECK(stream.position() == 7u);
    CHECK(std::wstring(fasticc::ThumbnailFormatLabel(ThumbnailStreamFormat::Psd)) == L"PSD");
    CHECK(std::wstring(fasticc::ThumbnailFormatLabel(ThumbnailStreamFormat::Ai)) == L"AI");

    // A directionized 4:3 preview with symmetric top/bottom padding should
    // only lose the rows needed to reach the real 3:2 source ratio.
    const UINT landscapeWidth = 400u;
    const UINT landscapeHeight = 300u;
    auto horizontalBars = MakePbgra(landscapeWidth, landscapeHeight, 96u);
    PaintBlackRows(horizontalBars, landscapeWidth, 0u, 16u);
    PaintBlackRows(horizontalBars, landscapeWidth, 283u, landscapeHeight);
    const auto horizontalCrop = fasticc::DetectEmbeddedPreviewCrop(
        horizontalBars, landscapeWidth, landscapeHeight, 6000u, 4000u);
    CHECK(horizontalCrop.cropped);
    CHECK(horizontalCrop.left == 0u && horizontalCrop.top == 16u);
    CHECK(horizontalCrop.right == landscapeWidth && horizontalCrop.bottom == 284u);
    std::vector<BYTE> croppedPixels;
    UINT croppedWidth = 0u;
    UINT croppedHeight = 0u;
    CHECK(fasticc::CropEmbeddedPreviewPbgra(
        horizontalBars, landscapeWidth, landscapeHeight, horizontalCrop,
        croppedPixels, croppedWidth, croppedHeight));
    CHECK(croppedWidth == landscapeWidth && croppedHeight == 268u);
    CHECK(croppedPixels.size() == static_cast<std::size_t>(croppedWidth) * croppedHeight * 4u);
    CHECK(croppedPixels[0] == 96u && croppedPixels[1] == 96u && croppedPixels[3] == 255u);

    // The production corpus has 160x120 EXIF previews with exactly seven
    // opaque black rows on each side.  The measured crop must remove all
    // fourteen rows instead of leaving one row after source-ratio rounding.
    auto corpusSizedBars = MakePbgra(160u, 120u, 96u);
    PaintBlackRows(corpusSizedBars, 160u, 0u, 7u);
    PaintBlackRows(corpusSizedBars, 160u, 113u, 120u);
    const auto corpusSizedCrop = fasticc::DetectEmbeddedPreviewCrop(
        corpusSizedBars, 160u, 120u, 6192u, 4128u);
    CHECK(corpusSizedCrop.cropped);
    CHECK(corpusSizedCrop.sourceGeometryVerified);
    CHECK(corpusSizedCrop.left == 0u && corpusSizedCrop.top == 7u);
    CHECK(corpusSizedCrop.right == 160u && corpusSizedCrop.bottom == 113u);

    // EXIF 8 rotates the same camera thumbnail to 120x160 before inspection.
    // The seven-pixel bars therefore become symmetric left/right bars and the
    // portrait result must be exactly 106x160.
    auto corpusPortraitBars = MakePbgra(120u, 160u, 96u);
    PaintBlackColumns(corpusPortraitBars, 120u, 160u, 0u, 7u);
    PaintBlackColumns(corpusPortraitBars, 120u, 160u, 113u, 120u);
    const auto corpusPortraitCrop = fasticc::DetectEmbeddedPreviewCrop(
        corpusPortraitBars, 120u, 160u, 4128u, 6192u);
    CHECK(corpusPortraitCrop.cropped);
    CHECK(corpusPortraitCrop.left == 7u && corpusPortraitCrop.top == 0u);
    CHECK(corpusPortraitCrop.right == 113u && corpusPortraitCrop.bottom == 160u);
    UINT portraitCroppedWidth = 0u;
    UINT portraitCroppedHeight = 0u;
    CHECK(fasticc::CropEmbeddedPreviewPbgra(
        corpusPortraitBars, 120u, 160u, corpusPortraitCrop,
        croppedPixels, portraitCroppedWidth, portraitCroppedHeight));
    CHECK(portraitCroppedWidth == 106u && portraitCroppedHeight == 160u);
    CHECK(croppedPixels.size() == static_cast<std::size_t>(106u) * 160u * 4u);
    CHECK(croppedPixels[0] == 96u && croppedPixels[1] == 96u && croppedPixels[3] == 255u);

    // A wider source ratio requests a symmetric left/right crop; this guards
    // the side-bar path independently from the top/bottom path.
    auto verticalBars = MakePbgra(landscapeWidth, landscapeHeight, 96u);
    PaintBlackColumns(verticalBars, landscapeWidth, landscapeHeight, 0u, 20u);
    PaintBlackColumns(verticalBars, landscapeWidth, landscapeHeight, 380u, landscapeWidth);
    const auto verticalCrop = fasticc::DetectEmbeddedPreviewCrop(
        verticalBars, landscapeWidth, landscapeHeight, 6000u, 5000u);
    CHECK(verticalCrop.cropped);
    CHECK(verticalCrop.left == 20u && verticalCrop.top == 0u);
    CHECK(verticalCrop.right == 380u && verticalCrop.bottom == landscapeHeight);

    // The same top/bottom rule also works for a portrait-oriented thumbnail
    // after EXIF orientation has already been applied.
    const UINT portraitWidth = 300u;
    const UINT portraitHeight = 400u;
    auto portraitBars = MakePbgra(portraitWidth, portraitHeight, 96u);
    PaintBlackRows(portraitBars, portraitWidth, 0u, 20u);
    PaintBlackRows(portraitBars, portraitWidth, 380u, portraitHeight);
    const auto portraitCrop = fasticc::DetectEmbeddedPreviewCrop(
        portraitBars, portraitWidth, portraitHeight, 3000u, 3600u);
    CHECK(portraitCrop.cropped);
    CHECK(portraitCrop.left == 0u && portraitCrop.top == 20u);
    CHECK(portraitCrop.right == portraitWidth && portraitCrop.bottom == 380u);

    // A dark or pure-black frame has no readable interior evidence, so a
    // ratio mismatch alone must not turn it into a crop candidate.
    CheckNoEmbeddedPreviewCrop(
        MakePbgra(landscapeWidth, landscapeHeight, 8u),
        landscapeWidth, landscapeHeight, 6000u, 4000u);
    CheckNoEmbeddedPreviewCrop(
        MakePbgra(landscapeWidth, landscapeHeight, 0u),
        landscapeWidth, landscapeHeight, 6000u, 4000u);

    // Real letterbox pixels whose source dimensions already describe the
    // complete frame have no aspect mismatch and must be retained.
    auto realLetterbox = MakePbgra(landscapeWidth, landscapeHeight, 96u);
    PaintBlackRows(realLetterbox, landscapeWidth, 0u, 16u);
    PaintBlackRows(realLetterbox, landscapeWidth, 284u, landscapeHeight);
    const auto realLetterboxGeometry = fasticc::DetectEmbeddedPreviewCrop(
        realLetterbox, landscapeWidth, landscapeHeight, 4000u, 3000u);
    CHECK(!realLetterboxGeometry.cropped);
    CHECK(realLetterboxGeometry.sourceGeometryVerified);

    // A transparent edge is not evidence of an opaque artificial bar.
    auto unreadableAlpha = MakePbgra(landscapeWidth, landscapeHeight, 96u);
    PaintTransparentRows(unreadableAlpha, landscapeWidth, 0u, 16u);
    PaintTransparentRows(unreadableAlpha, landscapeWidth, 283u, landscapeHeight);
    CheckNoEmbeddedPreviewCrop(
        unreadableAlpha, landscapeWidth, landscapeHeight, 6000u, 4000u);

    // The retained-area bound rejects an overly aggressive crop even when
    // the edge evidence and requested source ratio agree.
    auto excessiveBars = MakePbgra(landscapeWidth, landscapeHeight, 96u);
    PaintBlackRows(excessiveBars, landscapeWidth, 0u, 75u);
    PaintBlackRows(excessiveBars, landscapeWidth, 225u, landscapeHeight);
    CheckNoEmbeddedPreviewCrop(
        excessiveBars, landscapeWidth, landscapeHeight, 8000u, 3000u);

    // Invalid rectangles fail closed and do not leave stale output metadata.
    fasticc::EmbeddedPreviewCropRect invalidCrop;
    invalidCrop.right = landscapeWidth + 1u;
    invalidCrop.bottom = landscapeHeight;
    CHECK(!fasticc::CropEmbeddedPreviewPbgra(
        horizontalBars, landscapeWidth, landscapeHeight, invalidCrop,
        croppedPixels, croppedWidth, croppedHeight));
    CHECK(croppedPixels.empty() && croppedWidth == 0u && croppedHeight == 0u);

    std::cout << "embedded preview decode tests passed\n";
    return 0;
}
