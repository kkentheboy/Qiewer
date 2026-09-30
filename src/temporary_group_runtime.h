#pragma once

#include "file_identity.h"
#include "image_types.h"
#include "temporary_group.h"
#include "ui_async_gate.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <unordered_map>

namespace fasticc {

struct TemporaryGroupAvailabilityRequest {
    std::vector<std::wstring> paths;
    std::uint64_t generation = 0u;
    std::uint64_t revision = 0u;
    bool invalidate = true;
    std::wstring monitorProfilePath;
    UiAsyncTicket ticket;
};

struct TemporaryGroupThumbnailCacheWriteLane {
    std::size_t gateIndex = 0u;
    UiAsyncTicket ticket;
};

// Owns persistent temporary-group data and its background availability/cache
// maintenance. Gesture hit-testing, D2D bitmaps and transition geometry remain
// ViewerApp presentation state.
class TemporaryGroupRuntime {
public:
    const TemporaryGroupState& State() const noexcept { return state_; }
    void CommitState(TemporaryGroupState state) { state_ = std::move(state); }

    const std::vector<std::pair<std::wstring, FileIdentityRecord>>& FileIdentities() const noexcept {
        return fileIdentities_;
    }
    void ReplaceFileIdentities(std::vector<std::pair<std::wstring, FileIdentityRecord>> identities) {
        fileIdentities_ = std::move(identities);
    }

    std::uint64_t CurrentAvailabilityGeneration() const noexcept {
        return availabilityGeneration_.load(std::memory_order_acquire);
    }
    std::uint64_t NextAvailabilityGeneration() noexcept {
        return availabilityGeneration_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    }
    UiAsyncTicket BeginAvailabilityAuthority(const std::wstring& identity) {
        return availabilityGate_.Begin(identity);
    }
    bool CanCommitAvailability(const UiAsyncTicket& ticket) const {
        return availabilityGate_.CanCommit(ticket);
    }
    template <typename Deliver>
    bool DeliverAvailabilityIfCurrent(const UiAsyncTicket& ticket, Deliver&& deliver) {
        return availabilityGate_.DeliverIfCurrent(ticket, std::forward<Deliver>(deliver));
    }
    void CancelAvailabilityAuthority() { availabilityGate_.Cancel(); }

    template <typename Worker>
    void StartAvailabilityWorker(Worker&& worker) {
        {
            std::lock_guard<std::mutex> lock(availabilityMutex_);
            stopAvailabilityWorker_ = false;
        }
        availabilityThread_ = std::thread(std::forward<Worker>(worker));
    }
    bool AvailabilityWorkerJoinable() const noexcept { return availabilityThread_.joinable(); }
    std::thread::native_handle_type AvailabilityWorkerNativeHandle() { return availabilityThread_.native_handle(); }
    void JoinAvailabilityWorker() {
        if (availabilityThread_.joinable()) availabilityThread_.join();
    }
    std::optional<TemporaryGroupAvailabilityRequest> WaitTakeAvailabilityRequest() {
        std::unique_lock<std::mutex> lock(availabilityMutex_);
        availabilityCondition_.wait(lock, [this]() {
            return stopAvailabilityWorker_ || availabilityPending_.has_value();
        });
        if (stopAvailabilityWorker_) return std::nullopt;
        std::optional<TemporaryGroupAvailabilityRequest> request = std::move(availabilityPending_);
        availabilityPending_.reset();
        return request;
    }
    void QueueAvailabilityRequest(TemporaryGroupAvailabilityRequest request) {
        {
            std::lock_guard<std::mutex> lock(availabilityMutex_);
            availabilityPending_ = std::move(request);
        }
        availabilityCondition_.notify_one();
    }
    void ClearPendingAvailabilityRequest() {
        std::lock_guard<std::mutex> lock(availabilityMutex_);
        availabilityPending_.reset();
    }
    void RequestAvailabilityWorkerStop() {
        availabilityGate_.Cancel();
        {
            std::lock_guard<std::mutex> lock(availabilityMutex_);
            stopAvailabilityWorker_ = true;
            availabilityPending_.reset();
        }
        availabilityCondition_.notify_all();
    }

