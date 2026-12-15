#include "ui_async_gate.h"

#include <atomic>
#include <utility>

namespace fasticc {

struct UiAsyncCancellationToken::State {
    std::atomic<bool> cancelled{false};
};

UiAsyncCancellationToken::UiAsyncCancellationToken(std::shared_ptr<State> state)
    : state_(std::move(state)) {}

bool UiAsyncCancellationToken::IsCancelled() const noexcept {
    return !state_ || state_->cancelled.load(std::memory_order_acquire);
}

UiAsyncGate::UiAsyncGate() = default;

UiAsyncTicket UiAsyncGate::Begin(std::wstring sourceIdentity) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancellation_) cancellation_->cancelled.store(true, std::memory_order_release);
    ++generation_;
    sourceIdentity_ = std::move(sourceIdentity);
    cancellation_ = std::make_shared<UiAsyncCancellationToken::State>();
    active_ = !closing_ && windowAlive_;
    if (!active_) cancellation_->cancelled.store(true, std::memory_order_release);
    return UiAsyncTicket{generation_, sourceIdentity_, UiAsyncCancellationToken(cancellation_)};
}

void UiAsyncGate::Cancel() {
    std::lock_guard<std::mutex> lock(mutex_);
    active_ = false;
    if (cancellation_) cancellation_->cancelled.store(true, std::memory_order_release);
}

void UiAsyncGate::SetWindowAlive(bool alive) {
    std::lock_guard<std::mutex> lock(mutex_);
    windowAlive_ = alive;
    if (!windowAlive_) {
        active_ = false;
        if (cancellation_) cancellation_->cancelled.store(true, std::memory_order_release);
    }
}

void UiAsyncGate::SetClosing(bool closing) {
    std::lock_guard<std::mutex> lock(mutex_);
    closing_ = closing;
    if (closing_) {
        active_ = false;
        if (cancellation_) cancellation_->cancelled.store(true, std::memory_order_release);
    }
}

UiAsyncGateSnapshot UiAsyncGate::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return UiAsyncGateSnapshot{generation_, sourceIdentity_, windowAlive_, closing_, active_};
}

bool UiAsyncGate::CanCommitLocked(const UiAsyncTicket& ticket) const {
    return active_ && windowAlive_ && !closing_ && ticket.generation != 0u &&
        ticket.generation == generation_ && ticket.sourceIdentity == sourceIdentity_ &&
        ticket.cancellation.state_ == cancellation_ &&
        !ticket.cancellation.IsCancelled();
}

bool UiAsyncGate::CanCommit(const UiAsyncTicket& ticket) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return CanCommitLocked(ticket);
}

bool UiAsyncGate::DeliverIfCurrent(
    const UiAsyncTicket& ticket,
    const std::function<bool()>& deliver) const {
    if (!deliver || !CanCommit(ticket)) return false;
    return deliver();
}

}  // namespace fasticc
