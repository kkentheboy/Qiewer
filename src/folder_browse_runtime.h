#pragma once

#include "file_identity.h"
#include "file_scan.h"
#include "ui_async_gate.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace fasticc {

struct FolderScanRequest {
    std::uint64_t generation = 0u;
    UiAsyncTicket ticket;
    std::wstring path;
    bool preferRasterCompanion = true;
    bool includeCurrentIfMissing = true;
    bool refresh = false;
    BrowseSortMode sortMode = BrowseSortMode::FollowExplorer;
    std::vector<std::pair<std::wstring, FileIdentityRecord>> refreshCacheBaselines;
};

struct InitialPathResolveRequest {
    std::uint64_t generation = 0u;
    UiAsyncTicket ticket;
    std::wstring requestedPath;
    bool preferRasterCompanion = true;
    std::wstring monitorProfilePath;
    UINT maximumEdge = 0u;
};

// Owns folder discovery / refresh and initial-path resolution state. ViewerApp
// decides how completed scans affect UI, while the runtime owns generations,
// cancellation authority, request queues and folder indexes.
class FolderBrowseRuntime {
public:
    // ---- Scan authority / status ----
    std::uint64_t CurrentScanGeneration() const noexcept { return scanGeneration_.load(std::memory_order_acquire); }
    std::uint64_t NextScanGeneration() noexcept { return scanGeneration_.fetch_add(1u, std::memory_order_acq_rel) + 1u; }
    UiAsyncTicket BeginScanAuthority(std::wstring identity) { return scanGate_.Begin(std::move(identity)); }
    bool CanCommitScan(const UiAsyncTicket& ticket) const { return scanGate_.CanCommit(ticket); }
    template<class Deliver>
    bool DeliverScanIfCurrent(const UiAsyncTicket& ticket, Deliver&& deliver) const {
        return scanGate_.DeliverIfCurrent(ticket, std::forward<Deliver>(deliver));
    }
    void CancelScanAuthority() noexcept { scanGate_.Cancel(); }

    bool FolderRefreshInProgress() const noexcept { return folderRefreshInProgress_; }
    void SetFolderRefreshInProgress(bool value) noexcept { folderRefreshInProgress_ = value; }
    bool FolderScanPending() const noexcept { return folderScanPending_; }
    void SetFolderScanPending(bool value) noexcept { folderScanPending_ = value; }
    const std::wstring& PendingFolderPath() const noexcept { return pendingFolderPath_; }
    void SetPendingFolderPath(std::wstring path) { pendingFolderPath_ = std::move(path); }
    void ClearPendingFolderPath() noexcept { pendingFolderPath_.clear(); }

    // ---- Deferred scan message bookkeeping ----
    const std::wstring& DeferredFolderScanPath() const noexcept { return deferredFolderScanPath_; }
    std::uint64_t DeferredFolderScanGeneration() const noexcept { return deferredFolderScanGeneration_; }
    bool DeferredFolderScanMessageQueued() const noexcept { return deferredFolderScanMessageQueued_; }
    void SetDeferredFolderScan(std::wstring path, std::uint64_t generation) {
        deferredFolderScanPath_ = std::move(path);
        deferredFolderScanGeneration_ = generation;
    }
    bool MarkDeferredFolderScanMessageQueued() noexcept {
        if (deferredFolderScanMessageQueued_) return false;
        deferredFolderScanMessageQueued_ = true;
        return true;
    }
    void ClearDeferredFolderScanMessageQueued() noexcept { deferredFolderScanMessageQueued_ = false; }
    std::optional<std::pair<std::wstring, std::uint64_t>> TakeDeferredFolderScan() {
        if (deferredFolderScanPath_.empty() || deferredFolderScanGeneration_ == 0u) return std::nullopt;
        auto result = std::make_pair(std::move(deferredFolderScanPath_), deferredFolderScanGeneration_);
        deferredFolderScanPath_.clear();
        deferredFolderScanGeneration_ = 0u;
        deferredFolderScanMessageQueued_ = false;
        return result;
    }

