#include "pdf_session_runtime.h"
#include "pdf_image_color.h"
#include "ai_pdfium_runtime.h"
#include <windows.h>
#include <wincodec.h>
#include <combaseapi.h>
#include <fstream>
#include "pdf_async_runtime.h"
#include <cstdio>
#include <memory>
#include <thread>

namespace {
int failures=0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"CHECK failed: %s (%s:%d)\n",#x,__FILE__,__LINE__); ++failures; } } while (false)
using fasticc::PdfSessionRuntime;
auto Image(std::uint32_t edge=1800u) {
    auto image=std::make_shared<fasticc::DecodedImage>();
    image->width=edge; image->height=edge*2u/3u;
    return image;
}
std::size_t Count(PdfSessionRuntime& s, std::uint32_t last) {
    std::size_t count=0;
    for (std::uint32_t page=0; page<=last; ++page) if (s.FindPageCache(page)) ++count;
    return count;
}
void TestCancellationBeforeRetirement() {
    PdfSessionRuntime s;
    const auto generation = s.BeginDocumentOpen(L"active.pdf", 0u);
    auto image = Image();
    s.StorePageCache(0u, image, generation);
    const auto open = s.OpenCancel();
    const auto page = s.PageCancel();
    const auto gallery = s.ResetGalleryCancel();
    const auto photoshop = s.ResetPhotoshopCancel();
    const auto exportWork = s.ResetExportCancel();
    const auto text = s.BeginTextExtraction().cancel;
    s.CancelOperations();
    CHECK(open->load() && page->load() && gallery->load() && photoshop->load() &&
          exportWork->load() && text->load());
    CHECK(s.DocumentActive() && s.Generation() == generation);
    CHECK(s.FindPageCache(0u) == image);
    s.ExitDocumentSession();
    CHECK(!s.DocumentActive());
}
void TestLifecycle() {
    PdfSessionRuntime s;
    CHECK(!s.DocumentActive() && s.PageIndex()==0u && s.Fit());
    const auto generation=s.BeginDocumentOpen(L"sample.pdf",3u);
    CHECK(generation==1u && s.DocumentActive() && s.PageBusy() && s.PageIndex()==3u);
    auto image=Image();
    s.StorePageCache(3u,image,generation);
    CHECK(s.FindPageCache(3u)==image);
    CHECK(!s.ReservePagePrefetch(3u,1200u,generation));
    CHECK(s.ReservePagePrefetch(4u,1200u,generation));
    s.FinishPagePrefetch(4u,generation);
    CHECK(s.ReservePagePrefetch(4u,1200u,generation));
    s.FinishPagePrefetch(4u,generation);
    s.AbortPageRequestStart();
    const auto work=s.BeginPageRequest(4u);
    CHECK(work.operationGeneration>0u && work.cancel && s.PageBusy());
    s.QueuePageRequest({5u,2200u,false});
    CHECK(work.cancel->load(std::memory_order_relaxed));
    const auto completion=s.FinishPageRequest(4u);
    CHECK(completion.queued && completion.queued->pageIndex==5u);
    const auto text=s.BeginTextExtraction();
    CHECK(s.SearchBusy() && text.cancel);
    std::vector<std::wstring> pages{L"hello"};
    CHECK(s.CompleteTextExtraction(text.searchGeneration,std::move(pages),true,L"",false));
    CHECK(!s.SearchBusy() && s.HasText() && s.TextPages().size()==1u);
    s.ExitDocumentSession();
    CHECK(!s.DocumentActive() && !s.PageBusy() && !s.HasText() && !s.FindPageCache(3u));
    s.StorePageCache(3u,image,generation);
    CHECK(!s.FindPageCache(3u));
}
void TestSingleEvictionAndTouch() {
    PdfSessionRuntime s;
    s.SetCacheByteBudget(1024u*1024u*1024u); // Isolate item LRU from byte-pressure tests below.
    const auto generation=s.BeginDocumentOpen(L"lru.pdf",100u);
    for (std::uint32_t page=0; page<32u; ++page) s.StorePageCache(page,Image(),generation);
    const auto first=s.FindPageCache(0u);
    CHECK(first!=nullptr);
    for (int repeat=0; repeat<4; ++repeat) CHECK(s.FindPageCache(0u)==first);
    s.StorePageCache(32u,Image(),generation);
    CHECK(!s.FindPageCache(1u));
    CHECK(s.FindPageCache(0u)==first);
    for (std::uint32_t page=2u; page<=32u; ++page) CHECK(s.FindPageCache(page)!=nullptr);
    CHECK(Count(s,32u)==32u);
}
void TestFullCacheUpdateAndQuality() {
    PdfSessionRuntime s;
    s.SetCacheByteBudget(1024u*1024u*1024u);
    const auto generation=s.BeginDocumentOpen(L"quality.pdf",100u);
    for (std::uint32_t page=0; page<32u; ++page) s.StorePageCache(page,Image(),generation);
    const auto high=Image(3000u);
    s.StorePageCache(10u,high,generation);
    CHECK(s.FindPageCache(10u)==high);
    for (std::uint32_t page=0; page<32u; ++page) CHECK(s.FindPageCache(page)!=nullptr);
    s.StorePageCache(10u,Image(1200u),generation);
    CHECK(s.FindPageCache(10u)==high);
    const auto equal=Image(3000u);
    s.StorePageCache(10u,equal,generation);
    CHECK(s.FindPageCache(10u)==equal);
    s.StorePageCache(10u,nullptr,generation);
    s.StorePageCache(32u,nullptr,generation);
    CHECK(s.FindPageCache(10u)==equal && Count(s,32u)==32u);
    CHECK(PdfSessionRuntime::PageImageMeetsPreview(*equal,3000u,{300.0f,200.0f}));
    CHECK(!PdfSessionRuntime::PageImageMeetsPreview(*equal,3001u,{300.0f,200.0f}));
    CHECK(!PdfSessionRuntime::PageImageMeetsPreview(*equal,1200u,{200.0f,300.0f}));
    CHECK(!PdfSessionRuntime::PageImageMeetsPreview(*Image(0u),0u));
    CHECK(s.ReservePagePrefetch(10u,4000u,generation));
    s.FinishPagePrefetch(10u,generation);
    CHECK(!s.ReservePagePrefetch(10u,3000u,generation,{300.0f,200.0f}));
    CHECK(s.ReservePagePrefetch(10u,1200u,generation,{200.0f,300.0f}));
}
void TestProtectionAndReset() {
    PdfSessionRuntime s;
    s.SetCacheByteBudget(1024u*1024u*1024u);
    auto generation=s.BeginDocumentOpen(L"protected.pdf",1u);
    for (std::uint32_t page=0; page<33u; ++page) s.StorePageCache(page,Image(),generation);
    CHECK(!s.FindPageCache(3u)); // 0/1/2 are protected even though they are oldest.
    s.CommitPageIndex(20u);
    s.StorePageCache(33u,Image(),generation);
    CHECK(!s.FindPageCache(0u)); // Previous protection is no longer sticky.
    s.BeginPageRequest(1u);
    s.StorePageCache(34u,Image(),generation);
    CHECK(!s.FindPageCache(1u)); // A requested page is not the committed current.
    CHECK(s.PageIndex()==20u && s.FindPageCache(19u) && s.FindPageCache(20u) && s.FindPageCache(21u));
    s.CommitCachedPage(4u);
    s.StorePageCache(35u,Image(),generation);
    CHECK(s.FindPageCache(4u)!=nullptr && Count(s,35u)==32u);
    s.ClearPageCache();
    CHECK(Count(s,35u)==0u);
    for (std::uint32_t page=0; page<33u; ++page) s.StorePageCache(page,Image(),generation);
    CHECK(!s.FindPageCache(0u)); // Clear removed the previous current snapshot.
    generation=s.BeginDocumentOpen(L"new.pdf",31u);
    CHECK(Count(s,35u)==0u);
    fasticc::PdfDocumentDescriptor document{L"new.pdf",std::vector<fasticc::PdfPageDescriptor>(40u)};
    s.CompleteDocumentOpen(nullptr,std::move(document),0u);
    for (std::uint32_t page=0; page<33u; ++page) s.StorePageCache(page,Image(),generation);
    CHECK(!s.FindPageCache(2u)); // CompleteOpen publishes page 0 (protects 0/1).
    CHECK(s.FindPageCache(0u)!=nullptr && s.FindPageCache(1u)!=nullptr);
    s.FailDocumentOpen();
    CHECK(Count(s,35u)==0u);
    s.StorePageCache(0u,Image(),generation);
    CHECK(!s.FindPageCache(0u));
}
void TestOldDocumentPrefetch() {
    PdfSessionRuntime s;
    const auto old=s.BeginDocumentOpen(L"old.pdf",0u);
    CHECK(s.ReservePagePrefetch(2u,1200u,old));
    const auto current=s.BeginDocumentOpen(L"new.pdf",0u);
    CHECK(s.ReservePagePrefetch(2u,1200u,current));
    // Complete on another thread after the owner has changed documents.
    std::thread late([&] {
        s.StorePageCache(2u,Image(),old);
        s.FinishPagePrefetch(2u,old);
    });
    late.join();
    CHECK(!s.FindPageCache(2u));
    CHECK(!s.ReservePagePrefetch(2u,1200u,current));
    s.FinishPagePrefetch(2u,current);
    CHECK(s.ReservePagePrefetch(2u,1200u,current));
    s.StorePageCache(2u,Image(),current);
    CHECK(s.FindPageCache(2u)!=nullptr);
    s.ExitDocumentSession();
    s.StorePageCache(2u,Image(),current);
    CHECK(!s.FindPageCache(2u));
    s.StorePageCache(2u,Image(),s.Generation());
    CHECK(!s.FindPageCache(2u));
}
void TestCacheCommitSupersedesPageWork() {
    PdfSessionRuntime s;
    const auto generation=s.BeginDocumentOpen(L"cached.pdf",0u);
    const auto work=s.BeginPageRequest(3u);
    const auto ticket=s.Async().Begin(fasticc::PdfAsyncKind::PagePreview,L"cached.pdf:3");
    s.QueuePageRequest({4u,2200u,false});
    s.StorePageCache(2u,Image(),generation);
    s.CommitCachedPage(2u);
    CHECK(work.cancel->load(std::memory_order_relaxed));
    CHECK(!s.PageCancel()->load(std::memory_order_relaxed));
    CHECK(s.PageRequestGeneration()>work.operationGeneration);
    CHECK(!s.Async().CanCommit(fasticc::PdfAsyncKind::PagePreview,ticket));
    CHECK(s.PageIndex()==2u && !s.PageBusy() && !s.PendingPageIndex() && !s.QueuedPageRequest());
    const auto next=s.BeginPageRequest(5u);
    const auto nextTicket=s.Async().Begin(fasticc::PdfAsyncKind::PagePreview,L"cached.pdf:5");
    CHECK(s.PageBusy() && next.operationGeneration==s.PageRequestGeneration());
    CHECK(s.Async().CanCommit(fasticc::PdfAsyncKind::PagePreview,nextTicket));
    CHECK(!s.Async().DeliverIfCurrent(fasticc::PdfAsyncKind::PagePreview,ticket,[] { return true; }));
}
}

