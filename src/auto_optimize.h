#pragma once

#include "image_types.h"
#include "restore_engine.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fasticc {

struct AutoOptimizeState;

// Semantic engine identity for Restore artifact keys and refs. This is a
// cache/render contract version, not a new baseline or validation gate.
inline constexpr std::uint32_t kRestoreArtifactEngineVersion = 1u;

// User-controlled inputs are kept separate from the analyzer output.  The
// legacy scalar fields on AutoOptimizeState remain as a compatibility view
// while callers migrate to this explicit intent payload.
struct AutoOptimizeIntent {
    bool enabled = false;
    float correctionStrength = 1.0f;
    float saturationStrength = 1.0f;
    float denoiseStrength = 1.0f;
};

struct RestoreArtifactRef {
    // Runtime cache identity only. It is never history/persistent/render
    // semantic equality by itself.
    std::uint64_t artifactId = 0u;

    // Complete Restore output identity. These fields travel with a history or
    // persisted reference so a cache hit cannot cross source/color contracts.
    std::uint64_t sourceIdentity = 0u;
    std::uint64_t sourceRevision = 0u;
    std::uint32_t engineVersion = 0u;
    std::uint32_t inputColorContractVersion = 1u;
    std::uint64_t renderSignature = 0u;

    bool Valid() const noexcept { return artifactId != 0u; }
    bool operator==(const RestoreArtifactRef& other) const noexcept {
        return artifactId == other.artifactId && sourceIdentity == other.sourceIdentity &&
            sourceRevision == other.sourceRevision && engineVersion == other.engineVersion &&
            inputColorContractVersion == other.inputColorContractVersion &&
            renderSignature == other.renderSignature;
    }
    bool operator!=(const RestoreArtifactRef& other) const noexcept { return !(*this == other); }
};

// Artifact ids identify an in-process cache entry only. These fields are the
// semantic identity used by history, persistence, and render-key decisions.
bool RestoreArtifactSemanticEqual(
    const RestoreArtifactRef& left,
    const RestoreArtifactRef& right) noexcept;

// Runtime provenance/debug output.  This deliberately is not part of the
// editable intent or render identity.  New SDK diagnostics belong here first;
// they are promoted to intent only when they become true SDK inputs.
struct RestoreDiagnostics {
    bool sceneActive = false;
    float sceneCoverage = 0.0f;
    float sceneStrength = 0.0f;
    bool polyWbActive = false;
    std::array<float, 33> polyCoef{};
    bool linearGainsActive = false;
    std::array<float, 3> linearGains{1.0f, 1.0f, 1.0f};
    bool chromaNrActive = false;
    float chromaNrStrength = 0.0f;
    float chromaNoiseP90 = 0.0f;
    float guideLumaNoiseP90 = 0.0f;
    float guideDarkFraction = 0.0f;
    // Restore SDK execution diagnostics are runtime provenance only. Keep the
    // existing backend alias for compatibility with the UI path while
    // preserving the complete typed SDK response for save/diagnostics.
    std::string mode;
    std::string repairRoute;
    std::string backendUsed;
    std::string deviceName;
    std::string error;
    std::string backend;
    double totalMs = 0.0;
};

// The component pair is immutable after it leaves the adapter. A non-success
// SDK status may still carry exact-source components for a fail-open preview,
// but only Success is eligible for cache Store or Session artifact metadata.
struct AutoOptimizeComponentsResult {
    bool requested = false;
    RestoreSdkRunStatus status = RestoreSdkRunStatus::Success;
    RestoreDiagnostics diagnostics{};
    std::shared_ptr<const DecodedImage> luminance;
    std::shared_ptr<const DecodedImage> color;
    bool degraded = false;

    bool HasComponents() const noexcept {
        return luminance != nullptr && color != nullptr;
    }
    bool Succeeded() const noexcept {
        return status == RestoreSdkRunStatus::Success && HasComponents();
    }
    bool ArtifactEligible() const noexcept {
        return requested && Succeeded() && !degraded;
    }
};

// Compatibility boundary for the pre-existing analyzer payload.  The old
// AutoOptimizePlan members remain source-compatible for this migration; new
// code should place legacy render inputs behind this named boundary.
struct LegacyAutoOptimizePlan {
    std::array<float, 2> shadowAb{0.0f, 0.0f};
    std::array<float, 2> midtoneAb{0.0f, 0.0f};
    std::array<float, 2> highlightAb{0.0f, 0.0f};
    float blackPoint = 0.0f;
    float whitePoint = 1.0f;
    float shadowStrength = 0.0f;
    float highlightStrength = 0.0f;
    bool whiteBalanceApplied = false;
    bool levelsApplied = false;
};

