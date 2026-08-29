#pragma once

#include "edit_session.h"
#include "file_identity.h"
#include "qiewer_document.h"
#include "ui_async_gate.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <utility>

namespace fasticc {

// Owns the normal raster edit workspace lifecycle. Persistent content lives in
// QiewerDocument; editable action/history state has one authority,
// DocumentSession. PSD/AI editor internals remain separate until their own PRs.
class EditWorkspaceRuntime {
public:
    void BeginWorkspace(
        std::shared_ptr<DecodedImage> originalPreview,
        std::wstring sourcePath,
        FileIdentityRecord sourceIdentity);
    std::wstring ResetWorkspace();

    bool Active() const noexcept { return active_; }
    bool PrepareBusy() const noexcept { return prepareBusy_; }
    std::uint64_t PrepareGeneration() const noexcept { return prepareGeneration_; }
    bool SaveBusy() const noexcept { return saveBusy_; }
    bool ExitAfterSave() const noexcept { return exitAfterSave_; }

    UiAsyncTicket BeginPrepare(std::wstring sourceIdentity);
    void CancelPrepare();
    bool OwnsPrepareGeneration(std::uint64_t generation) const noexcept;
    bool CompletePrepareGeneration(std::uint64_t generation);
    bool CanCommitPrepare(const UiAsyncTicket& ticket) const;
    bool DeliverPrepareIfCurrent(
        const UiAsyncTicket& ticket,
        const std::function<bool()>& deliver) const;

    void MarkSaveQueued() noexcept { saveBusy_ = true; }
    void MarkSaveComplete() noexcept { saveBusy_ = false; }
    void MarkSaveFailed() noexcept { saveBusy_ = false; exitAfterSave_ = false; }
    void RequestExitAfterSave() noexcept { exitAfterSave_ = true; }
    void CancelExitAfterSave() noexcept { exitAfterSave_ = false; }
    bool ConsumeExitAfterSave() noexcept;

    DocumentSession& Session() noexcept { return session_; }
    const DocumentSession& Session() const noexcept { return session_; }
    QiewerDocument& Document() noexcept { return document_; }
    const QiewerDocument& Document() const noexcept { return document_; }

    const std::shared_ptr<DecodedImage>& OriginalPreview() const noexcept { return originalPreview_; }
    const FileIdentityRecord& SourceIdentity() const noexcept { return sourceIdentity_; }
    const std::wstring& SourcePath() const noexcept { return sourcePath_; }
    const std::wstring& OriginalDiskPath() const noexcept { return originalDiskPath_; }
    void SetOriginalPreview(std::shared_ptr<DecodedImage> preview) noexcept { originalPreview_ = std::move(preview); }
    void SetSourceIdentity(FileIdentityRecord identity) noexcept { sourceIdentity_ = std::move(identity); }
    bool AdoptOriginalDiskPath(std::wstring path);

    const std::shared_ptr<DecodedImage>& RecipeSourceImage() const noexcept { return recipeSourceImage_; }
    const EditRecipe& Recipe() const noexcept { return recipe_; }
    void SetRecipeSourceImage(std::shared_ptr<DecodedImage> image) noexcept { recipeSourceImage_ = std::move(image); }
    void ClearRecipeSourceImage() noexcept { recipeSourceImage_.reset(); }
    void ReplaceRecipe(EditRecipe recipe) { recipe_ = std::move(recipe); }
    void ClearRecipe() { recipe_ = EditRecipe{}; }
    void AppendRecipeOperation(EditOperation operation) { recipe_.Append(std::move(operation)); }
    void TruncateRecipe(std::size_t operationCount);

    std::uint64_t NextRecipePreviewGeneration() noexcept { return ++recipePreviewGeneration_; }
    std::uint64_t CurrentRecipePreviewGeneration() const noexcept {
        return recipePreviewGeneration_.load(std::memory_order_acquire);
    }
    template <typename Function>
    void StartRecipePreviewWorker(Function&& function) {
        recipePreviewThreads_.emplace_back(std::forward<Function>(function));
    }
    void ReapFinishedRecipePreviewWorkers();
    void CancelRecipePreviewSynchronousIo();
    void JoinRecipePreviewWorkers();

    void SetWindowAlive(bool alive);
    void SetClosing(bool closing);

private:
    UiAsyncGate prepareGate_;
    bool active_ = false;
    bool prepareBusy_ = false;
    std::uint64_t prepareGeneration_ = 0u;
    QiewerDocument document_{};
    DocumentSession session_{};
    std::uint64_t nextDocumentId_ = 1u;
    std::shared_ptr<DecodedImage> originalPreview_;
    FileIdentityRecord sourceIdentity_{};
    std::wstring sourcePath_;
    std::wstring originalDiskPath_;
    bool exitAfterSave_ = false;
    bool saveBusy_ = false;
    std::shared_ptr<DecodedImage> recipeSourceImage_;
    EditRecipe recipe_{};
    std::atomic<std::uint64_t> recipePreviewGeneration_{0u};
    std::vector<std::thread> recipePreviewThreads_;
};

}  // namespace fasticc
