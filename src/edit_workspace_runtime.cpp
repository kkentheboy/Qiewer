#include "edit_workspace_runtime.h"

#include <algorithm>
#include <limits>
#include <utility>
#include <windows.h>

namespace fasticc {

namespace {

bool ProvenSameEditSource(
    const std::wstring& currentPath,
    const FileIdentityRecord& currentIdentity,
    const std::wstring& candidatePath,
    const FileIdentityRecord& candidateIdentity) noexcept {
    // A path is only a locator. For a file-backed edit session, reusing the
    // existing document requires both sides of the hand-off to carry the same
    // verified identity. Empty paths with no identity are the explicit
    // memory-only/clipboard source and remain safely reusable.
    const bool memoryOnly = currentPath.empty() && candidatePath.empty() &&
        !currentIdentity.valid && !candidateIdentity.valid;
    const bool verifiedFile = !currentPath.empty() && !candidatePath.empty() &&
        SamePath(currentPath, candidatePath) && currentIdentity.valid &&
        candidateIdentity.valid && SameFileIdentity(currentIdentity, candidateIdentity);
    return memoryOnly || verifiedFile;
}

bool SameFilePathNeedsIdentityProof(
    const std::wstring& currentPath,
    const std::wstring& candidatePath) noexcept {
    // A same-path hand-off is ambiguous until the file identity is proven.
    // Keep the existing workspace in that case: replacing it would bind the
    // user's edits to pixels whose source has not been authenticated.
    return !currentPath.empty() && !candidatePath.empty() &&
        SamePath(currentPath, candidatePath);
}

}  // namespace

EditWorkspaceRuntime::~EditWorkspaceRuntime() noexcept {
    closing_.store(true, std::memory_order_release);
    CancelRestoreRequest();
    JoinRecipePreviewWorkers();
}

bool EditWorkspaceRuntime::EnsureRasterEditSession(
    std::shared_ptr<DecodedImage> sourceImage,
    std::wstring sourcePath,
    FileIdentityRecord sourceIdentity) {
    if (session_.Active() && ProvenSameEditSource(
            sourcePath_, sourceIdentity_, sourcePath, sourceIdentity)) {
        if (!originalPreview_ && sourceImage) originalPreview_ = sourceImage;
        return true;
    }
    if (session_.Active() && SameFilePathNeedsIdentityProof(sourcePath_, sourcePath)) {
        // The caller may be observing the same path before or after identity
        // preparation. Until both identities are present and equal, reject
        // the promotion and preserve the current document/history.
        return false;
    }
    CancelPrepare();
    closing_.store(false, std::memory_order_release);
    CancelRestoreRequest();
    ClearRenderedPreviewCache();
    contextEpoch_.fetch_add(1u, std::memory_order_acq_rel);
    originalPreview_ = std::move(sourceImage);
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
    const std::uint32_t sWidth = originalPreview_ ? (originalPreview_->sourceWidth ? originalPreview_->sourceWidth : originalPreview_->width) : 0u;
    const std::uint32_t sHeight = originalPreview_ ? (originalPreview_->sourceHeight ? originalPreview_->sourceHeight : originalPreview_->height) : 0u;
    session_.Begin(sWidth, sHeight);
    saveBusy_ = false;
    return true;
}

bool EditWorkspaceRuntime::BeginWorkspace(
    std::shared_ptr<DecodedImage> originalPreview,
    std::wstring sourcePath,
    FileIdentityRecord sourceIdentity) {
    if (session_.Active() && ProvenSameEditSource(
            sourcePath_, sourceIdentity_, sourcePath, sourceIdentity)) {
        active_ = true;
        saveBusy_ = false;
        if (!originalPreview_ && originalPreview) originalPreview_ = std::move(originalPreview);
        return true;
    }
    if (session_.Active() && SameFilePathNeedsIdentityProof(sourcePath_, sourcePath)) {
        // Preserve the current document/history and report refused promotion.
        return false;
    }
    if (!EnsureRasterEditSession(std::move(originalPreview), std::move(sourcePath), std::move(sourceIdentity))) return false;
    active_ = true;
    return true;
}

std::wstring EditWorkspaceRuntime::ResetWorkspace() {
    CancelPrepare();
    closing_.store(true, std::memory_order_release);
    CancelRestoreRequest();
    ClearRenderedPreviewCache();
    contextEpoch_.fetch_add(1u, std::memory_order_acq_rel);
    active_ = false;
    document_.Reset();
    session_.Reset();
    originalPreview_.reset();
    sourceIdentity_ = {};
    sourcePath_.clear();
    saveBusy_ = false;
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

bool EditWorkspaceRuntime::AdoptOriginalDiskPath(std::wstring path) {
    if (path.empty() || !originalDiskPath_.empty()) return false;
    originalDiskPath_ = std::move(path);
    return true;
}

void EditWorkspaceRuntime::SetOriginalPreview(std::shared_ptr<DecodedImage> preview) noexcept {
    // DecodedImage is the immutable pixel backing for the edit session. A
    // different backing therefore starts a new preview lifetime even when the
    // document/session identity is unchanged (for example, a prepared proxy
    // replacing the initially decoded preview).
    if (originalPreview_ == preview) return;
    CancelRestoreRequest();
    contextEpoch_.fetch_add(1u, std::memory_order_acq_rel);
    previewGeneration_.fetch_add(1u, std::memory_order_acq_rel);
    ClearRenderedPreviewCache();
    (void)session_.ClearRestoreRuntimeMetadata();
    originalPreview_ = std::move(preview);
}

void EditWorkspaceRuntime::TruncateRecipe(std::size_t operationCount) {
    if (recipe_.operations.size() <= operationCount) return;
    recipe_.operations.resize(operationCount);
    ++recipe_.revision;
}

void EditWorkspaceRuntime::ReapFinishedRecipePreviewWorkers() {
    // The latest-preview worker is intentionally persistent. It owns no UI
    // state and waits on latestPreviewCondition_ between serial tasks, so there
    // is no finished per-request thread to reap there. Recipe-upgrade workers
    // remain an independent vector and share this lifecycle mutex with the
    // watchdog/caller that starts or cancels them.
    std::vector<std::thread> finished;
    {
        std::lock_guard<std::mutex> lock(recipePreviewMutex_);
        auto iterator = recipePreviewThreads_.begin();
        while (iterator != recipePreviewThreads_.end()) {
            if (iterator->joinable() &&
                WaitForSingleObject(iterator->native_handle(), 0) == WAIT_OBJECT_0) {
                finished.emplace_back(std::move(*iterator));
                iterator = recipePreviewThreads_.erase(iterator);
            } else {
                ++iterator;
            }
        }
    }
    for (auto& worker : finished) {
        if (worker.joinable()) worker.join();
    }
}

void EditWorkspaceRuntime::CancelRecipePreviewSynchronousIo() {
    {
        std::lock_guard<std::mutex> lock(latestPreviewMutex_);
        if (latestPreviewWorker_.joinable()) {
            CancelSynchronousIo(latestPreviewWorker_.native_handle());
        }
    }
    {
        std::lock_guard<std::mutex> lock(recipePreviewMutex_);
        for (std::thread& worker : recipePreviewThreads_) {
            if (worker.joinable()) CancelSynchronousIo(worker.native_handle());
        }
    }
    ReapFinishedRecipePreviewWorkers();
}

void EditWorkspaceRuntime::DuplicateRecipePreviewWorkerHandles(std::vector<void*>& out) {
    const HANDLE selfProcess = GetCurrentProcess();
    const auto capture = [&](HANDLE raw) {
        if (!raw) return;
        HANDLE duplicated = nullptr;
        if (DuplicateHandle(
                selfProcess, raw, selfProcess, &duplicated,
                THREAD_TERMINATE | SYNCHRONIZE, FALSE, 0) != FALSE && duplicated) {
            out.push_back(duplicated);
        }
    };
    {
        std::lock_guard<std::mutex> lock(latestPreviewMutex_);
        if (latestPreviewWorker_.joinable()) {
            capture(latestPreviewWorker_.native_handle());
        }
    }
    {
        std::lock_guard<std::mutex> lock(recipePreviewMutex_);
        for (std::thread& worker : recipePreviewThreads_) {
            if (worker.joinable()) capture(worker.native_handle());
        }
    }
}

void EditWorkspaceRuntime::JoinRecipePreviewWorkers() {
    std::function<void()> pending;
    std::thread latestWorker;
    {
        std::lock_guard<std::mutex> lock(latestPreviewMutex_);
        latestPreviewStop_ = true;
        pending = std::move(latestPreviewPending_);
        latestWorker = std::move(latestPreviewWorker_);
    }
    std::vector<std::thread> recipeWorkers;
    {
        std::lock_guard<std::mutex> lock(recipePreviewMutex_);
        recipePreviewStop_ = true;
        recipeWorkers.swap(recipePreviewThreads_);
    }
    // Release arbitrary closure captures outside the lifecycle mutex. A
    // pending result may own substantial state and must never run a destructor
    // that can re-enter this runtime while the mutex is held.
    pending = {};
    latestPreviewCondition_.notify_all();
    if (latestWorker.joinable()) latestWorker.join();
    for (auto& worker : recipeWorkers) {
        if (worker.joinable()) worker.join();
    }
    // Joining an open owner's current producers is not a permanent close.
    // Re-arm only after every old executor has retired; shutdown admission
    // remains closed through the existing closing authority.
    std::scoped_lock lock(latestPreviewMutex_, recipePreviewMutex_);
    if (!closing_.load(std::memory_order_acquire)) {
        latestPreviewStop_ = false;
        recipePreviewStop_ = false;
    }
}

void EditWorkspaceRuntime::StartLatestPreviewWorkerTask(std::function<void()> task) {
    if (!task) return;
    std::function<void()> replaced;
    {
        std::lock_guard<std::mutex> lock(latestPreviewMutex_);
        if (latestPreviewStop_ || closing_.load(std::memory_order_acquire)) return;
        // Replacing a pending closure releases the previous shared_ptr wrapper
        // after leaving the lifecycle mutex; only the task already taken by the
        // worker may continue running.
        replaced = std::move(latestPreviewPending_);
        latestPreviewPending_ = std::move(task);
        if (!latestPreviewWorker_.joinable()) {
            try {
                latestPreviewWorker_ = std::thread(
                    &EditWorkspaceRuntime::RunLatestPreviewWorker, this);
            } catch (...) {
                task = std::move(latestPreviewPending_);
                throw;
            }
        }
    }
    replaced = {};
    latestPreviewCondition_.notify_one();
}

void EditWorkspaceRuntime::RunLatestPreviewWorker() noexcept {
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(latestPreviewMutex_);
            latestPreviewCondition_.wait(lock, [this] {
                return latestPreviewStop_ || static_cast<bool>(latestPreviewPending_);
            });
            if (latestPreviewStop_ && !latestPreviewPending_) return;
            task = std::move(latestPreviewPending_);
        }
        try {
            if (task) task();
        } catch (...) {
            // The UI-owned closure is responsible for publishing a terminal
            // failure. The persistent transport must survive an unexpected
            // exception so a later latest request can still execute.
        }
    }
}