    // ---- Initial-path authority / feedback ----
    std::uint64_t CurrentInitialPathGeneration() const noexcept { return initialPathGeneration_.load(std::memory_order_acquire); }
    std::uint64_t NextInitialPathGeneration() noexcept { return initialPathGeneration_.fetch_add(1u, std::memory_order_acq_rel) + 1u; }
    UiAsyncTicket BeginInitialPathAuthority(std::wstring identity) { return initialPathGate_.Begin(std::move(identity)); }
    bool CanCommitInitialPath(const UiAsyncTicket& ticket) const { return initialPathGate_.CanCommit(ticket); }
    template<class Deliver>
    bool DeliverInitialPathIfCurrent(const UiAsyncTicket& ticket, Deliver&& deliver) const {
        return initialPathGate_.DeliverIfCurrent(ticket, std::forward<Deliver>(deliver));
    }
    void CancelInitialPathAuthority() noexcept { initialPathGate_.Cancel(); }
    bool InitialPathResolvePending() const noexcept { return initialPathResolvePending_; }
    std::uint64_t InitialPathFeedbackGeneration() const noexcept { return initialPathFeedbackGeneration_; }
    void MarkInitialPathResolvePending(std::uint64_t generation) noexcept {
        initialPathResolvePending_ = true;
        initialPathFeedbackGeneration_ = generation;
    }
    void ClearInitialPathResolvePending() noexcept {
        initialPathResolvePending_ = false;
        initialPathFeedbackGeneration_ = 0u;
    }

    // ---- Initial-path worker queue / lifecycle ----
    template<class Worker>
    void StartInitialPathWorker(Worker&& worker) {
        initialPathResolveThread_ = std::thread(std::forward<Worker>(worker));
    }
    bool InitialPathWorkerJoinable() const noexcept { return initialPathResolveThread_.joinable(); }
    std::thread::native_handle_type InitialPathWorkerNativeHandle() { return initialPathResolveThread_.native_handle(); }
    void JoinInitialPathWorker() { if (initialPathResolveThread_.joinable()) initialPathResolveThread_.join(); }
    void ResumeInitialPathWorker() {
        std::lock_guard<std::mutex> lock(initialPathResolveMutex_);
        stopInitialPathResolveWorker_ = false;
    }
    void RequestInitialPathWorkerStop() {
        {
            std::lock_guard<std::mutex> lock(initialPathResolveMutex_);
            stopInitialPathResolveWorker_ = true;
            initialPathResolvePendingRequest_.reset();
        }
        initialPathResolveCondition_.notify_all();
    }
    bool WaitTakeInitialPathRequest(InitialPathResolveRequest& request) {
        std::unique_lock<std::mutex> lock(initialPathResolveMutex_);
        initialPathResolveCondition_.wait(lock, [this] {
            return stopInitialPathResolveWorker_ || initialPathResolvePendingRequest_.has_value();
        });
        if (stopInitialPathResolveWorker_) return false;
        request = std::move(*initialPathResolvePendingRequest_);
        initialPathResolvePendingRequest_.reset();
        return true;
    }
    void QueueInitialPathRequest(InitialPathResolveRequest request) {
        {
            std::lock_guard<std::mutex> lock(initialPathResolveMutex_);
            initialPathResolvePendingRequest_ = std::move(request);
        }
        initialPathResolveCondition_.notify_one();
    }
    void ClearPendingInitialPathRequest() {
        std::lock_guard<std::mutex> lock(initialPathResolveMutex_);
        initialPathResolvePendingRequest_.reset();
    }

    // ---- Scan worker queue / lifecycle ----
    template<class Worker>
    void StartScanWorker(Worker&& worker) { scanThread_ = std::thread(std::forward<Worker>(worker)); }
    bool ScanWorkerJoinable() const noexcept { return scanThread_.joinable(); }
    std::thread::native_handle_type ScanWorkerNativeHandle() { return scanThread_.native_handle(); }
    void JoinScanWorker() { if (scanThread_.joinable()) scanThread_.join(); }
    void ResumeScanWorker() {
        std::lock_guard<std::mutex> lock(scanMutex_);
        stopScanWorker_ = false;
    }
    void RequestScanWorkerStop() {
        {
            std::lock_guard<std::mutex> lock(scanMutex_);
            stopScanWorker_ = true;
            scanQueue_.clear();
        }
        scanCondition_.notify_all();
    }
    bool StopScanWorkerRequested() const {
        std::lock_guard<std::mutex> lock(scanMutex_);
        return stopScanWorker_;
    }
    void QueueLatestScan(FolderScanRequest request) {
        {
            std::lock_guard<std::mutex> lock(scanMutex_);
            scanQueue_.clear();
            scanQueue_.push_back(std::move(request));
        }
        scanCondition_.notify_one();
    }
    bool WaitTakeLatestScan(FolderScanRequest& request) {
        std::unique_lock<std::mutex> lock(scanMutex_);
        scanCondition_.wait(lock, [this] { return stopScanWorker_ || !scanQueue_.empty(); });
        if (stopScanWorker_) return false;
        request = std::move(scanQueue_.back());
        scanQueue_.clear();
        return true;
    }

