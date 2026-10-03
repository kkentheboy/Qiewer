#pragma once

#include <cstdint>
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

    std::unique_ptr<Payload> Take(Id id) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto entry = pending_.find(id);
        if (entry == pending_.end()) return {};
        auto payload = std::move(entry->second);
        pending_.erase(entry);
        return payload;
    }

    void Close() {
        std::lock_guard<std::mutex> lock(mutex_);
        accepting_ = false;
        pending_.clear();
    }

    std::size_t PendingCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return pending_.size();
    }

private:
    mutable std::mutex mutex_;
    bool accepting_ = true;
    Id lastId_ = 0;
    std::unordered_map<Id, std::unique_ptr<Payload>> pending_;
};

}  // namespace fasticc
