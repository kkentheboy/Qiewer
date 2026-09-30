#pragma once

#include <opencv2/core.hpp>

namespace restore::v2 {

// Scalar diagnostics from Python V13 _v52_global_cast_restore_safe.
struct GlobalCastBaseMeta {
    float neutral_a = 0.0f;
    float neutral_b = 0.0f;
    float residual_a = 0.0f;
    float residual_b = 0.0f;
    float cast_x = 0.0f;
    float cast_y = 0.0f;
    float cast_mag = 0.0f;
    float blend = 0.0f;
    float chroma_threshold = 0.0f;
    int support_count = 0;
};

// Direct C++ translation of Python V13 _v52_global_cast_restore_safe.
// OpenCV owns RGB<->Lab and GaussianBlur. NumPy-style pointwise array math is
// expressed through xtensor; percentile/median edge semantics stay in numpy_compat.
cv::Mat globalCastRestoreSafe(const cv::Mat& rgb,
                              float conf,
                              GlobalCastBaseMeta* meta = nullptr,
                              const cv::Mat* lab_hint = nullptr);

// Python: (lab1[...,1:3] - lab0[...,1:3]).astype(np.float32)
cv::Mat labAbDelta(const cv::Mat& lab1, const cv::Mat& lab0);

// Python V54 base-field regularization: independent sigma blur on da/db.
void gaussianBlurAbInPlace(cv::Mat& dab, double sigma);

} // namespace restore::v2
