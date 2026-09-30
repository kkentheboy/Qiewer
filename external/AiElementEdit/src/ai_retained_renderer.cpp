#include "ai_element_document.h"
#include "ai_retained_scene.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace qiewer::aiedit::detail {
namespace {

bool Cancelled(const std::atomic<std::uint64_t>* generation, std::uint64_t expected) noexcept {
    return generation && generation->load(std::memory_order_acquire) != expected;
}

AiRectF ViewportPageBounds(const AiRectF& workspaceBounds,
    std::uint32_t pagePixelWidth, std::uint32_t pagePixelHeight,
    std::uint32_t viewX, std::uint32_t viewY, std::uint32_t viewWidth, std::uint32_t viewHeight) noexcept {
    if (!workspaceBounds.Valid() || pagePixelWidth == 0u || pagePixelHeight == 0u ||
        viewWidth == 0u || viewHeight == 0u) return {};
    const double width = static_cast<double>(workspaceBounds.right - workspaceBounds.left);
    const double height = static_cast<double>(workspaceBounds.top - workspaceBounds.bottom);
    const double x0 = static_cast<double>(viewX) / pagePixelWidth;
    const double x1 = static_cast<double>(viewX + viewWidth) / pagePixelWidth;
    const double y0 = static_cast<double>(viewY) / pagePixelHeight;
    const double y1 = static_cast<double>(viewY + viewHeight) / pagePixelHeight;
    const float pixelMarginX = static_cast<float>(width / pagePixelWidth * 2.0);
    const float pixelMarginY = static_cast<float>(height / pagePixelHeight * 2.0);
    return AiRectF{
        static_cast<float>(workspaceBounds.left + width * x0) - pixelMarginX,
        static_cast<float>(workspaceBounds.top - height * y1) - pixelMarginY,
        static_cast<float>(workspaceBounds.left + width * x1) + pixelMarginX,
        static_cast<float>(workspaceBounds.top - height * y0) + pixelMarginY};
}

bool MakeTransparentBitmap(std::uint32_t width, std::uint32_t height, AiBitmap& out) {
    out = {};
    if (width == 0u || height == 0u || width > 24000u || height > 24000u) return false;
    const std::uint64_t bytes = static_cast<std::uint64_t>(width) * height * 4ull;
    if (bytes > 1024ull * 1024ull * 1024ull || bytes > std::numeric_limits<std::size_t>::max()) return false;
    try {
        out.width = width;
        out.height = height;
        out.bgra.assign(static_cast<std::size_t>(bytes), std::uint8_t{0});
        return true;
    } catch (...) {
        out = {};
        return false;
    }
}

} // namespace

void AiElementDocument::EnsureRetainedScene() const noexcept {
    if (retainedScene_) return;
    EnsureNeutralShadow();
    if (neutralDocument_.pages.empty() || snapshot_.pages.empty()) return;
    try {
        retainedScene_ = AiRetainedScene::Build(neutralDocument_, snapshot_);
    } catch (...) {
        retainedScene_.reset();
    }
}

