#include "restore_engine.h"
#include "restore_pipeline.h"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {
constexpr const char* kEngineVersion = "0.2.7-stage3-gate-candidate";

struct Args {
    fs::path input;
    fs::path output;
    restore::Backend backend = restore::Backend::Auto;
    int jpeg_quality = 95;
    bool preserve_metadata = true;
    bool copy_original = true;
    bool enable_skin = true;
    bool enable_scene = true;
    bool enable_gamut = true;
    bool enable_chroma_only = true;
    bool lossless_png = false;
    bool force_v65 = false;
    bool stop_after_tone = false;
    bool stop_after_dab = false;
    bool large_mp_scheduler = true;
    fs::path checkpoint_dir;
};

using WorkloadSentinels = restore::WorkloadSentinels;

struct WorkloadReport {
    std::string plan = "UNCERTAIN";
    float confidence = 0.0f;
    std::string predicted_skips = "none";
    std::string actual_heavy_owners = "none";
    bool owner_miss = false;
};

struct WorkloadPreflight {
    bool ran = false;
    bool ok = false;
    double ms = 0.0;
    WorkloadReport report;
    std::string error;
    bool scheduler_applied = false;
    std::string scheduler_skips = "none";
};

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
std::wstring lowerW(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}
bool supported(const fs::path& p) {
    static const std::set<std::string> exts = {".jpg", ".jpeg", ".png", ".bmp", ".tif", ".tiff", ".webp"};
    return exts.count(lower(p.extension().string())) != 0;
}
std::string pathUtf8(const fs::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}
std::string csvEscape(const std::string& s) {
    if (s.find_first_of(",\"\n\r") == std::string::npos) return s;
    std::string o = "\"";
    for (char c : s) o += (c == '"') ? "\"\"" : std::string(1, c);
    o += '"';
    return o;
}

cv::Mat makeWorkloadProxy(const cv::Mat& source) {
    if (source.empty()) return {};
    constexpr int kMaxDim = 640;
    const int max_dim = std::max(source.rows, source.cols);
    if (max_dim <= kMaxDim) return source.clone();
    const double scale = static_cast<double>(kMaxDim) / static_cast<double>(max_dim);
    cv::Mat proxy;
    cv::resize(source, proxy,
               cv::Size(std::max(1, static_cast<int>(std::nearbyint(source.cols * scale))),
                        std::max(1, static_cast<int>(std::nearbyint(source.rows * scale)))),
               0.0, 0.0, cv::INTER_AREA);
    return proxy;
}

std::string appendOwner(std::string owners, const char* owner) {
    if (owners == "none") return owner;
    owners += '|';
    owners += owner;
    return owners;
}

