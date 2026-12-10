#pragma once
#include "ui_async_gate.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
namespace fasticc {
struct DecodeRequest {
    std::uint64_t generation = 0;
    std::wstring path;
    std::wstring monitorProfilePath;
    std::uint32_t maximumEdge = 0;
    bool sequenceProxy = false;
    bool foregroundPreview = false;
    bool fastBrowsePreview = false;
    std::uint64_t upgradeEpoch = 0u;
    // Snapshot of ViewerApp content-mutation authority when this decode was queued.
    // Load generation identifies the file; this revision distinguishes the same
    // file before/after a user edit so late source/native results cannot overwrite
    // edited pixels.
    std::uint64_t contentRevision = 0u;
    UiAsyncTicket ticket;
    bool idleDetailCache = false;
    std::uint32_t fitViewportWidth = 0u;
    std::uint32_t fitViewportHeight = 0u;
    bool viewportQualityUpgrade = false;
};

struct PendingFullUpgradeRequest {
    std::wstring path;
    std::uint64_t generation = 0u;
    std::uint32_t maximumEdge = 0u;
    std::uint64_t contentRevision = 0u;
    bool idleDetailCache = false;
    explicit operator bool() const noexcept { return !path.empty() && generation != 0u; }
};

// Owns foreground/full-upgrade request authority and worker queues.  The public
// surface is intentionally intent-level: ViewerApp asks to begin/cancel/queue/
// consume work instead of mutating queue/generation state directly. Thread
// handles remain exposed only for Win32 lifecycle operations (join/native_handle).
class ImageLoadRuntime {
public:
    std::uint64_t CurrentGeneration() const noexcept {
        return generation_.load(std::memory_order_acquire);
    }
    bool IsCurrentGeneration(std::uint64_t generation) const noexcept {
        return generation != 0u && generation == CurrentGeneration();
    }
    std::uint64_t AdvanceGeneration() noexcept {
        foregroundDecodeOwnerTicket_.store(0u, std::memory_order_release);
        foregroundPresentationOwnerTicket_.store(0u, std::memory_order_release);
        return generation_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    }

    bool IsForegroundActive() const noexcept {
        return SchedulingFenceActive() || HasForegroundDecodeOwner() || HasForegroundPresentationOwner();
    }
    bool SchedulingFenceActive() const noexcept {
        return foregroundActive_.load(std::memory_order_acquire);
    }
    bool HasForegroundDecodeOwner() const noexcept {
        return foregroundDecodeOwnerTicket_.load(std::memory_order_acquire) != 0u;
    }
    bool HasForegroundPresentationOwner() const noexcept {
        return foregroundPresentationOwnerTicket_.load(std::memory_order_acquire) != 0u;
    }
    std::uint64_t ForegroundDecodeOwnerTicket() const noexcept {
        return foregroundDecodeOwnerTicket_.load(std::memory_order_acquire);
    }
    std::uint64_t ForegroundPresentationOwnerTicket() const noexcept {
        return foregroundPresentationOwnerTicket_.load(std::memory_order_acquire);
    }
    void SetForegroundActive(bool active) noexcept {
        foregroundActive_.store(active, std::memory_order_release);
    }

