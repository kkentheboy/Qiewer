#pragma once

#include "auto_optimize.h"
#include "edit_recipe.h"
#include "image_types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fasticc {

enum class EditTool {
    None,
    AutoOptimize,
    ColorAdjustment,
    CropTransform,
    Mask,
    Annotation
};

struct AutoOptimizeState {
    bool enabled = false;
    bool planValid = false;
    AutoOptimizePlan plan{};
    // Explicit semantic payloads introduced during the compatibility
    // migration. The scalar fields below remain the legacy UI view until all
    // callers have moved to intent/artifact refs.
    bool intentValid = false;
    AutoOptimizeIntent intent{};
    RestoreArtifactRef restoreArtifact{};
    RestoreDiagnostics restoreDiagnostics{};
    float strength = 0.80f;
    float luminanceStrength = 0.80f;
    float colorStrength = 0.80f;
};

inline constexpr float kGrainSizeMinimum = 0.0f;
inline constexpr float kGrainSizeMaximum = 100.0f;
inline constexpr float kGrainSizeDefault = 25.0f;
inline constexpr float kGrainSizePointsPerDoubling = 25.0f;

struct ColorAdjustmentState {
    float exposureEv = 0.0f;
    float contrast = 0.0f;
    float highlights = 0.0f;
    float shadows = 0.0f;
    float temperature = 0.0f;
    float tint = 0.0f;
    float vibrance = 0.0f;
    float saturation = 0.0f;
    float hslHueDegrees = 0.0f;
    float hslSaturation = 0.0f;
    float hslLightness = 0.0f;
    float texture = 0.0f;
    float clarity = 0.0f;
    float dehaze = 0.0f;
    float vignette = 0.0f;
    float grain = 0.0f;
    bool invert = false;
    // Particle-diameter index relative to the pre-size grain field. Range
    // [0,100]: 25 preserves the previous output; each 25-point step scales
    // particle diameter by two, giving [0.5x,8x] across the supported range.
    float grainSize = kGrainSizeDefault;

    bool IsIdentity() const noexcept;
    void Reset() noexcept;
};

struct MaskState {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    // 255 = fully retained; 0 = fully hidden. When chromaOperations is
    // present, this buffer is an additional/manual mask and is applied after
    // semantic Chroma replay; it is never a copy of the Chroma result alpha.
    // The shared buffer makes DocumentSession history cheap. Writers use
    // MutableAlpha(), which performs copy-on-write.
    std::shared_ptr<std::vector<std::uint8_t>> alpha;
    std::uint64_t revision = 0u;

    std::uint64_t contentId = 0u;

    // Chroma commits retain the semantic operations that produced the mask.
    // The renderer replays them at save/source resolution so the edge-colour
    // correction is not lost when a quick preview is promoted to Session.
    // The immutable input state preserves the crop/color/annotation space;
    // contiguous Chroma entries share the Add/Subtract restore baseline.
    std::vector<EditOperation> chromaOperations;

    bool IsIdentity() const noexcept;
    const std::vector<std::uint8_t>* Alpha() const noexcept;
    std::vector<std::uint8_t>& MutableAlpha(std::uint32_t newWidth, std::uint32_t newHeight);
    void AppendChromaOperation(EditOperation operation);
    void Reset() noexcept;
    std::uint64_t ContentId() const noexcept { return contentId; }
};

enum class CanvasResizeFitMode : std::uint8_t {
    Contain = 0,
    Cover = 1
};

struct CropTransformState {
    bool enabled = false;
    float left = 0.0f;
    float top = 0.0f;
    float right = 1.0f;
    float bottom = 1.0f;
    double scale = 1.0;
    float rotationDegrees = 0.0f;
    // Whole-image orientation is independent of the crop's fine correction.
    int quarterTurns = 0;
    bool flipHorizontal = false;
    bool flipVertical = false;
    // Canvas size transforms applied after Crop/Rotate/Flip in order:
    // Resize (Contain or Cover) -> Expand (additive margins + bg).
    bool resizeEnabled = false;
    std::uint32_t resizeWidthPx = 0u;
    std::uint32_t resizeHeightPx = 0u;
    CanvasResizeFitMode resizeFitMode = CanvasResizeFitMode::Contain;
    bool resizeBackgroundEnabled = false;
    std::uint32_t resizeBackgroundRgb = 0xffffffu;
    bool expandEnabled = false;
    std::uint32_t expandLeftPx = 0u;
    std::uint32_t expandTopPx = 0u;
    std::uint32_t expandRightPx = 0u;
    std::uint32_t expandBottomPx = 0u;
    bool expandBackgroundEnabled = false;
    std::uint32_t expandBackgroundRgb = 0xffffffu;
    // 0 keeps source / default 72 DPI; non-zero overrides output metadata DPI.
    std::uint32_t outputDpi = 0u;

