#pragma once

#include "preview_proxy.h"

#include "edit_session.h"
#include "file_identity.h"
#include "qiewer_document.h"
#include "ui_async_gate.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>
#include <utility>

namespace fasticc {

struct RenderedPreviewCacheKey {
    DocumentId documentId{};
    std::uint64_t historyNodeId = 0u;
    std::uint64_t stateVersion = 0u;
    std::uint32_t stageOrVariant = 0u;
    std::uint64_t maskContentId = 0u;
    std::uint64_t contextEpoch = 0u;

    bool operator==(const RenderedPreviewCacheKey& o) const noexcept {
        return documentId == o.documentId &&
               historyNodeId == o.historyNodeId &&
               stateVersion == o.stateVersion &&
               stageOrVariant == o.stageOrVariant &&
               maskContentId == o.maskContentId &&
               contextEpoch == o.contextEpoch;
    }
};

struct RenderedPreviewCacheKeyHash {
    std::size_t operator()(const RenderedPreviewCacheKey& k) const noexcept {
        std::size_t h = std::hash<std::uint64_t>{}(k.documentId.value);
        h = (h * 1315423911u) ^ std::hash<std::uint64_t>{}(k.historyNodeId);
        h = (h * 1315423911u) ^ std::hash<std::uint64_t>{}(k.stateVersion);
        h = (h * 1315423911u) ^ std::hash<std::uint32_t>{}(k.stageOrVariant);
        h = (h * 1315423911u) ^ std::hash<std::uint64_t>{}(k.maskContentId);
        h = (h * 1315423911u) ^ std::hash<std::uint64_t>{}(k.contextEpoch);
        return h;
    }
};

struct RenderedPreviewCacheEntry {
    RenderedPreviewCacheKey key;
    std::shared_ptr<DecodedImage> image;
    std::size_t byteSize = 0u;
    std::uint64_t lastUse = 0u;
};

// Owns the normal raster edit workspace lifecycle. Persistent content lives in
// QiewerDocument; editable action/history state has one authority,
// DocumentSession. PSD/AI editor internals remain separate until their own PRs.
class EditWorkspaceRuntime {
public:
    ~EditWorkspaceRuntime() noexcept;

    struct RestoreRequestToken {
        std::uint64_t requestId = 0u;
        std::uint64_t generation = 0u;
        std::uint64_t sourceRevision = 0u;

        bool Valid() const noexcept {
            return requestId != 0u && generation != 0u;
        }
    };

    bool BeginWorkspace(
        std::shared_ptr<DecodedImage> originalPreview,
        std::wstring sourcePath,
        FileIdentityRecord sourceIdentity);
    bool EnsureRasterEditSession(
        std::shared_ptr<DecodedImage> sourceImage,
        std::wstring sourcePath,
        FileIdentityRecord sourceIdentity);
    std::wstring ResetWorkspace();

    bool Active() const noexcept { return active_; }
    bool HasActiveSession() const noexcept { return session_.Active(); }
    bool PrepareBusy() const noexcept { return prepareBusy_; }
    std::uint64_t PrepareGeneration() const noexcept { return prepareGeneration_; }
    bool SaveBusy() const noexcept { return saveBusy_; }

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
    void MarkSaveFailed() noexcept { saveBusy_ = false; }

    DocumentSession& Session() noexcept { return session_; }
    const DocumentSession& Session() const noexcept { return session_; }
    QiewerDocument& Document() noexcept { return document_; }
    const QiewerDocument& Document() const noexcept { return document_; }

    const std::shared_ptr<DecodedImage>& OriginalPreview() const noexcept { return originalPreview_; }
    const FileIdentityRecord& SourceIdentity() const noexcept { return sourceIdentity_; }
    const std::wstring& SourcePath() const noexcept { return sourcePath_; }
    const std::wstring& OriginalDiskPath() const noexcept { return originalDiskPath_; }
    // Replacing the source pixels starts a new preview lifecycle. The
    // implementation retires Restore work and runtime-only artifact metadata
    // before publishing the new immutable preview.
    void SetOriginalPreview(std::shared_ptr<DecodedImage> preview) noexcept;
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

    // Keeps one serial worker alive and replaces only the not-yet-started
    // preview closure. The shared_ptr wrapper makes the internal std::function
    // copyable without requiring callers' lambdas to be copyable.
    template <typename Function>
    void StartLatestPreviewWorker(Function&& function) {
        using Task = std::decay_t<Function>;
        auto task = std::make_shared<Task>(std::forward<Function>(function));
        StartLatestPreviewWorkerTask([task = std::move(task)]() mutable {
            (*task)();
        });
    }

