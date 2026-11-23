#include "pdf_text_search.h"
#include "ipc/pdf_worker_client_win.h"
#include "pdf_inprocess_backend_abi.h"

namespace fasticc {
namespace {
using fasticc::ipc::pdfworker::CallStatus;
using fasticc::ipc::pdfworker::PdfWorkerClient;
bool ShouldFallback(CallStatus status) noexcept {
    return status == CallStatus::Disabled || status == CallStatus::WorkerUnavailable;
}
}

bool ExtractPdfTextPages(const std::wstring& path, std::vector<std::wstring>& pages,
    std::wstring& error, const std::atomic<bool>* cancel) {
    const CallStatus status = PdfWorkerClient::Shared().ExtractTextPages(path, pages, error, cancel, 0u);
    if (status == CallStatus::Success) return true;
    if (!ShouldFallback(status)) return false;
    return ExtractPdfTextPagesInProcess(path, pages, error, cancel);
}
bool SearchPdfTextLayer(const std::wstring& path, const std::wstring& query,
    PdfTextSearchReport& report, std::wstring& error, const std::atomic<bool>* cancel) {
    const CallStatus status = PdfWorkerClient::Shared().SearchText(path, query, report, error, cancel, 0u);
    if (status == CallStatus::Success) return true;
    if (!ShouldFallback(status)) return false;
    return SearchPdfTextLayerInProcess(path, query, report, error, cancel);
}
bool CheckPdfHasTextLayer(const std::wstring& path, const std::atomic<bool>* cancel) {
    bool hasText = false;
    std::wstring error;
    const CallStatus status = PdfWorkerClient::Shared().HasText(path, hasText, error, cancel, 0u);
    if (status == CallStatus::Success) return hasText;
    if (!ShouldFallback(status)) return false;
    return CheckPdfHasTextLayerInProcess(path, cancel);
}

} // namespace fasticc
