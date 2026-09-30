#include "pdf_async_runtime.h"

#include <utility>

namespace fasticc {

UiAsyncTicket PdfAsyncRuntime::Begin(PdfAsyncKind kind, std::wstring sourceIdentity) {
    return gates_[Index(kind)].Begin(std::move(sourceIdentity));
}

void PdfAsyncRuntime::Cancel(PdfAsyncKind kind) {
    gates_[Index(kind)].Cancel();
}

void PdfAsyncRuntime::CancelAll() {
    for (auto& gate : gates_) gate.Cancel();
}

bool PdfAsyncRuntime::CanCommit(PdfAsyncKind kind, const UiAsyncTicket& ticket) const {
    return gates_[Index(kind)].CanCommit(ticket);
}

bool PdfAsyncRuntime::DeliverIfCurrent(
    PdfAsyncKind kind,
    const UiAsyncTicket& ticket,
    const std::function<bool()>& deliver) const {
    return gates_[Index(kind)].DeliverIfCurrent(ticket, deliver);
}

void PdfAsyncRuntime::SetWindowAlive(bool alive) {
    for (auto& gate : gates_) gate.SetWindowAlive(alive);
}

void PdfAsyncRuntime::SetClosing(bool closing) {
    for (auto& gate : gates_) gate.SetClosing(closing);
}

}  // namespace fasticc