    // Compatibility for the existing caller while the UI call site migrates
    // recipe-upgrade work. Recipe upgrades retain their independent worker
    // vector and are not part of the latest interactive preview queue.
    template <typename Function>
    void StartRecipePreviewWorker(Function&& function) {
        std::lock_guard<std::mutex> lock(recipePreviewMutex_);
        if (recipePreviewStop_ || closing_.load(std::memory_order_acquire)) return;
        recipePreviewThreads_.emplace_back(std::forward<Function>(function));
    }
    void ReapFinishedRecipePreviewWorkers();
    void CancelRecipePreviewSynchronousIo();
    void DuplicateRecipePreviewWorkerHandles(std::vector<void*>& out);
    void JoinRecipePreviewWorkers();

    void SetWindowAlive(bool alive);
    void SetClosing(bool closing);

    RestoreRequestToken BeginRestoreRequest() noexcept;
    // The source revision is the original-preview ContextEpoch carried by the
    // caller, never the editable recipe revision.
    RestoreRequestToken BeginRestoreRequest(std::uint64_t sourceRevision) noexcept;
    // Interactive preview requests share one epoch for the duration of a
    // scrub. A new request may replace the exact restore token without
    // invalidating that epoch, so historical snapshots from the same gesture
    // can still be presented in serial order.
    std::uint64_t BeginPreviewInteraction() noexcept;
    void EndPreviewInteraction() noexcept;
    std::uint64_t CurrentPreviewInteraction() const noexcept {
        if (!previewInteractionActive_.load(std::memory_order_acquire)) return 0u;
        return previewInteractionEpoch_.load(std::memory_order_acquire);
    }
    bool IsPreviewInteractionCurrent(std::uint64_t epoch) const noexcept;
    bool IsPreviewWorkCurrent(const RestoreRequestToken& token, std::uint64_t epoch) const noexcept {
        return IsRestoreRequestCurrent(token) && (epoch == 0u || IsPreviewInteractionCurrent(epoch));
    }
    // UI-owner access; workers capture the retained input before dispatch.
    const std::shared_ptr<InteractionPreviewInput>& InteractionInput() const noexcept { return interactionInput_; }
    void SetInteractionInput(std::shared_ptr<InteractionPreviewInput> input) noexcept { interactionInput_ = std::move(input); }

    // Invalidates only the current preview request. Lifecycle cancellation
    // additionally ends any active interaction through CancelRestoreRequest.
    void CancelPreviewRequest() noexcept;
    void CancelRestoreRequest() noexcept;
    bool CompleteRestoreRequest(const RestoreRequestToken& token) noexcept;
    bool RestoreRequestActive() const noexcept {
        return restoreRequestActive_.load(std::memory_order_acquire);
    }
    bool IsRestoreRequestCurrent(const RestoreRequestToken& token) const noexcept;
    bool CanCommitRestore(
        const RestoreRequestToken& token,
        const std::wstring& sourcePath) const noexcept;
    // Interactive snapshots are allowed to lag the latest mutable state, but
    // must remain within the same active gesture and immutable source context.
    // The request id barrier prevents a cache-hit cancellation from admitting
    // a late frame from the retired request.
    bool CanCommitInteractivePreview(
        const RestoreRequestToken& token,
        std::uint64_t interactionEpoch,
        const std::wstring& sourcePath,
        const FileIdentityRecord& sourceIdentity,
        DocumentId docId,
        std::uint64_t contextEpoch) const noexcept;
    void MarkPreviewPresented(const RestoreRequestToken& token) noexcept;

    static std::size_t ImageByteSize(const std::shared_ptr<DecodedImage>& image) noexcept {
        if (!image) return 0u;
        return image->srgbPixels.size() + image->displayPixels.size();
    }

    using ColorToggleStateEqualFn = bool (*)(const EditSessionState&, const EditSessionState&) noexcept;

    RenderedPreviewCacheKey MakePreviewKey(std::uint32_t stageOrVariant = 0u) const;
    RenderedPreviewCacheKey MakePreviewKey(const EditSessionRenderOptions& options) const;
    std::shared_ptr<DecodedImage> LookupRenderedPreview(const RenderedPreviewCacheKey& key);
    void StoreRenderedPreview(const RenderedPreviewCacheKey& key, std::shared_ptr<DecodedImage> image);
    std::shared_ptr<DecodedImage> LookupColorTogglePreview(
        const EditSessionState& state,
        const EditSessionRenderOptions& options,
        bool targetCmyk,
        ColorToggleStateEqualFn stateEqual) const;
    void StoreColorTogglePreview(
        const EditSessionState& state,
        const EditSessionRenderOptions& options,
        bool targetCmyk,
        std::shared_ptr<DecodedImage> image,
        ColorToggleStateEqualFn stateEqual);
    void ClearRenderedPreviewCache();
    void TrimRenderedPreviewCache(std::size_t targetBudgetBytes);
    // A rendered preview may gain its monitor-prepared display buffer after it
    // enters this cache. Recompute entry sizes from the shared payload before
    // the owner applies a memory budget or reports cache usage.
    void RecalculateRenderedPreviewCacheBytes() noexcept;
    std::size_t RenderedPreviewCacheBytes() const noexcept;
    std::size_t RenderedPreviewCacheBudget() const noexcept { return previewCacheBudget_; }
    void SetRenderedPreviewCacheBudget(std::size_t budgetBytes) noexcept { previewCacheBudget_ = budgetBytes; }

