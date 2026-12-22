#include "../../src/input_route_policy.h"

#include <cstdio>
#include <string>

namespace {

int g_failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
            ++g_failures; \
        } \
    } while (false)

constexpr unsigned int kVkEscape = 0x1B;
constexpr unsigned int kVkReturn = 0x0D;
constexpr unsigned int kVkDelete = 0x2E;
constexpr unsigned int VK_F11 = 0x7A;

void TestGlobalProtectionAndTextFocus() {
    fasticc::KeyRouteContext ctx;
    ctx.compareTransferLeaseActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 'A', false) == fasticc::KeyRouteOwner::Ignore);
    CHECK(fasticc::ResolveKeyRoute(ctx, kVkEscape, false) == fasticc::KeyRouteOwner::Ignore);

    ctx.compareTransferLeaseActive = false;
    ctx.isTextEntryFocused = true;
    ctx.editImeComposing = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, kVkEscape, false) == fasticc::KeyRouteOwner::Ignore);
    CHECK(fasticc::ResolveKeyRoute(ctx, 'F', false) == fasticc::KeyRouteOwner::TextEntry);

    ctx.editImeComposing = false;
    ctx.isThumbnailSearchEditFocused = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, kVkEscape, false) == fasticc::KeyRouteOwner::ThumbnailBrowser);

    ctx.isThumbnailSearchEditFocused = false;
    CHECK(fasticc::ResolveKeyRoute(ctx, kVkEscape, false) == fasticc::KeyRouteOwner::TextEntry);
}

void TestTransientInteractionPrecedence() {
    fasticc::KeyRouteContext ctx;
    ctx.normalActive = true;
    ctx.ocrBoxSelectionActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, kVkEscape, false) == fasticc::KeyRouteOwner::OcrBoxSelection);
    CHECK(fasticc::ResolveKeyRoute(ctx, 'A', false) == fasticc::KeyRouteOwner::OcrBoxSelection);

    ctx.ocrBoxSelectionActive = false;
    ctx.colorSamplerActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, '0', false) == fasticc::KeyRouteOwner::ColorSampler);
    CHECK(fasticc::ResolveKeyRoute(ctx, kVkEscape, false) == fasticc::KeyRouteOwner::ColorSampler);

    ctx.colorSamplerActive = false;
    ctx.ocrSplitWorkspaceActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 'F', false) == fasticc::KeyRouteOwner::OcrWorkspace);
    CHECK(fasticc::ResolveKeyRoute(ctx, VK_F11, false) == fasticc::KeyRouteOwner::OcrWorkspace);
}

void TestMajorModePrecedence() {
    fasticc::KeyRouteContext ctx;
    ctx.normalActive = true;

    // PDF 模式
    ctx.pdfActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 'F', true) == fasticc::KeyRouteOwner::Pdf);
    CHECK(fasticc::ResolveKeyRoute(ctx, 0x25, false) == fasticc::KeyRouteOwner::Pdf); // VK_LEFT
    ctx.pdfActive = false;

    // Thumbnail wall owns input above Compare / Advanced presentation.
    ctx.thumbnailBrowserVisible = true;
    ctx.compareActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 'F', false) == fasticc::KeyRouteOwner::ThumbnailBrowser);
    ctx.compareActive = false;
    ctx.advanced2DActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 0x25, false) == fasticc::KeyRouteOwner::ThumbnailBrowser);
    ctx.advanced2DActive = false;
    ctx.thumbnailBrowserVisible = false;

    // OCR box selection is modal for every key, not only Escape.
    ctx.ocrBoxSelectionActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 'O', true) == fasticc::KeyRouteOwner::OcrBoxSelection);
    CHECK(fasticc::ResolveKeyRoute(ctx, 0x2E, false) == fasticc::KeyRouteOwner::OcrBoxSelection); // VK_DELETE
    ctx.ocrBoxSelectionActive = false;

    // Edit 模式
    ctx.editWorkspaceActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 'C', false) == fasticc::KeyRouteOwner::EditWorkspace);
    CHECK(fasticc::ResolveKeyRoute(ctx, 'Z', true) == fasticc::KeyRouteOwner::EditWorkspace);
    ctx.editWorkspaceActive = false;

    // Compare 模式
    ctx.compareActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 'D', false) == fasticc::KeyRouteOwner::CompareMode);
    CHECK(fasticc::ResolveKeyRoute(ctx, 'V', true) == fasticc::KeyRouteOwner::CompareMode);

    // CompressionCompare must win even if a broader visual-compare predicate is also true.
    ctx.compressionCompareActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 'O', true) == fasticc::KeyRouteOwner::CompressionCompareMode);
    ctx.compressionCompareActive = false;
    ctx.compareActive = false;

    // Sequence 模式
    ctx.sequenceActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 0x20, false) == fasticc::KeyRouteOwner::SequenceMode); // VK_SPACE
    ctx.sequenceActive = false;

    // CompressionCompare 模式
    ctx.compressionCompareActive = true;
    ctx.normalActive = false;
    CHECK(fasticc::ResolveKeyRoute(ctx, 'O', true) == fasticc::KeyRouteOwner::CompressionCompareMode);
    CHECK(fasticc::ResolveKeyRoute(ctx, 'F', false) == fasticc::KeyRouteOwner::CompressionCompareMode);
    ctx.compressionCompareActive = false;

    // 未建模的非 Normal 模式不能逃逸为 NormalMode
    ctx.normalActive = false;
    CHECK(fasticc::ResolveKeyRoute(ctx, 'F', false) == fasticc::KeyRouteOwner::Ignore);
    ctx.normalActive = true;

    // Normal 模式
    CHECK(fasticc::ResolveKeyRoute(ctx, 'F', false) == fasticc::KeyRouteOwner::NormalMode);
    CHECK(fasticc::ResolveKeyRoute(ctx, 'R', false) == fasticc::KeyRouteOwner::NormalMode);
}

