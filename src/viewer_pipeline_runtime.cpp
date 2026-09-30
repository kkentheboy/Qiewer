#include "viewer_pipeline_runtime.h"

#include <utility>

namespace fasticc {

UiAsyncTicket ViewerPipelineRuntime::Begin(
    ViewerPipelineLane lane, std::wstring sourceIdentity) {
    return gates_[Index(lane)].Begin(std::move(sourceIdentity));
}

void ViewerPipelineRuntime::Cancel(ViewerPipelineLane lane) {
    gates_[Index(lane)].Cancel();
}

bool ViewerPipelineRuntime::CanCommit(
    ViewerPipelineLane lane, const UiAsyncTicket& ticket) const {
    return gates_[Index(lane)].CanCommit(ticket);
}

bool ViewerPipelineRuntime::DeliverIfCurrent(
    ViewerPipelineLane lane,
    const UiAsyncTicket& ticket,
    const std::function<bool()>& deliver) const {
    return gates_[Index(lane)].DeliverIfCurrent(ticket, deliver);
}

void ViewerPipelineRuntime::SetWindowAlive(bool alive) {
    for (auto& gate : gates_) gate.SetWindowAlive(alive);
}

void ViewerPipelineRuntime::SetClosing(bool closing) {
    for (auto& gate : gates_) gate.SetClosing(closing);
}

UiAsyncGateSnapshot ViewerPipelineRuntime::Snapshot(ViewerPipelineLane lane) const {
    return gates_[Index(lane)].Snapshot();
}

}  // namespace fasticc
