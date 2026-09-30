#include "raw_core/raw_core.h"
#include "raw_core/raw_core_surface.h"
#include "raw_orientation.h"
#include "raw_white_balance.h"

#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

int Fail(const char* message) {
    std::cerr << "FAIL: " << message << '\n';
    return 1;
}

qiewer::raw::RawFrame MakeRggb(std::uint32_t width, std::uint32_t height, std::uint16_t value) {
    qiewer::raw::RawFrame frame;
    frame.metadata.width = width;
    frame.metadata.height = height;
    frame.metadata.cfaFilters = 0x94949494U;
    frame.metadata.whiteLevel = 4095.0f;
    frame.metadata.blackLevel = {{64.0f, 64.0f, 64.0f, 64.0f}};
    frame.metadata.cameraWhiteBalance = {{2.0f, 1.0f, 1.5f, 1.0f}};
    frame.metadata.cameraToWorking = {{1.0f, 0.0f, 0.0f, 0.0f,
                                       0.0f, 1.0f, 0.0f, 0.0f,
                                       0.0f, 0.0f, 1.0f, 0.0f}};
    frame.samples.assign(static_cast<std::size_t>(width) * height, value);
    return frame;
}

}  // namespace

int main() {
    using namespace qiewer::raw;

    RawFrame frame = MakeRggb(8, 8, 1024);
    if (CfaChannelAt(frame.metadata, 0, 0) != 0 ||
        CfaChannelAt(frame.metadata, 0, 1) != 1 ||
        CfaChannelAt(frame.metadata, 1, 0) != 1 ||
        CfaChannelAt(frame.metadata, 1, 1) != 2) {
        return Fail("RGGB CFA mapping mismatch");
    }

    RawMetadata shifted = frame.metadata;
    shifted.topMargin = 1;
    shifted.leftMargin = 1;
    if (CfaChannelAt(shifted, 0, 0) != 2) return Fail("CFA margin offset was ignored");

    RawCoreResult first;
    std::string error;
    if (ProcessReference(frame, &first, &error) != RawCoreStatus::Ok) {
        std::cerr << error << '\n';
        return Fail("reference processing rejected valid Bayer frame");
    }
    RawCoreResult second;
    if (ProcessReference(frame, &second, &error) != RawCoreStatus::Ok ||
        first.linearWorkingRgb != second.linearWorkingRgb) {
        return Fail("CPU reference is not deterministic");
    }

    RawPreparedFrame prepared;
    RawCoreResult split;
    if (PrepareReference(frame, &prepared, &error) != RawCoreStatus::Ok ||
        ProcessPreparedReference(prepared, &split, &error) != RawCoreStatus::Ok ||
        split.linearWorkingRgb != first.linearWorkingRgb || split.metrics.workingBytes != first.metrics.workingBytes) {
        return Fail("PR06B preparation split changed the frozen CPU golden");
    }
    if (first.linearWorkingRgb.size() != 8U * 8U * 3U || first.metrics.workingBytes == 0U) {
        return Fail("output dimensions or working byte metrics invalid");
    }

    auto owner = std::make_shared<RawCoreResult>(first);
    const auto surface = fasticc::rawcore::CreateLinearWorkingSurface(owner);
    if (!surface || surface->Format().sampleType != fasticc::SampleType::Float32 ||
        surface->Format().layout != fasticc::ChannelLayout::RGB ||
        surface->Format().alpha != fasticc::AlphaMode::None ||
        surface->Color().state != fasticc::ColorState::Working ||
        surface->Color().encoding != fasticc::ColorEncoding::SceneLinear ||
        surface->Data() != reinterpret_cast<const std::uint8_t*>(owner->linearWorkingRgb.data())) {
        return Fail("PR06B float ImageSurface contract/zero-copy backing mismatch");
    }
    std::vector<std::uint8_t> legacyFromResult;
    std::vector<std::uint8_t> legacyFromSurface;
    EncodeLinearWorkingToLegacyRgb8(first, &legacyFromResult);
    if (!fasticc::rawcore::EncodeLinearWorkingSurfaceToLegacyRgb8(*surface, &legacyFromSurface) ||
        legacyFromSurface != legacyFromResult) {
        return Fail("float ImageSurface changed legacy presentation bytes");
    }

    frame = MakeRggb(10, 10, 3000);
    frame.samples[4U * 10U + 4U] = 4095;
    RawCoreResult highlight;
    if (ProcessReference(frame, &highlight, &error) != RawCoreStatus::Ok) {
        return Fail("highlight fixture failed to process");
    }
    if (highlight.metrics.clippedSamples == 0 || highlight.metrics.recoveredSamples == 0) {
        return Fail("raw-domain highlight recovery was not exercised");
    }

    std::vector<std::uint8_t> encoded;
    EncodeLinearWorkingToSrgb8(highlight, &encoded);
    if (encoded.size() != highlight.linearWorkingRgb.size()) {
        return Fail("sRGB diagnostic encoding size mismatch");
    }

    std::vector<std::uint8_t> legacyFirst;
    std::vector<std::uint8_t> legacySecond;
    EncodeLinearWorkingToLegacyRgb8(highlight, &legacyFirst);
    EncodeLinearWorkingToLegacyRgb8(highlight, &legacySecond);
    if (legacyFirst.size() != highlight.linearWorkingRgb.size() || legacyFirst != legacySecond) {
        return Fail("PR06 legacy display adapter is not deterministic");
    }
    bool anyLegacySignal = false;
    for (std::uint8_t value : legacyFirst) anyLegacySignal = anyLegacySignal || value != 0u;
    if (!anyLegacySignal) return Fail("PR06 legacy display adapter produced an empty-black result");

    RawCoreResult malformedResult = highlight;
    malformedResult.linearWorkingRgb.pop_back();
    std::vector<std::uint8_t> malformedDisplay{1u};
    EncodeLinearWorkingToLegacyRgb8(malformedResult, &malformedDisplay);
    if (!malformedDisplay.empty()) return Fail("legacy display adapter accepted malformed RGB dimensions");

    frame.metadata.cfaFilters = 0;
    RawCoreResult unsupported;
    if (ProcessReference(frame, &unsupported, &error) != RawCoreStatus::Unsupported) {
        return Fail("non-Bayer fixture did not fall back as unsupported");
    }

    RawFrame malformed = MakeRggb(8, 8, 512);
    malformed.samples.pop_back();
    if (ProcessReference(malformed, &unsupported, &error) != RawCoreStatus::InvalidInput) {
        return Fail("malformed frame was not rejected");
    }

    RawFrame invalidLevels = MakeRggb(8, 8, 512);
    invalidLevels.metadata.whiteLevel = 64.0f;
    if (ProcessReference(invalidLevels, &unsupported, &error) != RawCoreStatus::InvalidInput) {
        return Fail("invalid RAW white/black levels were accepted");
    }

    RawCoreResult blackResult;
    blackResult.width = 8u;
    blackResult.height = 8u;
    blackResult.linearWorkingRgb.assign(8u * 8u * 3u, 0.0f);
    if (ValidateRawCoreResult(blackResult, &error) != RawCoreStatus::InvalidOutput) {
        return Fail("structurally black RawCore result was accepted");
    }

    std::array<float, 4> cameraWb{{2.0f, 1.0f, 1.5f, 0.0f}};
    if (!NormalizeCameraWhiteBalance(cameraWb) || cameraWb[3] != cameraWb[1]) {
        return Fail("three-channel RAW G2 normalization failed");
    }

    const auto rotated = OrientedRawDimensions(3u, 2u, 6u);
    const auto topLeft = MapOrientedRawPixelToSource(0u, 0u, 3u, 2u, 6u);
    const auto bottomRight = MapOrientedRawPixelToSource(1u, 2u, 3u, 2u, 6u);
    if (rotated.width != 2u || rotated.height != 3u ||
        topLeft.x != 0u || topLeft.y != 1u || bottomRight.x != 2u || bottomRight.y != 0u) {
        return Fail("RAW orientation 6 mapping mismatch");
    }

    std::cout << "PASS raw_core frozen-cpu/prepared/surface/highlight/fallback/validity/wb/orientation\n";
    return 0;
}