    void MarkForegroundWorkerStarted() noexcept {
        foregroundInFlight_.fetch_add(1u, std::memory_order_relaxed);
        foregroundStarted_.fetch_add(1u, std::memory_order_relaxed);
    }
    void MarkForegroundWorkerFinished(bool discarded) noexcept {
        const auto current = foregroundInFlight_.load(std::memory_order_relaxed);
        if (current != 0u) foregroundInFlight_.fetch_sub(1u, std::memory_order_relaxed);
        foregroundFinished_.fetch_add(1u, std::memory_order_relaxed);
        if (discarded) foregroundDiscarded_.fetch_add(1u, std::memory_order_relaxed);
    }
    void MarkUpgradeWorkerStarted() noexcept {
        upgradeInFlight_.fetch_add(1u, std::memory_order_relaxed);
        upgradeStarted_.fetch_add(1u, std::memory_order_relaxed);
    }
    void MarkUpgradeWorkerFinished(bool discarded) noexcept {
        const auto current = upgradeInFlight_.load(std::memory_order_relaxed);
        if (current != 0u) upgradeInFlight_.fetch_sub(1u, std::memory_order_relaxed);
        upgradeFinished_.fetch_add(1u, std::memory_order_relaxed);
        if (discarded) upgradeDiscarded_.fetch_add(1u, std::memory_order_relaxed);
    }
    std::size_t ForegroundInFlightCount() const noexcept { return foregroundInFlight_.load(std::memory_order_relaxed); }
    std::size_t UpgradeInFlightCount() const noexcept { return upgradeInFlight_.load(std::memory_order_relaxed); }
    std::uint64_t ForegroundStartedCount() const noexcept { return foregroundStarted_.load(std::memory_order_relaxed); }
    std::uint64_t ForegroundFinishedCount() const noexcept { return foregroundFinished_.load(std::memory_order_relaxed); }
    std::uint64_t ForegroundDiscardedCount() const noexcept { return foregroundDiscarded_.load(std::memory_order_relaxed); }
    std::uint64_t UpgradeStartedCount() const noexcept { return upgradeStarted_.load(std::memory_order_relaxed); }
    std::uint64_t UpgradeFinishedCount() const noexcept { return upgradeFinished_.load(std::memory_order_relaxed); }
    std::uint64_t UpgradeDiscardedCount() const noexcept { return upgradeDiscarded_.load(std::memory_order_relaxed); }
    void MarkUiResultRetired(bool backgroundUpgrade) noexcept {
        if (backgroundUpgrade) upgradeUiRetired_.fetch_add(1u, std::memory_order_relaxed);
        else foregroundUiRetired_.fetch_add(1u, std::memory_order_relaxed);
    }
    void MarkForegroundTerminalRetired() noexcept {
        foregroundTerminalRetired_.fetch_add(1u, std::memory_order_relaxed);
    }
    std::uint64_t ForegroundUiRetiredCount() const noexcept { return foregroundUiRetired_.load(std::memory_order_relaxed); }
    std::uint64_t UpgradeUiRetiredCount() const noexcept { return upgradeUiRetired_.load(std::memory_order_relaxed); }
    std::uint64_t ForegroundTerminalRetiredCount() const noexcept { return foregroundTerminalRetired_.load(std::memory_order_relaxed); }
    std::size_t PendingForegroundQueueCount() const {
        std::lock_guard<std::mutex> lock(foregroundMutex_);
        return foregroundQueue_.size();
    }
    std::size_t PendingUpgradeQueueCount() const {
        std::lock_guard<std::mutex> lock(upgradeMutex_);
        return upgradeQueue_.size();
    }
    void BeginForegroundDecode(const UiAsyncTicket& ticket) noexcept {
        foregroundDecodeOwnerTicket_.store(ticket.generation, std::memory_order_release);
    }
    bool EndForegroundDecodeIfOwner(const UiAsyncTicket& ticket) noexcept {
        return EndForegroundDecodeIfOwnerGeneration(ticket.generation);
    }
    bool EndForegroundDecodeIfOwnerGeneration(std::uint64_t ticketGeneration) noexcept {
        if (ticketGeneration == 0u) return false;
        std::uint64_t expected = ticketGeneration;
        return foregroundDecodeOwnerTicket_.compare_exchange_strong(
            expected, 0u, std::memory_order_acq_rel, std::memory_order_acquire);
    }
    bool IsForegroundDecodeOwnerGeneration(std::uint64_t ticketGeneration) const noexcept {
        return ticketGeneration != 0u &&
            foregroundDecodeOwnerTicket_.load(std::memory_order_acquire) == ticketGeneration;
    }
    void BeginForegroundPresentation(const UiAsyncTicket& ticket) noexcept {
        foregroundPresentationOwnerTicket_.store(ticket.generation, std::memory_order_release);
    }
    bool EndForegroundPresentationIfOwner(const UiAsyncTicket& ticket) noexcept {
        if (ticket.generation == 0u) return false;
        std::uint64_t expected = ticket.generation;
        return foregroundPresentationOwnerTicket_.compare_exchange_strong(
            expected, 0u, std::memory_order_acq_rel, std::memory_order_acquire);
    }
    std::uint64_t InvalidateForeground() {
        const std::uint64_t generation = AdvanceGeneration();
        SetForegroundActive(false);
        ClearForegroundQueue();
        return generation;
    }
    void CancelForegroundForCurrentGeneration() {
        SetForegroundActive(false);
        foregroundDecodeOwnerTicket_.store(0u, std::memory_order_release);
        foregroundPresentationOwnerTicket_.store(0u, std::memory_order_release);
        ClearForegroundQueue();
    }
    void QueueLatestForeground(DecodeRequest request) {
        {
            std::lock_guard<std::mutex> lock(foregroundMutex_);
            foregroundQueue_.clear();
            foregroundQueue_.push_front(std::move(request));
        }
        foregroundCondition_.notify_all();
    }
    void ClearForegroundQueue() {
        std::lock_guard<std::mutex> lock(foregroundMutex_);
        foregroundQueue_.clear();
    }
    template <typename Match>
    bool WaitTakeForeground(DecodeRequest& request, Match&& match) {
        std::unique_lock<std::mutex> lock(foregroundMutex_);
        foregroundCondition_.wait(lock, [&]() {
            return stopForegroundWorkers_ || std::any_of(
                foregroundQueue_.begin(), foregroundQueue_.end(), match);
        });
        if (stopForegroundWorkers_) return false;
        auto iterator = std::find_if(foregroundQueue_.begin(), foregroundQueue_.end(), match);
        if (iterator == foregroundQueue_.end()) return false;
        request = std::move(*iterator);
        foregroundQueue_.erase(iterator);
        return true;
    }
    void PrepareForegroundWorkers(std::size_t count) {
        {
            std::lock_guard<std::mutex> lock(foregroundMutex_);
            stopForegroundWorkers_ = false;
        }
        if (foregroundThreads_.size() < count) foregroundThreads_.resize(count);
    }
    void RequestForegroundWorkersStop() {
        {
            std::lock_guard<std::mutex> lock(foregroundMutex_);
            stopForegroundWorkers_ = true;
            foregroundQueue_.clear();
        }
        foregroundCondition_.notify_all();
    }
    bool ForegroundWorkersStopping() const {
        std::lock_guard<std::mutex> lock(foregroundMutex_);
        return stopForegroundWorkers_;
    }
    std::size_t ForegroundWorkerCount() const noexcept { return foregroundThreads_.size(); }
    bool ForegroundWorkerJoinable(std::size_t index) const noexcept {
        return index < foregroundThreads_.size() && foregroundThreads_[index].joinable();
    }
    std::thread::native_handle_type ForegroundWorkerNativeHandle(std::size_t index) {
        return foregroundThreads_.at(index).native_handle();
    }
    bool ForegroundWorkersReady(std::size_t count) const noexcept {
        if (foregroundThreads_.size() < count) return false;
        for (std::size_t index = 0; index < count; ++index) {
            if (!foregroundThreads_[index].joinable()) return false;
        }
        return true;
    }
    template <typename Function>
    void StartForegroundWorker(std::size_t index, Function&& function) {
        if (foregroundThreads_.size() <= index) foregroundThreads_.resize(index + 1u);
        if (foregroundThreads_[index].joinable()) return;
        foregroundThreads_[index] = std::thread(std::forward<Function>(function));
    }
    void JoinForegroundWorker(std::size_t index) {
        if (index < foregroundThreads_.size() && foregroundThreads_[index].joinable()) {
            foregroundThreads_[index].join();
        }
    }
    void JoinForegroundWorkers() {
        for (auto& worker : foregroundThreads_) if (worker.joinable()) worker.join();
        foregroundThreads_.clear();
    }