    bool HasResize() const noexcept {
        return resizeEnabled && resizeWidthPx > 0u && resizeHeightPx > 0u;
    }
    bool HasExpand() const noexcept {
        return expandEnabled &&
            (expandLeftPx > 0u || expandTopPx > 0u || expandRightPx > 0u || expandBottomPx > 0u);
    }
    // Clear only the crop stage, never orientation, resize, expand or DPI.
    void ClearSelection() noexcept {
        enabled = false;
        left = top = 0.0f;
        right = bottom = 1.0f;
        rotationDegrees = 0.0f;
        scale = 1.0;
    }
    bool IsIdentity() const noexcept;
    void RotateQuarterTurn(bool clockwise) noexcept;
    void Reset() noexcept;
};

RecipeDimensions ResolveCropBaseDimensions(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    const CropTransformState& crop) noexcept;

RecipeDimensions ResolveCropResizeDimensions(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    const CropTransformState& crop) noexcept;

// Returns empty dimensions if an enabled resize or expansion exceeds the
// actual output resource budget. Untransformed source dimensions remain valid.
RecipeDimensions ResolveCropOutputDimensions(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    const CropTransformState& crop) noexcept;

// Value-only proposals: a rejected proposal never changes the DocumentSession.
std::optional<CropTransformState> ProjectCanvasCropDraft(
    RecipeDimensions source, const CropTransformState& committed,
    float left, float top, float right, float bottom,
    float rotationDegrees, double scale) noexcept;

std::optional<CropTransformState> ProjectCanvasResizeDraft(
    RecipeDimensions source, const CropTransformState& committed,
    std::uint32_t width, std::uint32_t height, CanvasResizeFitMode fit,
    bool backgroundEnabled, std::uint32_t backgroundRgb, std::uint32_t outputDpi) noexcept;

std::optional<CropTransformState> ProjectCanvasExpandDraft(
    RecipeDimensions source, const CropTransformState& committed,
    std::uint32_t left, std::uint32_t top, std::uint32_t right, std::uint32_t bottom,
    bool backgroundEnabled, std::uint32_t backgroundRgb) noexcept;

struct CanvasExpandMargins {
    std::uint32_t left = 0u;
    std::uint32_t top = 0u;
    std::uint32_t right = 0u;
    std::uint32_t bottom = 0u;
};

// Validate a floating-point UI value before converting it to an integer.
// Rejected inputs leave the previous output unchanged.
bool TryRoundCanvasInput(double value, std::uint32_t minimum, std::uint32_t maximum,
    std::uint32_t& pixels) noexcept;

// Convert a proposed final canvas size to centered margins. Odd extra pixels
// are assigned to right/bottom. On failure, the output structure is unchanged.
bool ResolveCenteredCanvasExpandMargins(
    RecipeDimensions base, RecipeDimensions target, CanvasExpandMargins& margins) noexcept;

// Convert a proposed final canvas edge to its two margins. Odd pixels go
// to the trailing edge; invalid proposals leave the caller's values alone.
bool ResolveCenteredCanvasMargins(std::uint32_t baseEdge, std::uint32_t totalEdge,
    std::uint32_t& leading, std::uint32_t& trailing) noexcept;

bool CanvasResizeNeedsFitChoice(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    std::uint32_t targetWidth,
    std::uint32_t targetHeight) noexcept;

bool CropStateEqual(const CropTransformState& a, const CropTransformState& b) noexcept;

struct AnnotationObject {
    std::uint64_t id = 0u;
    bool enabled = true;
    RedactToolKind tool = RedactToolKind::Brush;
    RedactEffectKind effect = RedactEffectKind::Mosaic;
    float brushRadius = 0.025f;
    std::vector<RedactPoint> points;
    std::vector<AnnotationEraseStroke> erasures;
};

