#pragma once

#include "edit_recipe.h"
#include "edit_session.h"
#include "edit_commit_coordinator.h"
#include "file_identity.h"
#include "image_types.h"
#include "path_utils.h"
#include "settings.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fasticc {

struct RecipeSaveAsyncResult {
    std::uint64_t generation = 0u;
    std::uint64_t recipeRevision = 0u;
    std::shared_ptr<std::atomic<std::uint64_t>> latestGenerationToken;
    std::wstring sourcePath;
    std::wstring renderSourcePath;
    std::shared_ptr<DecodedImage> recipeSource;
    std::shared_ptr<DecodedImage> undoPreview;
    std::shared_ptr<DecodedImage> pendingPreview;
    EditRecipe recipe;
    bool editSessionSave = false;
    std::uint64_t editCommitId = 0u;
    EditCommitRequest editCommitRequest{};
    EditSessionState editSessionState{};
    DocumentSession::DocumentSessionSnapshot editSessionSnapshot{};
    AppSettings saveSettings;
    std::shared_ptr<DecodedImage> rendered;
    bool notifyUser = true;
    bool cropOutput = false;
    bool overwriteRequested = false;
    SaveCopyOptions copyOptions{};
    bool diskSaveAttempted = false;
    bool diskSaved = false;
    // Replacement was refused during metadata validation, before moving the source.
    bool replacementMetadataRejected = false;
    bool completionUndelivered = false;
    std::wstring outputPath;
    FileIdentityRecord sourceFileIdentity{};
    FileIdentityRecord committedIdentity{};
    SourceRevisionToken sourceToken{};
    std::wstring backupPath;
    bool sourceRecycledAfterConversion = false;
    std::wstring warning;
    std::wstring error;
};

struct FailedRecipeSaveSnapshot {
    std::wstring sourcePath;
    std::shared_ptr<DecodedImage> recipeSource;
    std::shared_ptr<DecodedImage> undoPreview;
    EditRecipe recipe;
    FileIdentityRecord sourceFileIdentity{};
    bool cropOutput = false;
    bool overwriteRequested = false;
    SaveCopyOptions copyOptions{};
    bool editSessionSave = false;
    std::wstring renderSourcePath;
    EditSessionState editSessionState{};
    EditCommitRequest editCommitRequest{};
    std::shared_ptr<DecodedImage> previewImage;
    std::wstring lastError;
    std::uint64_t failureId = 0u;
    std::uint64_t sessionRevision = 0u;
    AppSettings saveSettings{};
    bool hasSaveSettings = false;
    SourceRevisionToken sourceToken{};
    DocumentSession::DocumentSessionSnapshot editSessionSnapshot{};
};

struct RecipeSaveSubmissionAuthority {
    std::uint64_t generation = 0u;
    std::shared_ptr<std::atomic<std::uint64_t>> token;
    // The caller's existing logical source identity.  Save lifecycle maps use
    // this key rather than manufacturing a lower-cased pathname.
    LogicalPathKey sourceKey;
};

struct RecipeSaveCompletionAccounting {
    unsigned int remaining = 0u;
    bool latestForSource = false;
    // If the exact request still owned a post action when it retired, the UI
    // must retire the corresponding presentation authority as well.
    std::uint64_t retiredPostActionAuthority = 0u;
    // False means that this exact request was already accounted (or was never
    // owned by this runtime).  Callers must not decrement UI state again.
    bool accounted = false;
};

struct RecipeSavePostActionRegistration {
    std::uint64_t generation = 0u;
    std::uint64_t revision = 0u;
    std::uint64_t authority = 0u;
    EditCommitPostAction action{};
};

struct RecipeSaveDrainPostActionRegistration {
    std::uint64_t authority = 0u;
    EditCommitPostAction action{};
};

// The save owner is the authority for the request lifecycle.  In particular,
// the file transaction is deliberately not asked to interpret a generation
// token: TryBeginCommit() serializes cancellation with the transition into the
// irreversible file operation.
enum class RecipeSaveRequestState {
    Queued,
    Rendering,
    ReadyToCommit,
    Committing,
    Committed,
    Failed,
    Cancelled,
    Retired,
    Undelivered
};

enum class RecipeSaveCommitDecision {
    Started,
    Cancelled,
    Stale,
    AlreadyCommitting,
    AlreadyTerminal
};

enum class RecipeSaveCancellationDecision {
    Cancelled,
    CommitInProgress,
    AlreadyTerminal,
    NotFound
};

enum class RecipeSaveTerminalKind {
    Success,
    Failed,
    Cancelled,
    Retired,
    Undelivered
};

struct RecipeSaveTerminalRecord {
    std::wstring sourcePath;
    std::uint64_t generation = 0u;
    std::uint64_t recipeRevision = 0u;
    RecipeSaveTerminalKind kind = RecipeSaveTerminalKind::Undelivered;
};

struct RecipeSaveRequestSnapshot {
    RecipeSaveRequestState state = RecipeSaveRequestState::Retired;
    bool cancellationRequested = false;
};

// Deterministic admission failure injection for runtime tests. This per-call
// option has no persistent state and is never used by production callers.
enum class RecipeSavePreparationFault {
    None,
    BeforeRequestRecord,
    AfterRequestRecord
};

enum class RecipeSaveAdmissionFault {
    None,
    BeforeQueueInsert,
    AfterQueueInsert,
    AfterRevisionReservation,
    AfterLatestReservation,
    AfterPostActionReservation
};

// Per-call deterministic injection for completion queue allocation failures.
// No persistent fault state is carried into production.
enum class RecipeSaveTerminalFault {
    None,
    BeforeQueueInsert
};

// Owns asynchronous edit-recipe disk-save scheduling/accounting. ViewerApp still
// performs the actual full-resolution render and Win32/WIC disk commit, but it
// no longer receives mutable queue/thread/generation/failure containers.
class RecipeSaveRuntime {
private:
    struct RecipeSaveRequestRecord {
        std::wstring sourcePath;
        LogicalPathKey sourceKey;
        std::uint64_t generation = 0u;
        std::uint64_t recipeRevision = 0u;
        std::shared_ptr<std::atomic<std::uint64_t>> token;
        RecipeSaveRequestState state = RecipeSaveRequestState::Queued;
        bool cancellationRequested = false;
        bool terminalQueued = false;
        bool accounted = false;
        bool enqueued = false;
        FileIdentityRecord sourceFileIdentity{};
        std::shared_ptr<DecodedImage> pendingPreview;
    };

