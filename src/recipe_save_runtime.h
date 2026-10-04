#pragma once

#include "edit_recipe.h"
#include "edit_session.h"
#include "edit_commit_coordinator.h"
#include "file_identity.h"
#include "image_types.h"
#include "settings.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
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
    EditRecipe recipe;
    bool editSessionSave = false;
    std::uint64_t editCommitId = 0u;
    EditCommitRequest editCommitRequest{};
    EditSessionState editSessionState{};
    AppSettings saveSettings;
    std::shared_ptr<DecodedImage> rendered;
    bool notifyUser = true;
    bool cropOutput = false;
    bool overwriteRequested = false;
    bool diskSaveAttempted = false;
    bool diskSaved = false;
    std::wstring outputPath;
    FileIdentityRecord sourceFileIdentity{};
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
};

struct RecipeSaveSubmissionAuthority {
    std::uint64_t generation = 0u;
    std::shared_ptr<std::atomic<std::uint64_t>> token;
};

struct RecipeSaveCompletionAccounting {
    unsigned int remaining = 0u;
    bool latestForSource = false;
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

// Owns asynchronous edit-recipe disk-save scheduling/accounting. ViewerApp still
// performs the actual full-resolution render and Win32/WIC disk commit, but it
// no longer receives mutable queue/thread/generation/failure containers.
class RecipeSaveRuntime {
public:
    unsigned int PendingCount() const noexcept {
        return pendingCount_.load(std::memory_order_acquire);
    }
    bool HasPending() const noexcept { return PendingCount() != 0u; }

    bool IsRevisionQueued(const std::wstring& source, std::uint64_t revision) const {
        const auto found = queuedRevisions_.find(source);
        return found != queuedRevisions_.end() && found->second == revision;
    }
    bool HasQueuedSource(const std::wstring& source) const {
        return queuedRevisions_.find(source) != queuedRevisions_.end();
    }

    bool AttachPostActionToLatest(
        const std::wstring& source,
        std::uint64_t revision,
        const EditCommitPostAction& action,
        std::uint64_t authority) {
        if (action.kind == EditCommitPostActionKind::None || authority == 0u) return false;
        const auto queued = queuedRevisions_.find(source);
        const auto generation = latestGenerationBySource_.find(source);
        if (queued == queuedRevisions_.end() || queued->second != revision ||
            generation == latestGenerationBySource_.end() || generation->second == 0u) {
            return false;
        }
        pendingPostActions_[source] = RecipeSavePostActionRegistration{
            generation->second, revision, authority, action};
        return true;
    }

    std::optional<std::uint64_t> PendingPostActionAuthority(
        const std::wstring& source) const {
        const auto found = pendingPostActions_.find(source);
        if (found == pendingPostActions_.end() || found->second.authority == 0u) {
            return std::nullopt;
        }
        return found->second.authority;
    }

    std::optional<RecipeSavePostActionRegistration> TakePostAction(
        const std::wstring& source,
        std::uint64_t generation,
        std::uint64_t revision) {
        const auto found = pendingPostActions_.find(source);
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
        drainPostAction_ = RecipeSaveDrainPostActionRegistration{authority, action};
        return true;
    }

    std::optional<RecipeSaveDrainPostActionRegistration> TakeDrainPostActionIfDrained(
        unsigned int remaining) {
        if (remaining != 0u || !drainPostAction_) return std::nullopt;
        RecipeSaveDrainPostActionRegistration action = std::move(*drainPostAction_);
        drainPostAction_.reset();
        return action;
    }

    bool HasDrainPostAction() const noexcept { return drainPostAction_.has_value(); }

    void CancelPostActions() {
        pendingPostActions_.clear();
        drainPostAction_.reset();
    }

    RecipeSaveSubmissionAuthority BeginSubmission(
        const std::wstring& source, std::uint64_t revision, bool clearFailed = true) {
        RecipeSaveSubmissionAuthority authority;
        authority.generation = generation_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
        latestGenerationBySource_[source] = authority.generation;
        auto& token = generationTokens_[source];
        if (!token) token = std::make_shared<std::atomic<std::uint64_t>>(0u);
        token->store(authority.generation, std::memory_order_release);
        authority.token = token;
        queuedRevisions_[source] = revision;
        pendingPostActions_.erase(source);
        if (clearFailed) failedSaves_.erase(source);
        return authority;
    }