void EditWorkspaceRuntime::SetWindowAlive(bool alive) {
    prepareGate_.SetWindowAlive(alive);
}

void EditWorkspaceRuntime::SetClosing(bool closing) {
    prepareGate_.SetClosing(closing);
    closing_.store(closing, std::memory_order_release);
    if (closing) CancelRestoreRequest();
}

EditWorkspaceRuntime::RestoreRequestToken EditWorkspaceRuntime::BeginRestoreRequest() noexcept {
    return BeginRestoreRequest(contextEpoch_.load(std::memory_order_acquire));
}

EditWorkspaceRuntime::RestoreRequestToken EditWorkspaceRuntime::BeginRestoreRequest(
    std::uint64_t sourceRevision) noexcept {
    // Publish the active marker last so a worker cannot observe a partially
    // initialized request while the UI replaces an existing one.
    restoreRequestActive_.store(false, std::memory_order_release);
    const std::uint64_t generation = restoreGeneration_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    const std::uint64_t requestId = activeRestoreRequestId_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    activeRestoreSourceRevision_.store(sourceRevision, std::memory_order_release);
    restoreRequestActive_.store(true, std::memory_order_release);
    return RestoreRequestToken{requestId, generation, sourceRevision};
}

std::uint64_t EditWorkspaceRuntime::BeginPreviewInteraction() noexcept {
    interactionInput_.reset();
    const std::uint64_t epoch =
        previewInteractionEpoch_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    previewInteractionActive_.store(true, std::memory_order_release);
    return epoch;
}

