#pragma once

#include <opencv2/core.hpp>
#include <array>

namespace restore::v2 {

// Python V13 _rgb_stats_for_severe + _severe_cast_score contract.
struct SevereCastStats {
    std::array<float,3> q1{};
    std::array<float,3> q5{};
    std::array<float,3> q50{};
    std::array<float,3> q95{};
    std::array<float,3> q99{};
    float median_spread = 0.0f;
    float high_spread = 0.0f;
    float span_spread = 0.0f;
    float median_score = 0.0f;
    float cast_score = 0.0f;
    float severe_score = 0.0f;
    bool skipped_exact_zero_route = false;
};

SevereCastStats severeCastStats(const cv::Mat& rgb,
                                float global_cast_conf,
                                float field_mag,
                                bool color_branch_global_cast,
                                bool tonal_global_promoted);

inline float severeCastScore(const cv::Mat& rgb,
                             float global_cast_conf,
                             float field_mag,
                             bool color_branch_global_cast,
                             bool tonal_global_promoted) {
    return severeCastStats(rgb,global_cast_conf,field_mag,color_branch_global_cast,tonal_global_promoted).severe_score;
}

} // namespace restore::v2