void CompleteTrustedOpen(PdfSessionRuntime& runtime, const std::wstring& path,
    const fasticc::FileIdentityRecord& identity, std::uint32_t count=50u) {
    fasticc::PdfDocumentDescriptor descriptor{};
    descriptor.path=path;
    descriptor.pages.resize(count);
    runtime.CompleteDocumentOpen(nullptr, std::move(descriptor), 0u, identity);
}

void TestInactiveDocumentLifecycle() {
    PdfSessionRuntime s;
    fasticc::FileIdentityRecord identityA{};
    identityA.valid = true;
    identityA.fileSize = 1024000;
    identityA.volumeSerialNumber = 12345;
    identityA.fileIndex = 67890;
    identityA.hasStableFileId = true;
    identityA.logicalPathKey = fasticc::MakeLogicalPathKey(L"docA.pdf", fasticc::FullPath(L"."));

    const auto gen = s.BeginDocumentOpen(L"docA.pdf", 0u);
    CompleteTrustedOpen(s, L"docA.pdf", identityA);
    s.CommitPageIndex(17u);
    s.SetFit(false);
    s.SetZoom(2.5f);

    auto img17 = Image(2200u);
    auto img16 = Image(1800u);
    s.StorePageCache(17u, img17, gen);
    s.StorePageCache(16u, img16, gen);

    // Also populate a search state to verify it is NOT preserved
    const auto search = s.BeginSearch(L"secret");
    CHECK(s.SearchPanelActive());

    // Normal navigation exit preserving inactive record
    s.ExitDocumentSession(true, &identityA, 120.0f, -50.0f);
    CHECK(!s.DocumentActive());
    CHECK(!s.Session());
    CHECK(!s.SearchPanelActive());
    CHECK(s.SearchQuery().empty());
    CHECK(s.InactiveRecordCount() == 1u);
    CHECK(s.HasInactiveRecord(L"docA.pdf"));
    CHECK(!s.FindPageCache(17u)); // Active cache cleared

    auto peeked = s.PeekInactiveRecord(L"docA.pdf", identityA);
    CHECK(peeked.has_value());
    CHECK(peeked->pageIndex == 17u);
    CHECK(peeked->zoom == 2.5f);
    CHECK(!peeked->fit);
    CHECK(peeked->panX == 120.0f);
    CHECK(peeked->panY == -50.0f);
    CHECK(peeked->pages.size() == 2u);

    // Return to docA and restore
    std::uint32_t restoredPage = 0u;
    float restoredZoom = 1.0f;
    bool restoredFit = true;
    float restoredPanX = 0.0f, restoredPanY = 0.0f;

    CHECK(s.RestoreInactiveDocument(L"docA.pdf", identityA, 50u,
        restoredPage, restoredZoom, restoredFit, restoredPanX, restoredPanY));

    CHECK(restoredPage == 17u);
    CHECK(restoredZoom == 2.5f);
    CHECK(!restoredFit);
    CHECK(restoredPanX == 120.0f);
    CHECK(restoredPanY == -50.0f);
    CHECK(s.PageIndex() == 17u);
    CHECK(!s.Fit());
    CHECK(s.Zoom() == 2.5f);
    CHECK(s.FindPageCache(17u) == img17);
    CHECK(s.FindPageCache(16u) == img16);
    CHECK(s.InactiveRecordCount() == 0u); // Moved out of inactive records
}

void TestInactiveDocumentIdentityValidation() {
    PdfSessionRuntime s;
    fasticc::FileIdentityRecord original{};
    original.valid = true;
    original.fileSize = 50000;
    original.volumeSerialNumber = 1;
    original.fileIndex = 2;
    original.hasStableFileId = true;
    original.logicalPathKey = fasticc::MakeLogicalPathKey(L"ident.pdf", fasticc::FullPath(L"."));

    const auto gen = s.BeginDocumentOpen(L"ident.pdf", 0u);
    CompleteTrustedOpen(s, L"ident.pdf", original, 10u);
    s.CommitPageIndex(5u);
    s.StorePageCache(5u, Image(), gen);
    s.ExitDocumentSession(true, &original, 10.0f, 20.0f);
    CHECK(s.InactiveRecordCount() == 1u);

    // 1. Unknown / invalid identity must reject
    fasticc::FileIdentityRecord invalidIdentity{};
    invalidIdentity.valid = false;
    CHECK(!s.PeekInactiveRecord(L"ident.pdf", invalidIdentity).has_value());

    std::uint32_t page = 0u; float zoom = 1.0f; bool fit = true; float px = 0.0f, py = 0.0f;
    CHECK(!s.RestoreInactiveDocument(L"ident.pdf", invalidIdentity, 10u, page, zoom, fit, px, py));
    CHECK(s.InactiveRecordCount() == 1u); // Unchanged

    // 2. Changed identity (e.g. modified file size/index) must reject and drop stale record
    fasticc::FileIdentityRecord modified = original;
    modified.fileSize += 100;
    CHECK(!s.PeekInactiveRecord(L"ident.pdf", modified).has_value());
    CHECK(!s.RestoreInactiveDocument(L"ident.pdf", modified, 10u, page, zoom, fit, px, py));
    CHECK(s.InactiveRecordCount() == 0u); // Stale record purged
}