void EditWorkspaceRuntime::EndPreviewInteraction() noexcept {
    interactionInput_.reset();
    previewInteractionActive_.store(false, std::memory_order_release);
    previewInteractionEpoch_.fetch_add(1u, std::memory_order_acq_rel);
}

bool EditWorkspaceRuntime::IsPreviewInteractionCurrent(std::uint64_t epoch) const noexcept {
    return epoch != 0u &&
        previewInteractionActive_.load(std::memory_order_acquire) &&
        epoch == previewInteractionEpoch_.load(std::memory_order_acquire);
}

void EditWorkspaceRuntime::CancelPreviewRequest() noexcept {
    // Keep request ids monotonic even though there is no active request after
    // cancellation. The next BeginRestoreRequest receives exactly this
    // barrier value, while every late result from the retired request is
    // strictly below it.
    const std::uint64_t activeRequestId =
        activeRestoreRequestId_.load(std::memory_order_acquire);
    const std::uint64_t barrier = activeRequestId ==
            (std::numeric_limits<std::uint64_t>::max)()
        ? activeRequestId : activeRequestId + 1u;
    auto lastPresented = lastPresentedPreviewRequestId_.load(std::memory_order_acquire);
    while (lastPresented < barrier &&
           !lastPresentedPreviewRequestId_.compare_exchange_weak(
               lastPresented, barrier, std::memory_order_acq_rel,
               std::memory_order_acquire)) {}

    restoreRequestActive_.store(false, std::memory_order_release);
    restoreGeneration_.fetch_add(1u, std::memory_order_acq_rel);
    activeRestoreSourceRevision_.store(0u, std::memory_order_release);
    std::function<void()> pending;
    {
        std::lock_guard<std::mutex> lock(latestPreviewMutex_);
        pending = std::move(latestPreviewPending_);
    }
}