// Render identity is intentionally separate from EditSession history and
// persistence equality. sourceRevision is owned by the caller; the signature
// contains only user/render inputs and the selected engine, never diagnostics.
struct AutoOptimizeRenderKey {
    std::uint64_t sourceRevision = 0u;
    std::uint64_t renderSignature = 0u;

    bool operator==(const AutoOptimizeRenderKey& other) const noexcept {
        return sourceRevision == other.sourceRevision &&
            renderSignature == other.renderSignature;
    }
    bool operator!=(const AutoOptimizeRenderKey& other) const noexcept {
        return !(*this == other);
    }
};

struct AutoOptimizePlan {
    // CIE Lab colour-cast & levels compatibility fields
    std::array<float, 2> shadowAb{0.0f, 0.0f};
    std::array<float, 2> midtoneAb{0.0f, 0.0f};
    std::array<float, 2> highlightAb{0.0f, 0.0f};
    float blackPoint = 0.0f;   // relative Lab L, 0..1
    float whitePoint = 1.0f;   // relative Lab L, 0..1
    float shadowStrength = 0.0f;   // -35..35
    float highlightStrength = 0.0f; // -35..35
    float whiteBalanceConfidence = 0.0f;
    float levelsConfidence = 0.0f;
    bool whiteBalanceApplied = false;
    bool levelsApplied = false;

    // Restore v0.1.11 parity fields
    bool restoreEngineActive = false;
    std::string mode = "v72_passthrough";
    std::string colorBranch = "none";
    std::array<float, 256> toneLut{};
    std::vector<float> abLutsDa;  // 96 bins
    std::vector<float> abLutsDb;  // 96 bins
    float densityBoost = 0.0f;
    float densityStart = 28.0f;
    float densityZero = 58.0f;
    bool sceneActive = false;
    float sceneCoverage = 0.0f;
    float sceneStrength = 0.0f;
    std::array<float, 33> polyCoef{}; // 11x3 quadratic polynomial for RGB WB
    std::array<float, 3> linearGains{1.0f, 1.0f, 1.0f};
    bool polyWbActive = false;
    bool linearGainsActive = false;
    float wbMix = 0.0f;
    bool chromaNrActive = false;
    float chromaNrStrength = 0.0f;
    float chromaNoiseP90 = 0.0f;
    float guideLumaNoiseP90 = 0.0f;
    float guideDarkFraction = 0.0f;

    // Phase-2 compatibility boundary. These refs are populated by the
    // Restore-producing path; diagnostics are copied here only for old UI and
    // parity callers and are never used as render authority.
    RestoreArtifactRef restoreArtifact{};
    RestoreDiagnostics restoreDiagnostics{};
};

inline std::uint32_t QuantizeStrength(float value) noexcept {
    const float clamped = std::clamp(value, 0.0f, 1.0f);
    return static_cast<std::uint32_t>(std::lround(clamped * 10000.0f));
}

AutoOptimizeRenderKey BuildAutoOptimizeRenderKey(
    const AutoOptimizeState& state,
    std::uint64_t sourceRevision) noexcept;

bool BuildAutoOptimizePlan(
    const DecodedImage& source,
    AutoOptimizePlan& plan,
    const std::function<bool()>& shouldCancel = {});
AutoOptimizeComponentsResult BuildAutoOptimizeComponentsResult(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    const std::function<bool()>& shouldCancel = {},
    bool produceDisplayPixels = false,
    RestoreExecutionService* restoreService = nullptr);
std::shared_ptr<DecodedImage> ApplyAutoOptimizeSplit(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    float luminanceStrength,
    float colorStrength,
    const std::function<bool()>& shouldCancel = {},
    bool produceDisplayPixels = true,
    RestoreExecutionService* restoreService = nullptr,
    std::wstring* errorMessage = nullptr,
    AutoOptimizeComponentsResult* executionResult = nullptr);
std::shared_ptr<DecodedImage> ComposeAutoOptimizeComponents(
    const DecodedImage& original,
    const DecodedImage& luminanceOptimized,
    const DecodedImage& colorOptimized,
    float luminanceStrength,
    float colorStrength,
    bool produceDisplayPixels = true);
std::shared_ptr<DecodedImage> ApplyAutoOptimize(
    const DecodedImage& source,
    const AutoOptimizePlan& plan,
    float strength,
    const std::function<bool()>& shouldCancel = {},
    bool produceDisplayPixels = true,
    RestoreExecutionService* restoreService = nullptr,
    std::wstring* errorMessage = nullptr,
    AutoOptimizeComponentsResult* executionResult = nullptr);
std::shared_ptr<DecodedImage> BlendImages(
    const DecodedImage& original,
    const DecodedImage& optimized,
    float strength,
    bool produceDisplayPixels = true);

} // namespace fasticc
