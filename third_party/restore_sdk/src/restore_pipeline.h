#pragma once

#include "repair_plan_analyzer.h"
#include "restore_engine.h"

#include <string>

namespace restore {

// Full-resolution/patch evidence used only by the production large-image scheduler.
// Hosts must not calculate or override these values themselves.
struct WorkloadSentinels {
    float chroma_spread = 0.0f;
    float noise_max = 0.0f;
    float luma_spread = 0.0f;
    float highlight_max = 0.0f;
    float shadow_max = 0.0f;
    float effective_detail_score = 0.0f;
    float halfscale_loss_peak = 0.0f;
    float detail_density_peak = 0.0f;
    bool low_effective_detail = false;
    bool local_risk = false;
    std::string device_class = "unknown";
};

// C++ production-host settings. Algorithm-owner decisions remain internal to the pipeline.
// The force/stop/checkpoint fields are parity/diagnostic controls and are not public SDK settings.
struct ProductionSettings {
    Backend backend = Backend::Auto;
    bool enable_skin_v5 = true;
    bool enable_scene = true;
    bool enable_gamut_guard = true;
    bool enable_chroma_only = true;
    bool enable_large_mp_scheduler = true;

    bool force_v65_baseline = false;
    bool stop_after_tone = false;
    bool stop_after_dab = false;

    std::filesystem::path checkpoint_dir;
    std::filesystem::path cascade_root;
    std::function<void(const char*)> stage_callback;
};

struct ProductionDiagnostics {
    RepairPlanEvidence repair_plan;
    RepairPlanControlDecision repair_control;
    WorkloadSentinels workload;
};

// Metadata/device inference and workload sampling are part of Restore's production authority.
// They are exposed for diagnostics/tests, not for hosts to replace with their own routing logic.
std::string inferDeviceClass(const SourceMetadata& metadata);
WorkloadSentinels sampleWorkloadSentinels(const cv::Mat& source);

// The single C++ production entry. CLI, GUI and future adapters must use this function instead
// of preparing RepairPlan/workload control fields around processImage independently.
cv::Mat processProductionImage(const cv::Mat& bgr,
                               const SourceMetadata& metadata,
                               const ProductionSettings& settings,
                               ProcessStats& stats,
                               ProductionDiagnostics& diagnostics,
                               std::string& error);

} // namespace restore
