#pragma once

#include "ui_async_gate.h"

#include <array>
#include <cstddef>
#include <functional>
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

    void SetWindowAlive(bool alive);
    void SetClosing(bool closing);

private:
    UiAsyncGate& Gate(std::size_t roleIndex, CompareAsyncLane lane);
    const UiAsyncGate& Gate(std::size_t roleIndex, CompareAsyncLane lane) const;

    std::array<UiAsyncGate, kRoleCount> load_{};
    std::array<UiAsyncGate, kRoleCount> upgrade_{};
};

}  // namespace fasticc
