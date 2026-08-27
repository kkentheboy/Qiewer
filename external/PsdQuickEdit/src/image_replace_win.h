#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "psd_text_core.h"

enum class ImageFitMode {
    Contain = 0,
    Cover = 1,
    Stretch = 2,
    Center = 3,
};

struct ImagePlacement {
    double width = 0.0;
    double height = 0.0;
    double offset_x = 0.0;
    double offset_y = 0.0;
};

ImagePlacement ResolveImagePlacement(
    double sourceWidth,
    double sourceHeight,
    double targetWidth,
    double targetHeight,
    ImageFitMode mode,
    double userScale = 1.0,
    double offsetX = 0.0,
    double offsetY = 0.0);

struct DecodedReplacementImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;
};

struct ImageTransform {
    ImageFitMode fit_mode = ImageFitMode::Contain;
    double scale = 1.0;      // user multiplier after base fit
    double offset_x = 0.0;   // target-layer pixels, +right
    double offset_y = 0.0;   // target-layer pixels, +down
    double rotation_degrees = 0.0; // clockwise around the target/content centre
};

struct PreparedImageReplacement {
    psdtext::ImageRaster raster;
    uint32_t source_width = 0;
    uint32_t source_height = 0;
};

DecodedReplacementImage LoadReplacementImageWic(const std::filesystem::path& path);

std::optional<psdtext::RgbRaster> LoadPsdEmbeddedThumbnailWic(
    const std::filesystem::path& psdPath,
    uint32_t maxEdge,
    std::string& note);

psdtext::ImageRaster TransformReplacementImage(
    const DecodedReplacementImage& source,
    uint32_t targetWidth,
    uint32_t targetHeight,
    const ImageTransform& transform,
    const std::atomic<uint64_t>* generation = nullptr,
    uint64_t expectedGeneration = 0);

std::vector<uint8_t> EncodePngRgbaWic(const psdtext::ImageRaster& raster);

PreparedImageReplacement LoadAndFitImageWic(
    const std::filesystem::path& path,
    uint32_t targetWidth,
    uint32_t targetHeight,
    ImageFitMode mode);