void TestInactiveDocumentPageCountClamp() {
    PdfSessionRuntime s;
    fasticc::FileIdentityRecord id{};
    id.valid = true;
    id.fileSize = 1000;
    id.volumeSerialNumber = 1;
    id.fileIndex = 10;
    id.hasStableFileId = true;
    id.logicalPathKey = fasticc::MakeLogicalPathKey(L"clamp.pdf", fasticc::FullPath(L"."));

    s.BeginDocumentOpen(L"clamp.pdf", 0u);
    CompleteTrustedOpen(s, L"clamp.pdf", id, 26u);
    s.CommitPageIndex(25u);
    s.ExitDocumentSession(true, &id, 0.0f, 0.0f);

    // Changed page count is a cold-open miss; old pages and bookmark cannot be restored.
    std::uint32_t page = 99u; float zoom = 1.0f; bool fit = true; float px = 0.0f, py = 0.0f;
    CHECK(!s.RestoreInactiveDocument(L"clamp.pdf", id, 10u, page, zoom, fit, px, py));
    CHECK(s.InactiveRecordCount() == 0u);
}

void TestInactiveDocumentCapacityAndTtl() {
    PdfSessionRuntime s;
    s.SetMaxInactiveDocuments(2u);

    auto makeId = [](const std::wstring& path, std::uint64_t fileIdx) {
        fasticc::FileIdentityRecord id{};
        id.valid = true;
        id.fileSize = 1000;
        id.volumeSerialNumber = 1;
        id.fileIndex = fileIdx;
        id.hasStableFileId = true;
        id.logicalPathKey = fasticc::MakeLogicalPathKey(path, fasticc::FullPath(L"."));
        return id;
    };

    auto id1 = makeId(L"1.pdf", 1);
    auto id2 = makeId(L"2.pdf", 2);
    auto id3 = makeId(L"3.pdf", 3);

    // Open & exit 1.pdf
    s.BeginDocumentOpen(L"1.pdf", 0u);
    CompleteTrustedOpen(s, L"1.pdf", id1);
    s.ExitDocumentSession(true, &id1);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));

    // Open & exit 2.pdf
    s.BeginDocumentOpen(L"2.pdf", 0u);
    CompleteTrustedOpen(s, L"2.pdf", id2);
    s.ExitDocumentSession(true, &id2);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));

    CHECK(s.InactiveRecordCount() == 2u);
    CHECK(s.HasInactiveRecord(L"1.pdf"));
    CHECK(s.HasInactiveRecord(L"2.pdf"));

    // Open & exit 3.pdf -> capacity 2 exceeded, oldest (1.pdf) must be evicted!
    s.BeginDocumentOpen(L"3.pdf", 0u);
    CompleteTrustedOpen(s, L"3.pdf", id3);
    s.ExitDocumentSession(true, &id3);

    CHECK(s.InactiveRecordCount() == 2u);
    CHECK(!s.HasInactiveRecord(L"1.pdf")); // Evicted
    CHECK(s.HasInactiveRecord(L"2.pdf"));
    CHECK(s.HasInactiveRecord(L"3.pdf"));

    // TTL expiry: set TTL to 0 seconds, trigger prune via SetMaxInactiveDocuments
    s.SetInactiveTtl(std::chrono::seconds(0));
    CHECK(s.InactiveRecordCount() == 0u); // Expired records pruned
}

void TestInactiveDocumentInvalidation() {
    PdfSessionRuntime s;
    fasticc::FileIdentityRecord id{};
    id.valid = true;
    id.fileSize = 1000;
    id.volumeSerialNumber = 1;
    id.fileIndex = 1;
    id.hasStableFileId = true;
    id.logicalPathKey = fasticc::MakeLogicalPathKey(L"inv.pdf", fasticc::FullPath(L"."));

    s.BeginDocumentOpen(L"inv.pdf", 0u);
    CompleteTrustedOpen(s, L"inv.pdf", id);
    s.ExitDocumentSession(true, &id);
    CHECK(s.HasInactiveRecord(L"inv.pdf"));

    s.InvalidateInactiveRecord(L"inv.pdf");
    CHECK(!s.HasInactiveRecord(L"inv.pdf"));

    s.BeginDocumentOpen(L"inv.pdf", 0u);
    CompleteTrustedOpen(s, L"inv.pdf", id);
    s.ExitDocumentSession(true, &id);
    CHECK(s.InactiveRecordCount() == 1u);

    s.ClearAllInactiveRecords();
    CHECK(s.InactiveRecordCount() == 0u);
}

void TestOpenedIdentityAndSharedBudget() {
    PdfSessionRuntime s;
    fasticc::FileIdentityRecord original{};
    original.valid=true; original.hasStableFileId=true;
    original.fileIndex=1; original.fileSize=256;
    original.logicalPathKey=fasticc::MakeLogicalPathKey(L"bytes.pdf", fasticc::FullPath(L"."));
    auto makeImage=[] {
        auto image=Image(8u); image->height=8u;
        image->srgbPixels.resize(256u); image->displayPixels.resize(256u);
        return image;
    };
    auto generation=s.BeginDocumentOpen(L"bytes.pdf",0u);
    CompleteTrustedOpen(s,L"bytes.pdf",original);
    auto image=makeImage();
    CHECK(PdfSessionRuntime::CalculateImageBytes(image.get())==512u);
    s.StorePageCache(0u,image,generation);
    auto replaced=original; ++replaced.fileIndex;
    s.ExitDocumentSession(true,&replaced);
    CHECK(s.InactiveRecordCount()==0u); // Never stamp old pixels with exit-time identity.
    generation=s.BeginDocumentOpen(L"bytes.pdf",0u);
    s.StorePageCache(0u,image,generation);
    s.ExitDocumentSession(true,&original);
    CHECK(s.InactiveRecordCount()==0u); // Unknown opened identity cannot become trusted at exit.

    generation=s.BeginDocumentOpen(L"bytes.pdf",0u);
    CompleteTrustedOpen(s,L"bytes.pdf",original);
    s.StorePageCache(0u,image,generation);
    s.ExitDocumentSession(true,&original);
    CHECK(s.TotalCachedBytes()==512u);
    s.SetCacheByteBudget(700u);
    generation=s.BeginDocumentOpen(L"active.pdf",0u);
    CompleteTrustedOpen(s,L"active.pdf",replaced);
    s.CommitPageIndex(0u);
    s.StorePageCache(0u,makeImage(),generation);
    CHECK(s.TotalCachedBytes()==512u && s.InactiveRecordCount()==0u);
    s.StorePageCache(1u,makeImage(),generation);
    CHECK(s.FindPageCache(0u) && !s.FindPageCache(1u));
    s.SetCacheByteBudget(128u);
    CHECK(s.TotalCachedBytes()==512u && s.FindPageCache(0u)); // Only current page may be oversize.
    s.ExitDocumentSession(true,&replaced);
    CHECK(s.TotalCachedBytes()==0u); // Oversize becomes reclaimable on exit.
    s.SetCacheByteBudget(2048u);
    generation=s.BeginDocumentOpen(L"bytes.pdf",0u);
    CompleteTrustedOpen(s,L"bytes.pdf",original);
    s.StorePageCache(0u,image,generation);
    s.ExitDocumentSession(true,&original);
    s.SetInactiveTtl(std::chrono::seconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(1050));
    s.MaintainCache();
    CHECK(s.TotalCachedBytes()==0u && s.InactiveRecordCount()==0u);
}