    std::uint64_t CurrentUpgradeEpoch() const noexcept {
        return upgradeEpoch_.load(std::memory_order_acquire);
    }
    std::uint64_t AdvanceUpgradeEpoch() noexcept {
        return upgradeEpoch_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    }
    void QueueLatestUpgrade(DecodeRequest request) {
        // Prepare both owners before changing the current queue/snapshot. If
        // either allocation or the request copy fails, the previous accepted
        // request remains intact in both places.
        auto snapshot = std::make_shared<const DecodeRequest>(request);
        std::deque<DecodeRequest> replacementQueue;
        replacementQueue.push_back(std::move(request));
        {
            std::lock_guard<std::mutex> lock(upgradeMutex_);
            interactiveUpgradeTicketGeneration_.store(0u, std::memory_order_release);
            upgradeQueue_.swap(replacementQueue);
            latestUpgradeRequest_.swap(snapshot);
        }
        upgradeCondition_.notify_one();
    }
    bool WaitTakeLatestUpgrade(DecodeRequest& request) {
        std::unique_lock<std::mutex> lock(upgradeMutex_);
        upgradeCondition_.wait(lock, [&]() { return stopUpgradeWorker_ || !upgradeQueue_.empty(); });
        if (stopUpgradeWorker_) return false;
        request = std::move(upgradeQueue_.back());
        upgradeQueue_.clear();
        return true;
    }
    void CancelQueuedUpgrade() {
        {
            std::lock_guard<std::mutex> lock(upgradeMutex_);
            upgradeQueue_.clear();
            latestUpgradeRequest_.reset();
            interactiveUpgradeTicketGeneration_.store(0u, std::memory_order_release);
        }
        upgradeCondition_.notify_all();
    }
    // The queue entry is moved to the worker when decoding starts, but its
    // accepted snapshot remains available through decode and UI handoff. The
    // request's idleDetailCache bit is priority/presentation metadata and does
    // not change the CPU decode result, so it is deliberately not compared.
    bool HasReusableUpgrade(
        const DecodeRequest& request, UiAsyncTicket* acceptedTicket = nullptr) const {
        std::lock_guard<std::mutex> lock(upgradeMutex_);
        if (!latestUpgradeRequest_) return false;
        const DecodeRequest& accepted = *latestUpgradeRequest_;
        if (accepted.generation == 0u || accepted.generation != CurrentGeneration() ||
            request.generation != accepted.generation ||
            accepted.upgradeEpoch == 0u || accepted.upgradeEpoch != CurrentUpgradeEpoch() ||
            request.upgradeEpoch != accepted.upgradeEpoch ||
            accepted.path != request.path ||
            accepted.monitorProfilePath != request.monitorProfilePath ||
            accepted.maximumEdge != request.maximumEdge ||
            accepted.fitViewportWidth != request.fitViewportWidth ||
            accepted.fitViewportHeight != request.fitViewportHeight ||
            accepted.contentRevision != request.contentRevision ||
            accepted.sequenceProxy != request.sequenceProxy ||
            accepted.foregroundPreview != request.foregroundPreview ||
            accepted.fastBrowsePreview != request.fastBrowsePreview ||
            accepted.viewportQualityUpgrade != request.viewportQualityUpgrade ||
            accepted.ticket.cancellation.IsCancelled() ||
            (request.ticket.generation != 0u && request.ticket.cancellation.IsCancelled())) {
            return false;
        }
        if (acceptedTicket) *acceptedTicket = accepted.ticket;
        return true;
    }
    // A promoted idle Native request can satisfy an explicit request without
    // creating another decode. Keep that priority intent tied to its exact
    // accepted ticket; a later queue replacement starts with no promotion.
    bool PromoteUpgradeToInteractive(const UiAsyncTicket& ticket) {
        std::lock_guard<std::mutex> lock(upgradeMutex_);
        if (!latestUpgradeRequest_ ||
            !SameUpgradeTicket(latestUpgradeRequest_->ticket, ticket) ||
            ticket.cancellation.IsCancelled() ||
            latestUpgradeRequest_->generation != CurrentGeneration() ||
            latestUpgradeRequest_->upgradeEpoch != CurrentUpgradeEpoch()) {
            return false;
        }
        interactiveUpgradeTicketGeneration_.store(ticket.generation, std::memory_order_release);
        return true;
    }
    bool IsUpgradeInteractive(const UiAsyncTicket& ticket) const noexcept {
        return ticket.generation != 0u && !ticket.cancellation.IsCancelled() &&
            interactiveUpgradeTicketGeneration_.load(std::memory_order_acquire) == ticket.generation;
    }
    // UI delivery, failure, cancellation, or shutdown retires only the ticket
    // that produced it. An older terminal cannot erase a newer accepted task.
    void RetireUpgradeRequest(const UiAsyncTicket& ticket) {
        std::lock_guard<std::mutex> lock(upgradeMutex_);
        if (!latestUpgradeRequest_ ||
            !SameUpgradeTicket(latestUpgradeRequest_->ticket, ticket)) {
            return;
        }
        if (!upgradeQueue_.empty() && SameUpgradeTicket(upgradeQueue_.back().ticket, ticket)) {
            upgradeQueue_.clear();
        }
        latestUpgradeRequest_.reset();
        std::uint64_t expected = ticket.generation;
        interactiveUpgradeTicketGeneration_.compare_exchange_strong(
            expected, 0u, std::memory_order_acq_rel, std::memory_order_acquire);
    }
    void PrepareUpgradeWorker() {
        std::lock_guard<std::mutex> lock(upgradeMutex_);
        stopUpgradeWorker_ = false;
    }
    void RequestUpgradeWorkerStop() {
        {
            std::lock_guard<std::mutex> lock(upgradeMutex_);
            stopUpgradeWorker_ = true;
            upgradeQueue_.clear();
            latestUpgradeRequest_.reset();
            interactiveUpgradeTicketGeneration_.store(0u, std::memory_order_release);
        }
        upgradeCondition_.notify_all();
    }
    bool UpgradeWorkerJoinable() const noexcept { return upgradeThread_.joinable(); }
    std::thread::native_handle_type UpgradeWorkerNativeHandle() { return upgradeThread_.native_handle(); }
    template <typename Function>
    void StartUpgradeWorker(Function&& function) {
        if (upgradeThread_.joinable()) return;
        upgradeThread_ = std::thread(std::forward<Function>(function));
    }
    void JoinUpgradeWorker() { if (upgradeThread_.joinable()) upgradeThread_.join(); }