    std::shared_ptr<DecodedImage> FindFallbackImage(const std::wstring& path) const {
        const auto found = fallbackImages_.find(path);
        return found != fallbackImages_.end() ? found->second : std::shared_ptr<DecodedImage>{};
    }
    void SetFallbackImage(const std::wstring& path, std::shared_ptr<DecodedImage> image) {
        fallbackImages_[path] = std::move(image);
    }
    void EraseFallbackImage(const std::wstring& path) { fallbackImages_.erase(path); }
    void ClearFallbackImages() { fallbackImages_.clear(); }
    template <typename Predicate>
    void EraseFallbackImagesIf(Predicate&& predicate) {
        for (auto it = fallbackImages_.begin(); it != fallbackImages_.end();) {
            if (predicate(it->first)) it = fallbackImages_.erase(it);
            else ++it;
        }
    }
    std::vector<std::shared_ptr<DecodedImage>> FallbackImagesSnapshot() const {
        std::vector<std::shared_ptr<DecodedImage>> result;
        result.reserve(fallbackImages_.size());
        for (const auto& item : fallbackImages_) result.push_back(item.second);
        return result;
    }

    std::optional<std::string> FindSourceFingerprint(const std::wstring& key) const {
        const auto found = sourceFingerprints_.find(key);
        if (found == sourceFingerprints_.end()) return std::nullopt;
        return found->second;
    }
    void SetSourceFingerprint(const std::wstring& key, std::string fingerprint) {
        sourceFingerprints_[key] = std::move(fingerprint);
    }
    void EraseSourceFingerprint(const std::wstring& key) { sourceFingerprints_.erase(key); }
    void ClearSourceFingerprints() { sourceFingerprints_.clear(); }
    template <typename Predicate>
    void EraseSourceFingerprintsIf(Predicate&& predicate) {
        for (auto it = sourceFingerprints_.begin(); it != sourceFingerprints_.end();) {
            if (predicate(it->first)) it = sourceFingerprints_.erase(it);
            else ++it;
        }
    }

    template <typename SamePath>
    bool MarkThumbnailCacheDirty(const std::wstring& path, SamePath&& samePath) {
        if (path.empty() || std::any_of(
                thumbnailCacheDirtyPaths_.begin(), thumbnailCacheDirtyPaths_.end(),
                [&](const std::wstring& candidate) { return samePath(candidate, path); })) {
            return false;
        }
        thumbnailCacheDirtyPaths_.push_back(path);
        return true;
    }
    template <typename SamePath>
    void RemoveThumbnailCacheDirty(const std::wstring& path, SamePath&& samePath) {
        thumbnailCacheDirtyPaths_.erase(
            std::remove_if(
                thumbnailCacheDirtyPaths_.begin(), thumbnailCacheDirtyPaths_.end(),
                [&](const std::wstring& candidate) { return samePath(candidate, path); }),
            thumbnailCacheDirtyPaths_.end());
    }
    void ClearThumbnailCacheDirty() { thumbnailCacheDirtyPaths_.clear(); }
    std::vector<std::wstring> ThumbnailCacheDirtySnapshot() const { return thumbnailCacheDirtyPaths_; }
    template <typename Predicate>
    void EraseThumbnailCacheDirtyIf(Predicate&& predicate) {
        thumbnailCacheDirtyPaths_.erase(
            std::remove_if(thumbnailCacheDirtyPaths_.begin(), thumbnailCacheDirtyPaths_.end(),
                           std::forward<Predicate>(predicate)),
            thumbnailCacheDirtyPaths_.end());
    }

