#pragma once

#include "ui_async_gate.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace fasticc {

enum class PdfAsyncKind : std::uint8_t {
    FolderPreview = 0,
    OpenDocument,
    PagePreview,
    PageRegion,
    ThumbnailBatch,
    PhotoshopSend,
    TextSearch,
    ExportPages,
    PrefetchPage,
    ColorProbe,
    ColorConvert,
    Count,
};

class PdfAsyncRuntime {
public:
    UiAsyncTicket Begin(PdfAsyncKind kind, std::wstring sourceIdentity);
    void Cancel(PdfAsyncKind kind);
    void CancelAll();
    bool CanCommit(PdfAsyncKind kind, const UiAsyncTicket& ticket) const;
    bool DeliverIfCurrent(
        PdfAsyncKind kind,
        const UiAsyncTicket& ticket,
        const std::function<bool()>& deliver) const;

    void SetWindowAlive(bool alive);
    void SetClosing(bool closing);

private:
    static constexpr std::size_t Index(PdfAsyncKind kind) noexcept {
        return static_cast<std::size_t>(kind);
    }
    std::array<UiAsyncGate, static_cast<std::size_t>(PdfAsyncKind::Count)> gates_{};
};

}  // namespace fasticc
