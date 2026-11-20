#pragma once

#include "ai_document_source.h"
#include "ai_element_model.h"
#include "ai_neutral_model.h"
#include "ai_pdfium_runtime.h"

#include "../../../src/file_identity.h"
#include "../../../src/qiewer_document.h"

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace qiewer::aiedit::detail {

class AiRetainedScene;

// The UI owns the authorization decision for an export target.  A target
// without an expected identity is a new-file publication; a target with an
// expected identity is an explicit, identity-bound replacement.  The worker
// carries this value to the document but never creates a fresh authorization
// from a mutable pathname.
struct AiExportTarget {
    std::wstring destination;
    fasticc::FileIdentityRecord expectedIdentity{};
    bool allowReplace = false;
};

struct AiExportFileResult {
    bool committed = false;
    unsigned long errorCode = 0ul;
    std::wstring committedPath;
    std::wstring retainedStagePath;
    bool retainedStageIdentityUnknown = false;
    std::wstring recoveryPath;
    std::wstring warning;
    fasticc::FileIdentityRecord committedIdentity{};
};

class AiElementDocument final {
public:
    ~AiElementDocument();
    AiElementDocument(const AiElementDocument&) = delete;
    AiElementDocument& operator=(const AiElementDocument&) = delete;

    static std::unique_ptr<AiElementDocument> Open(
        const std::wstring& path, std::wstring& error, bool enumerateElements = false);

    const AiDocumentSnapshot& Snapshot() const noexcept {
        PdfiumExecutionGuard execution;
        EnsureNeutralShadow();
        return snapshot_;
    }
    const AiNeutralDocument& NeutralDocument() const noexcept {
        PdfiumExecutionGuard execution;
        EnsureNeutralShadow();
        return neutralDocument_;
    }
    const std::vector<fasticc::QiewerDocument>& NeutralQiewerDocuments() const noexcept {
        PdfiumExecutionGuard execution;
        EnsureNeutralShadow();
        return neutralQiewerDocuments_;
    }

    bool RenderPreview(std::uint32_t pageIndex, std::uint32_t maximumEdge, AiBitmap& out, std::wstring& error);
    bool RenderViewport(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
        std::uint32_t pagePixelWidth, std::uint32_t pagePixelHeight,
        std::uint32_t viewX, std::uint32_t viewY, std::uint32_t viewWidth, std::uint32_t viewHeight,
        AiBitmap& out, std::wstring& error, const std::atomic<std::uint64_t>* cancelGeneration = nullptr,
        std::uint64_t expectedGeneration = 0);
    bool RenderArtboardForExport(std::uint32_t pageIndex, const AiRectF& artboardBounds,
        std::uint32_t pixelWidth, std::uint32_t pixelHeight, bool transparent,
        AiBitmap& out, std::wstring& error, const std::function<bool()>& shouldCancel = {});
    bool RenderSelection(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids,
        std::uint32_t dpi, bool transparent, AiBitmap& out, AiRectF* selectionBounds, std::wstring& error);
    bool SaveSelectionPng(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids,
        std::uint32_t dpi, const AiExportTarget& target, AiExportFileResult* result,
        std::wstring& error, const std::atomic<std::uint64_t>* cancelGeneration = nullptr,
        std::uint64_t expectedGeneration = 0);
    bool SaveSelectionPng(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids,
        std::uint32_t dpi, const std::wstring& outputPath, std::wstring& error);

    bool SetVisibility(std::uint32_t pageIndex, std::uint64_t id, bool visible);
    bool SetAdjustment(std::uint32_t pageIndex, std::uint64_t id, const AiElementAdjustment& adjustment);
    bool SetFillColor(std::uint32_t pageIndex, std::uint64_t id, const AiColorRgba8& color);
    bool SetFillColors(std::uint32_t pageIndex, const std::vector<std::pair<std::uint64_t, AiColorRgba8>>& colors);
    bool TransformElements(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids,
        double a, double b, double c, double d, double e, double f);
    std::uint64_t HitTest(std::uint32_t pageIndex, float pageX, float pageY) const;

private:
    bool RenderViewportPdfiumLegacy(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
        std::uint32_t pagePixelWidth, std::uint32_t pagePixelHeight,
        std::uint32_t viewX, std::uint32_t viewY, std::uint32_t viewWidth, std::uint32_t viewHeight,
        AiBitmap& out, std::wstring& error, const std::atomic<std::uint64_t>* cancelGeneration = nullptr,
        std::uint64_t expectedGeneration = 0);
    bool SetVisibilityPdfiumLegacy(std::uint32_t pageIndex, std::uint64_t id, bool visible);
    bool SetAdjustmentPdfiumLegacy(std::uint32_t pageIndex, std::uint64_t id, const AiElementAdjustment& adjustment);
    bool SetFillColorPdfiumLegacy(std::uint32_t pageIndex, std::uint64_t id, const AiColorRgba8& color);
    bool SetFillColorsPdfiumLegacy(std::uint32_t pageIndex,
        const std::vector<std::pair<std::uint64_t, AiColorRgba8>>& colors);
    bool TransformElementsPdfiumLegacy(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids,
        double a, double b, double c, double d, double e, double f);
    std::uint64_t HitTestPdfiumLegacy(std::uint32_t pageIndex, float pageX, float pageY) const;

    struct AffineMatrix {
        double a = 1.0;
        double b = 0.0;
        double c = 0.0;
        double d = 1.0;
        double e = 0.0;
        double f = 0.0;
    };
    struct ElementRecord {
        AiElementSnapshot state;
        FPDF_PAGEOBJECT object = nullptr;
        // Maps this object's containing coordinate system into PDF page space.
        // For top-level objects this is identity; for objects nested in Forms it
        // accumulates every ancestor Form matrix. state.bounds is always page-space.
        AffineMatrix containerToPage{};
        std::vector<std::uint64_t> children;
    };
    struct PageRecord {
        FPDF_PAGE page = nullptr;
        std::vector<ElementRecord> elements;
        std::unordered_map<std::uint64_t, std::size_t> byId;
    };

    AiElementDocument() = default;
    bool ParsePages(std::wstring& error);
    bool EnumerateElements(std::wstring& error);
    bool HasPageObjects() const;
    void ClosePdfDocument() noexcept;
    void ParseObject(PageRecord& page, FPDF_PAGEOBJECT object, std::uint64_t parentId,
        std::uint32_t depth, std::uint64_t& nextId, std::uint64_t& paintOrder,
        const AffineMatrix& containerToPage, ULONGLONG deadline, bool& truncated);
    static AffineMatrix Compose(const AffineMatrix& outer, const AffineMatrix& inner);
    static bool Invert(const AffineMatrix& matrix, AffineMatrix& inverse);
    static AiRectF TransformRect(const AiRectF& rect, const AffineMatrix& matrix);
    ElementRecord* Find(std::uint32_t pageIndex, std::uint64_t id);
    const ElementRecord* Find(std::uint32_t pageIndex, std::uint64_t id) const;
    bool IsEffectivelyVisible(std::uint32_t pageIndex, const ElementRecord& element) const;
    bool RenderConfigured(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
        std::uint32_t pixelWidth, std::uint32_t pixelHeight,
        bool transparent, AiBitmap& out, std::wstring& error);
    bool RenderConfiguredRegion(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
        std::uint32_t pagePixelWidth,
        std::uint32_t pagePixelHeight, std::uint32_t viewX, std::uint32_t viewY,
        std::uint32_t viewWidth, std::uint32_t viewHeight, bool transparent, AiBitmap& out,
        std::wstring& error, const std::atomic<std::uint64_t>* cancelGeneration,
        std::uint64_t expectedGeneration,
        const std::function<bool()>& shouldCancel = {});
    void ApplyBaseVisibility(PageRecord& page);
    void SetAllActive(PageRecord& page, bool active);
    void ActivateSubtree(PageRecord& page, std::uint64_t id);
    void ActivateAncestors(PageRecord& page, std::uint64_t id);
    void RestoreBaseVisibility(PageRecord& page);
    std::vector<std::uint64_t> NormalizeSelection(std::uint32_t pageIndex,
        const std::vector<std::uint64_t>& ids) const;
    AiRectF UnionBounds(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids) const;
    bool RenderIsolatedFullPage(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids,
        const AiRectF& workspaceBounds,
        std::uint32_t pixelWidth, std::uint32_t pixelHeight, AiBitmap& out, std::wstring& error);
    bool RenderIsolatedRegion(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids,
        const AiRectF& workspaceBounds,
        std::uint32_t pagePixelWidth, std::uint32_t pagePixelHeight, std::uint32_t viewX,
        std::uint32_t viewY, std::uint32_t viewWidth, std::uint32_t viewHeight, AiBitmap& out,
        std::wstring& error, const std::atomic<std::uint64_t>* cancelGeneration,
        std::uint64_t expectedGeneration);
    bool RenderAdjustedPreview(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
        std::uint32_t pixelWidth, std::uint32_t pixelHeight,
        AiBitmap& out, std::wstring& error);
    bool RenderAdjustedRegion(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
        std::uint32_t pagePixelWidth,
        std::uint32_t pagePixelHeight, std::uint32_t viewX, std::uint32_t viewY,
        std::uint32_t viewWidth, std::uint32_t viewHeight, AiBitmap& out, std::wstring& error,
        const std::atomic<std::uint64_t>* cancelGeneration, std::uint64_t expectedGeneration);
    static void ApplyAdjustment(AiBitmap& bitmap, const AiElementAdjustment& adjustment);
    static void CompositeOver(AiBitmap& dst, const AiBitmap& src);
    static bool CropToBounds(const AiBitmap& full, float pageWidth, float pageHeight, const AiRectF& bounds,
        AiBitmap& cropped);
    bool SavePng(const AiBitmap& bitmap, const AiExportTarget& target,
        AiExportFileResult* result, std::wstring& error,
        const std::atomic<std::uint64_t>* cancelGeneration = nullptr,
        std::uint64_t expectedGeneration = 0);
    AiRectF VisibleWorkspaceBounds(std::uint32_t pageIndex) const;
    void EnsureNeutralShadow() const noexcept;
    void EnsureRetainedScene() const noexcept;

    AiDocumentSource source_{};
    AiRectF initialArtworkBounds_{};
    std::vector<std::uint8_t> pdfBytes_;
    std::shared_ptr<PdfiumApi> api_;
    FPDF_DOCUMENT document_ = nullptr;
    AiDocumentSnapshot snapshot_{};
    std::vector<PageRecord> pages_;
    mutable bool neutralShadowBuilt_ = false;
    mutable AiNeutralDocument neutralDocument_{};
    mutable std::vector<fasticc::QiewerDocument> neutralQiewerDocuments_;
    mutable std::shared_ptr<AiRetainedScene> retainedScene_;
};

} // namespace qiewer::aiedit::detail

// Keep the old PDFium implementation in ai_element_document.cpp as the exact
// semantic fallback. Only that translation unit receives this source-local
// definition; all other callers bind to the PR10 retained wrappers above.
#ifdef QIEWER_AI_ELEMENT_DOCUMENT_LEGACY_IMPL
#define RenderViewport RenderViewportPdfiumLegacy
#define SetVisibility SetVisibilityPdfiumLegacy
#define SetAdjustment SetAdjustmentPdfiumLegacy
#define SetFillColor SetFillColorPdfiumLegacy
#define SetFillColors SetFillColorsPdfiumLegacy
#define TransformElements TransformElementsPdfiumLegacy
#define HitTest HitTestPdfiumLegacy
#endif