void TestResolveEscapeAction() {
    fasticc::EscapeContext ctx;

    ctx.compareTransferLeaseActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::None);
    ctx.compareTransferLeaseActive = false;

    ctx.isTextEntryFocused = true;
    ctx.editImeComposing = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ImeCancel);
    ctx.editImeComposing = false;
    ctx.isTextEntryFocused = false;

    ctx.contextPopupVisible = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ContextPopup);
    ctx.contextPopupVisible = false;

    ctx.ocrBoxSelectionActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::OcrBoxSelection);
    ctx.ocrBoxSelectionActive = false;

    ctx.isTextEntryFocused = true;
    ctx.isThumbnailSearchEditFocused = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ThumbnailSearch);
    ctx.isThumbnailSearchEditFocused = false;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::TextEntryBlur);

    // PDF edit controls keep their workspace-level Esc behavior instead of
    // accidentally exiting the underlying operation or merely blurring.
    ctx.isPdfTextEntryFocused = true;
    ctx.pdfActive = true;
    ctx.pdfSearchPanelActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::PdfSearch);
    ctx.pdfSearchPanelActive = false;
    ctx.pdfActive = false;
    ctx.isPdfTextEntryFocused = false;
    ctx.isTextEntryFocused = false;

    ctx.colorSamplerActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ColorSampler);
    ctx.colorSamplerActive = false;

    ctx.ocrSplitWorkspaceActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::OcrWorkspace);
    ctx.ocrSplitWorkspaceActive = false;

    ctx.pdfActive = true;
    ctx.pdfPageScrubActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::PdfPageScrub);
    ctx.pdfPageScrubActive = false;
    ctx.pdfPageSelectionActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::PdfPageSelection);
    ctx.pdfPageSelectionActive = false;
    ctx.pdfSearchPanelActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::PdfSearch);
    ctx.pdfSearchPanelActive = false;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::PdfWorkspace);
    ctx.pdfActive = false;

    ctx.editWorkspaceActive = true;
    ctx.editCropHasPendingSelection = true;
    ctx.editQuickCropActive = true;
    ctx.editHasActiveTool = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::EditQuickCrop);
    ctx.editQuickCropActive = false;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::EditCropSelection);
    ctx.editCropHasPendingSelection = false;
    ctx.editQuickCropActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::EditQuickCrop);
    ctx.editQuickCropActive = false;
    ctx.editHasActiveTool = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::EditTool);
    ctx.editHasActiveTool = false;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::EditWorkspace);
    ctx.editWorkspaceActive = false;

    ctx.thumbnailBrowserVisible = true;
    ctx.compareActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ThumbnailSearch);
    ctx.compareActive = false;
    ctx.advancedBrowse2DActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ThumbnailSearch);
    ctx.thumbnailBrowserVisible = false;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::AdvancedBrowse2D);
    ctx.advancedBrowse2DActive = false;

    ctx.advancedPreviewActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::AdvancedPreviewExit);
    ctx.advancedPreviewActive = false;

    ctx.chromaActive = true;
    ctx.chromaHasPendingAction = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ChromaPendingAction);
    ctx.chromaHasPendingAction = false;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ChromaMode);
    ctx.chromaActive = false;

    ctx.compressionBusy = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::CompressionBusy);
    ctx.compressionBusy = false;
    ctx.compressionCompareActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::CompressionMode);
    ctx.compressionCompareActive = false;

    ctx.compareActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::CompareMode);
    ctx.compareActive = false;

    ctx.collageActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::CollageMode);
    ctx.collageActive = false;

    ctx.overscrollActive = true;
    ctx.fullscreen = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::NormalOverscroll);
    ctx.overscrollActive = false;
    ctx.fullscreen = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::Fullscreen);
    ctx.fullscreen = false;

    // Guidance popup takes precedence over underlying modes, but yields when closed.
    ctx.cropActive = true;
    ctx.modeGuidancePopupVisible = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ModeGuidancePopup);
    ctx.pdfActive = true;
    ctx.pdfSearchPanelActive = true;
    ctx.isTextEntryFocused = true;
    ctx.isPdfTextEntryFocused = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::PdfSearch);
    ctx.editImeComposing = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ImeCancel);
    ctx.editImeComposing = false;
    ctx.isTextEntryFocused = ctx.isPdfTextEntryFocused = false;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ModeGuidancePopup);
    ctx.pdfActive = ctx.pdfSearchPanelActive = false;
    ctx.modeGuidancePopupVisible = false;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::CropMode);
    ctx.cropActive = false;

    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::None);
}