void EditWorkspaceRuntime::CancelRestoreRequest() noexcept {
    CancelPreviewRequest();
    EndPreviewInteraction();
}

bool EditWorkspaceRuntime::CompleteRestoreRequest(
    const RestoreRequestToken& token) noexcept {
    // Completion is a UI-owner operation. Worker threads only call the
    // atomic-only IsRestoreRequestCurrent() predicate; Begin/Cancel/Complete
    // are serialized by the existing workspace owner.
    if (!IsRestoreRequestCurrent(token)) return false;
    restoreRequestActive_.store(false, std::memory_order_release);
    activeRestoreSourceRevision_.store(0u, std::memory_order_release);
    return true;
}

bool EditWorkspaceRuntime::IsRestoreRequestCurrent(
    const RestoreRequestToken& token) const noexcept {
    // This method is called by Restore workers. Workspace/session fields are
    // UI-owned and may be changing concurrently; currentness here is strictly
    // the atomic request identity published by the runtime owner.
    return restoreRequestActive_.load(std::memory_order_acquire) && token.Valid() &&
        token.generation == restoreGeneration_.load(std::memory_order_acquire) &&
        token.requestId == activeRestoreRequestId_.load(std::memory_order_acquire) &&
        token.sourceRevision == activeRestoreSourceRevision_.load(std::memory_order_acquire);
}

