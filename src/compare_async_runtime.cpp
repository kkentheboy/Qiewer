#include "compare_async_runtime.h"

#include <algorithm>
#include <utility>

namespace fasticc {

UiAsyncGate& CompareAsyncRuntime::Gate(std::size_t roleIndex, CompareAsyncLane lane) {
    roleIndex = std::min(roleIndex, kRoleCount - 1u);
    return lane == CompareAsyncLane::Upgrade ? upgrade_[roleIndex] : load_[roleIndex];
}

const UiAsyncGate& CompareAsyncRuntime::Gate(std::size_t roleIndex, CompareAsyncLane lane) const {
    roleIndex = std::min(roleIndex, kRoleCount - 1u);
    return lane == CompareAsyncLane::Upgrade ? upgrade_[roleIndex] : load_[roleIndex];
}

UiAsyncTicket CompareAsyncRuntime::Begin(
    std::size_t roleIndex, CompareAsyncLane lane, std::wstring sourceIdentity) {
    UiAsyncTicket ticket = Gate(roleIndex, lane).Begin(std::move(sourceIdentity));
    if (roleIndex < kRoleCount) {
        std::lock_guard<std::mutex> lock(failureMutex_);
        FailureSlots(lane)[roleIndex].reset();
    }
    return ticket;
}

void CompareAsyncRuntime::Cancel(std::size_t roleIndex, CompareAsyncLane lane) {
    Gate(roleIndex, lane).Cancel();
    if (roleIndex < kRoleCount) {
        std::lock_guard<std::mutex> lock(failureMutex_);
        FailureSlots(lane)[roleIndex].reset();
    }
}

void CompareAsyncRuntime::CancelAll(CompareAsyncLane lane) {
    auto& gates = lane == CompareAsyncLane::Upgrade ? upgrade_ : load_;
    for (auto& gate : gates) gate.Cancel();
    std::lock_guard<std::mutex> lock(failureMutex_);
    for (auto& failure : FailureSlots(lane)) failure.reset();
}

bool CompareAsyncRuntime::CanCommit(
    std::size_t roleIndex, CompareAsyncLane lane, const UiAsyncTicket& ticket) const {
    return Gate(roleIndex, lane).CanCommit(ticket);
}

bool CompareAsyncRuntime::DeliverIfCurrent(
    std::size_t roleIndex,
    CompareAsyncLane lane,
    const UiAsyncTicket& ticket,
    const std::function<bool()>& deliver) const {
    return Gate(roleIndex, lane).DeliverIfCurrent(ticket, deliver);
}

std::array<std::optional<UiAsyncTicket>, CompareAsyncRuntime::kRoleCount>&
CompareAsyncRuntime::FailureSlots(CompareAsyncLane lane) {
    return lane == CompareAsyncLane::Upgrade ? upgradeDeliveryFailures_ : loadDeliveryFailures_;
}

const std::array<std::optional<UiAsyncTicket>, CompareAsyncRuntime::kRoleCount>&
CompareAsyncRuntime::FailureSlots(CompareAsyncLane lane) const {
    return lane == CompareAsyncLane::Upgrade ? upgradeDeliveryFailures_ : loadDeliveryFailures_;
}

bool CompareAsyncRuntime::RecordDeliveryFailure(
    std::size_t roleIndex,
    CompareAsyncLane lane,
    UiAsyncTicket ticket) {
    if (roleIndex >= kRoleCount || !CanCommit(roleIndex, lane, ticket)) return false;
    std::lock_guard<std::mutex> lock(failureMutex_);
    // Begin/Cancel release the gate lock before acquiring failureMutex_.
    // Recheck here so a delayed older producer cannot replace a newer failure
    // already waiting for owner settlement in the same slot.
    if (!CanCommit(roleIndex, lane, ticket)) return false;
    FailureSlots(lane)[roleIndex] = std::move(ticket);
    return true;
}

std::optional<UiAsyncTicket> CompareAsyncRuntime::TakeDeliveryFailure(
    std::size_t roleIndex,
    CompareAsyncLane lane) {
    if (roleIndex >= kRoleCount) return std::nullopt;
    std::optional<UiAsyncTicket> failure;
    {
        std::lock_guard<std::mutex> lock(failureMutex_);
        failure = std::move(FailureSlots(lane)[roleIndex]);
        FailureSlots(lane)[roleIndex].reset();
    }
    if (!failure || !CanCommit(roleIndex, lane, *failure)) return std::nullopt;
    return failure;
}

bool CompareAsyncRuntime::HasDeliveryFailure(
    std::size_t roleIndex,
    CompareAsyncLane lane) const noexcept {
    if (roleIndex >= kRoleCount) return false;
    std::lock_guard<std::mutex> lock(failureMutex_);
    const auto& slot = FailureSlots(lane)[roleIndex];
    return slot.has_value() && CanCommit(roleIndex, lane, *slot);
}

bool CompareAsyncRuntime::HasDeliveryFailure(CompareAsyncLane lane) const noexcept {
    std::lock_guard<std::mutex> lock(failureMutex_);
    const auto& slots = FailureSlots(lane);
    for (std::size_t i = 0u; i < kRoleCount; ++i) {
        if (slots[i].has_value() && CanCommit(i, lane, *slots[i])) return true;
    }
    return false;
}

void CompareAsyncRuntime::SetWindowAlive(bool alive) {
    for (auto& gate : load_) gate.SetWindowAlive(alive);
    for (auto& gate : upgrade_) gate.SetWindowAlive(alive);
    if (!alive) {
        std::lock_guard<std::mutex> lock(failureMutex_);
        for (auto& failure : loadDeliveryFailures_) failure.reset();
        for (auto& failure : upgradeDeliveryFailures_) failure.reset();
    }
}

void CompareAsyncRuntime::SetClosing(bool closing) {
    for (auto& gate : load_) gate.SetClosing(closing);
    for (auto& gate : upgrade_) gate.SetClosing(closing);
    if (closing) {
        std::lock_guard<std::mutex> lock(failureMutex_);
        for (auto& failure : loadDeliveryFailures_) failure.reset();
        for (auto& failure : upgradeDeliveryFailures_) failure.reset();
    }
}

}  // namespace fasticc