    std::atomic<std::uint64_t> generation_{0u};
    mutable std::mutex stateMutex_;
    std::unordered_map<LogicalPathKey, std::shared_ptr<std::atomic<std::uint64_t>>> generationTokens_;
    // One record per active/pending request.  AccountCompletion/terminal
    // consumption and queue-drop retirement erase it, so this is bounded by
    // the runtime's in-flight save population rather than by total history.
    std::unordered_map<std::uint64_t, RecipeSaveRequestRecord> requests_;
    std::deque<RecipeSaveTerminalRecord> terminalRecords_;
    std::atomic<unsigned int> pendingCount_{0u};
    std::unordered_map<LogicalPathKey, std::uint64_t> queuedRevisions_;
    std::unordered_map<LogicalPathKey, std::uint64_t> latestGenerationBySource_;
    std::unordered_map<LogicalPathKey, RecipeSavePostActionRegistration> pendingPostActions_;
    std::optional<RecipeSaveDrainPostActionRegistration> drainPostAction_;
    // Failed snapshots use the same logical source authority as active save
    // lifecycle maps.  The snapshot retains its original sourcePath only as
    // the display/file-operation spelling.
    std::unordered_map<LogicalPathKey, FailedRecipeSaveSnapshot> failedSaves_;
    std::uint64_t nextFailureId_ = 1u;
    // A failed PostMessage still owns the complete save result.  Keep the
    // original payload in this owner-local queue until the UI consumes it so
    // backupPath, diskSaved and diagnostic fields cannot be lost with the
    // transport failure.  Producers and consumers synchronize through
    // stateMutex_; the queue never exposes UI maps to the worker.
    std::deque<std::unique_ptr<RecipeSaveAsyncResult>> undeliveredResults_;
    std::deque<std::unique_ptr<RecipeSaveAsyncResult>> queue_;
    mutable std::mutex queueMutex_;
    std::condition_variable queueCondition_;
    std::thread worker_;
    bool stopWorker_ = false;

    static bool IsTerminalState(RecipeSaveRequestState state) noexcept {
        return state == RecipeSaveRequestState::Committed ||
            state == RecipeSaveRequestState::Failed ||
            state == RecipeSaveRequestState::Cancelled ||
            state == RecipeSaveRequestState::Retired ||
            state == RecipeSaveRequestState::Undelivered;
    }

    static RecipeSaveRequestState StateForTerminal(RecipeSaveTerminalKind kind) noexcept {
        switch (kind) {
            case RecipeSaveTerminalKind::Success:
                return RecipeSaveRequestState::Committed;
            case RecipeSaveTerminalKind::Failed:
                return RecipeSaveRequestState::Failed;
            case RecipeSaveTerminalKind::Cancelled:
                return RecipeSaveRequestState::Cancelled;
            case RecipeSaveTerminalKind::Retired:
                return RecipeSaveRequestState::Retired;
            case RecipeSaveTerminalKind::Undelivered:
                return RecipeSaveRequestState::Undelivered;
        }
        return RecipeSaveRequestState::Retired;
    }

    void DecrementPendingCount() noexcept {
        unsigned int current = pendingCount_.load(std::memory_order_acquire);
        while (current != 0u && !pendingCount_.compare_exchange_weak(
            current, current - 1u, std::memory_order_acq_rel, std::memory_order_acquire)) {
        }
    }

    void DecrementPendingCount(std::size_t amount) noexcept {
        while (amount != 0u) {
            unsigned int current = pendingCount_.load(std::memory_order_acquire);
            if (current == 0u) return;
            const unsigned int step = static_cast<unsigned int>(
                amount < current ? amount : current);
            if (pendingCount_.compare_exchange_weak(
                    current, current - step, std::memory_order_acq_rel,
                    std::memory_order_acquire)) {
                return;
            }
        }
    }

    static LogicalPathKey ResolveSourceKey(
        const std::wstring& source,
        const LogicalPathKey* known = nullptr) {
        if (known && !known->empty()) return *known;
        auto key = MakeLogicalPathKey(source, FullPath(L"."));
        // Keep malformed/unsupported spellings distinct without inventing a
        // case-folded alias.  Valid production paths are supplied with the
        // FolderBrowse/FileIdentity logical key by the caller.
        return key.empty() ? LogicalPathKey::PresentationToken(source) : key;
    }

    static bool RequestMatchesSource(
        const RecipeSaveRequestRecord& request,
        const std::wstring& source) {
        if (request.sourcePath == source) return true;
        if (!request.sourceKey.empty()) {
            const auto key = MakeLogicalPathKey(
                source, FullPath(L"."), request.sourceKey.CasePolicy());
            if (!key.empty() && key == request.sourceKey) return true;
        }
        return ResolveSourceKey(source) == request.sourceKey;
    }

    static void InvalidateExactGenerationLocked(
        const RecipeSaveRequestRecord& request) noexcept {
        if (!request.token) return;
        std::uint64_t expected = request.generation;
        request.token->compare_exchange_strong(expected, 0u,
            std::memory_order_acq_rel, std::memory_order_acquire);
    }

    void ReleaseUnusedTokenLocked(const LogicalPathKey& sourceKey) {
        if (latestGenerationBySource_.find(sourceKey) != latestGenerationBySource_.end()) return;
        for (const auto& entry : requests_) {
            if (entry.second.sourceKey == sourceKey) return;
        }
        generationTokens_.erase(sourceKey);
    }

    // Remove only bookkeeping owned by this exact generation.  A newer
    // request or a Committing request may still own the same logical source.
    void ClearGenerationBookkeepingLocked(
        const RecipeSaveRequestRecord& request,
        std::uint64_t generation,
        bool clearPostAction) {
        const auto latest = latestGenerationBySource_.find(request.sourceKey);
        const bool ownsLatest = latest != latestGenerationBySource_.end() &&
            latest->second == generation;
        if (ownsLatest) {
            latestGenerationBySource_.erase(latest);
            // A newer unqueued reservation must keep the shared token alive,
            // even when this admitted request completes first.
            const bool hasReservation = std::any_of(requests_.begin(), requests_.end(),
                [&](const auto& item) {
                    return item.first != generation && !item.second.enqueued &&
                        item.second.sourceKey == request.sourceKey;
                });
            if (!hasReservation) generationTokens_.erase(request.sourceKey);
            const auto queued = queuedRevisions_.find(request.sourceKey);
            if (queued != queuedRevisions_.end() &&
                queued->second == request.recipeRevision) {
                queuedRevisions_.erase(queued);
            }
        }
        if (clearPostAction) {
            const auto action = pendingPostActions_.find(request.sourceKey);
            if (action != pendingPostActions_.end() &&
                action->second.generation == generation &&
                action->second.revision == request.recipeRevision) {
                pendingPostActions_.erase(action);
            }
        }
    }

