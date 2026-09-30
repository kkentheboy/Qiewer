#include "../../src/pdf_async_runtime.h"

#include <cstdio>

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #x, __FILE__, __LINE__); ++failures; } } while (false)

void TestKindsStayIndependent() {
    fasticc::PdfAsyncRuntime runtime;
    const auto page = runtime.Begin(fasticc::PdfAsyncKind::PagePreview, L"doc:page:1");
    const auto search = runtime.Begin(fasticc::PdfAsyncKind::TextSearch, L"doc:search:1");
    const auto page2 = runtime.Begin(fasticc::PdfAsyncKind::PagePreview, L"doc:page:2");
    CHECK(!runtime.CanCommit(fasticc::PdfAsyncKind::PagePreview, page));
    CHECK(runtime.CanCommit(fasticc::PdfAsyncKind::PagePreview, page2));
    CHECK(runtime.CanCommit(fasticc::PdfAsyncKind::TextSearch, search));
}

void TestCancelAllAndClosing() {
    fasticc::PdfAsyncRuntime runtime;
    const auto open = runtime.Begin(fasticc::PdfAsyncKind::OpenDocument, L"open");
    const auto exportPages = runtime.Begin(fasticc::PdfAsyncKind::ExportPages, L"export");
    runtime.CancelAll();
    CHECK(!runtime.CanCommit(fasticc::PdfAsyncKind::OpenDocument, open));
    CHECK(!runtime.CanCommit(fasticc::PdfAsyncKind::ExportPages, exportPages));
    const auto thumb = runtime.Begin(fasticc::PdfAsyncKind::ThumbnailBatch, L"thumb");
    runtime.SetClosing(true);
    CHECK(!runtime.CanCommit(fasticc::PdfAsyncKind::ThumbnailBatch, thumb));
}
}

int main() {
    TestKindsStayIndependent();
    TestCancelAllAndClosing();
    return failures == 0 ? 0 : 1;
}
