#pragma once

#include "image_types.h"

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fasticc {

struct AutoOptimizePlan {
    // CIE Lab colour-cast & levels compatibility fields
    std::array<float, 2> shadowAb{0.0f, 0.0f};
    std::array<float, 2> midtoneAb{0.0f, 0.0f};
    std::array<float, 2> highlightAb{0.0f, 0.0f};
    float blackPoint = 0.0f;   // relative Lab L, 0..1
    float whitePoint = 1.0f;   // relative Lab L, 0..1
    float shadowStrength = 0.0f;   // -35..35
    float highlightStrength = 0.0f; // -35..35
    float whiteBalanceConfidence = 0.0f;
    float levelsConfidence = 0.0f;
    bool whiteBalanceApplied = false;
    bool levelsApplied = false;

    // Restore v0.1.11 parity fields
    bool restoreEngineActive = false;
    std::string mode = "v72_passthrough";
    std::string colorBranch = "none";
    std::array<float, 256> toneLut{};
    std::vector<float> abLutsDa;  // 96 bins
    std::vector<float> abLutsDb;  // 96 bins
    float densityBoost = 0.0f;
    float densityStart = 28.0f;
    float densityZero = 58.0f;
    bool sceneActive = false;
    float sceneCoverage = 0.0f;
    float sceneStrength = 0.0f;
    std::array<float, 33> polyCoef{}; // 11x3 quadratic polynomial for RGB WB
    std::array<float, 3> linearGains{1.0f, 1.0f, 1.0f};
    bool polyWbActive = false;
    bool linearGainsActive = false;
    float wbMix = 0.0f;
    bool chromaNrActive = false;
    float chromaNrStrength = 0.0f;
    float chromaNoiseP90 = 0.0f;
    float guideLumaNoiseP90 = 0.0f;
    float guideDarkFraction = 0.0f;
};

bool BuildAutoOptimizePlan(
    const DecodedImage& source,
    AutoOptimizePlan& plan,
    const std::function<bool()>& shouldCancel = {});
std::shared_ptr<DecodedImage> ApplyAutoOptimizeSplit(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    float luminanceStrength,
    float colorStrength,
    const std::function<bool()>& shouldCancel = {},
    bool produceDisplayPixels = true);
bool BuildAutoOptimizeComponents(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    std::shared_ptr<DecodedImage>& luminanceOptimized,
    std::shared_ptr<DecodedImage>& colorOptimized,
    const std::function<bool()>& shouldCancel = {},
    bool produceDisplayPixels = true);
std::shared_ptr<DecodedImage> ComposeAutoOptimizeComponents(
    const DecodedImage& original,
    const DecodedImage& luminanceOptimized,
    const DecodedImage& colorOptimized,
    float luminanceStrength,
    float colorStrength,
    bool produceDisplayPixels = true);
std::shared_ptr<DecodedImage> ApplyAutoOptimize(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    float strength,
    const std::function<bool()>& shouldCancel = {},
    bool produceDisplayPixels = true);
std::shared_ptr<DecodedImage> BlendImages(
    const DecodedImage& original,
    const DecodedImage& optimized,
    float strength,
    bool produceDisplayPixels = true);

} // namespace fasticc