bool EditWorkspaceRuntime::CanCommitRestore(
    const RestoreRequestToken& token,
    const std::wstring& sourcePath) const noexcept {
    if (!IsRestoreRequestCurrent(token)) return false;
    // This is the UI-owner boundary. Revalidate the mutable session/workspace
    // identity and the original-preview lifetime before accepting worker data.
    return session_.Active() && !closing_.load(std::memory_order_acquire) &&
        sourcePath_ == sourcePath &&
        token.sourceRevision == contextEpoch_.load(std::memory_order_acquire);
}

bool EditWorkspaceRuntime::CanCommitInteractivePreview(
    const RestoreRequestToken& token,
    std::uint64_t interactionEpoch,
    const std::wstring& sourcePath,
    const FileIdentityRecord& sourceIdentity,
    DocumentId docId,
    std::uint64_t contextEpoch) const noexcept {
    if (!IsPreviewInteractionCurrent(interactionEpoch) || !token.Valid()) return false;
    if (token.requestId < lastPresentedPreviewRequestId_.load(std::memory_order_acquire)) {
        return false;
    }
    if (!active_ || !session_.Active() || closing_.load(std::memory_order_acquire)) return false;
    if (contextEpoch == 0u || contextEpoch != contextEpoch_.load(std::memory_order_acquire) ||
        token.sourceRevision != contextEpoch) {
        return false;
    }
    if (sourcePath_ != sourcePath || docId != document_.Id()) return false;
    if (sourceIdentity.valid != sourceIdentity_.valid) return false;
    return !sourceIdentity.valid || SameFileIdentity(sourceIdentity, sourceIdentity_);
}

void EditWorkspaceRuntime::MarkPreviewPresented(const RestoreRequestToken& token) noexcept {
    if (!token.Valid()) return;
    auto lastPresented = lastPresentedPreviewRequestId_.load(std::memory_order_acquire);
    while (lastPresented < token.requestId &&
           !lastPresentedPreviewRequestId_.compare_exchange_weak(
               lastPresented, token.requestId, std::memory_order_acq_rel,
               std::memory_order_acquire)) {}
}

RenderedPreviewCacheKey EditWorkspaceRuntime::MakePreviewKey(std::uint32_t stageOrVariant) const {
    RenderedPreviewCacheKey key;
    key.documentId = document_.Id();
    key.historyNodeId = session_.CurrentHistoryNodeId();
    key.stateVersion = session_.StateVersion();
    key.stageOrVariant = stageOrVariant;
    key.maskContentId = session_.State().mask.ContentId();
    key.contextEpoch = contextEpoch_.load(std::memory_order_acquire);
    return key;
}

RenderedPreviewCacheKey EditWorkspaceRuntime::MakePreviewKey(const EditSessionRenderOptions& options) const {
    return MakePreviewKey(options.applyCropTransform ? 1u : 0u);
}

std::shared_ptr<DecodedImage> EditWorkspaceRuntime::LookupRenderedPreview(const RenderedPreviewCacheKey& key) {
    std::lock_guard<std::mutex> lock(previewCacheMutex_);
    const auto it = previewCache_.find(key);
    if (it == previewCache_.end()) return nullptr;
    it->second.lastUse = ++previewCacheUseCounter_;
    return it->second.image;
}