struct AnnotationState {
    std::vector<AnnotationObject> objects;
    std::uint64_t nextId = 1u;
    std::uint64_t revision = 0u;

    bool Empty() const noexcept { return objects.empty(); }
    void Reset() noexcept;
    std::uint64_t Add(AnnotationObject object);
    bool Remove(std::uint64_t id);
};

// Solid matte applied after Mask replay (top-level state only). Disabled keeps
// transparency; enabled flattens the render over rgb (0xRRGGBB), so preview,
// export and history all share this single state.
struct MatteBackgroundState {
    bool enabled = false;
    std::uint32_t rgb = 0xffffffu;
};
bool MatteBackgroundEqual(const MatteBackgroundState& a, const MatteBackgroundState& b) noexcept;

// Raster edit payload retained during PR07 so render/save behavior remains
// unchanged while the session authority is generalized. PSD migration is PR08.
struct EditSessionState {
    // Immutable input of a committed Chroma group. It contains state, never a
    // writable Session or a rendered proxy, so full-quality replay retains the
    // exact color/annotation/crop space seen by the operation.
    std::shared_ptr<const EditSessionState> renderBaseState;
    bool convertToCmyk = false;
    bool convertToRgb = false;
    AutoOptimizeState autoOptimize{};
    ColorAdjustmentState color{};
    MaskState mask{};
    MatteBackgroundState matte{};
    CropTransformState crop{};
    AnnotationState annotation{};
};

// Resolve the logical input of the live render group, excluding its own crop.
// Earlier immutable groups are replayed in chronological order.
RecipeDimensions ResolveRenderGroupInputDimensions(
    RecipeDimensions original, const EditSessionState& state) noexcept;

// Unique writable action/history authority for the active document. PR07 evolves
// the existing EditSession in place rather than creating a second session state.
class DocumentSession {
private:
    struct HistoryEntry {
        EditSessionState state;
        std::wstring label;
        std::uint64_t revision = 0u;
        std::uint64_t historyNodeId = 0u;
    };

public:
    struct HistoryItem {
        std::wstring label;
        std::uint64_t revision = 0u;
        std::uint64_t historyNodeId = 0u;
    };

    struct HistorySnapshotEntry {
        EditSessionState state{};
        std::wstring label;
        std::uint64_t revision = 0u;
        std::uint64_t historyNodeId = 0u;
    };

    struct DocumentSessionSnapshot {
        bool valid = false;
        std::uint32_t sourceWidth = 0u;
        std::uint32_t sourceHeight = 0u;
        EditSessionState currentState{};
        EditSessionState savedState{};
        std::vector<HistorySnapshotEntry> undo;
        std::vector<HistorySnapshotEntry> redo;
        std::uint64_t revision = 0u;
        std::uint64_t savedRevision = 0u;
        std::wstring lastHistoryLabel;
        std::uint64_t currentHistoryNodeId = 0u;
        std::uint64_t nextHistoryNodeId = 1u;
        std::uint64_t stateVersion = 0u;

        bool IsValid() const noexcept {
            if (!valid || sourceWidth == 0u || sourceHeight == 0u ||
                undo.empty() || currentHistoryNodeId == 0u ||
                nextHistoryNodeId <= currentHistoryNodeId || stateVersion == 0u) {
                return false;
            }
            if (undo.back().historyNodeId != currentHistoryNodeId ||
                undo.back().revision != revision) {
                return false;
            }
            for (const HistorySnapshotEntry& entry : undo) {
                if (entry.historyNodeId == 0u || entry.historyNodeId >= nextHistoryNodeId) {
                    return false;
                }
            }
            for (const HistorySnapshotEntry& entry : redo) {
                if (entry.historyNodeId == 0u || entry.historyNodeId >= nextHistoryNodeId) {
                    return false;
                }
            }
            return true;
        }
    };

    // A value draft holds no writable Session reference. Its origin and
    // version are private so only this Session can issue a valid proposal.
    struct CanvasTransformDraft {
        CropTransformState crop{};
        RecipeDimensions InputDimensions() const noexcept { return input_; }
    private:
        friend class DocumentSession;
        const DocumentSession* owner_ = nullptr;
        std::weak_ptr<const std::uint8_t> epoch_;
        std::uint64_t version_ = 0u;
        RecipeDimensions input_{};
    };