WorkloadReport classifyWorkloadReport(const restore::ProcessStats& s, const WorkloadSentinels& sentinels) {
    WorkloadReport out;
    const auto& c = s.color;

    const bool severe = c.severe_cast_score >= 0.50f ||
                        c.route_ambiguity >= 0.48f ||
                        c.split_structure_factor >= 1.35f;
    const bool coherent_global = c.branch == "global_cast" &&
                                 c.global_cast_conf >= 0.64f &&
                                 c.field_R >= 0.65f &&
                                 c.route_ambiguity <= 0.34f &&
                                 c.split_structure_factor <= 1.20f &&
                                 c.severe_cast_score < 0.50f;
    const bool near_clean = c.global_cast_conf <= 0.35f &&
                            c.field_mag <= 1.8f &&
                            c.wb_applied_mag_p95 <= 1.5f &&
                            c.severe_cast_score <= 0.25f &&
                            c.route_ambiguity <= 0.30f;

    if (s.workload_scheduler_applied && s.workload_shadow_plan == "LOW_DETAIL_WB") {
        out.plan = "LOW_DETAIL_WB";
        out.confidence = s.workload_shadow_confidence;
        out.predicted_skips = "tone|density|scene|skin|gamut|chroma";
    } else if (sentinels.local_risk || severe) {
        out.plan = "LOCAL_SEVERE";
        out.confidence = sentinels.local_risk && severe ? 0.95f : 0.88f;
    } else if (s.exact_skin_active) {
        if (coherent_global) {
            out.plan = "GLOBAL_SKIN";
            out.confidence = 0.82f;
            out.predicted_skips = "scene|chroma";
        } else {
            out.plan = "UNCERTAIN";
            out.confidence = 0.40f;
        }
    } else if (near_clean) {
        out.plan = "PASSTHROUGH";
        out.confidence = 0.76f;
        out.predicted_skips = "compose|wb|scene|skin|chroma";
    } else if (coherent_global) {
        out.plan = "GLOBAL_ONLY";
        out.confidence = 0.80f;
        out.predicted_skips = "scene|skin|chroma";
    } else {
        out.plan = "UNCERTAIN";
        out.confidence = 0.38f;
    }

    const bool actual_scene = s.scene_mode != "none" && s.scene_strength > 0.0f;
    const bool actual_skin = s.skin_active;
    const bool actual_chroma = s.chroma_nr_active;
    const bool actual_wb_material = c.wb_applied_mag_p95 > 1.5f;
    if (actual_wb_material) out.actual_heavy_owners = appendOwner(out.actual_heavy_owners, "wb");
    if (actual_scene) out.actual_heavy_owners = appendOwner(out.actual_heavy_owners, "scene");
    if (actual_skin) out.actual_heavy_owners = appendOwner(out.actual_heavy_owners, "skin");
    if (actual_chroma) out.actual_heavy_owners = appendOwner(out.actual_heavy_owners, "chroma");

    if (out.plan == "PASSTHROUGH")
        out.owner_miss = actual_wb_material || actual_scene || actual_skin || actual_chroma || s.exact_skin_active;
    else if (out.plan == "GLOBAL_ONLY")
        out.owner_miss = actual_scene || actual_skin || actual_chroma || s.exact_skin_active;
    else if (out.plan == "GLOBAL_SKIN")
        out.owner_miss = actual_scene || actual_chroma;
    return out;
}

void usage() {
    std::cout
        << "RestoreCpp - native C++ Restore parity port + Python V13 chroma-only post stage\n\n"
        << "Usage:\n"
        << "  RestoreCppCli.exe <image-or-folder> [--output <folder>] [--backend auto|cpu|gpu]\n"
        << "                     [--jpeg-quality 95] [--no-preserve-metadata] [--no-copy-original]\n"
        << "                     [--no-skin] [--no-scene] [--no-gamut] [--no-chroma-nr] [--lossless-png]\n"
        << "                     [--force-v65] [--stop-after-tone] [--stop-after-dab] [--no-large-mp-scheduler]\n"
        << "                     [--checkpoint-dir <folder>]\n\n"
        << "Examples:\n"
        << "  RestoreCppCli.exe C:\\photos\\test.jpg --backend gpu\n"
        << "  RestoreCppCli.exe C:\\photos --backend auto\n";
}

enum class ParseResult { Ok, Help, Error };
ParseResult parseArgs(int argc, wchar_t** argv, Args& a) {
    if (argc < 2) return ParseResult::Help;
    for (int i = 1; i < argc; ++i) {
        const std::wstring key = argv[i];
        if (key == L"--help" || key == L"-h") return ParseResult::Help;
    }
    a.input = fs::path(argv[1]);
    for (int i = 2; i < argc; ++i) {
        const std::wstring key = argv[i];
        if (key == L"--output" && i + 1 < argc) a.output = fs::path(argv[++i]);
        else if (key == L"--backend" && i + 1 < argc) {
            const auto v = lowerW(argv[++i]);
            if (v == L"auto") a.backend = restore::Backend::Auto;
            else if (v == L"cpu") a.backend = restore::Backend::CPU;
            else if (v == L"gpu" || v == L"opencl") a.backend = restore::Backend::GPUOpenCL;
            else return ParseResult::Error;
        } else if (key == L"--jpeg-quality" && i + 1 < argc) {
            a.jpeg_quality = std::stoi(std::wstring(argv[++i]));
        } else if (key == L"--no-preserve-metadata") a.preserve_metadata = false;
        else if (key == L"--no-copy-original") a.copy_original = false;
        else if (key == L"--no-skin") a.enable_skin = false;
        else if (key == L"--no-scene") a.enable_scene = false;
        else if (key == L"--no-gamut") a.enable_gamut = false;
        else if (key == L"--no-chroma-nr" || key == L"--no-denoise") a.enable_chroma_only = false;
        else if (key == L"--lossless-png") a.lossless_png = true;
        else if (key == L"--force-v65") a.force_v65 = true;
        else if (key == L"--stop-after-tone") a.stop_after_tone = true;
        else if (key == L"--stop-after-dab") a.stop_after_dab = true;
        else if (key == L"--no-large-mp-scheduler") a.large_mp_scheduler = false;
        else if (key == L"--checkpoint-dir" && i + 1 < argc) a.checkpoint_dir = fs::path(argv[++i]);
        else return ParseResult::Error;
    }
    a.jpeg_quality = std::clamp(a.jpeg_quality, 80, 100);
    return ParseResult::Ok;
}

