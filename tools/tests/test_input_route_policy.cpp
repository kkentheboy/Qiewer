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
    CHECK(fasticc::ResolveKeyRoute(ctx, 'A', false) == fasticc::KeyRouteOwner::NormalMode);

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

    // Edit 模式
    ctx.editWorkspaceActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 'C', false) == fasticc::KeyRouteOwner::EditWorkspace);
    CHECK(fasticc::ResolveKeyRoute(ctx, 'Z', true) == fasticc::KeyRouteOwner::EditWorkspace);
    ctx.editWorkspaceActive = false;

    // Compare 模式
    ctx.compareActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 'D', false) == fasticc::KeyRouteOwner::CompareMode);
    CHECK(fasticc::ResolveKeyRoute(ctx, 'V', true) == fasticc::KeyRouteOwner::CompareMode);
    ctx.compareActive = false;

    // Sequence 模式
    ctx.sequenceActive = true;
    CHECK(fasticc::ResolveKeyRoute(ctx, 0x20, false) == fasticc::KeyRouteOwner::SequenceMode); // VK_SPACE
    ctx.sequenceActive = false;

    // Normal 模式
    CHECK(fasticc::ResolveKeyRoute(ctx, 'F', false) == fasticc::KeyRouteOwner::NormalMode);
    CHECK(fasticc::ResolveKeyRoute(ctx, 'R', false) == fasticc::KeyRouteOwner::NormalMode);
}

void TestResolveEscapeAction() {
    fasticc::EscapeContext ctx;

    // Lease 保护
    ctx.compareTransferLeaseActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::None);
    ctx.compareTransferLeaseActive = false;

    // IME
    ctx.isTextEntryFocused = true;
    ctx.editImeComposing = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ImeCancel);
    ctx.editImeComposing = false;
    ctx.isTextEntryFocused = false;

    // Context popup
    ctx.contextPopupVisible = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ContextPopup);
    ctx.contextPopupVisible = false;

    // OCR box selection
    ctx.ocrBoxSelectionActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::OcrBoxSelection);
    ctx.ocrBoxSelectionActive = false;

    // Thumbnail search
    ctx.isTextEntryFocused = true;
    ctx.isThumbnailSearchEditFocused = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ThumbnailSearch);
    ctx.isTextEntryFocused = false;
    ctx.isThumbnailSearchEditFocused = false;

    // Color sampler
    ctx.colorSamplerActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ColorSampler);
    ctx.colorSamplerActive = false;

    // Non-PDF OCR split owns Esc before the normal viewer.
    ctx.ocrSplitWorkspaceActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::OcrWorkspace);
    ctx.ocrSplitWorkspaceActive = false;

    // PDF
    ctx.pdfActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::PdfWorkspace);
    ctx.pdfActive = false;

    // Thumbnail surface closes before the underlying Compare / Advanced owner.
    ctx.thumbnailBrowserVisible = true;
    ctx.compareActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ThumbnailSearch);
    ctx.compareActive = false;
    ctx.advancedBrowse2DActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::ThumbnailSearch);
    ctx.advancedBrowse2DActive = false;
    ctx.thumbnailBrowserVisible = false;

    // Edit workspace
    ctx.editWorkspaceActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::EditWorkspace);
    ctx.editWorkspaceActive = false;

    // Compare
    ctx.compareActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::CompareMode);
    ctx.compareActive = false;

    // Compression compare owns Esc even after the worker is no longer busy.
    ctx.compressionCompareActive = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::CompressionMode);
    ctx.compressionCompareActive = false;

    // Normal fullscreen / overscroll
    ctx.fullscreen = true;
    CHECK(fasticc::ResolveEscapeAction(ctx) == fasticc::EscapeActionTarget::NormalMode);
    ctx.fullscreen = false;

    // Normal default (does not exit application)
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

    // Split hover is presentation-only and never an explicit Delete target.
    ctx.splitActive = true;
    CHECK(fasticc::ResolveDeleteTarget(ctx) == fasticc::DeleteActionTarget::None);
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
    CHECK(fasticc::IsPointerInteractionActive(Owner::ThumbnailMarquee));

    CHECK(std::string(fasticc::PointerInteractionOwnerName(Owner::None)) == "None");
    CHECK(std::string(fasticc::PointerInteractionOwnerName(Owner::ViewportPan)) == "ViewportPan");
    CHECK(std::string(fasticc::PointerInteractionOwnerName(Owner::ComparePan)) == "ComparePan");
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