    void Begin(std::uint32_t sourceWidth, std::uint32_t sourceHeight) {
        canvasDraftEpoch_ = std::make_shared<const std::uint8_t>(std::uint8_t{0});
        active_ = true;
        sourceWidth_ = sourceWidth;
        sourceHeight_ = sourceHeight;
        state_ = {};
        savedState_ = state_;
        undo_.clear();
        redo_.clear();
        revision_ = 0u;
        savedRevision_ = 0u;
        lastHistoryLabel_.clear();
        nextHistoryNodeId_ = 1u;
        currentHistoryNodeId_ = nextHistoryNodeId_++;
        stateVersion_ = 1u;
        undo_.push_back(HistoryEntry{state_, L"原始状态", revision_});
        undo_.back().historyNodeId = currentHistoryNodeId_;
    }
    void Reset() noexcept {
        canvasDraftEpoch_.reset();
        active_ = false;
        sourceWidth_ = sourceHeight_ = 0u;
        state_ = {};
        savedState_ = {};
        undo_.clear();
        redo_.clear();
        revision_ = savedRevision_ = 0u;
        lastHistoryLabel_.clear();
        currentHistoryNodeId_ = 0u;
        nextHistoryNodeId_ = 1u;
        stateVersion_ = 0u;
    }

    DocumentSessionSnapshot CaptureSnapshot() const {
        if (!active_ || undo_.empty() || sourceWidth_ == 0u || sourceHeight_ == 0u ||
            currentHistoryNodeId_ == 0u || nextHistoryNodeId_ <= currentHistoryNodeId_ ||
            stateVersion_ == 0u) {
            return {};
        }
        DocumentSessionSnapshot snapshot;
        snapshot.valid = true;
        snapshot.sourceWidth = sourceWidth_;
        snapshot.sourceHeight = sourceHeight_;
        snapshot.currentState = state_;
        snapshot.savedState = savedState_;
        snapshot.undo.reserve(undo_.size());
        for (const HistoryEntry& entry : undo_) {
            snapshot.undo.push_back(HistorySnapshotEntry{
                entry.state, entry.label, entry.revision, entry.historyNodeId});
        }
        snapshot.redo.reserve(redo_.size());
        for (const HistoryEntry& entry : redo_) {
            snapshot.redo.push_back(HistorySnapshotEntry{
                entry.state, entry.label, entry.revision, entry.historyNodeId});
        }
        snapshot.revision = revision_;
        snapshot.savedRevision = savedRevision_;
        snapshot.lastHistoryLabel = lastHistoryLabel_;
        snapshot.currentHistoryNodeId = currentHistoryNodeId_;
        snapshot.nextHistoryNodeId = nextHistoryNodeId_;
        snapshot.stateVersion = stateVersion_;
        return snapshot;
    }

    bool RestoreSnapshot(const DocumentSessionSnapshot& snapshot) {
        if (!snapshot.IsValid()) return false;
        if (active_ &&
            (sourceWidth_ != snapshot.sourceWidth || sourceHeight_ != snapshot.sourceHeight)) {
            return false;
        }
        std::vector<HistoryEntry> restoredUndo;
        restoredUndo.reserve(snapshot.undo.size());
        for (const HistorySnapshotEntry& entry : snapshot.undo) {
            restoredUndo.push_back(HistoryEntry{
                entry.state, entry.label, entry.revision, entry.historyNodeId});
        }
        std::vector<HistoryEntry> restoredRedo;
        restoredRedo.reserve(snapshot.redo.size());
        for (const HistorySnapshotEntry& entry : snapshot.redo) {
            restoredRedo.push_back(HistoryEntry{
                entry.state, entry.label, entry.revision, entry.historyNodeId});
        }
        // Restoring a persisted version must never revive an old UI draft.
        canvasDraftEpoch_ = std::make_shared<const std::uint8_t>(std::uint8_t{0});
        active_ = true;
        sourceWidth_ = snapshot.sourceWidth;
        sourceHeight_ = snapshot.sourceHeight;
        state_ = snapshot.currentState;
        savedState_ = snapshot.savedState;
        undo_ = std::move(restoredUndo);
        redo_ = std::move(restoredRedo);
        revision_ = snapshot.revision;
        savedRevision_ = snapshot.savedRevision;
        lastHistoryLabel_ = snapshot.lastHistoryLabel;
        currentHistoryNodeId_ = snapshot.currentHistoryNodeId;
        nextHistoryNodeId_ = snapshot.nextHistoryNodeId;
        stateVersion_ = snapshot.stateVersion;
        return true;
    }

