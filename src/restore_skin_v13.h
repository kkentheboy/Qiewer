#pragma once

#include "restore_engine.h"

#include <opencv2/core.hpp>
#include <filesystem>
#include <string>

namespace restore {

struct SkinV13Meta {
    bool active = false;
    bool residual_active = false;
    std::string mode = "none";
    float coverage = 0.0f;
    float max_dab = 0.0f;
    int anchors = 0;
};

// Python alpha-v1-perf-final-v13 post-WB colour ownership:
// bounded V93 residual followed by Skin v4/v5 full-resolution tile re-ownership.
// result_lab is OpenCV float Lab and is modified in place; L* is never edited.
SkinV13Meta applySkinV13(const cv::Mat& source_lab,
                         const cv::Mat& baseline_lab,
                         cv::Mat& result_lab,
                         const ColorAnalysis& color,
                         const std::filesystem::path& cascade_root);

} // namespace restore