    RecipeSaveCompletionAccounting AccountCompletionLocked(
        const std::wstring& source,
        std::uint64_t generation,
        std::uint64_t recipeRevision,
        RecipeSaveTerminalKind kind,
        bool clearPostAction) {
        RecipeSaveCompletionAccounting accounting;
        accounting.remaining = pendingCount_.load(std::memory_order_acquire);
        const auto found = requests_.find(generation);
        if (found == requests_.end() || !RequestMatchesSource(found->second, source) ||
            found->second.recipeRevision != recipeRevision || !found->second.enqueued ||
            found->second.accounted) {
            return accounting;
        }

        auto& request = found->second;
        request.accounted = true;
        if (kind != RecipeSaveTerminalKind::Undelivered ||
            !IsTerminalState(request.state)) {
            request.state = StateForTerminal(kind);
        }
        const auto latest = latestGenerationBySource_.find(request.sourceKey);
        accounting.latestForSource = latest != latestGenerationBySource_.end() &&
            latest->second == generation;
        if (clearPostAction) {
            const auto action = pendingPostActions_.find(request.sourceKey);
            if (action != pendingPostActions_.end() &&
                action->second.generation == generation &&
                action->second.revision == recipeRevision) {
                accounting.retiredPostActionAuthority = action->second.authority;
                pendingPostActions_.erase(action);
            }
        }
        if (accounting.latestForSource) {
            ClearGenerationBookkeepingLocked(
                request, generation, false);
        }
        unsigned int current = pendingCount_.load(std::memory_order_acquire);
        while (current != 0u && !pendingCount_.compare_exchange_weak(
            current, current - 1u, std::memory_order_acq_rel,
            std::memory_order_acquire)) {
        }
        if (current != 0u) accounting.remaining = current - 1u;
        accounting.accounted = true;
        requests_.erase(found);
        return accounting;
    }

public:
    unsigned int PendingCount() const noexcept {
        return pendingCount_.load(std::memory_order_acquire);
    }
    bool HasPending() const noexcept { return PendingCount() != 0u; }

