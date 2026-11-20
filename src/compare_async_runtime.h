#pragma once

#include "ui_async_gate.h"

#include <array>
#include <cstddef>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace fasticc {

enum class CompareAsyncLane : unsigned char {
    Load = 0,
    Upgrade,
};

class CompareAsyncRuntime {
public:
    static constexpr std::size_t kRoleCount = 4u;

    UiAsyncTicket Begin(std::size_t roleIndex, CompareAsyncLane lane, std::wstring sourceIdentity);
    void Cancel(std::size_t roleIndex, CompareAsyncLane lane);
    void CancelAll(CompareAsyncLane lane);
    bool CanCommit(std::size_t roleIndex, CompareAsyncLane lane, const UiAsyncTicket& ticket) const;
    bool DeliverIfCurrent(
        std::size_t roleIndex,
        CompareAsyncLane lane,
        const UiAsyncTicket& ticket,
        const std::function<bool()>& deliver) const;

    // A worker may own a completed payload whose pointer PostMessage failed to
    // enqueue. It records only the current ticket here; the UI owner later
    // takes the ticket and settles its pane state. Workers never mutate pane
    // business state through this mailbox.
    bool RecordDeliveryFailure(
        std::size_t roleIndex,
        CompareAsyncLane lane,
        UiAsyncTicket ticket);
    std::optional<UiAsyncTicket> TakeDeliveryFailure(
        std::size_t roleIndex,
        CompareAsyncLane lane);
    bool HasDeliveryFailure(
        std::size_t roleIndex,
        CompareAsyncLane lane) const noexcept;
    bool HasDeliveryFailure(CompareAsyncLane lane) const noexcept;

    void SetWindowAlive(bool alive);
    void SetClosing(bool closing);

private:
    UiAsyncGate& Gate(std::size_t roleIndex, CompareAsyncLane lane);
    const UiAsyncGate& Gate(std::size_t roleIndex, CompareAsyncLane lane) const;
    std::array<std::optional<UiAsyncTicket>, kRoleCount>& FailureSlots(CompareAsyncLane lane);
    const std::array<std::optional<UiAsyncTicket>, kRoleCount>& FailureSlots(CompareAsyncLane lane) const;

    std::array<UiAsyncGate, kRoleCount> load_{};
    std::array<UiAsyncGate, kRoleCount> upgrade_{};
    mutable std::mutex failureMutex_;
    std::array<std::optional<UiAsyncTicket>, kRoleCount> loadDeliveryFailures_{};
    std::array<std::optional<UiAsyncTicket>, kRoleCount> upgradeDeliveryFailures_{};
};

}  // namespace fasticc