    bool Active() const noexcept { return active_; }
    std::uint32_t SourceWidth() const noexcept { return sourceWidth_; }
    std::uint32_t SourceHeight() const noexcept { return sourceHeight_; }

    EditSessionState& MutableState() noexcept {
        ++stateVersion_;
        return state_;
    }
    EditSessionState& State() noexcept { return MutableState(); }
    const EditSessionState& State() const noexcept { return state_; }
    const EditSessionState& SavedState() const noexcept { return savedState_; }

    bool Checkpoint(const std::wstring& label = {});
    // Captures the settled crop, logical group input, version and live Session
    // identity. Discarding the value is cancellation, not a Session mutation.
    std::optional<CanvasTransformDraft> BeginCanvasTransformDraft() const;
    bool IsCanvasTransformDraftCurrent(const CanvasTransformDraft& draft) const noexcept;
    // Only this owner may publish its validated draft. A stale, invalid or
    // identical proposal does not mutate state, history or version.
    bool CommitCanvasTransformDraft(const CanvasTransformDraft& draft,
        const std::wstring& label);
    bool CanUndo() const noexcept;
    bool CanRedo() const noexcept;
    bool Undo();
    bool Redo();

    std::vector<HistoryItem> History() const;
    std::size_t CurrentHistoryIndex() const noexcept;
    bool JumpToHistory(std::size_t index);
    // Stable node identity is required by modal tools. Numeric history indexes
    // can be reused after a branch is rewritten, but node IDs never are.
    bool JumpToHistoryNode(std::uint64_t historyNodeId);

    void MarkSaved();
    void MarkSavedState(const EditSessionState& state, std::uint64_t revision);
    // Runtime Restore metadata is attached after a successful immutable
    // artifact Store. It must not create a user history entry, advance the
    // state version/revision, or change dirty state. Only canonical states
    // (raw source input: no renderBase/chroma replay) are eligible.
    bool AttachRestoreRuntimeMetadata(
        const RestoreArtifactRef& ref,
        const RestoreDiagnostics& diagnostics);
    bool ClearRestoreRuntimeMetadata() {
        if (!active_) return false;
        const auto clear = [](EditSessionState& state) {
            state.autoOptimize.restoreArtifact = {};
            state.autoOptimize.plan.restoreArtifact = {};
            state.autoOptimize.restoreDiagnostics = {};
            state.autoOptimize.plan.restoreDiagnostics = {};
        };
        // This is runtime cleanup for source replacement. It deliberately
        // clears only provenance fields across the existing current/saved and
        // history snapshots, without touching history, revision, or state
        // version counters. Keeping it inline avoids making the lightweight
        // workspace runtime test target link the render implementation.
        clear(state_);
        clear(savedState_);
        for (HistoryEntry& entry : undo_) clear(entry.state);
        for (HistoryEntry& entry : redo_) clear(entry.state);
        return true;
    }
    bool HasUnsavedChanges() const;
    std::uint64_t Revision() const noexcept { return revision_; }
    std::uint64_t SavedRevision() const noexcept { return savedRevision_; }
    const std::wstring& LastHistoryLabel() const noexcept { return lastHistoryLabel_; }
    std::uint64_t CurrentHistoryNodeId() const noexcept { return currentHistoryNodeId_; }
    std::uint64_t CurrentHistoryStateVersion() const noexcept { return stateVersion_; }
    std::uint64_t StateVersion() const noexcept { return stateVersion_; }

private:
    bool active_ = false;
    std::uint32_t sourceWidth_ = 0u;
    std::uint32_t sourceHeight_ = 0u;
    EditSessionState state_{};
    EditSessionState savedState_{};
    std::vector<HistoryEntry> undo_;
    std::vector<HistoryEntry> redo_;
    std::uint64_t revision_ = 0u;
    std::uint64_t savedRevision_ = 0u;
    std::wstring lastHistoryLabel_;
    std::uint64_t currentHistoryNodeId_ = 0u;
    std::uint64_t nextHistoryNodeId_ = 1u;
    std::uint64_t stateVersion_ = 0u;
    // Ephemeral identity only; not a second history or serialized generation.
    std::shared_ptr<const std::uint8_t> canvasDraftEpoch_;
};

