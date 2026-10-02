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
int main() {
    TestLifecycle(); TestSingleEvictionAndTouch(); TestFullCacheUpdateAndQuality();
    TestProtectionAndReset(); TestOldDocumentPrefetch(); TestCacheCommitSupersedesPageWork();
    return failures==0?0:1;
}