    void SchedulePendingFullUpgrade(
        std::wstring path,
        std::uint64_t generation,
        std::uint32_t maximumEdge,
        std::uint64_t contentRevision, bool idleDetailCache = false) {
        pendingFullUpgradePath_ = std::move(path);
        pendingFullUpgradeGeneration_ = generation;
        pendingFullUpgradeEdge_ = maximumEdge;
        pendingFullUpgradeContentRevision_ = contentRevision;
        pendingFullUpgradeIdleDetailCache_ = idleDetailCache;
    }
    bool HasPendingFullUpgrade() const noexcept { return pendingFullUpgradeGeneration_ != 0u; }
    PendingFullUpgradeRequest TakePendingFullUpgrade() {
        PendingFullUpgradeRequest request{
            std::move(pendingFullUpgradePath_), pendingFullUpgradeGeneration_, pendingFullUpgradeEdge_,
            pendingFullUpgradeContentRevision_, pendingFullUpgradeIdleDetailCache_};
        pendingFullUpgradePath_.clear();
        pendingFullUpgradeGeneration_ = 0u;
        pendingFullUpgradeEdge_ = 0u;
        pendingFullUpgradeContentRevision_ = 0u;
        return request;
    }
    void ClearPendingFullUpgrade() noexcept {
        pendingFullUpgradePath_.clear();
        pendingFullUpgradeGeneration_ = 0u;
        pendingFullUpgradeEdge_ = 0u;
        pendingFullUpgradeContentRevision_ = 0u;
    }