void TestInactiveDirectoryPolicyInvalidation() {
    for (const auto policy : {fasticc::PathCasePolicy::Insensitive, fasticc::PathCasePolicy::Sensitive}) {
        PdfSessionRuntime s;
        const auto cwd = fasticc::FullPath(L".");
        s.SetKeyResolver([cwd, policy](const std::wstring& path) {
            return fasticc::MakeLogicalPathKey(path, cwd, policy);
        });
        fasticc::FileIdentityRecord identity{};
        identity.valid = true;
        identity.logicalPathKey = fasticc::MakeLogicalPathKey(L"Policy.PDF", cwd, policy);
        identity.fileSize = 100u;
        identity.volumeSerialNumber = 1u;
        identity.fileIndex = 2u;
        identity.hasStableFileId = true;
        s.BeginDocumentOpen(L"Policy.PDF", 0u);
        CompleteTrustedOpen(s, L"Policy.PDF", identity);
        s.ExitDocumentSession(true, &identity);
        CHECK(s.HasInactiveRecord(L"Policy.PDF"));
        CHECK(s.HasInactiveRecord(L"policy.pdf") == (policy == fasticc::PathCasePolicy::Insensitive));
        s.InvalidateInactiveRecord(L"policy.pdf");
        CHECK(s.InactiveRecordCount() == (policy == fasticc::PathCasePolicy::Insensitive ? 0u : 1u));
        s.InvalidateInactiveRecord(L"Policy.PDF");
        CHECK(s.InactiveRecordCount() == 0u);
    }
}

void TestPdfScrubLatestWinsLargeDocument() {
    PdfSessionRuntime s;
    s.BeginDocumentOpen(L"scrub-1000.pdf", 0u);
    s.AbortPageRequestStart();

    const auto active = s.BeginPageRequest(0u);
    CHECK(active.cancel && !active.cancel->load(std::memory_order_relaxed));

    // A scrub can generate far more pointer updates than renders. The runtime
    // must coalesce them into exactly one latest queued request.
    for (std::uint32_t page = 0u; page < 1000u; ++page) {
        s.QueuePageRequest({page, 2200u, true});
        CHECK(s.QueuedPageRequest().has_value());
        CHECK(s.QueuedPageRequest()->pageIndex == page);
    }
    CHECK(active.cancel->load(std::memory_order_relaxed));
    CHECK(s.PendingPageIndex().has_value() && *s.PendingPageIndex() == 999u);

    const auto completed = s.FinishPageRequest(0u);
    CHECK(!completed.expected);
    CHECK(completed.queued.has_value());
    CHECK(completed.queued->pageIndex == 999u);
    CHECK(completed.queued->preserveView);
    CHECK(!s.QueuedPageRequest().has_value());

    const auto finalWork = s.BeginPageRequest(completed.queued->pageIndex);
    CHECK(finalWork.operationGeneration > active.operationGeneration);
    CHECK(s.PageBusy());
    CHECK(s.PendingPageIndex().has_value() && *s.PendingPageIndex() == 999u);

    // 1000-page scrub mapping must preserve exact endpoints and monotonicity.
    std::uint32_t previous = 0u;
    for (std::uint32_t sample = 0u; sample <= 1000u; ++sample) {
        const float ratio = static_cast<float>(sample) / 1000.0f;
        const auto page = fasticc::MapPdfScrubRatioToPage(ratio, 1000u);
        CHECK(page >= previous);
        CHECK(page < 1000u);
        previous = page;
    }
    CHECK(fasticc::MapPdfScrubRatioToPage(0.0f, 1000u) == 0u);
    CHECK(fasticc::MapPdfScrubRatioToPage(1.0f, 1000u) == 999u);
}

void TestPdfScrollIndicatorMetricsAndScrubbing() {
    // Idle hides both rail and page badge; hover/drag pins them, even without animation.
    for (const bool animations : {false, true}) {
        CHECK(fasticc::ComputePdfScrollIndicatorOpacity(0u, false, animations) == 1.0f);
        CHECK(fasticc::ComputePdfScrollIndicatorOpacity(1999u, false, animations) == 1.0f);
        CHECK(fasticc::ComputePdfScrollIndicatorOpacity(2200u, false, animations) == 0.0f);
        CHECK(fasticc::ComputePdfScrollIndicatorOpacity(60000u, true, animations) == 1.0f);
        // Renewed movement restarts the hold instead of leaving the badge faded.
        CHECK(fasticc::ComputePdfScrollIndicatorOpacity(0u, false, animations) == 1.0f);
    }
    CHECK(fasticc::ComputePdfScrollIndicatorOpacity(2075u, false, true) == 0.5f);
    CHECK(fasticc::ComputePdfScrollIndicatorOpacity(2075u, false, false) == 0.0f);

    // A two-page thumb used almost the whole rail, leaving only ~12 DIP of travel
    // in wide windows. Size against the rail so each page retains useful travel.
    for (const float width : {400.0f, 1000.0f, 1600.0f}) {
        for (const float scale : {1.0f, 1.5f, 2.0f}) {
            const auto m = fasticc::ComputePdfScrollIndicatorMetrics(0, 0, width, 2u, 0, scale);
            CHECK(m.canScrub);
            CHECK(m.thumbWidth < m.railWidth);
            CHECK(m.travel >= m.railWidth * 0.5f - 0.01f);
            const float ratio = fasticc::ComputePdfScrubRatioFromPointer(m, m.railRight, m.thumbWidth);
            CHECK(fasticc::MapPdfScrubRatioToPage(ratio, 2u) == 1u);
        }
    }
    // Narrow windows must keep ordered clamp bounds and stay inside the
    // client even when the rail is smaller than the normal 18-DIP thumb.
    // Use DIP-equivalent widths at several scales because the production
    // caller passes physical pixels as clientWidth and UiF(1) as uiScale.
    for (const float scale : {1.0f, 1.5f, 2.0f}) {
        for (const float dipWidth : {32.0f, 33.0f, 40.0f, 41.0f, 42.0f,
                                     50.0f, 70.0f, 100.0f}) {
            const float clientLeft = 10.0f * scale;
            const float clientWidth = dipWidth * scale;
            const auto mNarrow = fasticc::ComputePdfScrollIndicatorMetrics(
                clientLeft, 0.0f, clientWidth, 5u, 0.5f, scale);
            if (dipWidth <= 32.0f) {
                CHECK(mNarrow.railWidth == 0.0f);
                CHECK(mNarrow.thumbWidth == 0.0f);
                CHECK(mNarrow.travel == 0.0f);
                CHECK(!mNarrow.canScrub);
                continue;
            }
            CHECK(mNarrow.railWidth >= 0.0f);
            CHECK(mNarrow.railLeft >= clientLeft - 0.01f);
            CHECK(mNarrow.railRight <= clientLeft + clientWidth + 0.01f);
            CHECK(mNarrow.railLeft <= mNarrow.railRight + 0.01f);
            CHECK(mNarrow.thumbWidth >= 0.0f);
            CHECK(mNarrow.thumbWidth <= mNarrow.railWidth + 0.01f);
            CHECK(mNarrow.travel >= -0.01f);
            CHECK(mNarrow.thumbLeft >= mNarrow.railLeft - 0.01f);
            CHECK(mNarrow.thumbLeft + mNarrow.thumbWidth <= mNarrow.railRight + 0.01f);
            if (dipWidth <= 42.0f) {
                CHECK(mNarrow.railWidth > 0.0f);
                CHECK(!mNarrow.canScrub);
                CHECK(mNarrow.travel <= 0.01f);
            } else {
                CHECK(mNarrow.canScrub);
                CHECK(mNarrow.travel > 0.0f);
            }
        }
    }

    // Zero or single page documents cannot scrub
    {
        const auto m0 = fasticc::ComputePdfScrollIndicatorMetrics(0.0f, 0.0f, 1000.0f, 0u, 0.0f, 1.0f);
        CHECK(!m0.canScrub);
        CHECK(fasticc::MapPdfScrubRatioToPage(0.5f, 0u) == 0u);
        CHECK(fasticc::MapPdfPageToScrubRatio(0u, 0u) == 0.0f);

        const auto m1 = fasticc::ComputePdfScrollIndicatorMetrics(0.0f, 0.0f, 1000.0f, 1u, 0.0f, 1.0f);
        CHECK(!m1.canScrub);
        CHECK(fasticc::MapPdfScrubRatioToPage(0.5f, 1u) == 0u);
        CHECK(fasticc::MapPdfPageToScrubRatio(0u, 1u) == 0.0f);
    }

    // Multi-page layout metrics
    {
        const float clientWidth = 1000.0f;
        const std::uint32_t pageCount = 10u;
        const auto m = fasticc::ComputePdfScrollIndicatorMetrics(0.0f, 0.0f, clientWidth, pageCount, 0.0f, 1.0f);
        CHECK(m.canScrub);
        CHECK(m.railWidth == 500.0f); // 1000 * 0.5f = 500
        CHECK(m.railLeft == 250.0f);  // centered: (1000 - 500) / 2
        CHECK(m.railRight == 750.0f);
        CHECK(m.travel > 0.0f);
        CHECK(m.thumbLeft == m.railLeft);

        // When position is 1.0 (last page)
        const auto mLast = fasticc::ComputePdfScrollIndicatorMetrics(0.0f, 0.0f, clientWidth, pageCount, 1.0f, 1.0f);
        CHECK(std::abs((mLast.thumbLeft + mLast.thumbWidth) - mLast.railRight) < 0.01f);

        // Scrub ratio from pointer
        // Click at left edge of thumb with grabOffset 0
        const float ratio0 = fasticc::ComputePdfScrubRatioFromPointer(m, m.railLeft, 0.0f);
        CHECK(std::abs(ratio0 - 0.0f) < 0.001f);

        // Click past right edge
        const float ratioPast = fasticc::ComputePdfScrubRatioFromPointer(m, 2000.0f, 0.0f);
        CHECK(ratioPast == 1.0f);

        // Click before left edge
        const float ratioBefore = fasticc::ComputePdfScrubRatioFromPointer(m, -500.0f, 0.0f);
        CHECK(ratioBefore == 0.0f);
    }

    // Page mapping rounding and clamping
    {
        const std::uint32_t pageCount = 5u; // pages 0, 1, 2, 3, 4
        CHECK(fasticc::MapPdfScrubRatioToPage(0.0f, pageCount) == 0u);
        CHECK(fasticc::MapPdfScrubRatioToPage(0.24f, pageCount) == 1u); // 0.24 * 4 = 0.96 -> 1
        CHECK(fasticc::MapPdfScrubRatioToPage(0.26f, pageCount) == 1u); // 0.26 * 4 = 1.04 -> 1
        CHECK(fasticc::MapPdfScrubRatioToPage(0.50f, pageCount) == 2u); // 0.50 * 4 = 2.0 -> 2
        CHECK(fasticc::MapPdfScrubRatioToPage(0.75f, pageCount) == 3u); // 0.75 * 4 = 3.0 -> 3
        CHECK(fasticc::MapPdfScrubRatioToPage(1.00f, pageCount) == 4u);
        CHECK(fasticc::MapPdfScrubRatioToPage(1.50f, pageCount) == 4u); // clamped
        CHECK(fasticc::MapPdfScrubRatioToPage(-0.5f, pageCount) == 0u); // clamped

        CHECK(fasticc::MapPdfPageToScrubRatio(0u, pageCount) == 0.0f);
        CHECK(fasticc::MapPdfPageToScrubRatio(2u, pageCount) == 0.5f);
        CHECK(fasticc::MapPdfPageToScrubRatio(4u, pageCount) == 1.0f);
        CHECK(fasticc::MapPdfPageToScrubRatio(10u, pageCount) == 1.0f); // clamped
    }
}