    std::uint64_t ContextEpoch() const noexcept { return contextEpoch_.load(std::memory_order_acquire); }
    std::uint64_t CurrentPreviewGeneration() const noexcept { return previewGeneration_.load(std::memory_order_acquire); }
    std::uint64_t NextPreviewGeneration() noexcept { return ++previewGeneration_; }
    bool IsPreviewCurrent(
        std::uint64_t generation,
        std::uint64_t contextEpoch,
        const FileIdentityRecord& sourceIdentity,
        DocumentId docId,
        std::uint64_t stateVersion) const noexcept;

    std::wstring MakeGpuPreviewKey(const EditSessionRenderOptions& options) const;
    static std::wstring MakeGpuPreviewKey(
        DocumentId docId,
        std::uint64_t historyNodeId,
        std::uint64_t stateVersion,
        std::uint32_t stageOrVariant,
        std::uint64_t maskContentId,
        std::uint64_t contextEpoch);
    static bool IsGpuPreviewKey(const std::wstring& key) noexcept;

private:
    void StartLatestPreviewWorkerTask(std::function<void()> task);
    void RunLatestPreviewWorker() noexcept;
    void RecalculateRenderedPreviewCacheBytesLocked() noexcept;

    UiAsyncGate prepareGate_;
    bool active_ = false;
    bool prepareBusy_ = false;
    std::uint64_t prepareGeneration_ = 0u;
    QiewerDocument document_{};
    DocumentSession session_{};
    std::uint64_t nextDocumentId_ = 1u;
    std::shared_ptr<DecodedImage> originalPreview_;
    std::shared_ptr<InteractionPreviewInput> interactionInput_;
    FileIdentityRecord sourceIdentity_{};
    std::wstring sourcePath_;
    std::wstring originalDiskPath_;
    bool saveBusy_ = false;
    std::shared_ptr<DecodedImage> recipeSourceImage_;
    EditRecipe recipe_{};
    std::atomic<std::uint64_t> recipePreviewGeneration_{0u};
    mutable std::mutex latestPreviewMutex_;
    std::condition_variable latestPreviewCondition_;
    std::function<void()> latestPreviewPending_;
    std::thread latestPreviewWorker_;
    bool latestPreviewStop_ = false;
    mutable std::mutex recipePreviewMutex_;
    std::vector<std::thread> recipePreviewThreads_;
    bool recipePreviewStop_ = false;

    mutable std::mutex previewCacheMutex_;
    std::unordered_map<RenderedPreviewCacheKey, RenderedPreviewCacheEntry, RenderedPreviewCacheKeyHash> previewCache_;
    std::size_t previewCacheBytes_ = 0u;
    std::size_t previewCacheBudget_ = 128u * 1024u * 1024u;
    std::uint64_t previewCacheUseCounter_ = 0u;
    std::atomic<std::uint64_t> previewGeneration_{0u};
    std::atomic<std::uint64_t> contextEpoch_{1u};
    std::atomic<std::uint64_t> restoreGeneration_{0u};
    std::atomic<std::uint64_t> activeRestoreRequestId_{0u};
    std::atomic<std::uint64_t> activeRestoreSourceRevision_{0u};
    std::atomic<std::uint64_t> lastPresentedPreviewRequestId_{0u};
    std::atomic<std::uint64_t> previewInteractionEpoch_{0u};
    std::atomic_bool restoreRequestActive_{false};
    std::atomic_bool previewInteractionActive_{false};
    struct ColorTogglePreviewCache {
        bool valid = false;
        EditSessionState baseState{};
        std::uint32_t optionsVariant = 0u;
        std::shared_ptr<DecodedImage> rgbPreview;
        std::shared_ptr<DecodedImage> cmykPreview;
    };
    ColorTogglePreviewCache colorToggleCache_{};
    std::atomic_bool closing_{false};
};

}  // namespace fasticc
