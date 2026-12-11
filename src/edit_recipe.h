#pragma once

#include "auto_optimize.h"
#include "chroma_key.h"
#include "image_types.h"
#include "image_scale.h"
#include "annotation_raster_geometry.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace fasticc {

enum class EditOperationKind {
    AutoOptimize,
    Crop,
    Rotate90,
    FlipHorizontal,
    FlipVertical,
    Scale,
    ChromaKey,
    Invert,
    Redact
};

enum class ChromaKeyCombineMode {
    Add,
    Subtract
};

enum class RedactToolKind {
    Brush,
    Rectangle,
    Lasso
};

enum class RedactEffectKind {
    SolidRed,
    SolidGreen,
    SolidBlack,
    SolidWhite,
    Mosaic,
    Blur
};

struct RedactPoint {
    float u = 0.0f;
    float v = 0.0f;
};

using AnnotationEraseStroke = annotation_raster::EraseStroke<RedactPoint>;

struct EditOperation {
    EditOperationKind kind = EditOperationKind::AutoOptimize;

    // Auto optimize
    AutoOptimizePlan autoPlan{};
    float strength = 1.0f;
    float luminanceStrength = 1.0f;
    float colorStrength = 1.0f;

    // Crop, normalized to the image state immediately before this operation.
    float left = 0.0f;
    float top = 0.0f;
    float right = 1.0f;
    float bottom = 1.0f;
    // Free-angle crop rotation in degrees, clockwise around the crop centre.
    float cropRotationDegrees = 0.0f;

    // Scale is a raster-size operation.  Crop + Scale appends it immediately
    // after the crop so save/clipboard replay at full source resolution.
    double scaleFactor = 1.0;

    // Rotate90: +1 clockwise, -1 counter-clockwise.
    int quarterTurns = 1;

    // Chroma key
    ChromaKeySample chromaSample{};
    ChromaKeySelectionMode chromaMode = ChromaKeySelectionMode::Global;
    ChromaKeyCombineMode chromaCombineMode = ChromaKeyCombineMode::Add;
    int tolerance = 30;
    int edgeRadius = 2; // legacy fixed fallback; normal chroma recipes use adaptive 1-6px edges
    int connectivityStrictness = 50;
    float seedU = 0.5f;
    float seedV = 0.5f;

    // Redaction / privacy masking. Geometry is normalized to the image state
    // immediately before this operation so full-resolution save replay is lossless.
    RedactToolKind redactTool = RedactToolKind::Brush;
    RedactEffectKind redactEffect = RedactEffectKind::Mosaic;
    float redactBrushRadius = 0.025f; // fraction of the shorter image edge
    std::vector<RedactPoint> redactPoints;
    std::vector<AnnotationEraseStroke> redactErasures; // object-frame cutouts
};

struct EditRecipe {
    std::vector<EditOperation> operations;
    std::uint64_t revision = 0;

    bool Empty() const noexcept { return operations.empty(); }
    void Clear() {
        operations.clear();
        ++revision;
    }
    void Append(EditOperation operation) {
        if (!operations.empty()) {
            if (operation.kind == EditOperationKind::Rotate90 &&
                operations.back().kind == EditOperationKind::Rotate90) {
                int turns = (operations.back().quarterTurns + operation.quarterTurns) % 4;
                if (turns < 0) turns += 4;
                if (turns == 0) {
                    operations.pop_back();
                    ++revision;
                    return;
                }
                operations.back().quarterTurns = (turns == 3 ? -1 : turns);
                ++revision;
                return;
            }
            if (operation.kind == EditOperationKind::FlipHorizontal &&
                operations.back().kind == EditOperationKind::FlipHorizontal) {
                operations.pop_back();
                ++revision;
                return;
            }
            if (operation.kind == EditOperationKind::FlipVertical &&
                operations.back().kind == EditOperationKind::FlipVertical) {
                operations.pop_back();
                ++revision;
                return;
            }
            if (operation.kind == EditOperationKind::Invert &&
                operations.back().kind == EditOperationKind::Invert) {
                operations.pop_back();
                ++revision;
                return;
            }
        }
        operations.push_back(std::move(operation));
        ++revision;
    }
};


struct RecipeDimensions {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

RecipeDimensions ResolveEditRecipeDimensions(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    const EditRecipe& recipe) noexcept;

// The default preserves legacy Redact recipe pixels. The internal Annotation
// adapter explicitly selects fractional, single-pixel brush rasterization.
enum class RedactBrushRasterMode { LegacyRecipe, Annotation };

std::shared_ptr<DecodedImage> ApplyEditRecipe(
    const DecodedImage& source,
    const EditRecipe& recipe,
    const std::function<bool()>& shouldCancel = {},
    std::wstring* errorMessage = nullptr,
    RestoreExecutionService* restoreService = nullptr,
    AutoOptimizeComponentsResult* executionResult = nullptr,
    RedactBrushRasterMode brushRasterMode = RedactBrushRasterMode::LegacyRecipe);

}  // namespace fasticc