std::vector<fs::path> resolveInputs(const fs::path& input) {
    std::vector<fs::path> out;
    std::error_code ec;
    if (fs::is_regular_file(input, ec)) {
        if (supported(input)) out.push_back(input);
    } else if (fs::is_directory(input, ec)) {
        for (const auto& e : fs::directory_iterator(input, ec)) {
            if (!ec && e.is_regular_file() && supported(e.path())) out.push_back(e.path());
        }
        std::sort(out.begin(), out.end());
    }
    return out;
}

void writeHeader(std::ofstream& f) {
    f << "engine_version,file,status,backend,device,mode,megapixels,color_branch,load_ms,analysis_ms,compose_ms,tone_ms,wb_ms,scene_ms,density_ms,skin_ms,gamut_ms,chroma_nr_ms,encode_ms,total_ms,exact_skin_active,skin_residual_active,skin_active,skin_mode,skin_coverage,skin_max_dab,skin_anchors,scene_mode,scene_coverage,scene_strength,global_cast_conf,severe_cast_score,wb_applied_mag_p80,wb_applied_mag_p95,chroma_nr_active,chroma_nr_strength,chroma_noise_p90,chroma_guide_luma_noise_p90,chroma_guide_dark_fraction,chroma_y_plane_preserved,output,error\n";
}
void writeRow(std::ofstream& f, const fs::path& input, const fs::path& output,
              const restore::ProcessStats& s, const std::string& status, const std::string& error) {
    f << kEngineVersion << ',' << csvEscape(pathUtf8(input.filename())) << ',' << status << ','
      << csvEscape(s.backend_used) << ',' << csvEscape(s.device_name) << ',' << csvEscape(s.mode) << ','
      << std::fixed << std::setprecision(4) << s.megapixels << ',' << csvEscape(s.color_branch) << ','
      << std::setprecision(3) << s.load_ms << ',' << s.analysis_ms << ',' << s.compose_ms << ',' << s.tone_ms << ',' << s.wb_ms << ','
      << s.scene_ms << ',' << s.density_ms << ',' << s.skin_ms << ',' << s.gamut_ms << ',' << s.chroma_nr_ms << ',' << s.encode_ms << ',' << s.total_ms << ','
      << (s.exact_skin_active ? 1 : 0) << ',' << (s.skin_residual_active ? 1 : 0) << ','
      << (s.skin_active ? 1 : 0) << ',' << csvEscape(s.skin_mode) << ',' << std::setprecision(6) << s.skin_coverage << ',' << s.skin_max_dab << ',' << s.skin_anchors << ','
      << csvEscape(s.scene_mode) << ',' << s.scene_coverage << ',' << s.scene_strength << ','
      << s.color.global_cast_conf << ',' << s.color.severe_cast_score << ','
      << s.color.wb_applied_mag_p80 << ',' << s.color.wb_applied_mag_p95 << ','
      << (s.chroma_nr_active ? 1 : 0) << ',' << s.chroma_nr_strength << ',' << s.chroma_noise_p90 << ','
      << s.chroma_guide_luma_noise_p90 << ',' << s.chroma_guide_dark_fraction << ',' << (s.chroma_y_plane_preserved ? 1 : 0) << ','
      << csvEscape(pathUtf8(output)) << ',' << csvEscape(error) << '\n';
    f.flush();
}