    void SetRawActualSizeUpgrade(std::wstring path, std::uint64_t generation) {
        rawActualSizeUpgradePath_ = std::move(path);
        rawActualSizeUpgradeGeneration_ = generation;
    }
    bool MatchesRawActualSizeUpgrade(const std::wstring& path, std::uint64_t generation) const noexcept {
        return generation != 0u && generation == rawActualSizeUpgradeGeneration_ &&
            !rawActualSizeUpgradePath_.empty() && path == rawActualSizeUpgradePath_;
    }
    const std::wstring& RawActualSizeUpgradePath() const noexcept { return rawActualSizeUpgradePath_; }
    std::uint64_t RawActualSizeUpgradeGeneration() const noexcept { return rawActualSizeUpgradeGeneration_; }
    void ClearRawActualSizeUpgrade() noexcept {
        rawActualSizeUpgradePath_.clear();
        rawActualSizeUpgradeGeneration_ = 0u;
    }

private:
    static bool SameUpgradeTicket(const UiAsyncTicket& left, const UiAsyncTicket& right) {
        // Upgrade tickets come from one ViewerPipelineRuntime Upgrade gate,
        // whose monotonically increasing generation uniquely identifies them.
        return left.generation != 0u && left.generation == right.generation &&
            left.sourceIdentity == right.sourceIdentity;
    }