    template <typename SamePath>
    void EnqueueLatest(std::unique_ptr<RecipeSaveAsyncResult> result, SamePath&& samePath) {
        if (!result) return;
        const std::wstring source = result->sourcePath;
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            for (auto iterator = queue_.begin(); iterator != queue_.end();) {
                if (*iterator && samePath((*iterator)->sourcePath, source)) {
                    iterator = queue_.erase(iterator);
                    pendingCount_.fetch_sub(1u, std::memory_order_acq_rel);
                } else {
                    ++iterator;
                }
            }
            queue_.push_back(std::move(result));
            pendingCount_.fetch_add(1u, std::memory_order_acq_rel);
        }
        queueCondition_.notify_one();
    }

    std::unique_ptr<RecipeSaveAsyncResult> WaitTakeNext() {
        std::unique_lock<std::mutex> lock(queueMutex_);
        queueCondition_.wait(lock, [this]() { return stopWorker_ || !queue_.empty(); });
        if (queue_.empty()) return {};
        std::unique_ptr<RecipeSaveAsyncResult> result = std::move(queue_.front());
        queue_.pop_front();
        return result;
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

    // Invalidate running work and drop work that has not started. PendingCount is
    // reduced for the dropped queue entries so close UI/accounting remains exact.
    std::size_t CancelGenerationsAndDropQueued() {
        for (auto& item : generationTokens_) {
            if (item.second) item.second->fetch_add(1u, std::memory_order_acq_rel);
        }
        std::size_t dropped = 0u;
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            dropped = queue_.size();
            queue_.clear();
            queuedRevisions_.clear();
            pendingPostActions_.clear();
            drainPostAction_.reset();
        }
        if (dropped != 0u) pendingCount_.fetch_sub(static_cast<unsigned int>(dropped), std::memory_order_acq_rel);
        queueCondition_.notify_all();
        return dropped;
    }

    void AccountUndeliveredCompletion() {
        pendingCount_.fetch_sub(1u, std::memory_order_acq_rel);
    }

    RecipeSaveCompletionAccounting AccountCompletion(
        const std::wstring& source, std::uint64_t generation, std::uint64_t recipeRevision) {
        RecipeSaveCompletionAccounting accounting;
        accounting.remaining = pendingCount_.fetch_sub(1u, std::memory_order_acq_rel) - 1u;
        const auto latest = latestGenerationBySource_.find(source);
        accounting.latestForSource = latest != latestGenerationBySource_.end() && latest->second == generation;
        if (!accounting.latestForSource) return accounting;
        latestGenerationBySource_.erase(latest);
        generationTokens_.erase(source);
        const auto queued = queuedRevisions_.find(source);
        if (queued != queuedRevisions_.end() && queued->second == recipeRevision) {
            queuedRevisions_.erase(queued);
        }
        return accounting;
    }

    bool HasFailedSaves() const noexcept { return !failedSaves_.empty(); }
    std::size_t FailedSaveCount() const noexcept { return failedSaves_.size(); }
    void ClearFailedSaves() { failedSaves_.clear(); }
    void EraseFailedSave(const std::wstring& source) { failedSaves_.erase(source); }
    void StoreFailedSave(FailedRecipeSaveSnapshot snapshot) {
        failedSaves_[snapshot.sourcePath] = std::move(snapshot);
    }
    std::vector<FailedRecipeSaveSnapshot> FailedSaveSnapshots() const {
        std::vector<FailedRecipeSaveSnapshot> snapshots;
        snapshots.reserve(failedSaves_.size());
        for (const auto& item : failedSaves_) snapshots.push_back(item.second);
        return snapshots;
    }

private:
    std::atomic<std::uint64_t> generation_{0u};
    std::unordered_map<std::wstring, std::shared_ptr<std::atomic<std::uint64_t>>> generationTokens_;
    std::atomic<unsigned int> pendingCount_{0u};
    std::unordered_map<std::wstring, std::uint64_t> queuedRevisions_;
    std::unordered_map<std::wstring, std::uint64_t> latestGenerationBySource_;
    std::unordered_map<std::wstring, RecipeSavePostActionRegistration> pendingPostActions_;
    std::optional<RecipeSaveDrainPostActionRegistration> drainPostAction_;
    std::unordered_map<std::wstring, FailedRecipeSaveSnapshot> failedSaves_;
    std::deque<std::unique_ptr<RecipeSaveAsyncResult>> queue_;
    mutable std::mutex queueMutex_;
    std::condition_variable queueCondition_;
    std::thread worker_;
    bool stopWorker_ = false;
};

} // namespace fasticc