// Temporary source-compatibility name only. This is the same type and same
// storage, not a second writable authority.
using EditSession = DocumentSession;

bool MaskStateEqual(const MaskState& a, const MaskState& b) noexcept;
bool HasSessionMasks(const EditSessionState& state) noexcept;
void ClearSessionMasks(EditSessionState& state);
bool CropStateEqual(const CropTransformState& a, const CropTransformState& b) noexcept;
// These are deliberately separate semantic seams.  History deduplication and
// saved-state/dirty comparison happen to share the same state payload today,
// but must not be coupled through an implementation-named general equality.
bool HistoryEquivalent(const EditSessionState& a, const EditSessionState& b) noexcept;
bool PersistentEquivalent(const EditSessionState& a, const EditSessionState& b) noexcept;
// Source compatibility for callers outside the current tree. New history and
// persistence code must use the explicit semantic comparator above.
bool EditSessionStateEqual(const EditSessionState& a, const EditSessionState& b) noexcept;

enum class UnsavedEditCategory : std::uint8_t {
    ConvertToCmyk,
    ConvertToRgb,
    Rotate,
    Flip,
    Crop,
    CanvasSize,
    AutoOptimize,
    ColorAdjustment,
    MaskOrMatte,
    Annotation
};

struct UnsavedEditSummaryItem {
    UnsavedEditCategory category = UnsavedEditCategory::ColorAdjustment;
    std::wstring singleSentence;
    std::wstring shortPhrase;
};

// Summarizes active unsaved edit categories between `current` and `saved`.
std::vector<UnsavedEditSummaryItem> SummarizeUnsavedEditCategories(
    const EditSessionState& current,
    const EditSessionState& saved);

// Formats the concise unsaved-edits prompt text (1 item, 2-3 items, or 4+ items).
std::wstring FormatUnsavedEditsSummary(
    const EditSessionState& current,
    const EditSessionState& saved);

struct EditSessionRenderOptions {
    bool produceDisplayPixels = false;
    bool applyCropTransform = true;
    bool applyAnnotations = true;

    // Immutable canonical components supplied by RestoreArtifactCache. The
    // renderer composes these before the remaining color/mask/annotation/crop
    // pipeline; it never owns or mutates cache storage.
    std::shared_ptr<const DecodedImage> restoreLuminance;
    std::shared_ptr<const DecodedImage> restoreColor;

    // Only transient, uncached canvas drafts may use a bounded output frame.
    // Logical dimensions and full-resolution replay remain unchanged.
    bool boundedCanvasDraftPreview = false;
};

struct EditSessionRenderResult {
    bool restoreRequested = false;
    RestoreSdkRunStatus restoreStatus = RestoreSdkRunStatus::Success;
    RestoreDiagnostics restoreDiagnostics{};
    bool restoreDegraded = false;
    bool restoreArtifactEligible = false;
    std::shared_ptr<const DecodedImage> restoreLuminance;
    std::shared_ptr<const DecodedImage> restoreColor;
};

std::shared_ptr<DecodedImage> RenderEditSession(
    const DecodedImage& original,
    const EditSessionState& state,
    const EditSessionRenderOptions& options = {},
    const std::function<bool()>& shouldCancel = {},
    std::wstring* errorMessage = nullptr,
    RestoreExecutionService* restoreService = nullptr,
    EditSessionRenderResult* renderResult = nullptr);

// Geometry-only seam used by presentation/inspection code.  Keeping the
// crop transform in EditSession avoids a second crop/rotation implementation in
// ViewerApp while allowing transient inspection to reuse an already-rendered
// edit result without rerunning color/Restore/mask work.
std::shared_ptr<DecodedImage> RenderCropTransformPreview(
    const DecodedImage& source,
    const CropTransformState& crop,
    const std::function<bool()>& shouldCancel = {},
    std::wstring* errorMessage = nullptr);

RedactPoint MapRenderedPointToOriginal(
    float renderedU,
    float renderedV,
    const CropTransformState& crop) noexcept;

RedactPoint MapOriginalPointToRendered(
    float originalU,
    float originalV,
    const CropTransformState& crop) noexcept;

} // namespace fasticc