    bool IsRevisionQueued(
        const std::wstring& source,
        std::uint64_t revision,
        const LogicalPathKey& knownKey = {}) const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const auto found = queuedRevisions_.find(ResolveSourceKey(source, &knownKey));
        return found != queuedRevisions_.end() && found->second == revision;
    }

    // Return the authority for the current queued/terminal-but-unaccounted
    // submission of this logical source and revision.  Callers that coalesce
    // an already queued revision need the exact generation so their UI
    // projection can remain bound to the existing request.
    std::optional<RecipeSaveSubmissionAuthority> CurrentSubmissionAuthority(
        const std::wstring& source,
        std::uint64_t revision,
        const LogicalPathKey& knownKey = {}) const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const LogicalPathKey sourceKey = ResolveSourceKey(source, &knownKey);
        const auto queued = queuedRevisions_.find(sourceKey);
        if (queued == queuedRevisions_.end() || queued->second != revision) {
            return std::nullopt;
        }
        const auto latest = latestGenerationBySource_.find(sourceKey);
        if (latest == latestGenerationBySource_.end() || latest->second == 0u) {
            return std::nullopt;
        }
        const auto request = requests_.find(latest->second);
        if (request == requests_.end() || request->second.sourceKey != sourceKey ||
            request->second.recipeRevision != revision) {
            return std::nullopt;
        }
        return RecipeSaveSubmissionAuthority{
            request->second.generation, request->second.token, request->second.sourceKey};
    }

    bool HasQueuedSource(
        const std::wstring& source,
        const LogicalPathKey& knownKey = {}) const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return queuedRevisions_.find(ResolveSourceKey(source, &knownKey)) !=
            queuedRevisions_.end();
    }

    std::shared_ptr<DecodedImage> PendingPreviewForSource(
        const std::wstring& source,
        const FileIdentityRecord& currentIdentity,
        const LogicalPathKey& knownKey = {}) const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const LogicalPathKey sourceKey = ResolveSourceKey(source, &knownKey);
        const auto latest = latestGenerationBySource_.find(sourceKey);
        if (latest == latestGenerationBySource_.end() || latest->second == 0u) {
            return nullptr;
        }
        const auto found = requests_.find(latest->second);
        if (found == requests_.end() || IsTerminalState(found->second.state) ||
            found->second.cancellationRequested || !found->second.pendingPreview) {
            return nullptr;
        }
        if (!MatchesStableFileIdentity(
                found->second.sourceFileIdentity, currentIdentity)) {
            return nullptr;
        }
        return found->second.pendingPreview;
    }

    std::optional<RecipeSaveRequestSnapshot> RequestSnapshot(
        std::uint64_t generation) const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const auto found = requests_.find(generation);
        if (found == requests_.end()) return std::nullopt;
        return RecipeSaveRequestSnapshot{found->second.state,
            found->second.cancellationRequested};
    }

    bool AttachPostActionToLatest(
        const std::wstring& source,
        std::uint64_t revision,
        const EditCommitPostAction& action,
        std::uint64_t authority,
        const LogicalPathKey& knownKey = {}) {
        if (action.kind == EditCommitPostActionKind::None || authority == 0u) return false;
        std::lock_guard<std::mutex> lock(stateMutex_);
        const LogicalPathKey sourceKey = ResolveSourceKey(source, &knownKey);
        const auto queued = queuedRevisions_.find(sourceKey);
        const auto generation = latestGenerationBySource_.find(sourceKey);
        if (queued == queuedRevisions_.end() || queued->second != revision ||
            generation == latestGenerationBySource_.end() || generation->second == 0u) {
            return false;
        }
        pendingPostActions_[sourceKey] = RecipeSavePostActionRegistration{
            generation->second, revision, authority, action};
        return true;
    }

    std::optional<std::uint64_t> PendingPostActionAuthority(
        const std::wstring& source,
        const LogicalPathKey& knownKey = {}) const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const auto found = pendingPostActions_.find(ResolveSourceKey(source, &knownKey));
        if (found == pendingPostActions_.end() || found->second.authority == 0u) {
            return std::nullopt;
        }
        return found->second.authority;
    }

    std::optional<RecipeSavePostActionRegistration> TakePostAction(
        const std::wstring& source,
        std::uint64_t generation,
        std::uint64_t revision,
        const LogicalPathKey& knownKey = {}) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const auto found = pendingPostActions_.find(ResolveSourceKey(source, &knownKey));
        if (found == pendingPostActions_.end() || found->second.generation != generation ||
            found->second.revision != revision) {
            return std::nullopt;
        }
        RecipeSavePostActionRegistration action = std::move(found->second);
        pendingPostActions_.erase(found);
        return action;
    }

    bool ArmDrainPostAction(
        const EditCommitPostAction& action,
        std::uint64_t authority) {
        if (action.kind == EditCommitPostActionKind::None || authority == 0u || !HasPending()) return false;
        std::lock_guard<std::mutex> lock(stateMutex_);
        drainPostAction_ = RecipeSaveDrainPostActionRegistration{authority, action};
        return true;
    }

    std::optional<RecipeSaveDrainPostActionRegistration> TakeDrainPostActionIfDrained(
        unsigned int remaining) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (remaining != 0u || !drainPostAction_) return std::nullopt;
        RecipeSaveDrainPostActionRegistration action = std::move(*drainPostAction_);
        drainPostAction_.reset();
        return action;
    }

    bool HasDrainPostAction() const noexcept {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return drainPostAction_.has_value();
    }

    void CancelPostActions() {
        std::lock_guard<std::mutex> lock(stateMutex_);
        pendingPostActions_.clear();
        drainPostAction_.reset();
    }

    // BeginSubmission is a preparation-only reservation. In particular it must
    // not publish the token, cancel an older task or consume its post action.
    // Ownership transfers only when EnqueueLatest has allocated all containers.
    RecipeSaveSubmissionAuthority BeginSubmission(
        const std::wstring& source, std::uint64_t revision) {
        return BeginSubmission(source, revision, LogicalPathKey{});
    }

    RecipeSaveSubmissionAuthority BeginSubmission(
        const std::wstring& source,
        std::uint64_t revision,
        const LogicalPathKey& knownKey,
        RecipeSavePreparationFault fault = RecipeSavePreparationFault::None) {
        RecipeSaveSubmissionAuthority authority;
        authority.generation = generation_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
        authority.sourceKey = ResolveSourceKey(source, &knownKey);
        std::lock_guard<std::mutex> lock(stateMutex_);
        bool insertedToken = false;
        bool insertedRequest = false;
        try {
            auto found = generationTokens_.find(authority.sourceKey);
            if (found == generationTokens_.end()) {
                auto token = std::make_shared<std::atomic<std::uint64_t>>(0u);
                const auto inserted = generationTokens_.emplace(authority.sourceKey, token);
                found = inserted.first;
                insertedToken = inserted.second;
            }
            authority.token = found->second;
            if (fault == RecipeSavePreparationFault::BeforeRequestRecord) throw std::bad_alloc();
            insertedRequest = requests_.emplace(authority.generation, RecipeSaveRequestRecord{
                source, authority.sourceKey, authority.generation, revision, authority.token,
                RecipeSaveRequestState::Queued, false, false, false, false}).second;
            if (!insertedRequest || fault == RecipeSavePreparationFault::AfterRequestRecord)
                throw std::bad_alloc();
        } catch (...) {
            if (insertedRequest) requests_.erase(authority.generation);
            if (insertedToken) generationTokens_.erase(authority.sourceKey);
            throw;
        }
        return authority;
    }

    template <typename SamePath>
    bool EnqueueLatest(
        std::unique_ptr<RecipeSaveAsyncResult> result,
        SamePath&& samePath,
        RecipeSaveAdmissionFault fault = RecipeSaveAdmissionFault::None,
        const RecipeSavePostActionRegistration* postAction = nullptr) {
        if (!result) return false;
        if (postAction && (postAction->generation != result->generation ||
            postAction->revision != result->recipeRevision ||
            postAction->authority == 0u ||
            postAction->action.kind == EditCommitPostActionKind::None)) return false;
        // Copy the action before entering the admission critical section.
        std::optional<RecipeSavePostActionRegistration> preparedAction;
        if (postAction) preparedAction = *postAction;
        const auto generation = result->generation;
        {
            // Always take queueMutex_ before stateMutex_, like the retry path.
            std::lock_guard<std::mutex> queueLock(queueMutex_);
            std::lock_guard<std::mutex> stateLock(stateMutex_);
            const auto request = requests_.find(generation);
            if (request == requests_.end() ||
                !RequestMatchesSource(request->second, result->sourcePath) ||
                request->second.recipeRevision != result->recipeRevision ||
                IsTerminalState(request->second.state) || request->second.enqueued) return false;
            const LogicalPathKey sourceKey = request->second.sourceKey;
            const auto latest = latestGenerationBySource_.find(sourceKey);
            // An older prepared reservation must not replace a request that
            // published first (including one that has already completed).
            if ((latest != latestGenerationBySource_.end() && latest->second > generation) ||
                (request->second.token &&
                 request->second.token->load(std::memory_order_acquire) > generation)) {
                return false;
            }
            std::vector<std::uint64_t> dropped;
            dropped.reserve(queue_.size());
            for (const auto& queued : queue_) {
                if (!queued) continue;
                const auto candidate = requests_.find(queued->generation);
                const bool sameSource = candidate != requests_.end()
                    ? candidate->second.sourceKey == sourceKey
                    : samePath(queued->sourcePath, result->sourcePath);
                if (sameSource) dropped.push_back(queued->generation);
            }
            // Snapshot preparation can allocate, but changes only this
            // unqueued reservation. No previously admitted request is touched.
            request->second.sourceFileIdentity = result->sourceFileIdentity;
            request->second.pendingPreview = result->pendingPreview;
            result->latestGenerationToken = request->second.token;
            if (fault == RecipeSaveAdmissionFault::BeforeQueueInsert) throw std::bad_alloc();
            queue_.push_back(std::move(result));
            bool insertedRevision = false;
            bool insertedLatest = false;
            bool insertedAction = false;
            try {
                if (fault == RecipeSaveAdmissionFault::AfterQueueInsert) throw std::bad_alloc();
                insertedRevision = queuedRevisions_.try_emplace(
                    sourceKey, request->second.recipeRevision).second;
                if (fault == RecipeSaveAdmissionFault::AfterRevisionReservation) throw std::bad_alloc();
                insertedLatest = latestGenerationBySource_.try_emplace(
                    sourceKey, generation).second;
                if (fault == RecipeSaveAdmissionFault::AfterLatestReservation) throw std::bad_alloc();
                if (preparedAction) {
                    insertedAction = pendingPostActions_.try_emplace(sourceKey).second;
                }
                if (fault == RecipeSaveAdmissionFault::AfterPostActionReservation) throw std::bad_alloc();
            } catch (...) {
                if (insertedAction) pendingPostActions_.erase(sourceKey);
                if (insertedLatest) latestGenerationBySource_.erase(sourceKey);
                if (insertedRevision) queuedRevisions_.erase(sourceKey);
                queue_.pop_back();
                throw;
            }

            // From here to the token publication, all changes are nonthrowing.
            // This entire block is invisible to the worker and cancellation
            // paths until both locks are released.
            const auto previous = latestGenerationBySource_.find(sourceKey);
            if (previous != latestGenerationBySource_.end() &&
                previous->second != generation) {
                const auto old = requests_.find(previous->second);
                if (old != requests_.end()) {
                    if (old->second.state == RecipeSaveRequestState::Committing) {
                        old->second.cancellationRequested = true;
                    } else if (!IsTerminalState(old->second.state)) {
                        old->second.state = RecipeSaveRequestState::Cancelled;
                        old->second.cancellationRequested = true;
                    }
                }
            }
            queuedRevisions_.find(sourceKey)->second = request->second.recipeRevision;
            latestGenerationBySource_.find(sourceKey)->second = generation;
            request->second.enqueued = true;
            // Post action ownership changes in the same admission critical
            // section as the queue, and never during BeginSubmission.
            if (preparedAction) {
                pendingPostActions_.find(sourceKey)->second = std::move(*preparedAction);
            } else {
                pendingPostActions_.erase(sourceKey);
            }
            pendingCount_.fetch_add(1u, std::memory_order_acq_rel);
            for (auto iterator = queue_.begin(); iterator != queue_.end();) {
                if (*iterator && std::find(dropped.begin(), dropped.end(),
                        (*iterator)->generation) != dropped.end()) {
                    const auto old = requests_.find((*iterator)->generation);
                    if (old != requests_.end() &&
                        old->second.state != RecipeSaveRequestState::Committing) {
                        ClearGenerationBookkeepingLocked(old->second, old->first, true);
                        requests_.erase(old);
                    }
                    iterator = queue_.erase(iterator);
                    DecrementPendingCount();
                } else ++iterator;
            }
            // Ordinary admission does not own an earlier detached
            // failure snapshot. A different Session may have unpublished
            // Undo/Redo history for this same source key. Only an exact
            // failureId retry or successful snapshot restoration can retire
            // that record; gaining queue ownership is not sufficient.
            // Publish only after the new request actually owns the queue.
            request->second.token->store(generation, std::memory_order_release);
        }
        queueCondition_.notify_one();
        return true;
    }

    // Atomically hands off a retained failed save record to a fresh queued
    // retry request. Previous failedSaves_ state is retired only after queue
    // admission succeeds and only if failureId still matches, so enqueue
    // failures keep the failed snapshot intact and fast worker failures cannot
    // be erased by retry cleanup.
    template <typename SamePath>
    bool EnqueueFailedSessionRetry(
        const FailedRecipeSaveSnapshot& snapshot,
        std::unique_ptr<RecipeSaveAsyncResult> result,
        SamePath&& samePath,
        RecipeSaveSubmissionAuthority* outAuthority = nullptr,
        RecipeSaveAdmissionFault fault = RecipeSaveAdmissionFault::None) {
        if (!result || snapshot.sourcePath.empty() || !snapshot.sourceFileIdentity.valid ||
            snapshot.failureId == 0u) {
            return false;
        }
        const LogicalPathKey sourceKey = snapshot.sourceFileIdentity.logicalPathKey.empty()
            ? ResolveSourceKey(snapshot.sourcePath)
            : snapshot.sourceFileIdentity.logicalPathKey;
        const std::uint64_t revision = snapshot.sessionRevision != 0u
            ? snapshot.sessionRevision
            : (snapshot.editSessionSave ? 1u : snapshot.recipe.revision);
        RecipeSaveSubmissionAuthority authority;
        {
            std::lock_guard<std::mutex> queueLock(queueMutex_);
            std::lock_guard<std::mutex> stateLock(stateMutex_);
            const auto existingFailed = failedSaves_.find(sourceKey);
            if (existingFailed == failedSaves_.end() ||
                existingFailed->second.failureId != snapshot.failureId) {
                return false;
            }

            std::vector<std::uint64_t> dropped;
            dropped.reserve(queue_.size());
            for (const auto& queued : queue_) {
                if (!queued) continue;
                const auto candidate = requests_.find(queued->generation);
                const bool sameSource = candidate != requests_.end()
                    ? candidate->second.sourceKey == sourceKey
                    : samePath(queued->sourcePath, snapshot.sourcePath);
                if (sameSource) dropped.push_back(queued->generation);
            }

            authority.generation = generation_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
            authority.sourceKey = sourceKey;
            // Prepare a token locally; a failed retry cannot leave a source
            // map entry behind or change an existing publication token.
            const auto existingToken = generationTokens_.find(sourceKey);
            auto token = existingToken != generationTokens_.end()
                ? existingToken->second : nullptr;
            if (!token) token = std::make_shared<std::atomic<std::uint64_t>>(0u);
            // Do not invalidate the previous generation until all fallible
            // allocations and map insertions have succeeded.  A failed retry
            // admission must leave the previous request and failure record live.
            authority.token = token;

            result->generation = authority.generation;
            result->latestGenerationToken = authority.token;
            result->recipeRevision = revision;
            result->sourcePath = snapshot.sourcePath;
            result->renderSourcePath = snapshot.renderSourcePath;
            result->recipeSource = snapshot.recipeSource;
            result->undoPreview = snapshot.undoPreview;
            result->recipe = snapshot.recipe;
            result->pendingPreview = snapshot.editSessionSave
                ? (snapshot.previewImage ? snapshot.previewImage : snapshot.undoPreview)
                : nullptr;
            result->editSessionSave = snapshot.editSessionSave;
            result->editSessionState = snapshot.editSessionState;
            result->editSessionSnapshot = snapshot.editSessionSnapshot;
            result->editCommitRequest = snapshot.editCommitRequest;
            result->sourceFileIdentity = snapshot.sourceFileIdentity;
            result->cropOutput = snapshot.cropOutput;
            result->overwriteRequested = snapshot.overwriteRequested;
            result->copyOptions = snapshot.copyOptions;
            if (snapshot.hasSaveSettings) {
                result->saveSettings = snapshot.saveSettings;
                result->saveSettings.overwriteOriginal = snapshot.overwriteRequested;
            } else {
                result->saveSettings.overwriteOriginal = snapshot.overwriteRequested;
            }
            result->sourceToken.sourcePath = snapshot.sourcePath;
            result->sourceToken.sourceIdentity = snapshot.sourceFileIdentity;
            result->sourceToken.sessionRevision = revision;
            result->sourceToken.submissionGeneration = authority.generation;

            RecipeSaveRequestRecord newRecord{
                snapshot.sourcePath, sourceKey, authority.generation, revision, token,
                RecipeSaveRequestState::Queued, false, false, false, true,
                snapshot.sourceFileIdentity, result->pendingPreview};

            if (fault == RecipeSaveAdmissionFault::BeforeQueueInsert) throw std::bad_alloc();
            queue_.push_back(std::move(result));
            bool insertedRequest = false;
            bool insertedRevision = false;
            bool insertedLatest = false;
            bool insertedToken = false;
            try {
                if (fault == RecipeSaveAdmissionFault::AfterQueueInsert) throw std::bad_alloc();
                insertedRequest = requests_.emplace(
                    authority.generation, std::move(newRecord)).second;
                if (!insertedRequest) {
                    queue_.pop_back();
                    return false;
                }
                // Reserve every source-map entry before changing any live
                // source authority, including a newly needed generation token.
                insertedRevision = queuedRevisions_.try_emplace(sourceKey, revision).second;
                if (fault == RecipeSaveAdmissionFault::AfterRevisionReservation) throw std::bad_alloc();
                insertedLatest = latestGenerationBySource_.try_emplace(sourceKey, authority.generation).second;
                if (fault == RecipeSaveAdmissionFault::AfterLatestReservation) throw std::bad_alloc();
                insertedToken = generationTokens_.try_emplace(sourceKey, token).second;
            } catch (...) {
                if (insertedToken) generationTokens_.erase(sourceKey);
                if (insertedLatest) latestGenerationBySource_.erase(sourceKey);
                if (insertedRevision) queuedRevisions_.erase(sourceKey);
                if (insertedRequest) requests_.erase(authority.generation);
                queue_.pop_back();
                throw;
            }
            // Previous null slots can only be upgraded after every
            // fallible reservation has succeeded.
            generationTokens_.find(sourceKey)->second = token;

            const auto previous = latestGenerationBySource_.find(sourceKey);
            if (previous != latestGenerationBySource_.end() && previous->second != authority.generation) {
                const auto oldRequest = requests_.find(previous->second);
                if (oldRequest != requests_.end()) {
                    if (oldRequest->second.state == RecipeSaveRequestState::Committing) {
                        oldRequest->second.cancellationRequested = true;
                    } else if (!IsTerminalState(oldRequest->second.state)) {
                        oldRequest->second.state = RecipeSaveRequestState::Cancelled;
                        oldRequest->second.cancellationRequested = true;
                    }
                }
            }
            queuedRevisions_[sourceKey] = revision;
            latestGenerationBySource_[sourceKey] = authority.generation;
            pendingPostActions_.erase(sourceKey);
            pendingCount_.fetch_add(1u, std::memory_order_acq_rel);

            for (auto iterator = queue_.begin(); iterator != queue_.end();) {
                if (*iterator && std::find(dropped.begin(), dropped.end(),
                        (*iterator)->generation) != dropped.end()) {
                    const auto old = requests_.find((*iterator)->generation);
                    if (old != requests_.end() && old->second.state != RecipeSaveRequestState::Committing) {
                        ClearGenerationBookkeepingLocked(old->second, old->first, true);
                        requests_.erase(old);
                    }
                    iterator = queue_.erase(iterator);
                    DecrementPendingCount();
                } else ++iterator;
            }
            // Only the exact failure record validated above can be consumed.
            failedSaves_.erase(existingFailed);
            // The queue, source maps, accounting and failure handoff are now
            // consistent; publish the token as the final authority transfer.
            token->store(authority.generation, std::memory_order_release);
        }
        // The request is already published: returning authority to the UI
        // must not perform a fallible LogicalPathKey copy after commit.
        static_assert(noexcept(std::declval<RecipeSaveSubmissionAuthority&>() =
            std::declval<RecipeSaveSubmissionAuthority&&>()),
            "published submission authority must be nothrow-movable");
        if (outAuthority) *outAuthority = std::move(authority);
        queueCondition_.notify_one();
        return true;
    }

    std::unique_ptr<RecipeSaveAsyncResult> WaitTakeNext() {
        std::unique_lock<std::mutex> lock(queueMutex_);
        queueCondition_.wait(lock, [this]() { return stopWorker_ || !queue_.empty(); });
        if (queue_.empty()) return {};
        std::unique_ptr<RecipeSaveAsyncResult> result = std::move(queue_.front());
        queue_.pop_front();
        lock.unlock();
        if (result) {
            std::lock_guard<std::mutex> stateLock(stateMutex_);
            const auto found = requests_.find(result->generation);
            if (found != requests_.end() && found->second.state == RecipeSaveRequestState::Queued) {
                found->second.state = RecipeSaveRequestState::Rendering;
            }
        }
        return result;
    }

    // Atomically arbitrates cancellation against the irreversible publication
    // boundary.  A Started result transfers completion responsibility to the
    // caller even if a later cancellation or superseding submission arrives.
    RecipeSaveCommitDecision TryBeginCommit(
        const std::wstring& source,
        std::uint64_t generation,
        std::uint64_t recipeRevision) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const auto found = requests_.find(generation);
        if (found == requests_.end() || !RequestMatchesSource(found->second, source) ||
            found->second.recipeRevision != recipeRevision) {
            return RecipeSaveCommitDecision::Stale;
        }
        auto& request = found->second;
        if (request.state == RecipeSaveRequestState::Committing) {
            return RecipeSaveCommitDecision::AlreadyCommitting;
        }
        if (!request.enqueued) return RecipeSaveCommitDecision::Stale;
        if (request.state == RecipeSaveRequestState::Cancelled || request.cancellationRequested ||
            (request.token && request.token->load(std::memory_order_acquire) != generation)) {
            request.state = RecipeSaveRequestState::Cancelled;
            request.cancellationRequested = true;
            return RecipeSaveCommitDecision::Cancelled;
        }
        if (IsTerminalState(request.state)) {
            return RecipeSaveCommitDecision::AlreadyTerminal;
        }
        request.state = RecipeSaveRequestState::Committing;
        return RecipeSaveCommitDecision::Started;
    }

    bool MarkReadyToCommit(
        const std::wstring& source,
        std::uint64_t generation,
        std::uint64_t recipeRevision) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const auto found = requests_.find(generation);
        if (found == requests_.end() || !RequestMatchesSource(found->second, source) ||
            found->second.recipeRevision != recipeRevision) {
            return false;
        }
        auto& request = found->second;
        // An unpublished reservation cannot receive worker progress.
        if (!request.enqueued) return false;
        // Once the file transaction owns commit, a late readiness callback
        // must never regress the request to Cancelled after supersession.
        if (request.state == RecipeSaveRequestState::Committing) return false;
        if (request.cancellationRequested || IsTerminalState(request.state) ||
            (request.token && request.token->load(std::memory_order_acquire) != generation)) {
            request.state = RecipeSaveRequestState::Cancelled;
            request.cancellationRequested = true;
            return false;
        }
        if (request.state != RecipeSaveRequestState::Queued &&
            request.state != RecipeSaveRequestState::Rendering &&
            request.state != RecipeSaveRequestState::ReadyToCommit) {
            return false;
        }
        request.state = RecipeSaveRequestState::ReadyToCommit;
        return true;
    }

    // Only the exact currently published generation may invalidate the shared
    // token. A stale cancellation must never cancel its newer replacement.
    RecipeSaveCancellationDecision RequestCancellation(
        const std::wstring& source,
        std::uint64_t generation,
        std::uint64_t recipeRevision) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const auto found = requests_.find(generation);
        if (found == requests_.end() || !RequestMatchesSource(found->second, source) ||
            found->second.recipeRevision != recipeRevision) {
            return RecipeSaveCancellationDecision::NotFound;
        }
        auto& request = found->second;
        if (request.state == RecipeSaveRequestState::Committing) {
            request.cancellationRequested = true;
            return RecipeSaveCancellationDecision::CommitInProgress;
        }
        if (IsTerminalState(request.state)) {
            return RecipeSaveCancellationDecision::AlreadyTerminal;
        }
        request.state = RecipeSaveRequestState::Cancelled;
        request.cancellationRequested = true;
        if (request.enqueued) {
            InvalidateExactGenerationLocked(request);
        } else {
            const LogicalPathKey sourceKey = request.sourceKey;
            requests_.erase(found);
            ReleaseUnusedTokenLocked(sourceKey);
        }
        return RecipeSaveCancellationDecision::Cancelled;
    }

    // Rollback of an unqueued reservation never affects an existing owner.
    RecipeSaveCancellationDecision CancelSubmission(
        const std::wstring& source,
        std::uint64_t generation,
        std::uint64_t recipeRevision) {
        return RequestCancellation(source, generation, recipeRevision);
    }

    // Called by the worker after the physical transaction has returned and
    // before it posts/delivers the result.  It does not perform accounting;
    // AccountCompletion/ConsumeTerminalRecord still owns that exact-once step.
    bool CompleteCommit(
        const std::wstring& source,
        std::uint64_t generation,
        std::uint64_t recipeRevision,
        bool committed) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const auto found = requests_.find(generation);
        if (found == requests_.end() || !RequestMatchesSource(found->second, source) ||
            found->second.recipeRevision != recipeRevision ||
            found->second.state != RecipeSaveRequestState::Committing) {
            return false;
        }
        found->second.state = committed
            ? RecipeSaveRequestState::Committed : RecipeSaveRequestState::Failed;
        return true;
    }

    template <typename Worker>
    void StartWorker(Worker&& worker) {
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            stopWorker_ = false;
        }
        worker_ = std::thread(std::forward<Worker>(worker));
    }
    bool WorkerJoinable() const noexcept { return worker_.joinable(); }
    std::thread::native_handle_type WorkerNativeHandle() { return worker_.native_handle(); }
    void JoinWorker() {
        if (worker_.joinable()) worker_.join();
    }
    void RequestWorkerStop() {
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            stopWorker_ = true;
        }
        queueCondition_.notify_all();
    }

    // Invalidate running work and drop not-yet-started work. Both containers
    // are retired under the same queue-then-state lock order as admission, so
    // a concurrent EnqueueLatest cannot slip between the queue and state pass.
    std::size_t CancelGenerationsAndDropQueued() {
        std::vector<std::uint64_t> droppedGenerations;
        {
            std::lock_guard<std::mutex> queueLock(queueMutex_);
            std::lock_guard<std::mutex> stateLock(stateMutex_);
            std::vector<std::uint64_t> unqueuedGenerations;
            droppedGenerations.reserve(queue_.size());
            unqueuedGenerations.reserve(requests_.size());
            for (const auto& item : queue_) {
                if (item) droppedGenerations.push_back(item->generation);
            }
            for (const auto& item : requests_) {
                if (!item.second.enqueued && !IsTerminalState(item.second.state)) {
                    unqueuedGenerations.push_back(item.first);
                }
            }
            // No allocation beyond this point; publication is atomic with the
            // owner state transition and cannot partially drop pending work.
            queue_.clear();
            DecrementPendingCount(droppedGenerations.size());
            for (auto& item : requests_) {
                if (item.second.state == RecipeSaveRequestState::Committing) {
                    item.second.cancellationRequested = true;
                } else if (!IsTerminalState(item.second.state)) {
                    item.second.state = RecipeSaveRequestState::Cancelled;
                    item.second.cancellationRequested = true;
                    if (item.second.enqueued) InvalidateExactGenerationLocked(item.second);
                }
            }
            for (const auto generation : unqueuedGenerations) {
                const auto found = requests_.find(generation);
                if (found == requests_.end() ||
                    found->second.state == RecipeSaveRequestState::Committing) continue;
                ClearGenerationBookkeepingLocked(found->second, generation, true);
                requests_.erase(found);
            }
            for (const auto generation : droppedGenerations) {
                const auto found = requests_.find(generation);
                if (found == requests_.end() ||
                    found->second.state == RecipeSaveRequestState::Committing) continue;
                ClearGenerationBookkeepingLocked(found->second, generation, true);
                requests_.erase(found);
            }
            // Reclaim source tokens retained for reservations that were never
            // published, without disturbing tokens held by active requests.
            for (auto it = generationTokens_.begin(); it != generationTokens_.end();) {
                const bool stillOwned = latestGenerationBySource_.find(it->first) !=
                    latestGenerationBySource_.end() ||
                    std::any_of(requests_.begin(), requests_.end(), [&](const auto& entry) {
                        return entry.second.sourceKey == it->first;
                    });
                if (!stillOwned) it = generationTokens_.erase(it);
                else ++it;
            }
        }
        queueCondition_.notify_all();
        return droppedGenerations.size();
    }

    // Worker-safe failed-post path.  It only appends an owner record under the
    // runtime lock; it never touches UI-owned presentation or action maps.
    bool RecordUndeliveredCompletion(
        const std::wstring& source,
        std::uint64_t generation,
        std::uint64_t recipeRevision,
        RecipeSaveTerminalKind kind = RecipeSaveTerminalKind::Undelivered,
        RecipeSaveTerminalFault fault = RecipeSaveTerminalFault::None) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const auto found = requests_.find(generation);
        if (found == requests_.end() || !RequestMatchesSource(found->second, source) ||
            found->second.recipeRevision != recipeRevision || !found->second.enqueued ||
            found->second.accounted || found->second.terminalQueued) {
            return false;
        }
        // Append before changing request ownership. A failed record allocation
        // cannot strand the worker in a terminal state without a completion
        // that the UI/closing owner can drain.
        try {
            if (fault == RecipeSaveTerminalFault::BeforeQueueInsert) throw std::bad_alloc();
            terminalRecords_.push_back(RecipeSaveTerminalRecord{
                source, generation, recipeRevision, kind});
        } catch (...) {
            return false;
        }
        found->second.terminalQueued = true;
        if (kind != RecipeSaveTerminalKind::Undelivered ||
            !IsTerminalState(found->second.state)) {
            found->second.state = StateForTerminal(kind);
        }
        return true;
    }

    // Worker-safe failed-post path for the real completion payload.  The
    // runtime takes ownership only after the exact request identity has been
    // checked and the payload has been appended to its owner-local queue.  An
    // rvalue-reference parameter is intentional: when this returns false the
    // caller still owns the original unique_ptr and can perform the documented
    // exact-accounting fallback without losing backup/diagnostic fields.
    bool RecordUndeliveredResult(
        std::unique_ptr<RecipeSaveAsyncResult>&& result) {
        if (!result) return false;
        const std::wstring& source = result->sourcePath;
        const std::uint64_t generation = result->generation;
        const std::uint64_t recipeRevision = result->recipeRevision;
        std::lock_guard<std::mutex> lock(stateMutex_);
        const auto found = requests_.find(generation);
        if (found == requests_.end() || !RequestMatchesSource(found->second, source) ||
            found->second.recipeRevision != recipeRevision || !found->second.enqueued ||
            found->second.accounted || found->second.terminalQueued) {
            return false;
        }
        const RecipeSaveRequestState previousState = found->second.state;
        found->second.terminalQueued = true;
        if (!IsTerminalState(found->second.state)) {
            found->second.state = RecipeSaveRequestState::Undelivered;
        }
        try {
            undeliveredResults_.push_back(std::move(result));
        } catch (...) {
            // Restore the request state and let the caller perform the exact
            // accounting fallback while it still owns result.  This keeps the
            // backup and diagnostics available if queue allocation fails.
            found->second.terminalQueued = false;
            found->second.state = previousState;
            return false;
        }
        return true;
    }

    // Convenience overload for callers that keep an lvalue unique_ptr while
    // handling a failed PostMessage.  It preserves ownership on false just as
    // the rvalue-reference overload does.
    bool RecordUndeliveredResult(
        std::unique_ptr<RecipeSaveAsyncResult>& result) {
        return RecordUndeliveredResult(std::move(result));
    }

    // Moves every failed-post payload out of the owner in one UI-side drain.
    // No payload is copied, and taking the queue does not account the request;
    // the consumer must call AccountCompletion(..., Undelivered) after it has
    // performed the same backup/output handling as a delivered completion.
    std::deque<std::unique_ptr<RecipeSaveAsyncResult>> TakeUndeliveredResults() {
        std::deque<std::unique_ptr<RecipeSaveAsyncResult>> results;
        std::lock_guard<std::mutex> lock(stateMutex_);
        results.swap(undeliveredResults_);
        return results;
    }

    bool HasUndeliveredResults() const noexcept {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return !undeliveredResults_.empty();
    }

    std::vector<RecipeSaveTerminalRecord> TakeTerminalRecords() {
        std::lock_guard<std::mutex> lock(stateMutex_);
        std::vector<RecipeSaveTerminalRecord> records;
        records.reserve(terminalRecords_.size());
        while (!terminalRecords_.empty()) {
            records.push_back(std::move(terminalRecords_.front()));
            terminalRecords_.pop_front();
        }
        return records;
    }

    bool HasTerminalRecords() const noexcept {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return !terminalRecords_.empty();
    }

    RecipeSaveCompletionAccounting AccountTerminalRecord(
        const RecipeSaveTerminalRecord& record) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return AccountCompletionLocked(
            record.sourcePath, record.generation, record.recipeRevision, record.kind, true);
    }

    RecipeSaveCompletionAccounting AccountCompletion(
        const std::wstring& source,
        std::uint64_t generation,
        std::uint64_t recipeRevision,
        RecipeSaveTerminalKind kind = RecipeSaveTerminalKind::Retired) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return AccountCompletionLocked(
            source, generation, recipeRevision, kind,
            kind == RecipeSaveTerminalKind::Undelivered);
    }

    bool HasFailedSaves() const noexcept {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return !failedSaves_.empty();
    }
    std::size_t FailedSaveCount() const noexcept {
        std::lock_guard<std::mutex> lock(stateMutex_);
        return failedSaves_.size();
    }
    void ClearFailedSaves() {
        std::lock_guard<std::mutex> lock(stateMutex_);
        failedSaves_.clear();
    }
    void EraseFailedSave(const std::wstring& source) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        failedSaves_.erase(ResolveSourceKey(source));
    }
    void EraseFailedSave(
        const std::wstring& source,
        const LogicalPathKey& knownKey) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        failedSaves_.erase(ResolveSourceKey(source, &knownKey));
    }
    void EraseFailedSaveIfId(
        const std::wstring& source,
        const LogicalPathKey& knownKey,
        std::uint64_t expectedFailureId) {
        if (expectedFailureId == 0u) return;
        std::lock_guard<std::mutex> lock(stateMutex_);
        const auto found = failedSaves_.find(ResolveSourceKey(source, &knownKey));
        if (found != failedSaves_.end() && found->second.failureId == expectedFailureId) {
            failedSaves_.erase(found);
        }
    }
    void StoreFailedSave(FailedRecipeSaveSnapshot snapshot) {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const LogicalPathKey sourceKey = snapshot.sourceFileIdentity.logicalPathKey.empty()
            ? ResolveSourceKey(snapshot.sourcePath)
            : snapshot.sourceFileIdentity.logicalPathKey;
        snapshot.failureId = nextFailureId_++;
        failedSaves_[sourceKey] = std::move(snapshot);
    }
    std::optional<FailedRecipeSaveSnapshot> FindFailedSave(
        const std::wstring& source,
        const LogicalPathKey& knownKey = {}) const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const auto found = failedSaves_.find(ResolveSourceKey(source, &knownKey));
        if (found == failedSaves_.end()) return std::nullopt;
        return found->second;
    }
    std::vector<FailedRecipeSaveSnapshot> FailedSaveSnapshots() const {
        std::lock_guard<std::mutex> lock(stateMutex_);
        std::vector<FailedRecipeSaveSnapshot> snapshots;
        snapshots.reserve(failedSaves_.size());
        for (const auto& item : failedSaves_) snapshots.push_back(item.second);
        return snapshots;
    }

};

} // namespace fasticc
