#pragma once

#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace fasticc {

// Owns payloads between nonblocking message posting and UI dispatch. Transport
// ids have no request/currentness authority. The receiver must still validate
// the original ticket before committing. Draft and folder-order transport use this.
template <typename Payload>
class UiPayloadMailbox {
public:
    using Id = std::uintptr_t;
    using PendingMap = std::unordered_map<Id, std::unique_ptr<Payload>>;

    struct PublishResult {
        Id id = 0;
        bool posted = false;
    };

    template <typename NonblockingPost>
    bool Publish(std::unique_ptr<Payload> payload, NonblockingPost&& post) {
        if (!payload) return false;
        std::lock_guard<std::mutex> lock(mutex_);
        if (!accepting_ || lastId_ == std::numeric_limits<Id>::max()) return false;
        const Id id = ++lastId_;
        pending_.emplace(id, std::move(payload));
        // Must not dispatch synchronously/re-enter this mailbox or block. The
        // entry is visible before posting; Take/Close wait for this lock.
        try {
            if (post(id)) return true;
        } catch (...) {
            pending_.erase(id);
            throw;
        }
        pending_.erase(id);
        return false;
    }

    // Retains ownership when the UI message cannot be queued.  The caller can
    // send a scalar terminal notification carrying id; if that notification
    // also cannot reach the UI, TakeOldest() lets the next owner action consume
    // the exact payload through its normal currentness/cleanup handler. Close
    // releases all retained payloads during shutdown.
    template <typename NonblockingPost>
    PublishResult PublishRetained(std::unique_ptr<Payload>&& payload, NonblockingPost&& post) {
        if (!payload) return {};
        std::lock_guard<std::mutex> lock(mutex_);
        if (!accepting_ || lastId_ == std::numeric_limits<Id>::max()) return {};
        const Id id = ++lastId_;
        // Allocate the node before moving ownership from the caller. On an
        // allocation failure the worker still owns the unique_ptr and can
        // clean it up without an exception escaping the thread.
        try {
            auto [entry, inserted] = pending_.try_emplace(id);
            if (!inserted) return {};
            entry->second = std::move(payload);
        } catch (...) {
            // This path is used by worker completion code.  A failed mailbox
            // allocation must become a scalar terminal completion, never an
            // exception escaping the worker thread.
            return {};
        }
        bool posted = false;
        try {
            posted = post(id);
        } catch (...) {
            posted = false;
        }
        return {id, posted};
    }

    std::unique_ptr<Payload> Take(Id id) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto entry = pending_.find(id);
        if (entry == pending_.end()) return {};
        auto payload = std::move(entry->second);
        pending_.erase(entry);
        return payload;
    }

    std::unique_ptr<Payload> TakeOldest() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_.empty()) return {};
        auto entry = pending_.begin();
        for (auto iterator = std::next(pending_.begin()); iterator != pending_.end(); ++iterator) {
            if (iterator->first < entry->first) entry = iterator;
        }
        auto payload = std::move(entry->second);
        pending_.erase(entry);
        return payload;
    }

    // Stop accepting producers and transfer every retained payload to the
    // owner. Producers should be joined before the owner performs per-result
    // cleanup on the returned map.
    PendingMap CloseAndTake() {
        std::lock_guard<std::mutex> lock(mutex_);
        accepting_ = false;
        PendingMap retained;
        retained.swap(pending_);
        return retained;
    }

    void Close() {
        CloseAndTake();
    }

    std::size_t PendingCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return pending_.size();
    }

private:
    mutable std::mutex mutex_;
    bool accepting_ = true;
    Id lastId_ = 0;
    PendingMap pending_;
};

}  // namespace fasticc