void EditWorkspaceRuntime::StoreRenderedPreview(
    const RenderedPreviewCacheKey& key,
    std::shared_ptr<DecodedImage> image) {
    if (!image) return;
    const std::size_t imageBytes = ImageByteSize(image);
    std::lock_guard<std::mutex> lock(previewCacheMutex_);
    RecalculateRenderedPreviewCacheBytesLocked();
    const auto it = previewCache_.find(key);
    if (it != previewCache_.end()) {
        previewCacheBytes_ = previewCacheBytes_ >= it->second.byteSize
            ? previewCacheBytes_ - it->second.byteSize : 0u;
        it->second.image = std::move(image);
        it->second.byteSize = imageBytes;
        it->second.lastUse = ++previewCacheUseCounter_;
        previewCacheBytes_ += imageBytes;
    } else {
        RenderedPreviewCacheEntry entry;
        entry.key = key;
        entry.image = std::move(image);
        entry.byteSize = imageBytes;
        entry.lastUse = ++previewCacheUseCounter_;
        previewCacheBytes_ += imageBytes;
        previewCache_.emplace(key, std::move(entry));
    }
    while (previewCacheBytes_ > previewCacheBudget_ && previewCache_.size() > 1u) {
        auto oldest = previewCache_.begin();
        for (auto iter = previewCache_.begin(); iter != previewCache_.end(); ++iter) {
            if (iter->second.lastUse < oldest->second.lastUse) {
                oldest = iter;
            }
        }
        previewCacheBytes_ = previewCacheBytes_ >= oldest->second.byteSize
            ? previewCacheBytes_ - oldest->second.byteSize : 0u;
        previewCache_.erase(oldest);
    }
}

void EditWorkspaceRuntime::ClearRenderedPreviewCache() {
    std::lock_guard<std::mutex> lock(previewCacheMutex_);
    previewCache_.clear();
    previewCacheBytes_ = 0u;
    colorToggleCache_ = {};
}

namespace {
std::uint32_t ColorToggleOptionsVariant(const EditSessionRenderOptions& options) noexcept {
    return (options.applyCropTransform ? 1u : 0u) |
           (options.applyAnnotations ? 2u : 0u) |
           (options.boundedCanvasDraftPreview ? 4u : 0u);
}

EditSessionState StripColorToggleFlags(const EditSessionState& state) {
    EditSessionState stripped = state;
    stripped.convertToCmyk = false;
    stripped.convertToRgb = false;
    return stripped;
}
}  // namespace

std::shared_ptr<DecodedImage> EditWorkspaceRuntime::LookupColorTogglePreview(
    const EditSessionState& state,
    const EditSessionRenderOptions& options,
    bool targetCmyk,
    ColorToggleStateEqualFn stateEqual) const {
    if (!stateEqual) return nullptr;
    const std::uint32_t variant = ColorToggleOptionsVariant(options);
    const EditSessionState base = StripColorToggleFlags(state);
    std::lock_guard<std::mutex> lock(previewCacheMutex_);
    if (!colorToggleCache_.valid || colorToggleCache_.optionsVariant != variant ||
        !stateEqual(base, colorToggleCache_.baseState)) {
        return nullptr;
    }
    return targetCmyk ? colorToggleCache_.cmykPreview : colorToggleCache_.rgbPreview;
}

void EditWorkspaceRuntime::StoreColorTogglePreview(
    const EditSessionState& state,
    const EditSessionRenderOptions& options,
    bool targetCmyk,
    std::shared_ptr<DecodedImage> image,
    ColorToggleStateEqualFn stateEqual) {
    if (!image || !stateEqual) return;
    const std::uint32_t variant = ColorToggleOptionsVariant(options);
    EditSessionState base = StripColorToggleFlags(state);
    std::lock_guard<std::mutex> lock(previewCacheMutex_);
    if (!colorToggleCache_.valid || colorToggleCache_.optionsVariant != variant ||
        !stateEqual(base, colorToggleCache_.baseState)) {
        colorToggleCache_ = {};
        colorToggleCache_.valid = true;
        colorToggleCache_.baseState = std::move(base);
        colorToggleCache_.optionsVariant = variant;
    }
    if (targetCmyk) colorToggleCache_.cmykPreview = std::move(image);
    else colorToggleCache_.rgbPreview = std::move(image);
}

