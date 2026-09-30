#pragma once

#include "ui_async_gate.h"

#include <array>
#include <cstddef>
#include <functional>
#include <string>

namespace fasticc {

enum class ViewerPipelineLane : unsigned char {
    Foreground = 0,
    Upgrade,
    Prefetch,
    Count,
};

// Owns the request-authority control plane for Qiewer's normal image pipeline.
// Decode threads, queues, cache storage and D2D presentation remain separate
// responsibilities; this class only answers which foreground/upgrade/prefetch
// request is still allowed to hand off and commit a result.
class ViewerPipelineRuntime {
public:
    UiAsyncTicket Begin(ViewerPipelineLane lane, std::wstring sourceIdentity);
    void Cancel(ViewerPipelineLane lane);
    bool CanCommit(ViewerPipelineLane lane, const UiAsyncTicket& ticket) const;
    bool DeliverIfCurrent(
        ViewerPipelineLane lane,
        const UiAsyncTicket& ticket,
        const std::function<bool()>& deliver) const;

    void SetWindowAlive(bool alive);
    void SetClosing(bool closing);

    UiAsyncGateSnapshot Snapshot(ViewerPipelineLane lane) const;

private:
    static constexpr std::size_t Index(ViewerPipelineLane lane) noexcept {
        return static_cast<std::size_t>(lane);
    }

    std::array<UiAsyncGate, static_cast<std::size_t>(ViewerPipelineLane::Count)> gates_{};
};

}  // namespace fasticc