    bool pendingFullUpgradeIdleDetailCache_ = false;
    std::atomic<std::uint64_t> generation_{0u};
    // foregroundActive_ remains the explicit/manual scheduling fence used by
    // fast-browse and preview transitions. Decode/presentation work has exact
    // UiAsyncTicket ownership so an older request cannot release a newer one.
    std::atomic<bool> foregroundActive_{false};
    std::atomic<std::size_t> foregroundInFlight_{0u};
    std::atomic<std::size_t> upgradeInFlight_{0u};
    std::atomic<std::uint64_t> foregroundStarted_{0u};
    std::atomic<std::uint64_t> foregroundFinished_{0u};
    std::atomic<std::uint64_t> foregroundDiscarded_{0u};
    std::atomic<std::uint64_t> upgradeStarted_{0u};
    std::atomic<std::uint64_t> upgradeFinished_{0u};
    std::atomic<std::uint64_t> upgradeDiscarded_{0u};
    std::atomic<std::uint64_t> foregroundUiRetired_{0u};
    std::atomic<std::uint64_t> upgradeUiRetired_{0u};
    std::atomic<std::uint64_t> foregroundTerminalRetired_{0u};
    std::atomic<std::uint64_t> foregroundDecodeOwnerTicket_{0u};
    std::atomic<std::uint64_t> foregroundPresentationOwnerTicket_{0u};
    std::deque<DecodeRequest> foregroundQueue_;
    mutable std::mutex foregroundMutex_;
    std::condition_variable foregroundCondition_;
    std::vector<std::thread> foregroundThreads_;
    bool stopForegroundWorkers_ = false;

    std::deque<DecodeRequest> upgradeQueue_;
    mutable std::mutex upgradeMutex_;
    std::shared_ptr<const DecodeRequest> latestUpgradeRequest_;
    std::atomic<std::uint64_t> interactiveUpgradeTicketGeneration_{0u};
    std::condition_variable upgradeCondition_;
    std::thread upgradeThread_;
    bool stopUpgradeWorker_ = false;
    std::atomic<std::uint64_t> upgradeEpoch_{1u};

    std::wstring pendingFullUpgradePath_;
    std::uint64_t pendingFullUpgradeGeneration_ = 0u;
    std::uint32_t pendingFullUpgradeEdge_ = 0u;
    std::uint64_t pendingFullUpgradeContentRevision_ = 0u;
    std::wstring rawActualSizeUpgradePath_;
    std::uint64_t rawActualSizeUpgradeGeneration_ = 0u;
};
} // namespace fasticc