void EditWorkspaceRuntime::TrimRenderedPreviewCache(std::size_t targetBudgetBytes) {
    std::lock_guard<std::mutex> lock(previewCacheMutex_);
    RecalculateRenderedPreviewCacheBytesLocked();
    while (previewCacheBytes_ > targetBudgetBytes && !previewCache_.empty()) {
        auto oldest = previewCache_.begin();
        for (auto iter = previewCache_.begin(); iter != previewCache_.end(); ++iter) {
            if (iter->second.lastUse < oldest->second.lastUse) {
                oldest = iter;
            }
        }
        previewCacheBytes_ = previewCacheBytes_ >= oldest->second.byteSize
            ? previewCacheBytes_ - oldest->second.byteSize : 0u;
        previewCache_.erase(oldest);
    }
    if (targetBudgetBytes == 0u) {
        colorToggleCache_ = {};
    }
}

void EditWorkspaceRuntime::RecalculateRenderedPreviewCacheBytesLocked() noexcept {
    previewCacheBytes_ = 0u;
    for (auto& entry : previewCache_) {
        entry.second.byteSize = ImageByteSize(entry.second.image);
        previewCacheBytes_ += entry.second.byteSize;
    }
}

void EditWorkspaceRuntime::RecalculateRenderedPreviewCacheBytes() noexcept {
    std::lock_guard<std::mutex> lock(previewCacheMutex_);
    RecalculateRenderedPreviewCacheBytesLocked();
}

std::size_t EditWorkspaceRuntime::RenderedPreviewCacheBytes() const noexcept {
    std::lock_guard<std::mutex> lock(previewCacheMutex_);
    // Read the shared payload directly so callers cannot observe a stale
    // accounting value when displayPixels was prepared after insertion.
    std::size_t total = 0u;
    for (const auto& entry : previewCache_) total += ImageByteSize(entry.second.image);
    return total;
}

bool EditWorkspaceRuntime::IsPreviewCurrent(
    std::uint64_t generation,
    std::uint64_t contextEpoch,
    const FileIdentityRecord& sourceIdentity,
    DocumentId docId,
    std::uint64_t stateVersion) const noexcept {
    if (!session_.Active()) return false;
    if (generation != previewGeneration_.load(std::memory_order_acquire)) return false;
    if (contextEpoch != contextEpoch_.load(std::memory_order_acquire)) return false;
    if (sourceIdentity.valid != sourceIdentity_.valid) return false;
    if (sourceIdentity.valid && !SameFileIdentity(sourceIdentity, sourceIdentity_)) return false;
    if (docId != document_.Id()) return false;
    if (stateVersion != session_.StateVersion()) return false;
    return true;
}

std::wstring EditWorkspaceRuntime::MakeGpuPreviewKey(const EditSessionRenderOptions& options) const {
    return MakeGpuPreviewKey(
        document_.Id(),
        session_.CurrentHistoryNodeId(),
        session_.StateVersion(),
        options.applyCropTransform ? 1u : 0u,
        session_.State().mask.ContentId(),
        contextEpoch_.load(std::memory_order_acquire));
}

std::wstring EditWorkspaceRuntime::MakeGpuPreviewKey(
    DocumentId docId,
    std::uint64_t historyNodeId,
    std::uint64_t stateVersion,
    std::uint32_t stageOrVariant,
    std::uint64_t maskContentId,
    std::uint64_t contextEpoch) {
    return L"edit-preview://" +
        std::to_wstring(docId.value) +
        L"/node/" + std::to_wstring(historyNodeId) +
        L"/v/" + std::to_wstring(stateVersion) +
        L"/stage/" + std::to_wstring(stageOrVariant) +
        L"/mask/" + std::to_wstring(maskContentId) +
        L"/epoch/" + std::to_wstring(contextEpoch);
}

bool EditWorkspaceRuntime::IsGpuPreviewKey(const std::wstring& key) noexcept {
    constexpr wchar_t kPrefix[] = L"edit-preview://";
    constexpr std::size_t kPrefixLen = 15u;
    return key.size() >= kPrefixLen && key.compare(0, kPrefixLen, kPrefix) == 0;
}

}  // namespace fasticc
