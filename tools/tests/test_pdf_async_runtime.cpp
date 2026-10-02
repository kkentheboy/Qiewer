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
void TestOldDocumentAndPageCannotPublish() {
    fasticc::PdfAsyncRuntime runtime;
    const auto oldOpen=runtime.Begin(fasticc::PdfAsyncKind::OpenDocument,L"old.pdf:open:1");
    const auto oldPage=runtime.Begin(fasticc::PdfAsyncKind::PagePreview,L"old.pdf:page:1");
    int delivered=0, published=0;
    CHECK(runtime.DeliverIfCurrent(fasticc::PdfAsyncKind::PagePreview,oldPage,[&] { ++delivered; return true; }));
    // A message already handed to the UI still needs the receiver's final check.
    runtime.CancelAll();
    const auto newOpen=runtime.Begin(fasticc::PdfAsyncKind::OpenDocument,L"new.pdf:open:2");
    const auto newPage=runtime.Begin(fasticc::PdfAsyncKind::PagePreview,L"new.pdf:page:2");
    if (runtime.CanCommit(fasticc::PdfAsyncKind::PagePreview,oldPage)) ++published;
    CHECK(delivered==1 && published==0);
    CHECK(!runtime.CanCommit(fasticc::PdfAsyncKind::OpenDocument,oldOpen));
    CHECK(!runtime.DeliverIfCurrent(fasticc::PdfAsyncKind::PagePreview,oldPage,[&] { ++delivered; return true; }));
    CHECK(runtime.CanCommit(fasticc::PdfAsyncKind::OpenDocument,newOpen));
    const auto newerPage=runtime.Begin(fasticc::PdfAsyncKind::PagePreview,L"new.pdf:page:3");
    CHECK(!runtime.CanCommit(fasticc::PdfAsyncKind::PagePreview,newPage));
    CHECK(runtime.CanCommit(fasticc::PdfAsyncKind::PagePreview,newerPage));
    runtime.SetClosing(true);
    CHECK(!runtime.CanCommit(fasticc::PdfAsyncKind::PagePreview,newerPage));
}
}

int main() {
    TestKindsStayIndependent();
    TestCancelAllAndClosing();
    TestOldDocumentAndPageCannotPublish();
    return failures == 0 ? 0 : 1;
}