void TestResolveEnterAction() {
    fasticc::EnterContext ctx;

    // Text entry
    ctx.isTextEntryFocused = true;
    CHECK(fasticc::ResolveEnterAction(ctx) == fasticc::EnterActionTarget::TextEntry);
    ctx.isTextEntryFocused = false;

    // Edit crop confirm
    ctx.editWorkspaceActive = true;
    ctx.editCropActiveWithSelection = true;
    CHECK(fasticc::ResolveEnterAction(ctx) == fasticc::EnterActionTarget::EditCropConfirm);
    ctx.editCropActiveWithSelection = false;
    CHECK(fasticc::ResolveEnterAction(ctx) == fasticc::EnterActionTarget::None);
    ctx.editWorkspaceActive = false;

    // Chroma pending action and session completion are distinct actions.
    ctx.chromaActive = true;
    ctx.chromaHasPendingAction = true;
    CHECK(fasticc::ResolveEnterAction(ctx) == fasticc::EnterActionTarget::ChromaPendingConfirm);
    ctx.chromaHasPendingAction = false;
    CHECK(fasticc::ResolveEnterAction(ctx) == fasticc::EnterActionTarget::ChromaFinish);
    ctx.chromaActive = false;

    ctx.collageActive = true;
    CHECK(fasticc::ResolveEnterAction(ctx) == fasticc::EnterActionTarget::CollageConfirm);
    ctx.collageActive = false;

    // Thumbnail browser enter opens selected item unless popup or text entry owns it.
    ctx.thumbnailBrowserActive = true;
    ctx.thumbnailPopupExpanded = false;
    CHECK(fasticc::ResolveEnterAction(ctx) == fasticc::EnterActionTarget::ThumbnailBrowserOpen);
    ctx.thumbnailPopupExpanded = true;
    CHECK(fasticc::ResolveEnterAction(ctx) == fasticc::EnterActionTarget::None);
    ctx.isTextEntryFocused = true;
    CHECK(fasticc::ResolveEnterAction(ctx) == fasticc::EnterActionTarget::TextEntry);
    ctx.isTextEntryFocused = false;
    ctx.thumbnailPopupExpanded = false;
    ctx.thumbnailBrowserActive = false;

    // Normal enter PDF
    ctx.normalActive = true;
    ctx.normalCurrentIsPdf = true;
    CHECK(fasticc::ResolveEnterAction(ctx) == fasticc::EnterActionTarget::PdfDocumentOpen);
    ctx.normalCurrentIsPdf = false;
    CHECK(fasticc::ResolveEnterAction(ctx) == fasticc::EnterActionTarget::None);
}

