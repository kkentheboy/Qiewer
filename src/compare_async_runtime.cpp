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
    return Gate(roleIndex, lane).Begin(std::move(sourceIdentity));
}

void CompareAsyncRuntime::Cancel(std::size_t roleIndex, CompareAsyncLane lane) {
    Gate(roleIndex, lane).Cancel();
}

void CompareAsyncRuntime::CancelAll(CompareAsyncLane lane) {
    auto& gates = lane == CompareAsyncLane::Upgrade ? upgrade_ : load_;
    for (auto& gate : gates) gate.Cancel();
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

void CompareAsyncRuntime::SetWindowAlive(bool alive) {
    for (auto& gate : load_) gate.SetWindowAlive(alive);
    for (auto& gate : upgrade_) gate.SetWindowAlive(alive);
}

void CompareAsyncRuntime::SetClosing(bool closing) {
    for (auto& gate : load_) gate.SetClosing(closing);
    for (auto& gate : upgrade_) gate.SetClosing(closing);
}

}  // namespace fasticc
