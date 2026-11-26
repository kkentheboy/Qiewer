#include <qiewer_preview/asset_loaders.h>
#include <filesystem>
#include <ImfOutputFile.h>
#include <ImfHeader.h>
#include <ImfChannelList.h>
#include <ImfFrameBuffer.h>
#include <fstream>
#include <qiewer_preview/pbr/pbr_generator.h>
#include <qiewer_preview/pbr/pbr_export.h>
#include <qiewer_preview/pbr/pbr_preview_state.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using namespace qiewer::preview::pbr;

static void TestRadianceBoundedStream() {
    using namespace qiewer::preview;
    const auto path = std::filesystem::path("radiance-reader-fixture.hdr");
    const auto write = [&](bool truncated) {
        std::ofstream file(path, std::ios::binary);
        file << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 8 +X 8\n";
        for (int y = 0; y < 8; ++y) {
            const char header[] = {2, 2, 0, 8};
            file.write(header, sizeof(header));
            for (int channel = 0; channel < 4; ++channel) {
                file.put(8); // literal packet, including unsampled rows
                for (int x = 0; x < 8; ++x) {
                    if (truncated && y == 1 && channel == 0 && x == 3) return;
                    file.put(static_cast<char>(channel == 3 ? 128 : 32 + x + y));
                }
            }
        }
    };
    HdrImageData full, bounded;
    std::wstring label, error;
    int width = 0, height = 0;
    write(false);
    assert(LoadHdrImage(path.wstring(), full, label, error));
    assert(LoadHdrImageBounded(path.wstring(), 1u, bounded, width, height, label, error));
    assert(width == 8 && height == 8 && bounded.width == 1 && bounded.height == 1);
    assert(std::equal(bounded.rgba16.begin(), bounded.rgba16.end(), full.rgba16.begin()));
    write(true);
    // Row 1 is skipped at edge=1. Skipping must still detect missing bytes.
    assert(!LoadHdrImageBounded(path.wstring(), 1u, bounded, width, height, label, error));
    assert(!LoadHdrImage(path.wstring(), full, label, error));
    assert(!LoadHdrImageBounded(path.wstring(), 1u, bounded, width, height, label, error,
        [] { return true; }));
    std::filesystem::remove(path);
}

static void TestExrBoundedScanlines() {
    using namespace qiewer::preview;
    namespace exr = OPENEXR_IMF_NAMESPACE;
    const auto path = std::filesystem::path("bounded-window-fixture.exr");
    // Layered FLOAT RGB/A, negative origin and a data window smaller than display.
    exr::Header header(12, 8);
    header.displayWindow() = IMATH_NAMESPACE::Box2i({-4, -3}, {7, 4});
    header.dataWindow() = IMATH_NAMESPACE::Box2i({-2, -1}, {5, 2});
    for (const char* channel : {"beauty.R", "beauty.G", "beauty.B", "beauty.A"})
        header.channels().insert(channel, exr::Channel(exr::FLOAT));
    std::vector<float> pixels(8u * 4u * 4u);
    for (std::size_t i = 0; i < pixels.size(); ++i) pixels[i] = float(i % 13u) / 16.0f;
    const auto pixelStride = sizeof(float) * 4u;
    const auto rowStride = pixelStride * 8u;
    char* base = reinterpret_cast<char*>(pixels.data()) + 2 * pixelStride + rowStride;
    exr::FrameBuffer frame;
    int channelIndex = 0;
    for (const char* channel : {"beauty.R", "beauty.G", "beauty.B", "beauty.A"}) {
        frame.insert(channel, exr::Slice(exr::FLOAT, base + channelIndex * sizeof(float),
            pixelStride, rowStride));
        ++channelIndex;
    }
    {
        exr::OutputFile file(path.string().c_str(), header);
        file.setFrameBuffer(frame);
        file.writePixels(4);
    }
    HdrImageData full, bounded;
    std::wstring label, error;
    int width = 0, height = 0;
    assert(LoadHdrImage(path.wstring(), full, label, error));
    assert(LoadHdrImageBounded(path.wstring(), 6u, bounded, width, height, label, error));
    assert(width == 12 && height == 8 && bounded.width == 6 && bounded.height == 4);
    for (int y = 0; y < bounded.height; ++y) {
        for (int x = 0; x < bounded.width; ++x) {
            const auto dst = (y * bounded.width + x) * 4u;
            const auto src = ((y * height / bounded.height) * width + x * width / bounded.width) * 4u;
            assert(std::equal(bounded.rgba16.begin() + dst, bounded.rgba16.begin() + dst + 4u,
                full.rgba16.begin() + src));
        }
    }
    assert(!LoadHdrImageBounded(path.wstring(), 6u, bounded, width, height, label, error,
        [] { return true; }));
    std::filesystem::remove(path);
}

