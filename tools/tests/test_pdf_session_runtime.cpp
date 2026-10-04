#include "pdf_session_runtime.h"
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

int main() {
    TestCancellationBeforeRetirement(); TestLifecycle(); TestSingleEvictionAndTouch(); TestFullCacheUpdateAndQuality();
    TestProtectionAndReset(); TestOldDocumentPrefetch(); TestCacheCommitSupersedesPageWork();
    TestInactiveDocumentLifecycle(); TestInactiveDocumentIdentityValidation();
    TestInactiveDocumentPageCountClamp(); TestInactiveDocumentCapacityAndTtl();
    TestInactiveDocumentInvalidation();
    TestOpenedIdentityAndSharedBudget();
    TestInactiveDirectoryPolicyInvalidation();
    return failures==0?0:1;
}