void writeRepairPlanHeader(std::ofstream& f) {
    f << "file,route,confidence,analysis_ms,proxy_ms,neutral_bias_strength,neutral_direction_agreement,neutral_coverage,neutral_anchor_count,regional_cast_variance,lighting_class,skin_coverage,skin_bias,skin_confidence,tone_dark_ratio,tone_highlight_ratio,tone_mid_balance,color_need,skin_need,tone_need,local_need,positive_evidence,negative_evidence,decision_reason\n";
}
void writeRepairPlanRow(std::ofstream& f, const fs::path& input, const restore::RepairPlanEvidence& r) {
    f << csvEscape(pathUtf8(input.filename())) << ',' << r.route << ','
      << std::fixed << std::setprecision(6) << r.confidence << ',' << std::setprecision(3)
      << r.analysis_ms << ',' << r.proxy_ms << ',' << std::setprecision(6)
      << r.neutral_bias_strength << ',' << r.neutral_direction_agreement << ',' << r.neutral_coverage << ','
      << r.neutral_anchor_count << ',' << r.regional_cast_variance << ',' << r.lighting_class << ','
      << r.skin_coverage << ',' << r.skin_bias << ',' << r.skin_confidence << ','
      << r.tone_dark_ratio << ',' << r.tone_highlight_ratio << ',' << r.tone_mid_balance << ','
      << (r.color_need ? 1 : 0) << ',' << (r.skin_need ? 1 : 0) << ',' << (r.tone_need ? 1 : 0) << ',' << (r.local_need ? 1 : 0) << ','
      << csvEscape(r.positive_evidence) << ',' << csvEscape(r.negative_evidence) << ',' << csvEscape(r.decision_reason) << '\n';
    f.flush();
}

void writeWorkloadHeader(std::ofstream& f) {
    f << "file,megapixels,plan,confidence,predicted_skips,owner_miss,actual_heavy_owners,field_R,field_mag,route_ambiguity,severe_cast_score,split_structure_factor,neutral_evidence_quality,wb_applied_mag_p95,exact_skin_preflight,sentinel_local_risk,sentinel_chroma_spread,sentinel_noise_max,sentinel_luma_spread,sentinel_highlight_max,sentinel_shadow_max,sentinel_device_class,sentinel_effective_detail_score,sentinel_halfscale_loss_peak,sentinel_detail_density_peak,sentinel_low_effective_detail,preflight_plan,preflight_confidence,preflight_predicted_skips,preflight_match,preflight_ms,preflight_error,shadow_plan,shadow_confidence,shadow_predicted_skips,shadow_match,scheduler_applied,scheduler_skips,total_ms\n";
}