    // ---- Companion index ----
    void ClearCompanionIndex() {
        rawRasterCompanionPaths_.clear();
        rasterCompanionByStem_.clear();
    }
    void ReplaceCompanionIndex(std::unordered_set<std::wstring> rawPaths,
                               std::unordered_map<std::wstring, std::wstring> rasterByStem) {
        rawRasterCompanionPaths_ = std::move(rawPaths);
        rasterCompanionByStem_ = std::move(rasterByStem);
    }
    bool IsRawRasterCompanion(const std::wstring& path) const {
        return rawRasterCompanionPaths_.find(path) != rawRasterCompanionPaths_.end();
    }
    std::optional<std::wstring> FindRasterCompanionByStem(const std::wstring& stem) const {
        const auto found = rasterCompanionByStem_.find(stem);
        if (found == rasterCompanionByStem_.end()) return std::nullopt;
        return found->second;
    }

    // ---- Folder file fingerprints ----
    std::optional<std::pair<std::uint64_t, std::uint64_t>> FindFolderFingerprint(const std::wstring& key) const {
        std::lock_guard<std::mutex> lock(folderFingerprintMutex_);
        const auto found = folderFileFingerprints_.find(key);
        if (found == folderFileFingerprints_.end()) return std::nullopt;
        return found->second;
    }
    void ReplaceFolderFingerprints(
        std::unordered_map<std::wstring, std::pair<std::uint64_t, std::uint64_t>> fingerprints) {
        std::lock_guard<std::mutex> lock(folderFingerprintMutex_);
        folderFileFingerprints_ = std::move(fingerprints);
    }
    void UpsertFolderFingerprint(std::wstring key, std::pair<std::uint64_t, std::uint64_t> fingerprint) {
        std::lock_guard<std::mutex> lock(folderFingerprintMutex_);
        folderFileFingerprints_[std::move(key)] = fingerprint;
    }

    void SetWindowAlive(bool alive) {
        scanGate_.SetWindowAlive(alive);
        initialPathGate_.SetWindowAlive(alive);
    }
    void SetClosing(bool closing) {
        scanGate_.SetClosing(closing);
        initialPathGate_.SetClosing(closing);
    }

private:
    std::atomic<std::uint64_t> scanGeneration_{0u};
    UiAsyncGate scanGate_;
    std::atomic<std::uint64_t> initialPathGeneration_{0u};
    UiAsyncGate initialPathGate_;
    bool initialPathResolvePending_ = false;
    std::uint64_t initialPathFeedbackGeneration_ = 0u;
    std::thread initialPathResolveThread_;
    std::mutex initialPathResolveMutex_;
    std::condition_variable initialPathResolveCondition_;
    std::optional<InitialPathResolveRequest> initialPathResolvePendingRequest_;
    bool stopInitialPathResolveWorker_ = false;

    std::wstring pendingFolderPath_;
    std::wstring deferredFolderScanPath_;
    std::uint64_t deferredFolderScanGeneration_ = 0u;
    bool deferredFolderScanMessageQueued_ = false;
    bool folderRefreshInProgress_ = false;
    bool folderScanPending_ = false;

    std::unordered_set<std::wstring> rawRasterCompanionPaths_;
    std::unordered_map<std::wstring, std::wstring> rasterCompanionByStem_;
    std::unordered_map<std::wstring, std::pair<std::uint64_t, std::uint64_t>> folderFileFingerprints_;
    mutable std::mutex folderFingerprintMutex_;
    std::deque<FolderScanRequest> scanQueue_;
    mutable std::mutex scanMutex_;
    std::condition_variable scanCondition_;
    std::thread scanThread_;
    bool stopScanWorker_ = false;
};

} // namespace fasticc
