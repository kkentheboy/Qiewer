#pragma once
#include "ui_async_gate.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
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
    UiAsyncTicket ticket;
};

struct PendingFullUpgradeRequest {
    std::wstring path;
    std::uint64_t generation = 0u;
    std::uint32_t maximumEdge = 0u;
    explicit operator bool() const noexcept { return !path.empty() && generation != 0u; }
};

struct PendingRawNavigationRequest {
    std::wstring path;
    std::uint64_t generation = 0u;
    bool showOverlay = false;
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
        return generation_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    }

    bool IsForegroundActive() const noexcept {
        return foregroundActive_.load(std::memory_order_acquire);
    }
    void SetForegroundActive(bool active) noexcept {
        foregroundActive_.store(active, std::memory_order_release);
    }
    std::uint64_t InvalidateForeground() {
        const std::uint64_t generation = AdvanceGeneration();
        SetForegroundActive(false);
        ClearForegroundQueue();
        return generation;
    }
    void CancelForegroundForCurrentGeneration() {
        SetForegroundActive(false);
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
        {
            std::lock_guard<std::mutex> lock(upgradeMutex_);
            upgradeQueue_.clear();
            upgradeQueue_.push_back(std::move(request));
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
        }
        upgradeCondition_.notify_all();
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

    void SchedulePendingFullUpgrade(std::wstring path, std::uint64_t generation, std::uint32_t maximumEdge) {
        pendingFullUpgradePath_ = std::move(path);
        pendingFullUpgradeGeneration_ = generation;
        pendingFullUpgradeEdge_ = maximumEdge;
    }
    bool HasPendingFullUpgrade() const noexcept { return pendingFullUpgradeGeneration_ != 0u; }
    PendingFullUpgradeRequest TakePendingFullUpgrade() {
        PendingFullUpgradeRequest request{
            std::move(pendingFullUpgradePath_), pendingFullUpgradeGeneration_, pendingFullUpgradeEdge_};
        pendingFullUpgradePath_.clear();
        pendingFullUpgradeGeneration_ = 0u;
        pendingFullUpgradeEdge_ = 0u;
        return request;
    }
    void ClearPendingFullUpgrade() noexcept {
        pendingFullUpgradePath_.clear();
        pendingFullUpgradeGeneration_ = 0u;
        pendingFullUpgradeEdge_ = 0u;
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

    void SetPendingRawNavigation(std::wstring path, std::uint64_t generation, bool showOverlay) {
        pendingRawNavigationPath_ = std::move(path);
        pendingRawNavigationGeneration_ = generation;
        pendingRawNavigationShowOverlay_ = showOverlay;
    }
    bool HasPendingRawNavigation() const noexcept { return !pendingRawNavigationPath_.empty(); }
    PendingRawNavigationRequest TakePendingRawNavigation() {
        PendingRawNavigationRequest request{
            std::move(pendingRawNavigationPath_), pendingRawNavigationGeneration_, pendingRawNavigationShowOverlay_};
        pendingRawNavigationPath_.clear();
        pendingRawNavigationGeneration_ = 0u;
        pendingRawNavigationShowOverlay_ = false;
        return request;
    }
    void ClearPendingRawNavigation() noexcept {
        pendingRawNavigationPath_.clear();
        pendingRawNavigationGeneration_ = 0u;
        pendingRawNavigationShowOverlay_ = false;
    }

private:
    std::atomic<std::uint64_t> generation_{0u};
    std::atomic<bool> foregroundActive_{false};
    std::deque<DecodeRequest> foregroundQueue_;
    mutable std::mutex foregroundMutex_;
    std::condition_variable foregroundCondition_;
    std::vector<std::thread> foregroundThreads_;
    bool stopForegroundWorkers_ = false;

    std::deque<DecodeRequest> upgradeQueue_;
    std::mutex upgradeMutex_;
    std::condition_variable upgradeCondition_;
    std::thread upgradeThread_;
    bool stopUpgradeWorker_ = false;
    std::atomic<std::uint64_t> upgradeEpoch_{1u};

    std::wstring pendingFullUpgradePath_;
    std::uint64_t pendingFullUpgradeGeneration_ = 0u;
    std::uint32_t pendingFullUpgradeEdge_ = 0u;
    std::wstring rawActualSizeUpgradePath_;
    std::uint64_t rawActualSizeUpgradeGeneration_ = 0u;
    std::wstring pendingRawNavigationPath_;
    std::uint64_t pendingRawNavigationGeneration_ = 0u;
    bool pendingRawNavigationShowOverlay_ = false;
};
} // namespace fasticc
