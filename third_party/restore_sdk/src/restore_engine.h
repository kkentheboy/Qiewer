#pragma once

#include <opencv2/core.hpp>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace restore {

enum class Backend {
    Auto,
    CPU,
    GPUOpenCL,
};

struct ColorAnalysis {
    float global_cast_conf = 0.0f;
    float global_cast_conf_raw = 0.0f;
    float split_tone_conf = 0.0f;
    float global_angle = 0.0f;
    float field_R = 0.0f;
    float field_aligned = 0.0f;
    float field_mag = 0.0f;
    float split_sep = 0.0f;
    float split_balance = 0.0f;
    float severe_cast_score = 0.0f;
    float neutral_evidence_quality = 0.0f;
    float neutral_evidence_penalty = 0.0f;
    float global_material_score = 0.0f;
    float global_material_penalty = 0.0f;
    float global_cast_counter_score = 0.0f;
    float global_cast_counter_penalty = 0.0f;
    float wb_applied_mag_p80 = 0.0f;
    float wb_applied_mag_p95 = 0.0f;
    bool global_cast_lowfreq_field_lock = false;
    float split_structure_factor = 1.0f;
    float route_ambiguity = 0.0f;
    bool tonal_global_candidate = false;
    bool tonal_global_promoted = false;
    // True only when the retained exactSkin/legacy baseline actually owned this image.
    // Do not infer this from a warm cast: V93 is strictly a post-exactSkin residual owner.
    bool quality10_exact_skin_fallback = false;
    float tonal_global_mid_R = 0.0f;
    float tonal_global_mid_angle = 0.0f;
    float tonal_global_mid_mag = 0.0f;
    float tonal_global_shadow_mag = 0.0f;
    float tonal_global_mid_to_shadow_ratio = 0.0f;
    float tonal_global_mid_a = 0.0f;
    float tonal_global_mid_b = 0.0f;
    int field_samples = 0;
    std::string branch = "none";
    std::string branch_name = "normal_v17";
};

struct ProcessStats {
    std::string backend_used;
    std::string device_name;
    std::string mode = "v72_passthrough";
    std::string color_branch = "none";
    double megapixels = 0.0;

    double load_ms = 0.0;
    double analysis_ms = 0.0;
    double compose_ms = 0.0;
    double tone_ms = 0.0;
    double wb_ms = 0.0;
    double scene_ms = 0.0;
    double density_ms = 0.0;
    double skin_ms = 0.0;
    double gamut_ms = 0.0;
    double chroma_nr_ms = 0.0;
    double encode_ms = 0.0;
    double total_ms = 0.0;

    bool opencl_used = false;
    bool exact_skin_active = false;
    bool skin_residual_active = false;
    bool skin_active = false;
    std::string skin_mode = "none";
    float skin_coverage = 0.0f;
    float skin_max_dab = 0.0f;
    int skin_anchors = 0;

    std::string scene_mode = "none";
    float scene_coverage = 0.0f;
    float scene_strength = 0.0f;


    bool chroma_nr_active = false;
    float chroma_nr_strength = 0.0f;
    float chroma_noise_p90 = 0.0f;
    float chroma_guide_luma_noise_p90 = 0.0f;
    float chroma_guide_dark_fraction = 0.0f;
    bool chroma_y_plane_preserved = true;

    // Report-only large-image workload shadow. These fields never control image math.
    bool workload_shadow_ran = false;
    std::string workload_shadow_plan = "NOT_RUN";
    float workload_shadow_confidence = 0.0f;
    std::string workload_shadow_predicted_skips = "none";
    bool workload_scheduler_applied = false;
    std::string workload_scheduler_skips = "none";
    std::string workload_device_class = "unknown";
    float workload_effective_detail_score = 0.0f;
    float workload_halfscale_loss_peak = 0.0f;
    float workload_detail_density_peak = 0.0f;
    bool workload_low_effective_detail = false;

    // Legacy R10.8 reference-only diagnostics. The product path never calls R10.8 in v0.1.11.
    float denoise_sigma = 0.0f;
    float chroma_gate = 0.0f;
    float fine_restore_conf_mean = 0.0f;
    float broad_restore_conf_mean = 0.0f;
    float line_restore_mae = 0.0f;

    ColorAnalysis color;
};

struct Options {
    Backend backend = Backend::Auto;
    int jpeg_quality = 95;
    bool preserve_metadata = true;
    bool copy_original = true;
    bool enable_skin_v5 = true; // Python V13 post-WB V93 residual + Skin v4/v5 final colour owner.
    bool enable_scene = true;
    bool enable_gamut_guard = true;
    bool enable_chroma_only = true;
    // RepairPlan Phase-2 control. The caller passes only a route admitted by the single
    // RepairPlan selector; unsupported or internally unsafe routes retain the full chain.
    bool enable_repair_plan_control = false;
    std::string repair_plan_control_route = "FULL_CHAIN";
    // Report-only shadow: classify workload from the real engine analysis instead of recursively
    // running a second <=640 processImage preflight. No owner is skipped from these fields.
    bool enable_workload_shadow = false;
    bool workload_local_risk = false;
    bool workload_scheduler_local_risk = false;
    // Cheap full-resolution patch evidence supplied by the CLI. Known cameras are never
    // downgraded to the WB-only route; known phones still need low effective-detail evidence.
    std::string workload_device_class = "unknown";
    float workload_effective_detail_score = 0.0f;
    float workload_halfscale_loss_peak = 0.0f;
    float workload_detail_density_peak = 0.0f;
    bool workload_low_effective_detail = false;
    // Production large-image scheduler. Decision is made from the in-engine workload shadow
    // after completed colour compose, so no recursive proxy processImage pass is required.
    bool enable_large_mp_scheduler = false;
    // Parity-only: force the regular V65 core even when Quality10 would normally route.
    bool force_v65_baseline = false;
    // Parity-only: stop immediately after the completed Tone ownership checkpoint.
    bool stop_after_tone = false;
    // Parity-only: stop immediately after the completed V65/Q10 dab checkpoint.
    bool stop_after_dab = false;
    // Optional per-image checkpoint directory. Empty keeps production behavior unchanged.
    std::filesystem::path checkpoint_dir;
    // Directory containing haarcascade_frontalface_alt2.xml and haarcascade_eye.xml.
    // Face/eye evidence is scalar routing only; final skin ownership is rebuilt at full resolution.
    std::filesystem::path cascade_root;
    // Diagnostics only: called synchronously at stage boundaries. Must not alter image math.
    std::function<void(const char*)> stage_callback;
};

struct SourceMetadata {
    std::vector<unsigned char> jpeg_app_segments;
    std::vector<unsigned char> png_color_chunks;
    int original_depth = 8;
    int channels = 3;
    int orientation = 1;
};

bool configureBackend(Backend requested,
                      std::string& backend_used,
                      std::string& device_name,
                      std::string& error);

// Finish pending OpenCL work and release reserved GPU buffer-pool memory.
// This changes resource lifetime only; image math/result is untouched.
void releaseBackendCaches() noexcept;

bool loadImage(const std::filesystem::path& path,
               cv::Mat& bgr,
               SourceMetadata& metadata,
               std::string& error);

cv::Mat processImage(const cv::Mat& bgr,
                     const Options& options,
                     ProcessStats& stats,
                     std::string& error);


bool saveImagePreservingMetadata(const std::filesystem::path& source_path,
                                 const std::filesystem::path& output_path,
                                 const cv::Mat& bgr,
                                 const SourceMetadata& metadata,
                                 const Options& options,
                                 std::string& error);

} // namespace restore
