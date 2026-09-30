#pragma once

#include <opencv2/core.hpp>

namespace restore::v2 {

struct SoftVectorLimitMeta {
    float limit = 0.0f;
    float coverage = 0.0f;
    float mean_scale = 1.0f;
};

// Python V13 _severe_cast_rebuild: blend stable base_dab with tonal channel_dab,
// then apply the exact L-normalized dark guard. This is pure NumPy-style array
// math in Python and therefore lives in the xtensor layer in C++.
cv::Mat severeBlendDarkGuard(const cv::Mat& lab,
                             const cv::Mat& base_dab,
                             const cv::Mat& channel_dab,
                             float score,
                             bool strong);

// Python V13 _soft_vector_limit. Hue-preserving vector-magnitude compression;
// never clips a* and b* independently.
SoftVectorLimitMeta softVectorLimitInPlace(cv::Mat& dab,
                                           float limit,
                                           float knee_ratio = 0.72f);

} // namespace restore::v2