    template <typename SamePath>
    std::optional<TemporaryGroupThumbnailCacheWriteLane> BeginThumbnailCacheWrite(
        const std::wstring& path,
        const std::wstring& gateIdentity,
        SamePath&& samePath) {
        std::lock_guard<std::mutex> lock(thumbnailCacheWriteMutex_);
        const bool inFlight = std::any_of(
            thumbnailCacheWritesInFlight_.begin(), thumbnailCacheWritesInFlight_.end(),
            [&](const std::wstring& candidate) { return samePath(candidate, path); });
        if (inFlight) {
            // Already queued counts as accepted; no second worker is required.
            return TemporaryGroupThumbnailCacheWriteLane{thumbnailCacheWriteGates_.size(), {}};
        }
        constexpr std::size_t kMaximumTemporaryGroupThumbnailWriters = 2u;
        if (thumbnailCacheWritesInFlight_.size() >= kMaximumTemporaryGroupThumbnailWriters) return std::nullopt;
        std::size_t gateIndex = thumbnailCacheWriteGates_.size();
        for (std::size_t index = 0u; index < thumbnailCacheWriteGateInUse_.size(); ++index) {
            if (!thumbnailCacheWriteGateInUse_[index]) {
                gateIndex = index;
                thumbnailCacheWriteGateInUse_[index] = true;
                break;
            }
        }
        if (gateIndex >= thumbnailCacheWriteGates_.size()) return std::nullopt;
        thumbnailCacheWritesInFlight_.push_back(path);
        return TemporaryGroupThumbnailCacheWriteLane{
            gateIndex, thumbnailCacheWriteGates_[gateIndex].Begin(gateIdentity)};
    }
    bool ThumbnailCacheWriteAlreadyQueued(const TemporaryGroupThumbnailCacheWriteLane& lane) const noexcept {
        return lane.gateIndex >= thumbnailCacheWriteGates_.size();
    }
    bool CanCommitThumbnailCacheWrite(std::size_t gateIndex, const UiAsyncTicket& ticket) const {
        return gateIndex < thumbnailCacheWriteGates_.size() &&
            thumbnailCacheWriteGates_[gateIndex].CanCommit(ticket);
    }
    template <typename Deliver>
    bool DeliverThumbnailCacheWriteIfCurrent(
        std::size_t gateIndex, const UiAsyncTicket& ticket, Deliver&& deliver) {
        return gateIndex < thumbnailCacheWriteGates_.size() &&
            thumbnailCacheWriteGates_[gateIndex].DeliverIfCurrent(
                ticket, std::forward<Deliver>(deliver));
    }
    template <typename SamePath>
    void CompleteThumbnailCacheWrite(
        std::size_t gateIndex, const std::wstring& path, SamePath&& samePath) {
        std::lock_guard<std::mutex> lock(thumbnailCacheWriteMutex_);
        thumbnailCacheWritesInFlight_.erase(
            std::remove_if(
                thumbnailCacheWritesInFlight_.begin(), thumbnailCacheWritesInFlight_.end(),
                [&](const std::wstring& candidate) { return samePath(candidate, path); }),
            thumbnailCacheWritesInFlight_.end());
        if (gateIndex < thumbnailCacheWriteGateInUse_.size()) thumbnailCacheWriteGateInUse_[gateIndex] = false;
    }
    template <typename SamePath>
    void CancelThumbnailCacheWrite(
        std::size_t gateIndex, const std::wstring& path, SamePath&& samePath) {
        if (gateIndex < thumbnailCacheWriteGates_.size()) thumbnailCacheWriteGates_[gateIndex].Cancel();
        CompleteThumbnailCacheWrite(gateIndex, path, std::forward<SamePath>(samePath));
    }
    std::size_t ThumbnailCacheWritesInFlightCount() const {
        std::lock_guard<std::mutex> lock(thumbnailCacheWriteMutex_);
        return thumbnailCacheWritesInFlight_.size();
    }

    void SetWindowAlive(bool alive) {
        availabilityGate_.SetWindowAlive(alive);
        for (auto& gate : thumbnailCacheWriteGates_) gate.SetWindowAlive(alive);
    }
    void SetClosing(bool closing) {
        availabilityGate_.SetClosing(closing);
        for (auto& gate : thumbnailCacheWriteGates_) gate.SetClosing(closing);
    }

private:
    TemporaryGroupState state_{};
    std::vector<std::pair<std::wstring, FileIdentityRecord>> fileIdentities_;
    std::atomic<std::uint64_t> availabilityGeneration_{0u};
    UiAsyncGate availabilityGate_;
    std::thread availabilityThread_;
    mutable std::mutex availabilityMutex_;
    std::condition_variable availabilityCondition_;
    std::optional<TemporaryGroupAvailabilityRequest> availabilityPending_;
    bool stopAvailabilityWorker_ = false;
    std::unordered_map<std::wstring, std::shared_ptr<DecodedImage>> fallbackImages_;
    std::unordered_map<std::wstring, std::string> sourceFingerprints_;
    std::vector<std::wstring> thumbnailCacheDirtyPaths_;
    mutable std::mutex thumbnailCacheWriteMutex_;
    std::vector<std::wstring> thumbnailCacheWritesInFlight_;
    std::array<UiAsyncGate, 2u> thumbnailCacheWriteGates_;
    std::array<bool, 2u> thumbnailCacheWriteGateInUse_{};
};

} // namespace fasticc