void TestReadingSpreadAndPagePlacement() {
    using fasticc::PdfPagePlacement;
    PdfSessionRuntime runtime;
    runtime.BeginDocumentOpen(L"reading.pdf", 0u);
    fasticc::PdfDocumentDescriptor document{L"reading.pdf", {{600, 800}, {600, 800}, {800, 600}, {600, 800}}};
    runtime.CompleteDocumentOpen({}, std::move(document), 0u);
    CHECK(runtime.ReadingPositionCount() == 4u && runtime.ReadingLastPage() == 3u);
    runtime.SetSpread(true);
    CHECK(runtime.ReadingPositionCount() == 3u && runtime.ReadingLastPage() == 2u);
    const auto prefetch = runtime.PageCancel();
    runtime.CommitCachedPage(1u);
    CHECK(!prefetch->load() && runtime.PageCancel() == prefetch);

    const PdfPagePlacement scroll{PdfPagePlacement::Kind::Scroll, 1.5f, 350.0f, 260.0f, 0.5f, 0.0f};
    const PdfPagePlacement zoom{PdfPagePlacement::Kind::Zoom, 1.17f, 710.0f, 300.0f, 0.2f, 0.4f};
    const auto initial = runtime.BeginPageRequest(1u, scroll);
    runtime.QueuePageRequest({2u, 2200u, false, zoom});
    const auto superseded = runtime.FinishPageRequest(1u);
    CHECK(initial.cancel->load() && !superseded.placement && superseded.queued);
    CHECK(superseded.queued && superseded.queued->placement &&
        superseded.queued->placement->kind == PdfPagePlacement::Kind::Zoom);

    runtime.BeginPageRequest(2u, zoom);
    const auto accepted = runtime.FinishPageRequest(2u);
    CHECK(accepted.expected && accepted.placement && accepted.placement->screenX == 710.0f);
    runtime.BeginPageRequest(3u, scroll);
    runtime.ClearPagePlacement();
    const auto reset = runtime.FinishPageRequest(3u);
    CHECK(reset.expected && !reset.placement);
    runtime.ExitDocumentSession();
    CHECK(!runtime.Spread() && runtime.ReadingPositionCount() == 0u);
}

void TestAsyncKindsStayIndependent() {
    fasticc::PdfAsyncRuntime runtime;
    const auto page = runtime.Begin(fasticc::PdfAsyncKind::PagePreview, L"doc:page:1");
    const auto search = runtime.Begin(fasticc::PdfAsyncKind::TextSearch, L"doc:search:1");
    const auto page2 = runtime.Begin(fasticc::PdfAsyncKind::PagePreview, L"doc:page:2");
    CHECK(!runtime.CanCommit(fasticc::PdfAsyncKind::PagePreview, page));
    CHECK(runtime.CanCommit(fasticc::PdfAsyncKind::PagePreview, page2));
    CHECK(runtime.CanCommit(fasticc::PdfAsyncKind::TextSearch, search));
}

