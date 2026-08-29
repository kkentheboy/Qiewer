#include "edit_workspace_runtime.h"

#include <algorithm>
#include <utility>
#include <windows.h>

namespace fasticc {

void EditWorkspaceRuntime::BeginWorkspace(
    std::shared_ptr<DecodedImage> originalPreview,
    std::wstring sourcePath,
    FileIdentityRecord sourceIdentity) {
    CancelPrepare();
    originalPreview_ = std::move(originalPreview);
    sourcePath_ = std::move(sourcePath);
    sourceIdentity_ = std::move(sourceIdentity);
    originalDiskPath_.clear();

    document_.Reset();
    if (originalPreview_) {
        const std::uint32_t width = originalPreview_->sourceWidth
            ? originalPreview_->sourceWidth : originalPreview_->width;
        const std::uint32_t height = originalPreview_->sourceHeight
            ? originalPreview_->sourceHeight : originalPreview_->height;
        if (width != 0u && height != 0u) {
            DocumentResourceReference resource;
            resource.uri = sourcePath_;
            document_.BeginRaster(DocumentId{nextDocumentId_++}, width, height,
                std::move(resource), L"Raster");
            if (nextDocumentId_ == 0u) nextDocumentId_ = 1u;
        }
    }

    active_ = true;
    saveBusy_ = false;
    exitAfterSave_ = false;
}

std::wstring EditWorkspaceRuntime::ResetWorkspace() {
    CancelPrepare();
    active_ = false;
    document_.Reset();
    originalPreview_.reset();
    sourceIdentity_ = {};
    sourcePath_.clear();
    saveBusy_ = false;
    exitAfterSave_ = false;
    std::wstring originalDiskPath = std::move(originalDiskPath_);
    originalDiskPath_.clear();
    return originalDiskPath;
}

UiAsyncTicket EditWorkspaceRuntime::BeginPrepare(std::wstring sourceIdentity) {
    UiAsyncTicket ticket = prepareGate_.Begin(std::move(sourceIdentity));
    prepareBusy_ = true;
    prepareGeneration_ = ticket.generation;
    return ticket;
}

void EditWorkspaceRuntime::CancelPrepare() {
    prepareGate_.Cancel();
    prepareBusy_ = false;
    prepareGeneration_ = 0u;
}

bool EditWorkspaceRuntime::OwnsPrepareGeneration(std::uint64_t generation) const noexcept {
    return prepareBusy_ && generation != 0u && generation == prepareGeneration_;
}

bool EditWorkspaceRuntime::CompletePrepareGeneration(std::uint64_t generation) {
    if (!OwnsPrepareGeneration(generation)) return false;
    CancelPrepare();
    return true;
}

bool EditWorkspaceRuntime::CanCommitPrepare(const UiAsyncTicket& ticket) const {
    return prepareGate_.CanCommit(ticket);
}

bool EditWorkspaceRuntime::DeliverPrepareIfCurrent(
    const UiAsyncTicket& ticket,
    const std::function<bool()>& deliver) const {
    return prepareGate_.DeliverIfCurrent(ticket, deliver);
}

bool EditWorkspaceRuntime::ConsumeExitAfterSave() noexcept {
    if (!exitAfterSave_) return false;
    exitAfterSave_ = false;
    return true;
}

bool EditWorkspaceRuntime::AdoptOriginalDiskPath(std::wstring path) {
    if (path.empty() || !originalDiskPath_.empty()) return false;
    originalDiskPath_ = std::move(path);
    return true;
}

void EditWorkspaceRuntime::TruncateRecipe(std::size_t operationCount) {
    if (recipe_.operations.size() <= operationCount) return;
    recipe_.operations.resize(operationCount);
    ++recipe_.revision;
}

void EditWorkspaceRuntime::ReapFinishedRecipePreviewWorkers() {
    auto iterator = recipePreviewThreads_.begin();
    while (iterator != recipePreviewThreads_.end()) {
        if (iterator->joinable() && WaitForSingleObject(iterator->native_handle(), 0) == WAIT_OBJECT_0) {
            iterator->join();
            iterator = recipePreviewThreads_.erase(iterator);
        } else {
            ++iterator;
        }
    }
}

void EditWorkspaceRuntime::CancelRecipePreviewSynchronousIo() {
    for (std::thread& worker : recipePreviewThreads_) {
        if (worker.joinable()) CancelSynchronousIo(worker.native_handle());
    }
    ReapFinishedRecipePreviewWorkers();
}

void EditWorkspaceRuntime::JoinRecipePreviewWorkers() {
    for (std::thread& worker : recipePreviewThreads_) {
        if (worker.joinable()) worker.join();
    }
    recipePreviewThreads_.clear();
}

void EditWorkspaceRuntime::SetWindowAlive(bool alive) {
    prepareGate_.SetWindowAlive(alive);
}

void EditWorkspaceRuntime::SetClosing(bool closing) {
    prepareGate_.SetClosing(closing);
}

}  // namespace fasticc