void writeWorkloadRow(std::ofstream& f, const fs::path& input, const restore::ProcessStats& s,
                      const WorkloadSentinels& sentinels, const WorkloadReport& report,
                      const WorkloadPreflight& preflight) {
    f << csvEscape(pathUtf8(input.filename())) << ','
      << std::fixed << std::setprecision(4) << s.megapixels << ','
      << report.plan << ',' << std::setprecision(3) << report.confidence << ','
      << report.predicted_skips << ',' << (report.owner_miss ? 1 : 0) << ',' << report.actual_heavy_owners << ','
      << std::setprecision(6) << s.color.field_R << ',' << s.color.field_mag << ',' << s.color.route_ambiguity << ','
      << s.color.severe_cast_score << ',' << s.color.split_structure_factor << ',' << s.color.neutral_evidence_quality << ','
      << s.color.wb_applied_mag_p95 << ',' << (s.exact_skin_active ? 1 : 0) << ','
      << (sentinels.local_risk ? 1 : 0) << ',' << sentinels.chroma_spread << ',' << sentinels.noise_max << ','
      << sentinels.luma_spread << ',' << sentinels.highlight_max << ',' << sentinels.shadow_max << ','
      << sentinels.device_class << ',' << sentinels.effective_detail_score << ',' << sentinels.halfscale_loss_peak << ','
      << sentinels.detail_density_peak << ',' << (sentinels.low_effective_detail ? 1 : 0) << ',';
    if (preflight.ran) {
        f << preflight.report.plan << ',' << std::setprecision(3) << preflight.report.confidence << ','
          << preflight.report.predicted_skips << ',' << (preflight.ok ? (preflight.report.plan == report.plan ? 1 : 0) : -1) << ','
          << preflight.ms << ',' << csvEscape(preflight.error) << ',';
    } else {
        f << "NOT_RUN,0.000,none,-1,0.000,,";
    }
    if (s.workload_shadow_ran) {
        const bool shadowMatch = preflight.ok &&
                                 preflight.report.plan == s.workload_shadow_plan &&
                                 std::abs(preflight.report.confidence - s.workload_shadow_confidence) <= 1.0e-6f &&
                                 preflight.report.predicted_skips == s.workload_shadow_predicted_skips;
        f << s.workload_shadow_plan << ',' << std::setprecision(3) << s.workload_shadow_confidence << ','
          << s.workload_shadow_predicted_skips << ',' << (shadowMatch ? 1 : 0) << ',';
    } else {
        f << "NOT_RUN,0.000,none,-1,";
    }
    f << (preflight.scheduler_applied ? 1 : 0) << ',' << preflight.scheduler_skips << ','
      << std::setprecision(3) << s.total_ms << '\n';
    f.flush();
}

std::string skinWbMode(std::string mode) {
    for (const std::string suffix : {std::string("+chroma_only_v13"), std::string("+skin_v13")}) {
        if (mode.size() >= suffix.size() && mode.compare(mode.size() - suffix.size(), suffix.size(), suffix) == 0)
            mode.resize(mode.size() - suffix.size());
    }
    return mode;
}