static std::vector<std::uint8_t> MakeGradient(std::uint32_t w, std::uint32_t h) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4u, 255u);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const auto v = static_cast<std::uint8_t>((255u * x) / std::max(1u, w - 1u));
            const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4u;
            rgba[i] = v; rgba[i + 1u] = v; rgba[i + 2u] = v;
        }
    }
    return rgba;
}

static std::vector<std::uint8_t> MakeChecker(std::uint32_t w, std::uint32_t h) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4u, 255u);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::uint8_t v = ((x / 4u + y / 4u) & 1u) ? 220u : 40u;
            const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4u;
            rgba[i] = v; rgba[i + 1u] = static_cast<std::uint8_t>(std::min(255, v + 10)); rgba[i + 2u] = v;
        }
    }
    return rgba;
}

int main() {
    TestRadianceBoundedStream();
    TestExrBoundedScanlines();
    constexpr std::uint32_t w = 64u, h = 32u;
    auto rgba = MakeGradient(w, h);
    Rgba8View view{rgba.data(), w, h, static_cast<std::size_t>(w) * 4u};

    Result out;
    Params params = DefaultParams();
    assert(Generate(view, AllMaps(), params, out));
    assert(out.diffuse.pixels == rgba); // default preprocessing must be lossless
    assert(out.height.pixels.size() == static_cast<std::size_t>(w) * h);
    assert(out.normal.pixels.size() == static_cast<std::size_t>(w) * h * 4u);
    assert(out.roughness.pixels.size() == static_cast<std::size_t>(w) * h);
    assert(out.metallic.uniform && out.metallic.uniformValue == 0u);
    assert(out.ao.pixels.size() == static_cast<std::size_t>(w) * h);

    // Horizontal gradient should tilt X but stay centered in Y.
    const std::size_t center = (static_cast<std::size_t>(h / 2u) * w + w / 2u) * 4u;
    assert(out.normal.pixels[center] != 128u);
    assert(out.normal.pixels[center + 1u] >= 126u && out.normal.pixels[center + 1u] <= 129u);
    assert(out.normal.pixels[center + 2u] > 128u);

    // Flat input: neutral normal and white AO.
    std::vector<std::uint8_t> flat(static_cast<std::size_t>(w) * h * 4u, 128u);
    for (std::size_t i = 3u; i < flat.size(); i += 4u) flat[i] = 255u;
    Result flatOut;
    assert(Generate({flat.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Normal | Map::Ao, params, flatOut));
    for (std::size_t i = 0u; i < flatOut.normal.pixels.size(); i += 4u) {
        assert(flatOut.normal.pixels[i] >= 127u && flatOut.normal.pixels[i] <= 128u);
        assert(flatOut.normal.pixels[i + 1u] >= 127u && flatOut.normal.pixels[i + 1u] <= 128u);
        assert(flatOut.normal.pixels[i + 2u] == 255u);
    }
    assert(std::all_of(flatOut.ao.pixels.begin(), flatOut.ao.pixels.end(), [](std::uint8_t v) { return v == 255u; }));

    // Seamless keeps dimensions, dramatically reduces border seam discontinuity
    // on non-periodic input, and avoids distorting an already-periodic texture.
    auto checker = MakeChecker(w, h);
    {
        Params seamless = params;
        seamless.seamlessEnabled = true;
        seamless.seamlessBlendPercent = 20.0f;
        Result seamlessGrad;
        assert(Generate(view, Map::Diffuse | Map::Normal | Map::Ao, seamless, seamlessGrad));
        assert(seamlessGrad.diffuse.width == w && seamlessGrad.diffuse.height == h);
        assert(seamlessGrad.diffuse.pixels != rgba);

        auto horizontalSeamError = [&](const std::vector<std::uint8_t>& px) -> double {
            double total = 0.0;
            for (std::uint32_t y = 0; y < h; ++y) {
                const std::size_t l = (static_cast<std::size_t>(y) * w) * 4u;
                const std::size_t r = (static_cast<std::size_t>(y) * w + (w - 1u)) * 4u;
                total += std::abs(static_cast<int>(px[l]) - static_cast<int>(px[r]));
            }
            return total / static_cast<double>(h);
        };
        const double beforeSeam = horizontalSeamError(rgba);
        const double afterSeam = horizontalSeamError(seamlessGrad.diffuse.pixels);
        assert(beforeSeam > 200.0);
        assert(afterSeam < beforeSeam * 0.15);

        // Already-periodic checkerboard must not be warped/blurred by seamless mode.
        Result seamlessChecker;
        assert(Generate({checker.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Diffuse, seamless, seamlessChecker));
        assert(seamlessChecker.diffuse.width == w && seamlessChecker.diffuse.height == h);
        assert(horizontalSeamError(seamlessChecker.diffuse.pixels) >= 150.0); // crisp opposite checker phases preserved
    }

    // Delight flattens an illuminated gradient while preserving alpha.
    Params delight = params;
    delight.delightEnabled = true;
    delight.delightRadius = 8u;
    delight.delightShadowStrength = 1.0f;
    delight.delightHighlightStrength = 1.0f;
    delight.delightSharpen = 0.5f;
    Result delightOut;
    assert(Generate(view, Map::Diffuse, delight, delightOut));
    assert(delightOut.diffuse.pixels != rgba);
    for (std::size_t i = 3u; i < delightOut.diffuse.pixels.size(); i += 4u) assert(delightOut.diffuse.pixels[i] == 255u);
    {
        const std::size_t row = static_cast<std::size_t>(h / 2u) * w;
        const int beforeSpread = std::abs(static_cast<int>(rgba[(row + w - 4u) * 4u]) -
                                          static_cast<int>(rgba[(row + 4u) * 4u]));
        const int afterSpread = std::abs(static_cast<int>(delightOut.diffuse.pixels[(row + w - 4u) * 4u]) -
                                         static_cast<int>(delightOut.diffuse.pixels[(row + 4u) * 4u]));
        assert(afterSpread < beforeSpread);
    }

    // HBAO crevice occlusion: deep pit floor must be significantly darker than raised plateau.
    {
        std::vector<std::uint8_t> pit(static_cast<std::size_t>(w) * h * 4u, 220u);
        for (std::size_t i = 3u; i < pit.size(); i += 4u) pit[i] = 255u;
        for (std::uint32_t y = 10u; y < 22u; ++y) {
            for (std::uint32_t x = 24u; x < 40u; ++x) {
                const std::size_t o = (static_cast<std::size_t>(y) * w + x) * 4u;
                pit[o] = 20u; pit[o + 1u] = 20u; pit[o + 2u] = 20u;
            }
        }
        Result pitOut;
        Params aoParams = params;
        aoParams.aoRadius = 6u;
        aoParams.aoStrength = 1.5f;
        assert(Generate({pit.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Ao, aoParams, pitOut));
        const std::uint8_t plateauAo = pitOut.ao.pixels[2u * w + 2u];
        const std::uint8_t pitCenterAo = pitOut.ao.pixels[16u * w + 32u];
        assert(plateauAo >= 245u);
        assert(pitCenterAo + 40u < plateauAo);
    }

    // Roughness micro-variance: textured surface with same mean luminance must be rougher than flat surface.
    {
        std::vector<std::uint8_t> flatMid(static_cast<std::size_t>(w) * h * 4u, 130u);
        for (std::size_t i = 3u; i < flatMid.size(); i += 4u) flatMid[i] = 255u;
        std::vector<std::uint8_t> roughMid(static_cast<std::size_t>(w) * h * 4u, 255u);
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint8_t v = ((x + y) & 1u) ? 180u : 80u; // exact mean = 130
                const std::size_t o = (static_cast<std::size_t>(y) * w + x) * 4u;
                roughMid[o] = v; roughMid[o + 1u] = v; roughMid[o + 2u] = v;
            }
        }
        Result flatRough, texRough;
        assert(Generate({flatMid.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Roughness, params, flatRough));
        assert(Generate({roughMid.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Roughness, params, texRough));
        double flatMean = 0.0, texMean = 0.0;
        for (std::size_t i = 0; i < flatRough.roughness.pixels.size(); ++i) {
            flatMean += flatRough.roughness.pixels[i];
            texMean += texRough.roughness.pixels[i];
        }
        assert(texMean > flatMean);
    }

    // Metallic chroma discrimination: neutral silver scores higher than vivid green dielectric of similar luma.
    {
        std::vector<std::uint8_t> metalTest(static_cast<std::size_t>(w) * h * 4u, 255u);
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::size_t o = (static_cast<std::size_t>(y) * w + x) * 4u;
                if (x < w / 2u) {
                    // Neutral silver (~165 luma)
                    metalTest[o] = 165u; metalTest[o + 1u] = 165u; metalTest[o + 2u] = 165u;
                } else {
                    // Vivid green dielectric (~165 luma: 0.2126*15 + 0.7152*225 + 0.0722*15 ≈ 165)
                    metalTest[o] = 15u; metalTest[o + 1u] = 225u; metalTest[o + 2u] = 15u;
                }
            }
        }
        Params mp = params;
        mp.inferMetallic = true;
        mp.metallicThreshold = 0.50f;
        mp.metallicTransition = 0.15f;
        Result metalOut;
        assert(Generate({metalTest.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Metallic, mp, metalOut));
        const std::uint8_t silverVal = metalOut.metallic.pixels[static_cast<std::size_t>(h / 2u) * w + w / 4u];
        const std::uint8_t greenVal = metalOut.metallic.pixels[static_cast<std::size_t>(h / 2u) * w + (3u * w) / 4u];
        assert(silverVal > 200u);
        assert(greenVal + 80u < silverVal);
    }

    // Odd and tiny dimensions must succeed cleanly with all maps + seamless + delight.
    for (const auto [tw, th] : std::vector<std::pair<std::uint32_t, std::uint32_t>>{{1u, 1u}, {3u, 3u}, {17u, 13u}}) {
        auto smallRgba = MakeGradient(tw, th);
        Params fullP = ParamsForPreset(Preset::Ground);
        fullP.inferMetallic = true;
        Result smallOut;
        assert(Generate({smallRgba.data(), tw, th, static_cast<std::size_t>(tw) * 4u}, AllMaps(), fullP, smallOut));
        assert(smallOut.diffuse.width == tw && smallOut.diffuse.height == th);
        assert(smallOut.normal.pixels.size() == static_cast<std::size_t>(tw) * th * 4u);
        assert(smallOut.ao.pixels.size() == static_cast<std::size_t>(tw) * th);
    }

    // Simple and Sobel are now real separate normal filters.
    Params simple = params;
    simple.normalFilter = NormalFilter::Simple;
    Result simpleOut;
    assert(Generate({checker.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Normal, simple, simpleOut));
    Result sobelOut;
    assert(Generate({checker.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Normal, params, sobelOut));
    assert(simpleOut.normal.pixels != sobelOut.normal.pixels);

    Params sharp = params;
    sharp.normalSharpen = true;
    Result sharpOut;
    assert(Generate({checker.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Normal, sharp, sharpOut));
    assert(sharpOut.normal.pixels != sobelOut.normal.pixels);

    // AO power/radius controls are active, unlike the source page's dead controls.
    Params aoA = params, aoB = params;
    aoA.aoRadius = 2u; aoA.aoPower = 0.5f;
    aoB.aoRadius = 8u; aoB.aoPower = 2.0f;
    Result aoOutA, aoOutB;
    assert(Generate({checker.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Ao, aoA, aoOutA));
    assert(Generate({checker.data(), w, h, static_cast<std::size_t>(w) * 4u}, Map::Ao, aoB, aoOutB));
    assert(aoOutA.ao.pixels != aoOutB.ao.pixels);

    // All six presets are implemented and source-compatible in intent.
    assert(ParamsForPreset(Preset::Rock).normalStrength == 2.5f);
    assert(ParamsForPreset(Preset::Organic).normalFilter == NormalFilter::Simple);
    assert(ParamsForPreset(Preset::Metal).inferMetallic);
    assert(ParamsForPreset(Preset::Ground).seamlessEnabled);
    assert(ParamsForPreset(Preset::Smooth).roughnessBias < -0.15f && ParamsForPreset(Preset::Smooth).roughnessBias > -0.16f);
    assert(!ParamsForPreset(Preset::Default).seamlessEnabled);

    // Preview contract covers all four geometry modes, every debug view, UV tiling,
    // Height displacement and environment controls. These are plain-state checks;
    // the D3D renderer contract is validated separately by Qiewer's source/runtime tests.
    PreviewState preview = DefaultPreviewState();
    assert(preview.shape == PreviewShape::Sphere);
    for (PreviewShape shape : {PreviewShape::Sphere, PreviewShape::Plane, PreviewShape::Cube, PreviewShape::Cylinder}) {
        preview.shape = shape;
        assert(preview.shape == shape);
    }
    for (ViewMode mode : {ViewMode::Pbr, ViewMode::Diffuse, ViewMode::Normal, ViewMode::Roughness,
                          ViewMode::Ao, ViewMode::Metallic, ViewMode::Height}) {
        preview.viewMode = mode;
        assert(preview.viewMode == mode);
    }
    preview.uvTiling = 4.0f;
    preview.displacementScale = 0.23f;
    preview.hdrRotationDeg = 90.0f;
    preview.environmentIntensity = 1.8f;
    preview.showEnvironmentBackground = true;
    assert(preview.uvTiling == 4.0f && preview.displacementScale == 0.23f);
    assert(preview.hdrRotationDeg == 90.0f && preview.environmentIntensity == 1.8f);
    assert(preview.showEnvironmentBackground);

    // Portable TGA single export and dependency-free ZIP bundle.
    std::vector<EncodedFile> encoded;
    ExportOptions ex;
    ex.projectName = "TestMaterial";
    ex.format = ExportFormat::Tga;
    ex.includeUniformMetallic = true;
    std::string error;
    assert(EncodeMapSet(out, ex, encoded, &error));
    assert(encoded.size() == 6u);
    assert(encoded.front().filename == "TestMaterial_Diffuse.tga");
    assert(encoded.front().bytes.size() > 18u && encoded.front().bytes[2] == 2u);
    std::vector<std::uint8_t> zip;
    assert(BuildZipBundle(encoded, "TestMaterial", zip, &error));
    assert(zip.size() > 22u && zip[0] == 'P' && zip[1] == 'K' && zip[2] == 3 && zip[3] == 4);

    int cancelChecks = 0;
    Result cancelledOut;
    const bool completed = Generate(view, AllMaps(), params, cancelledOut, [&]() { return ++cancelChecks > 2; });
    assert(!completed);

    std::cout << "pbr_generator_tests: OK\n";
    return 0;
}