bool AiElementDocument::RenderViewport(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
    std::uint32_t pagePixelWidth, std::uint32_t pagePixelHeight,
    std::uint32_t viewX, std::uint32_t viewY, std::uint32_t viewWidth, std::uint32_t viewHeight,
    AiBitmap& out, std::wstring& error, const std::atomic<std::uint64_t>* cancelGeneration,
    std::uint64_t expectedGeneration) {
    error.clear();
    EnsureRetainedScene();
    if (!retainedScene_ || !retainedScene_->HasPage(pageIndex) || !api_ || !api_->HasObjectActivation() ||
        retainedScene_->PageHasAdjustments(pageIndex)) {
        return RenderViewportPdfiumLegacy(pageIndex, workspaceBounds, pagePixelWidth, pagePixelHeight,
            viewX, viewY, viewWidth, viewHeight, out, error, cancelGeneration, expectedGeneration);
    }

    const AiRectF viewport = ViewportPageBounds(workspaceBounds, pagePixelWidth, pagePixelHeight,
        viewX, viewY, viewWidth, viewHeight);
    if (!viewport.Valid()) {
        return RenderViewportPdfiumLegacy(pageIndex, workspaceBounds, pagePixelWidth, pagePixelHeight,
            viewX, viewY, viewWidth, viewHeight, out, error, cancelGeneration, expectedGeneration);
    }

    auto ids = retainedScene_->QueryVisible(pageIndex, viewport);
    const std::size_t total = retainedScene_->RenderableObjectCount(pageIndex);
    // Small pages or views covering almost the whole retained display list are
    // cheaper and simpler through the existing single PDFium page submission.
    if (total <= 32u || ids.size() * 5u >= total * 4u) {
        return RenderViewportPdfiumLegacy(pageIndex, workspaceBounds, pagePixelWidth, pagePixelHeight,
            viewX, viewY, viewWidth, viewHeight, out, error, cancelGeneration, expectedGeneration);
    }

    if (ids.empty()) {
        if (Cancelled(cancelGeneration, expectedGeneration)) return false;
        if (MakeTransparentBitmap(viewWidth, viewHeight, out)) return true;
        error = L"AI retained viewport buffer allocation failed";
        return false;
    }

    if (RenderIsolatedRegion(pageIndex, ids, workspaceBounds, pagePixelWidth, pagePixelHeight,
        viewX, viewY, viewWidth, viewHeight, out, error, cancelGeneration, expectedGeneration)) {
        retainedScene_->ClearDirty(pageIndex);
        return true;
    }
    if (Cancelled(cancelGeneration, expectedGeneration)) return false;

    // Retained submission is an optimization, never a semantic fork. If the
    // current PDFium cannot isolate this exact object set, use the proven path.
    error.clear();
    return RenderViewportPdfiumLegacy(pageIndex, workspaceBounds, pagePixelWidth, pagePixelHeight,
        viewX, viewY, viewWidth, viewHeight, out, error, cancelGeneration, expectedGeneration);
}

bool AiElementDocument::SetVisibility(std::uint32_t pageIndex, std::uint64_t id, bool visible) {
    const bool changed = SetVisibilityPdfiumLegacy(pageIndex, id, visible);
    if (!changed) return false;
    EnsureRetainedScene();
    if (retainedScene_) retainedScene_->SetVisibility(pageIndex, id, visible);
    return true;
}

bool AiElementDocument::SetAdjustment(std::uint32_t pageIndex, std::uint64_t id,
    const AiElementAdjustment& adjustment) {
    const bool changed = SetAdjustmentPdfiumLegacy(pageIndex, id, adjustment);
    if (!changed) return false;
    EnsureRetainedScene();
    if (retainedScene_) retainedScene_->SetAdjustment(pageIndex, id, !adjustment.IsIdentity());
    return true;
}

bool AiElementDocument::SetFillColor(std::uint32_t pageIndex, std::uint64_t id, const AiColorRgba8& color) {
    const bool changed = SetFillColorPdfiumLegacy(pageIndex, id, color);
    if (!changed) return false;
    EnsureRetainedScene();
    if (retainedScene_) retainedScene_->MarkObjectDirty(pageIndex, id);
    return true;
}

bool AiElementDocument::SetFillColors(std::uint32_t pageIndex,
    const std::vector<std::pair<std::uint64_t, AiColorRgba8>>& colors) {
    const bool changed = SetFillColorsPdfiumLegacy(pageIndex, colors);
    if (!changed) return false;
    EnsureRetainedScene();
    if (retainedScene_) {
        std::vector<std::uint64_t> ids;
        ids.reserve(colors.size());
        for (const auto& item : colors) ids.push_back(item.first);
        retainedScene_->MarkObjectsDirty(pageIndex, ids);
    }
    return true;
}

bool AiElementDocument::TransformElements(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids,
    double a, double b, double c, double d, double e, double f) {
    const bool changed = TransformElementsPdfiumLegacy(pageIndex, ids, a, b, c, d, e, f);
    if (!changed) return false;
    EnsureRetainedScene();
    if (retainedScene_) {
        retainedScene_->MarkObjectsDirty(pageIndex, ids);
        if (pageIndex < snapshot_.pages.size()) retainedScene_->SyncPage(snapshot_.pages[pageIndex]);
    }
    return true;
}

std::uint64_t AiElementDocument::HitTest(std::uint32_t pageIndex, float pageX, float pageY) const {
    EnsureRetainedScene();
    if (!retainedScene_ || !retainedScene_->HasPage(pageIndex))
        return HitTestPdfiumLegacy(pageIndex, pageX, pageY);
    return retainedScene_->HitTest(pageIndex, pageX, pageY);
}

} // namespace qiewer::aiedit::detail
