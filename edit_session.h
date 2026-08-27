#pragma once

#include "auto_optimize.h"
#include "edit_recipe.h"
#include "image_types.h"

#include <cstdint>
#include <functional>
#include <memory>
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
    float strength = 0.80f;
    float luminanceStrength = 0.80f;
    float colorStrength = 0.80f;
};

struct ColorAdjustmentState {
    float exposureEv = 0.0f;       // -5 .. +5 EV
    float contrast = 0.0f;         // -100 .. +100
    float highlights = 0.0f;       // -100 .. +100
    float shadows = 0.0f;          // -100 .. +100
    float temperature = 0.0f;      // -100 .. +100
    float tint = 0.0f;             // -100 .. +100
    float saturation = 0.0f;       // -100 .. +100
    float hslHueDegrees = 0.0f;    // -180 .. +180
    float hslSaturation = 0.0f;    // -100 .. +100
    float hslLightness = 0.0f;     // -100 .. +100
    bool invert = false;

    bool IsIdentity() const noexcept;
    void Reset() noexcept;
};

struct MaskState {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    // 255 = fully retained; 0 = fully hidden. The shared buffer makes EditSession
    // history cheap. Writers use MutableAlpha(), which performs copy-on-write.
    std::shared_ptr<std::vector<std::uint8_t>> alpha;
    std::uint64_t revision = 0u;

    bool IsIdentity() const noexcept;
    const std::vector<std::uint8_t>* Alpha() const noexcept;
    std::vector<std::uint8_t>& MutableAlpha(std::uint32_t newWidth, std::uint32_t newHeight);
    void Reset() noexcept;
};

struct CropTransformState {
    bool enabled = false;
    float left = 0.0f;
    float top = 0.0f;
    float right = 1.0f;
    float bottom = 1.0f;
    double scale = 1.0;
    float rotationDegrees = 0.0f;

    bool IsIdentity() const noexcept;
    void Reset() noexcept;
};

struct AnnotationObject {
    std::uint64_t id = 0u;
    bool enabled = true;
    RedactToolKind tool = RedactToolKind::Brush;
    RedactEffectKind effect = RedactEffectKind::Mosaic;
    float brushRadius = 0.025f;
    std::vector<RedactPoint> points; // immutable/original-image normalized coordinates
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

struct EditSessionState {
    AutoOptimizeState autoOptimize{};
    ColorAdjustmentState color{};
    MaskState mask{};
    CropTransformState crop{};
    AnnotationState annotation{};
};

class EditSession {
public:
    struct HistoryItem {
        std::wstring label;
        std::uint64_t revision = 0u;
    };

    void Begin(std::uint32_t sourceWidth, std::uint32_t sourceHeight);
    void Reset() noexcept;

    bool Active() const noexcept { return active_; }
    std::uint32_t SourceWidth() const noexcept { return sourceWidth_; }
    std::uint32_t SourceHeight() const noexcept { return sourceHeight_; }

    EditSessionState& State() noexcept { return state_; }
    const EditSessionState& State() const noexcept { return state_; }

    // Checkpoint stores the complete state, not rendered pixels. It is intended to
    // be called at the end of a scrub/gesture or after an atomic parameter change.
    bool Checkpoint(const std::wstring& label = {});
    bool CanUndo() const noexcept;
    bool CanRedo() const noexcept;
    bool Undo();
    bool Redo();

    // A read-only linear projection of the same stacks used by Undo/Redo.  Entries
    // after CurrentHistoryIndex() are the redo branch, in chronological order.
    std::vector<HistoryItem> History() const;
    std::size_t CurrentHistoryIndex() const noexcept;
    bool JumpToHistory(std::size_t index);

    void MarkSaved();
    void MarkSavedState(const EditSessionState& state, std::uint64_t revision);
    bool HasUnsavedChanges() const;
    std::uint64_t Revision() const noexcept { return revision_; }
    std::uint64_t SavedRevision() const noexcept { return savedRevision_; }
    const std::wstring& LastHistoryLabel() const noexcept { return lastHistoryLabel_; }

private:
    struct HistoryEntry {
        EditSessionState state;
        std::wstring label;
        std::uint64_t revision = 0u;
    };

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
};

bool EditSessionStateEqual(const EditSessionState& a, const EditSessionState& b) noexcept;

struct EditSessionRenderOptions {
    bool produceDisplayPixels = false;
    bool applyCropTransform = true;
    bool applyAnnotations = true;
};

std::shared_ptr<DecodedImage> RenderEditSession(
    const DecodedImage& original,
    const EditSessionState& state,
    const EditSessionRenderOptions& options = {},
    const std::function<bool()>& shouldCancel = {},
    std::wstring* errorMessage = nullptr);

// Converts a point on the current transformed/cropped rendered image back to
// normalized original-image coordinates. Scale does not affect normalized
// coordinates; crop and rotation are inverted explicitly.
RedactPoint MapRenderedPointToOriginal(
    float renderedU,
    float renderedV,
    const CropTransformState& crop) noexcept;

// Forward mapping counterpart used for editable overlays/handles.
RedactPoint MapOriginalPointToRendered(
    float originalU,
    float originalV,
    const CropTransformState& crop) noexcept;

} // namespace fasticc
