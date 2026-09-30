#pragma once

#include <opencv2/core.hpp>

namespace restore::v2 {

struct PurpleGuardMeta {
    float purple_guard = 0.0f;
    float purple_strong = 0.0f;
    float purple_dir = 0.0f;
    float neutral_support = 0.0f;
    float vivid_ratio = 0.0f;
    float cast_evidence = 0.0f;
    float stylized = 0.0f;
};

PurpleGuardMeta normalPurpleGuardMeta(const cv::Mat& source_lab,
                                      bool global_cast,
                                      float cast_angle_deg,
                                      float cast_conf,
                                      float split_conf,
                                      float field_aligned,
                                      float field_R);

void applyPurpleGuardScaleInPlace(cv::Mat& dab, float purple_guard);

// Returns true when Python's purple_safe_uniform replacement field is active.
bool applyPurpleSafeUniformInPlace(const cv::Mat& source_lab,
                                   cv::Mat& dab,
                                   float field_mag,
                                   float cast_angle_deg,
                                   float cast_conf,
                                   float purple_strong);

void applyNormalDarkGuardInPlace(const cv::Mat& source_lab, cv::Mat& dab);

} // namespace restore::v2
