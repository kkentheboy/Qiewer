#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace fasticc {

class UiAsyncCancellationToken {
public:
    UiAsyncCancellationToken() = default;
    bool IsCancelled() const noexcept;

private:
    struct State;
    explicit UiAsyncCancellationToken(std::shared_ptr<State> state);

    std::shared_ptr<State> state_;

    friend class UiAsyncGate;
};

struct UiAsyncTicket {
    std::uint64_t generation = 0u;
    // The caller supplies its canonical path identity (for example FullPath +
    // case normalization). The gate intentionally does not perform I/O or path
    // normalization on worker threads.
    std::wstring sourceIdentity;
    UiAsyncCancellationToken cancellation;
};

struct UiAsyncGateSnapshot {
    std::uint64_t generation = 0u;
    std::wstring sourceIdentity;
    bool windowAlive = false;
    bool closing = false;
    bool active = false;
};

// Qiewer's standard authority gate for asynchronous work that can affect UI state.
// All viewer modules use the same rule: Begin gives the request its authority, a
// newer Begin/Cancel invalidates old work, DeliverIfCurrent protects hand-off, and
// the UI handler performs the final CanCommit before mutating visible state.
// It is deliberately HWND-free: the owner reports window lifetime and owns the
// actual worker/thread/message transport.
class UiAsyncGate {
public:
    UiAsyncGate();

    UiAsyncTicket Begin(std::wstring sourceIdentity);
    void Cancel();
    void SetWindowAlive(bool alive);
    void SetClosing(bool closing);
    UiAsyncGateSnapshot Snapshot() const;

    bool CanCommit(const UiAsyncTicket& ticket) const;

    // Runs a PostMessage-equivalent callback only for a currently committable
    // result. The callback's false return is preserved as a failed delivery.
    // Because posting and dispatch are asynchronous, the UI message handler
    // must call CanCommit(ticket) again before touching UI state.
    bool DeliverIfCurrent(const UiAsyncTicket& ticket, const std::function<bool()>& deliver) const;

private:
    bool CanCommitLocked(const UiAsyncTicket& ticket) const;

    mutable std::mutex mutex_;
    std::uint64_t generation_ = 0u;
    std::wstring sourceIdentity_;
    std::shared_ptr<UiAsyncCancellationToken::State> cancellation_;
    bool windowAlive_ = true;
    bool closing_ = false;
    bool active_ = false;
};

}  // namespace fasticc