void TestAsyncCancelAllAndClosing() {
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

void TestAsyncOldDocumentAndPageCannotPublish() {
    fasticc::PdfAsyncRuntime runtime;
    const auto oldOpen = runtime.Begin(fasticc::PdfAsyncKind::OpenDocument, L"old.pdf:open:1");
    const auto oldPage = runtime.Begin(fasticc::PdfAsyncKind::PagePreview, L"old.pdf:page:1");
    int delivered = 0, published = 0;
    CHECK(runtime.DeliverIfCurrent(fasticc::PdfAsyncKind::PagePreview, oldPage, [&] { ++delivered; return true; }));
    runtime.CancelAll();
    const auto newOpen = runtime.Begin(fasticc::PdfAsyncKind::OpenDocument, L"new.pdf:open:2");
    const auto newPage = runtime.Begin(fasticc::PdfAsyncKind::PagePreview, L"new.pdf:page:2");
    if (runtime.CanCommit(fasticc::PdfAsyncKind::PagePreview, oldPage)) ++published;
    CHECK(delivered == 1 && published == 0);
    CHECK(!runtime.CanCommit(fasticc::PdfAsyncKind::OpenDocument, oldOpen));
    CHECK(!runtime.DeliverIfCurrent(fasticc::PdfAsyncKind::PagePreview, oldPage, [&] { ++delivered; return true; }));
    CHECK(runtime.CanCommit(fasticc::PdfAsyncKind::OpenDocument, newOpen));
    const auto newerPage = runtime.Begin(fasticc::PdfAsyncKind::PagePreview, L"new.pdf:page:3");
    CHECK(!runtime.CanCommit(fasticc::PdfAsyncKind::PagePreview, newPage));
    CHECK(runtime.CanCommit(fasticc::PdfAsyncKind::PagePreview, newerPage));
    runtime.SetClosing(true);
    CHECK(!runtime.CanCommit(fasticc::PdfAsyncKind::PagePreview, newerPage));
}

namespace {
bool EncodeSolidRgbJpegBytes(std::uint32_t width, std::uint32_t height,
                             std::uint8_t r, std::uint8_t g, std::uint8_t b,
                             std::vector<std::uint8_t>& outJpeg) {
    outJpeg.clear();
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninit = SUCCEEDED(comHr);
    IWICImagingFactory* factory = nullptr;
    IStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    bool ok = false;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr) && factory) hr = CreateStreamOnHGlobal(nullptr, TRUE, &stream);
    if (SUCCEEDED(hr) && stream) hr = factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder);
    if (SUCCEEDED(hr) && encoder) hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr) && encoder) hr = encoder->CreateNewFrame(&frame, nullptr);
    if (SUCCEEDED(hr) && frame) hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr) && frame) hr = frame->SetSize(width, height);
    WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
    if (SUCCEEDED(hr) && frame) hr = frame->SetPixelFormat(&pf);
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 3u);
    for (std::size_t i = 0; i < pixels.size(); i += 3u) {
        pixels[i + 0u] = b;
        pixels[i + 1u] = g;
        pixels[i + 2u] = r;
    }
    if (SUCCEEDED(hr) && frame) {
        hr = frame->WritePixels(height, width * 3u, static_cast<UINT>(pixels.size()), pixels.data());
    }
    if (SUCCEEDED(hr) && frame) hr = frame->Commit();
    if (SUCCEEDED(hr) && encoder) hr = encoder->Commit();
    if (SUCCEEDED(hr) && stream) {
        STATSTG stat{};
        if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) && stat.cbSize.QuadPart > 0u) {
            const LARGE_INTEGER zero{};
            if (SUCCEEDED(stream->Seek(zero, STREAM_SEEK_SET, nullptr))) {
                outJpeg.resize(static_cast<std::size_t>(stat.cbSize.QuadPart));
                ULONG readBytes = 0u;
                ok = SUCCEEDED(stream->Read(outJpeg.data(), static_cast<ULONG>(outJpeg.size()), &readBytes)) &&
                    readBytes == outJpeg.size();
            }
        }
    }
    if (frame) frame->Release();
    if (encoder) encoder->Release();
    if (stream) stream->Release();
    if (factory) factory->Release();
    if (uninit) CoUninitialize();
    return ok && !outJpeg.empty();
}

bool WriteRawPdfObjects(const std::filesystem::path& outPath, const std::vector<std::string>& objects) {
    std::string pdf = "%PDF-1.4\n";
    std::vector<std::size_t> offsets;
    offsets.reserve(objects.size() + 1u);
    offsets.push_back(0u);
    for (std::size_t i = 0; i < objects.size(); ++i) {
        offsets.push_back(pdf.size());
        pdf += std::to_string(i + 1u) + " 0 obj\n" + objects[i] + "\nendobj\n";
    }
    const std::size_t xrefPos = pdf.size();
    pdf += "xref\n0 " + std::to_string(objects.size() + 1u) + "\n";
    pdf += "0000000000 65535 f \n";
    for (std::size_t i = 1u; i < offsets.size(); ++i) {
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%010zu 00000 n \n", offsets[i]);
        pdf += buf;
    }
    pdf += "trailer\n<< /Size " + std::to_string(objects.size() + 1u) + " /Root 1 0 R >>\n";
    pdf += "startxref\n" + std::to_string(xrefPos) + "\n%%EOF\n";
    std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(pdf.data(), static_cast<std::streamsize>(pdf.size()));
    return out.good();
}

bool WriteVectorOnlyPdf(const std::filesystem::path& outPath) {
    const std::string content = "0 0 0 rg 10 10 50 50 re f\n";
    return WriteRawPdfObjects(outPath, {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>",
        "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "\nendstream"
    });
}

bool WriteRgbJpegImagePdf(const std::filesystem::path& outPath, const std::vector<std::uint8_t>& jpeg, bool withSMask) {
    const std::string content = "q 64 0 0 64 10 10 cm /Im0 Do Q\n";
    std::string imgDict = "<< /Type /XObject /Subtype /Image /Width 16 /Height 16 "
                          "/ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode /Length " +
                          std::to_string(jpeg.size());
    if (withSMask) imgDict += " /SMask 6 0 R";
    imgDict += " >>\nstream\n";
    imgDict.append(reinterpret_cast<const char*>(jpeg.data()), jpeg.size());
    imgDict += "\nendstream";
    std::vector<std::string> objs = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /Im0 5 0 R >> >> /Contents 4 0 R >>",
        "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "\nendstream",
        imgDict
    };
    if (withSMask) {
        std::string maskBytes(256u, '\x80');
        objs.push_back(
            "<< /Type /XObject /Subtype /Image /Width 16 /Height 16 "
            "/ColorSpace /DeviceGray /BitsPerComponent 8 /Length " +
            std::to_string(maskBytes.size()) + " >>\nstream\n" + maskBytes + "\nendstream");
    }
    return WriteRawPdfObjects(outPath, objs);
}

std::vector<std::uint8_t> LoadSystemCmykIccForTest() {
    wchar_t winDir[MAX_PATH]{};
    const UINT n = GetWindowsDirectoryW(winDir, ARRAYSIZE(winDir));
    if (n == 0u || n >= ARRAYSIZE(winDir)) return {};
    const std::filesystem::path candidates[] = {
        std::filesystem::path(winDir) / L"System32" / L"spool" / L"drivers" / L"color" / L"USWebCoatedSWOP.icc",
        std::filesystem::path(winDir) / L"System32" / L"spool" / L"drivers" / L"color" / L"RSWOP.icm",
    };
    for (const auto& candidate : candidates) {
        std::ifstream in(candidate, std::ios::binary | std::ios::ate);
        if (!in) continue;
        const auto sz = in.tellg();
        if (sz <= 0) continue;
        in.seekg(0);
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(sz));
        if (in.read(reinterpret_cast<char*>(bytes.data()), sz)) return bytes;
    }
    return {};
}

bool RenderCenterBgraPixel(const std::filesystem::path& pdfPath,
                           std::uint8_t& outB, std::uint8_t& outG, std::uint8_t& outR) {
    outB = outG = outR = 0u;
    std::ifstream in(pdfPath, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz <= 0) return false;
    in.seekg(0);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(sz));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), sz)) return false;

    std::wstring err;
    const auto api = qiewer::aiedit::detail::PdfiumApi::Load(err);
    if (!api || !api->bitmapCreateEx || !api->renderPageBitmap) return false;
    qiewer::aiedit::detail::PdfiumExecutionGuard guard;
    auto doc = api->loadMemDocument64(bytes.data(), bytes.size(), nullptr);
    if (!doc) return false;
    auto page = api->loadPage(doc, 0);
    if (!page) {
        api->closeDocument(doc);
        return false;
    }
    std::vector<std::uint8_t> bgra(32u * 32u * 4u, 128u);
    auto bmp = api->bitmapCreateEx(32, 32, qiewer::aiedit::detail::FPDF_BITMAP_BGRA, bgra.data(), 32 * 4);
    bool ok = false;
    if (bmp) {
        api->renderPageBitmap(bmp, page, 0, 0, 32, 32, 0, 0);
        const std::size_t center = (16u * 32u + 16u) * 4u;
        outB = bgra[center + 0u];
        outG = bgra[center + 1u];
        outR = bgra[center + 2u];
        api->bitmapDestroy(bmp);
        ok = true;
    }
    api->closePage(page);
    api->closeDocument(doc);
    return ok;
}