void TestResolveDeleteTarget() {
    fasticc::DeleteContext ctx;

    // Normal valid file delete
    ctx.normalActive = true;
    ctx.normalHasValidSource = true;
    ctx.normalCanDelete = true;
    CHECK(fasticc::ResolveDeleteTarget(ctx) == fasticc::DeleteActionTarget::NormalCurrentFile);

    // CanDelete denied
    ctx.normalCanDelete = false;
    CHECK(fasticc::ResolveDeleteTarget(ctx) == fasticc::DeleteActionTarget::None);
    ctx.normalCanDelete = true;

    // Compare mode: strictly prevent deleting normal file underneath!
    ctx.isCompareVisual = true;
    CHECK(fasticc::ResolveDeleteTarget(ctx) == fasticc::DeleteActionTarget::None);
    ctx.isCompareVisual = false;

    // Edit mode: strictly prevent deleting normal file underneath!
    ctx.editActive = true;
    CHECK(fasticc::ResolveDeleteTarget(ctx) == fasticc::DeleteActionTarget::None);
    ctx.editActive = false;

    // Sequence mode: strictly prevent deleting normal file underneath!
    ctx.sequenceActive = true;
    CHECK(fasticc::ResolveDeleteTarget(ctx) == fasticc::DeleteActionTarget::None);
    ctx.sequenceActive = false;

    // Repro: Split has a hovered or selected boundary while a valid normal
    // source remains available. Delete must target the boundary, not the file.
    ctx.splitActive = true;
    ctx.splitHasBoundaryTarget = true;
    CHECK(fasticc::ResolveDeleteTarget(ctx) == fasticc::DeleteActionTarget::SplitBoundary);

    // No hovered or selected boundary means Delete must not delete anything.
    ctx.splitHasBoundaryTarget = false;
    CHECK(fasticc::ResolveDeleteTarget(ctx) == fasticc::DeleteActionTarget::None);

    // Native text editing keeps Delete with the control even if Split has a
    // hovered/selected boundary; it must not delete the line or the source file.
    ctx.splitHasBoundaryTarget = true;
    ctx.isTextEntryFocused = true;
    CHECK(fasticc::ResolveDeleteTarget(ctx) == fasticc::DeleteActionTarget::None);
    ctx.isTextEntryFocused = false;
    ctx.splitHasBoundaryTarget = false;
    ctx.splitActive = false;

    // Thumbnail selection
    ctx.thumbnailBrowserVisible = true;
    ctx.thumbnailHasSelection = true;
    CHECK(fasticc::ResolveDeleteTarget(ctx) == fasticc::DeleteActionTarget::ThumbnailSelection);
    ctx.thumbnailHasSelection = false;
    CHECK(fasticc::ResolveDeleteTarget(ctx) == fasticc::DeleteActionTarget::None);
}

void TestPointerInteractionOwner() {
    using Owner = fasticc::PointerInteractionOwner;
    CHECK(!fasticc::IsPointerInteractionActive(Owner::None));
    CHECK(fasticc::IsPointerInteractionActive(Owner::ViewportPan));
    CHECK(fasticc::IsPointerInteractionActive(Owner::ComparePan));
    CHECK(fasticc::IsPointerInteractionActive(Owner::CropDrag));
    CHECK(fasticc::IsPointerInteractionActive(Owner::OcrBox));
    CHECK(fasticc::IsPointerInteractionActive(Owner::OcrSplitDivider));
    CHECK(fasticc::IsPointerInteractionActive(Owner::ThumbnailMarquee));
    CHECK(fasticc::IsPointerInteractionActive(Owner::PdfPageScrub));

    CHECK(std::string(fasticc::PointerInteractionOwnerName(Owner::None)) == "None");
    CHECK(std::string(fasticc::PointerInteractionOwnerName(Owner::OcrSplitDivider)) == "OcrSplitDivider");
    CHECK(std::string(fasticc::PointerInteractionOwnerName(Owner::ViewportPan)) == "ViewportPan");
    CHECK(std::string(fasticc::PointerInteractionOwnerName(Owner::ComparePan)) == "ComparePan");
    CHECK(std::string(fasticc::PointerInteractionOwnerName(Owner::PdfPageScrub)) == "PdfPageScrub");
    CHECK(fasticc::IsPointerInteractionActive(Owner::ThumbnailScrollbar));
    CHECK(std::string(fasticc::PointerInteractionOwnerName(Owner::ThumbnailScrollbar)) == "ThumbnailScrollbar");
}

}  // namespace

int main() {
    TestGlobalProtectionAndTextFocus();
    TestTransientInteractionPrecedence();
    TestMajorModePrecedence();
    TestResolveEscapeAction();
    TestResolveEnterAction();
    TestResolveDeleteTarget();
    TestPointerInteractionOwner();

    if (g_failures != 0) {
        std::fprintf(stderr, "FAILED: %d tests failed\n", g_failures);
        return 1;
    }
    std::printf("PASS: all input route policy tests passed\n");
    return 0;
}