void writeSkinRouteCheckpoint(const fs::path& checkpoint_dir, const restore::ProcessStats& s) {
    if (checkpoint_dir.empty()) return;
    std::error_code ec;
    fs::create_directories(checkpoint_dir, ec);
    if (ec) return;
    std::ofstream route(checkpoint_dir / "11_skin_route.txt", std::ios::binary | std::ios::trunc);
    if (!route) return;
    const bool skinV4Active = s.skin_active && s.skin_mode != "none" && s.skin_mode != "v93_residual";
    route << "color_branch=" << s.color.branch << '\n'
          << "wb_mode=" << skinWbMode(s.mode) << '\n'
          << "exact_skin=" << (s.exact_skin_active ? 1 : 0) << '\n'
          << "v93_active=" << (s.skin_residual_active ? 1 : 0) << '\n'
          << "skin_v4_active=" << (skinV4Active ? 1 : 0) << '\n'
          << "skin_v4_mode=" << (skinV4Active ? s.skin_mode : "none") << '\n'
          << "skin_v4_anchors=" << s.skin_anchors << '\n'
          << std::setprecision(9)
          << "skin_v4_coverage=" << s.skin_coverage << '\n'
          << "skin_v4_max_dab=" << s.skin_max_dab << '\n';
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    Args args;
    const auto parsed = parseArgs(argc, argv, args);
    if (parsed == ParseResult::Help) { usage(); return 0; }
    if (parsed != ParseResult::Ok) { usage(); return 2; }

    const auto files = resolveInputs(args.input);
    if (files.empty()) { std::cerr << "No supported input images.\n"; return 1; }
    if (args.output.empty()) {
        const fs::path base = fs::is_directory(args.input) ? args.input : args.input.parent_path();
        args.output = base / "restore_cpp_output";
    }
    std::error_code ec;
    fs::create_directories(args.output, ec);
    if (ec) { std::cerr << "Cannot create output directory: " << ec.message() << '\n'; return 1; }

    std::string backend_used, device_name, backend_error;
    if (!restore::configureBackend(args.backend, backend_used, device_name, backend_error)) {
        std::cerr << "Backend error: " << backend_error << '\n';
        return 3;
    }
    std::cout << "RestoreCpp v" << kEngineVersion << "\nBackend: " << backend_used << " / " << device_name << "\n";

    std::ofstream csv(args.output / "restore_results.csv", std::ios::binary | std::ios::trunc);
    writeHeader(csv);
    std::ofstream workload_csv(args.output / "workload_report.csv", std::ios::binary | std::ios::trunc);
    writeWorkloadHeader(workload_csv);
    std::ofstream repair_plan_csv(args.output / "repair_plan_report.csv", std::ios::binary | std::ios::trunc);
    writeRepairPlanHeader(repair_plan_csv);

    restore::ProductionSettings production_settings;
    production_settings.backend = args.backend;
    production_settings.enable_skin_v5 = args.enable_skin;
    production_settings.enable_scene = args.enable_scene;
    production_settings.enable_gamut_guard = args.enable_gamut;
    production_settings.enable_chroma_only = args.enable_chroma_only;
    production_settings.enable_large_mp_scheduler = args.large_mp_scheduler;
    production_settings.force_v65_baseline = args.force_v65;
    production_settings.stop_after_tone = args.stop_after_tone;
    production_settings.stop_after_dab = args.stop_after_dab;
    production_settings.cascade_root = fs::absolute(fs::path(argv[0])).parent_path() / L"haarcascades";

    restore::Options save_options;
    save_options.backend = args.backend;
    save_options.jpeg_quality = args.jpeg_quality;
    save_options.preserve_metadata = args.preserve_metadata;
    save_options.copy_original = args.copy_original;

    int failed = 0;
    struct PerImageBackendCleanup {
        ~PerImageBackendCleanup() { restore::releaseBackendCaches(); }
    };
    for (size_t i = 0; i < files.size(); ++i) {
        // Covers success and every continue/failure path. Image Mats are destroyed first,
        // then reserved OpenCL pool buffers are returned before the next file starts.
        PerImageBackendCleanup backend_cleanup;
        const auto total0 = Clock::now();
        const fs::path& path = files[i];
        std::cout << '[' << (i + 1) << '/' << files.size() << "] " << path.filename().string() << '\n';
        restore::ProcessStats st;
        st.backend_used = backend_used;
        st.device_name = device_name;
        restore::SourceMetadata metadata;
        std::string error;
        cv::Mat img;

        auto t = Clock::now();
        if (!restore::loadImage(path, img, metadata, error)) {
            ++failed;
            st.load_ms = std::chrono::duration<double, std::milli>(Clock::now() - t).count();
            st.total_ms = std::chrono::duration<double, std::milli>(Clock::now() - total0).count();
            writeRow(csv, path, {}, st, "failed", error);
            std::cerr << "  FAILED: " << error << '\n';
            continue;
        }
        st.load_ms = std::chrono::duration<double, std::milli>(Clock::now() - t).count();
        restore::ProductionSettings image_settings = production_settings;
        if (!args.checkpoint_dir.empty()) image_settings.checkpoint_dir = args.checkpoint_dir / path.stem();
        restore::ProductionDiagnostics production;
        WorkloadPreflight workload_preflight;
        cv::Mat out = restore::processProductionImage(img, metadata, image_settings, st, production, error);
        const restore::RepairPlanEvidence& repair_plan = production.repair_plan;
        const WorkloadSentinels& workload_sentinels = production.workload;
        writeRepairPlanRow(repair_plan_csv, path, repair_plan);
        if (!out.empty()) writeSkinRouteCheckpoint(image_settings.checkpoint_dir, st);
        if (out.empty()) {
            ++failed;
            st.total_ms = std::chrono::duration<double, std::milli>(Clock::now() - total0).count();
            writeRow(csv, path, {}, st, "failed", error);
            std::cerr << "  FAILED: " << error << '\n';
            continue;
        }
        if (st.workload_shadow_ran) {
            // Preserve workload_report.csv columns while replacing the recursive preflight with
            // the equivalent in-engine decision. Zero ms explicitly means no second processImage pass.
            workload_preflight.ran = true;
            workload_preflight.ok = true;
            workload_preflight.ms = 0.0;
            workload_preflight.report.plan = st.workload_shadow_plan;
            workload_preflight.report.confidence = st.workload_shadow_confidence;
            workload_preflight.report.predicted_skips = st.workload_shadow_predicted_skips;
            workload_preflight.scheduler_applied = st.workload_scheduler_applied;
            workload_preflight.scheduler_skips = st.workload_scheduler_skips;
        }
        const WorkloadReport workload_report = classifyWorkloadReport(st, workload_sentinels);

        const fs::path out_path = args.output / fs::path(path.stem().wstring() + (args.lossless_png ? L"__restore_v0207.png" : L"__restore_v0207.jpg"));
        t = Clock::now();
        bool saved = false;
        if (args.lossless_png) {
            try {
                std::vector<unsigned char> encoded;
                saved = cv::imencode(".png", out, encoded, {cv::IMWRITE_PNG_COMPRESSION, 0});
                if (saved) {
                    std::ofstream pf(out_path, std::ios::binary | std::ios::trunc);
                    pf.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size()));
                    saved = static_cast<bool>(pf);
                }
            } catch (const cv::Exception& e) { error = e.what(); saved = false; }
            if (!saved && error.empty()) error = "lossless PNG encode/write failed";
        } else {
            saved = restore::saveImagePreservingMetadata(path, out_path, out, metadata, save_options, error);
        }
        if (!saved) {
            ++failed;
            st.encode_ms = std::chrono::duration<double, std::milli>(Clock::now() - t).count();
            st.total_ms = std::chrono::duration<double, std::milli>(Clock::now() - total0).count();
            writeWorkloadRow(workload_csv, path, st, workload_sentinels, workload_report, workload_preflight);
            writeRow(csv, path, out_path, st, "failed", error);
            std::cerr << "  FAILED: " << error << '\n';
            continue;
        }
        st.encode_ms = std::chrono::duration<double, std::milli>(Clock::now() - t).count();

        if (args.copy_original) {
            std::error_code copy_ec;
            const fs::path copy_path = args.output / path.filename();
            bool same = false;
            if (fs::exists(copy_path, copy_ec)) {
                std::error_code eq_ec;
                same = fs::equivalent(path, copy_path, eq_ec) && !eq_ec;
            }
            if (!same) fs::copy_file(path, copy_path, fs::copy_options::overwrite_existing, copy_ec);
            if (copy_ec && error.empty()) error = "output saved; original copy failed: " + copy_ec.message();
        }

        st.total_ms = std::chrono::duration<double, std::milli>(Clock::now() - total0).count();
        writeWorkloadRow(workload_csv, path, st, workload_sentinels, workload_report, workload_preflight);
        writeRow(csv, path, out_path, st, "ok", error);
        std::cout << "  mode=" << st.mode << "  " << std::fixed << std::setprecision(1)
                  << st.total_ms << " ms  skin=" << (st.skin_active ? st.skin_mode : "off")
                  << "  workload=" << workload_report.plan << " (report-only)"
                  << "  repair_plan=" << repair_plan.route
                  << "  control=" << (st.mode == "repair_plan_no_op" ? "NO_OP" :
                            (st.mode.find("repair_plan_wb_only") != std::string::npos ? "WB_ONLY" :
                             (st.mode.find("repair_plan_wb_tone_skin") != std::string::npos ? "WB_TONE_SKIN" :
                              (st.mode.find("repair_plan_wb_tone") != std::string::npos ? "WB_TONE" :
                               (st.mode.find("repair_plan_wb_skin") != std::string::npos ? "WB_SKIN" :
                                (st.mode.find("repair_plan_mixed_light") != std::string::npos ? "MIXED_LIGHT" : "FULL_CHAIN"))))));
        if (workload_preflight.ran) {
            std::cout << "  preflight=" << workload_preflight.report.plan
                      << " match=" << (workload_preflight.ok && workload_preflight.report.plan == workload_report.plan ? 1 : 0)
                      << "  " << std::setprecision(1) << workload_preflight.ms << " ms"
                      << "  scheduler=" << (workload_preflight.scheduler_applied ? workload_preflight.scheduler_skips : "none");
        }
        std::cout << '\n';
    }
    std::cout << "Output: " << args.output.string() << '\n';
    return failed == 0 ? 0 : 4;
}