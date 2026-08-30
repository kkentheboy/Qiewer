#pragma once

#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

namespace fasticc {

struct PdfTextSearchReport {
    std::size_t matchCount = 0u;
    std::vector<std::wstring> snippets;
};

// Search the PDF text layer with Qiewer's bundled PDFium first, then fall back
// to the registered Windows IFilter for compatibility. Image-only/scanned PDFs
// still return a no-text result and should use the explicit OCR workflow.
bool SearchPdfTextLayer(
    const std::wstring& path,
    const std::wstring& query,
    PdfTextSearchReport& report,
    std::wstring& error,
    const std::atomic<bool>* cancel = nullptr);


// Extracts the document text page-by-page. The output vector always matches
// the PDF page count so the text workspace can keep page numbers aligned with
// the visible document. Empty entries represent pages with no extractable text.
bool ExtractPdfTextPages(
    const std::wstring& path,
    std::vector<std::wstring>& pages,
    std::wstring& error,
    const std::atomic<bool>* cancel = nullptr);

// Quickly probes if the PDF file contains an extractable text layer.
// Returns false for scanned/image-only PDFs or unreadable documents.
bool CheckPdfHasTextLayer(
    const std::wstring& path,
    const std::atomic<bool>* cancel = nullptr);

// PR13 worker-internal compatibility adapter. The pre-existing public probe has
// no error channel, so keep that behavior and only provide an empty diagnostic
// to code paths that share the worker's result plumbing.
inline bool CheckPdfHasTextLayer(
    const std::wstring& path,
    std::wstring& error,
    const std::atomic<bool>* cancel) {
    error.clear();
    return CheckPdfHasTextLayer(path, cancel);
}

}  // namespace fasticc