bool QueryFirstImagePixelSize(const std::filesystem::path& pdfPath,
                              std::uint32_t& outW, std::uint32_t& outH) {
    outW = outH = 0u;
    std::ifstream in(pdfPath, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz <= 0) return false;
    in.seekg(0);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(sz));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), sz)) return false;

    std::wstring err;
    const auto api = qiewer::aiedit::detail::PdfiumApi::Load(err);
    if (!api || !api->imageObjGetImageMetadata) return false;
    qiewer::aiedit::detail::PdfiumExecutionGuard guard;
    auto doc = api->loadMemDocument64(bytes.data(), bytes.size(), nullptr);
    if (!doc) return false;
    auto page = api->loadPage(doc, 0);
    if (!page) {
        api->closeDocument(doc);
        return false;
    }
    bool ok = false;
    const int count = api->pageCountObjects(page);
    for (int i = 0; i < count; ++i) {
        auto obj = api->pageGetObject(page, i);
        if (obj && api->pageObjGetType(obj) == qiewer::aiedit::detail::FPDF_PAGEOBJ_IMAGE) {
            qiewer::aiedit::detail::FPDF_IMAGEOBJ_METADATA meta{};
            if (api->imageObjGetImageMetadata(obj, page, &meta)) {
                outW = meta.width;
                outH = meta.height;
                ok = true;
                break;
            }
        }
    }
    api->closePage(page);
    api->closeDocument(doc);
    return ok;
}
}  // namespace

void TestColorModeRuntimeLifecycle() {
    PdfSessionRuntime s;
    const auto docGen = s.BeginDocumentOpen(L"color_test.pdf", 0u);
    auto origSession = std::shared_ptr<fasticc::PdfDocumentSession>(
        reinterpret_cast<fasticc::PdfDocumentSession*>(0x2),
        [](fasticc::PdfDocumentSession*) {});
    fasticc::PdfDocumentDescriptor desc{};
    desc.pages.resize(1u);
    s.CompleteDocumentOpen(origSession, desc, 0u);
    auto rgbPageImg = Image(1200u);
    s.StorePageCache(0u, rgbPageImg, docGen);
    CHECK(s.SourceImageColorMode() == fasticc::PdfImageColorMode::Unknown);
    CHECK(s.CurrentImageColorMode() == fasticc::PdfImageColorMode::Unknown);
    CHECK(!s.HasUnsavedColorChange());

    const auto probe = s.BeginColorProbe();
    CHECK(s.ColorProbeBusy());
    CHECK(!s.CompleteColorProbe(docGen, probe.colorGeneration - 1u, fasticc::PdfImageColorMode::Rgb, 1u, 1u, false));
    CHECK(s.CompleteColorProbe(docGen, probe.colorGeneration, fasticc::PdfImageColorMode::Rgb, 2u, 2u, false));
    CHECK(!s.ColorProbeBusy());
    CHECK(s.SourceImageColorMode() == fasticc::PdfImageColorMode::Rgb);
    CHECK(s.CurrentImageColorMode() == fasticc::PdfImageColorMode::Rgb);
    CHECK(s.PdfImageCount() == 2u && s.PdfConvertibleImageCount() == 2u);

    const auto conv = s.BeginColorConvert();
    CHECK(s.ColorConvertBusy());
    CHECK(s.FailColorConvert(docGen, conv.colorGeneration));
    CHECK(!s.ColorConvertBusy());

    std::error_code ec;
    const auto tempRoot = std::filesystem::temp_directory_path(ec) / L"qiewer_pdf_runtime_color_test";
    std::filesystem::create_directories(tempRoot, ec);
    const auto stagedPath = tempRoot / L"staged.pdf";
    {
        std::ofstream out(stagedPath, std::ios::binary | std::ios::trunc);
        out << "%PDF-1.4\n";
    }
    const auto conv2 = s.BeginColorConvert();
    auto fakeSession = std::shared_ptr<fasticc::PdfDocumentSession>(
        reinterpret_cast<fasticc::PdfDocumentSession*>(0x1),
        [](fasticc::PdfDocumentSession*) {});
    CHECK(s.CommitColorConversion(
        docGen, conv2.colorGeneration, stagedPath.wstring(),
        fasticc::PdfImageColorMode::Cmyk, fakeSession, desc));
    auto cmykPageImg = Image(1200u);
    s.StorePageCache(0u, cmykPageImg, docGen);
    CHECK(s.HasUnsavedColorChange());
    CHECK(s.CurrentImageColorMode() == fasticc::PdfImageColorMode::Cmyk);
    CHECK(s.ActiveBackendPdfPath() == stagedPath.wstring());

    // Instant dual-variant swap back to RGB retains page cache and clears unsaved dirty flag.
    CHECK(s.CanSwapToAlternateColorVariant(fasticc::PdfImageColorMode::Rgb));
    CHECK(s.SwapToAlternateColorVariant());
    CHECK(s.CurrentImageColorMode() == fasticc::PdfImageColorMode::Rgb);
    CHECK(!s.HasUnsavedColorChange());
    CHECK(s.FindPageCache(0u) == rgbPageImg);
    CHECK(std::filesystem::exists(stagedPath, ec));

    // Swap back to cached CMYK without re-converting or re-rendering.
    CHECK(s.CanSwapToAlternateColorVariant(fasticc::PdfImageColorMode::Cmyk));
    CHECK(s.SwapToAlternateColorVariant());
    CHECK(s.CurrentImageColorMode() == fasticc::PdfImageColorMode::Cmyk);
    CHECK(s.HasUnsavedColorChange());
    CHECK(s.FindPageCache(0u) == cmykPageImg);
    CHECK(s.ActiveBackendPdfPath() == stagedPath.wstring());

    // Unsaved conversion: Discard removes staged file and restores source color mode.
    CHECK(s.DiscardStagedColorConversion());
    CHECK(!s.HasUnsavedColorChange());
    CHECK(s.CurrentImageColorMode() == fasticc::PdfImageColorMode::Rgb);
    CHECK(!std::filesystem::exists(stagedPath, ec));

    // Re-commit then Save Copy: clears dirty without discarding the staged preview path,
    // and ExitDocumentSession cleans up the staged file afterward.
    {
        std::ofstream out(stagedPath, std::ios::binary | std::ios::trunc);
        out << "%PDF-1.4\n";
    }
    const auto conv3 = s.BeginColorConvert();
    CHECK(s.CommitColorConversion(
        docGen, conv3.colorGeneration, stagedPath.wstring(),
        fasticc::PdfImageColorMode::Cmyk, fakeSession, desc));
    CHECK(s.MarkColorConversionSaved(false, {}));
    CHECK(!s.HasUnsavedColorChange());
    CHECK(s.CurrentImageColorMode() == fasticc::PdfImageColorMode::Cmyk);
    CHECK(s.ActiveBackendPdfPath() == stagedPath.wstring());
    CHECK(std::filesystem::exists(stagedPath, ec));
    s.ExitDocumentSession(false);
    CHECK(!s.DocumentActive());
    CHECK(!std::filesystem::exists(stagedPath, ec));
    std::filesystem::remove_all(tempRoot, ec);
}

