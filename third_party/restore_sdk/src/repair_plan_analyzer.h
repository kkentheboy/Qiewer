#pragma once

#include <opencv2/core.hpp>
#include <string>

namespace restore {

struct RepairPlanEvidence {
    std::string route = "HEAVY_FALLBACK";
    float confidence = 0.0f;
    float neutral_bias_strength = 0.0f;
    float neutral_direction_agreement = 0.0f;
    float neutral_coverage = 0.0f;
    int neutral_anchor_count = 0;
    float regional_cast_variance = 0.0f;
    std::string lighting_class = "unknown";
    float skin_coverage = 0.0f;
    float skin_bias = 0.0f;
    float skin_confidence = 0.0f;
    float tone_dark_ratio = 0.0f;
    float tone_highlight_ratio = 0.0f;
    float tone_mid_balance = 0.0f;
    bool color_need = false;
    bool skin_need = false;
    bool tone_need = false;
    bool local_need = false;
    // Conservative veto for RepairPlan shortcuts that would otherwise exit before Scene.
    // This does not classify the scene; the existing Scene authority remains responsible for
    // deciding night / blue-hour / inactive after the full chain is allowed to continue.
    bool scene_guard_required = false;
    std::string positive_evidence = "none";
    std::string negative_evidence = "none";
    std::string decision_reason = "insufficient_consistent_evidence";
    double proxy_ms = 0.0;
    double analysis_ms = 0.0;
};

// Evidence analysis remains the single RepairPlan judgment source.
RepairPlanEvidence analyzeRepairPlan(const cv::Mat& bgr, int max_dim = 512);

struct RepairPlanControlDecision {
    bool eligible = false;
    std::string route = "FULL_CHAIN";
    std::string reason = "conservative_fallback";
};

// Phase-2 production admission. Only explicitly validated low-risk routes are admitted;
// every other evidence combination falls back to the existing full processing chain.
RepairPlanControlDecision selectRepairPlanControl(const RepairPlanEvidence& evidence);

} // namespace restore