void TestPdfImageColorProbeAndConversionRoundtrip() {
    std::error_code ec;
    const auto root = std::filesystem::temp_directory_path(ec) / L"qiewer_pdf_image_color_e2e";
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);

    const auto vectorPdf = root / L"vector.pdf";
    CHECK(WriteVectorOnlyPdf(vectorPdf));
    const auto vectorProbe = fasticc::ProbePdfImageColorMode(vectorPdf.wstring());
    CHECK(vectorProbe.succeeded);
    CHECK(vectorProbe.mode == fasticc::PdfImageColorMode::NoImages);
    CHECK(vectorProbe.totalImages == 0u);

    std::vector<std::uint8_t> whiteJpeg;
    CHECK(EncodeSolidRgbJpegBytes(16u, 16u, 255u, 255u, 255u, whiteJpeg));

    const auto whiteRgbPdf = root / L"white_rgb_image.pdf";
    CHECK(WriteRgbJpegImagePdf(whiteRgbPdf, whiteJpeg, false));
    const auto whiteProbe = fasticc::ProbePdfImageColorMode(whiteRgbPdf.wstring());
    CHECK(whiteProbe.succeeded);
    CHECK(whiteProbe.mode == fasticc::PdfImageColorMode::Rgb);
    CHECK(whiteProbe.totalImages == 1u && whiteProbe.convertibleImages == 1u);

    std::vector<std::uint8_t> redJpeg;
    CHECK(EncodeSolidRgbJpegBytes(16u, 16u, 230u, 30u, 30u, redJpeg));
    const auto redRgbPdf = root / L"red_rgb_image.pdf";
    CHECK(WriteRgbJpegImagePdf(redRgbPdf, redJpeg, false));

    const auto cmykIcc = LoadSystemCmykIccForTest();
    if (!cmykIcc.empty()) {
        const auto cmykPdf = root / L"white_cmyk.pdf";
        const auto toCmyk = fasticc::ConvertPdfImagesColorMode(
            whiteRgbPdf.wstring(), cmykPdf.wstring(), true, cmykIcc);
        CHECK(toCmyk.succeeded);
        CHECK(toCmyk.convertedCount == 1u);
        CHECK(toCmyk.skippedTransparentCount == 0u);

        {
            std::ifstream cmykIn(cmykPdf, std::ios::binary);
            std::string rawPdf((std::istreambuf_iterator<char>(cmykIn)), std::istreambuf_iterator<char>());
            CHECK(rawPdf.find("/ColorSpace[/ICCBased ") != std::string::npos);
            CHECK(rawPdf.find("/DecodeParms<</ColorTransform 0>>") != std::string::npos);
        }

        std::uint8_t cb = 0u, cg = 0u, cr = 0u;
        CHECK(RenderCenterBgraPixel(cmykPdf, cb, cg, cr));
        CHECK(cb > 235u && cg > 235u && cr > 235u);

        const auto cmykProbe = fasticc::ProbePdfImageColorMode(cmykPdf.wstring());
        CHECK(cmykProbe.succeeded);
        CHECK(cmykProbe.mode == fasticc::PdfImageColorMode::Cmyk);
        CHECK(cmykProbe.convertibleImages == 1u);

        const auto backToRgbPdf = root / L"white_back_rgb.pdf";
        const auto toRgb = fasticc::ConvertPdfImagesColorMode(
            cmykPdf.wstring(), backToRgbPdf.wstring(), false, {});
        CHECK(toRgb.succeeded);
        CHECK(toRgb.convertedCount == 1u);

        std::uint8_t rb = 0u, rg = 0u, rr = 0u;
        CHECK(RenderCenterBgraPixel(backToRgbPdf, rb, rg, rr));
        CHECK(rb > 235u && rg > 235u && rr > 235u);

        const auto reRgbProbe = fasticc::ProbePdfImageColorMode(backToRgbPdf.wstring());
        CHECK(reRgbProbe.succeeded);
        CHECK(reRgbProbe.mode == fasticc::PdfImageColorMode::Rgb);

        const auto redCmykPdf = root / L"red_cmyk.pdf";
        const auto redToCmyk = fasticc::ConvertPdfImagesColorMode(
            redRgbPdf.wstring(), redCmykPdf.wstring(), true, cmykIcc);
        CHECK(redToCmyk.succeeded);
        std::uint8_t rcb = 0u, rcg = 0u, rcr = 0u;
        CHECK(RenderCenterBgraPixel(redCmykPdf, rcb, rcg, rcr));
        CHECK(rcr > 180u && rcg < 90u && rcb < 90u);

        // High-DPI image placed into 64x64 pt box must keep native pixel resolution (400x400), not 72 DPI.
        std::vector<std::uint8_t> hiResJpeg;
        CHECK(EncodeSolidRgbJpegBytes(400u, 400u, 20u, 120u, 220u, hiResJpeg));
        const auto hiResPdf = root / L"hires_rgb.pdf";
        const auto hiResCmykPdf = root / L"hires_cmyk.pdf";
        {
            const std::string content = "q 64 0 0 64 10 10 cm /Im0 Do Q\n";
            std::string imgDict = "<< /Type /XObject /Subtype /Image /Width 400 /Height 400 "
                                  "/ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode /Length " +
                                  std::to_string(hiResJpeg.size()) + " >>\nstream\n";
            imgDict.append(reinterpret_cast<const char*>(hiResJpeg.data()), hiResJpeg.size());
            imgDict += "\nendstream";
            CHECK(WriteRawPdfObjects(hiResPdf, {
                "<< /Type /Catalog /Pages 2 0 R >>",
                "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
                "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << /XObject << /Im0 5 0 R >> >> /Contents 4 0 R >>",
                "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "\nendstream",
                imgDict
            }));
        }
        const auto hiResConv = fasticc::ConvertPdfImagesColorMode(
            hiResPdf.wstring(), hiResCmykPdf.wstring(), true, cmykIcc);
        CHECK(hiResConv.succeeded);
        std::uint32_t hw = 0u, hh = 0u;
        CHECK(QueryFirstImagePixelSize(hiResCmykPdf, hw, hh));
        CHECK(hw == 400u && hh == 400u);
    }

    const auto alphaPdf = root / L"alpha_image.pdf";
    const auto alphaOutPdf = root / L"alpha_out.pdf";
    CHECK(WriteRgbJpegImagePdf(alphaPdf, redJpeg, true));
    const auto alphaProbe = fasticc::ProbePdfImageColorMode(alphaPdf.wstring());
    CHECK(alphaProbe.succeeded);
    CHECK(alphaProbe.totalImages == 1u);
    if (!cmykIcc.empty()) {
        const auto skipRes = fasticc::ConvertPdfImagesColorMode(
            alphaPdf.wstring(), alphaOutPdf.wstring(), true, cmykIcc);
        CHECK(!skipRes.succeeded);
        CHECK(skipRes.convertedCount == 0u);
        CHECK(skipRes.skippedTransparentCount == 1u);
        CHECK(!skipRes.error.empty());
    }

    std::filesystem::remove_all(root, ec);
}

int main() {
    TestCancellationBeforeRetirement(); TestLifecycle(); TestSingleEvictionAndTouch(); TestFullCacheUpdateAndQuality();
    TestProtectionAndReset(); TestOldDocumentPrefetch(); TestCacheCommitSupersedesPageWork();
    TestInactiveDocumentLifecycle(); TestInactiveDocumentIdentityValidation();
    TestInactiveDocumentPageCountClamp(); TestInactiveDocumentCapacityAndTtl();
    TestInactiveDocumentInvalidation();
    TestOpenedIdentityAndSharedBudget();
    TestInactiveDirectoryPolicyInvalidation();
    TestPdfScrubLatestWinsLargeDocument();
    TestPdfScrollIndicatorMetricsAndScrubbing();
    TestReadingSpreadAndPagePlacement();
    TestAsyncKindsStayIndependent();
    TestAsyncCancelAllAndClosing();
    TestAsyncOldDocumentAndPageCannotPublish();
    TestColorModeRuntimeLifecycle();
    TestPdfImageColorProbeAndConversionRoundtrip();
    return failures==0?0:1;
}
