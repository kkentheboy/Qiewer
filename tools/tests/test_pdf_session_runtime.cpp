#include "pdf_session_runtime.h"
#include <cassert>
#include <memory>
int main(){
    fasticc::PdfSessionRuntime s;
    assert(!s.DocumentActive() && s.PageIndex()==0u && s.Fit());

    const auto generation=s.BeginDocumentOpen(L"sample.pdf",3u);
    assert(generation==1u && s.DocumentActive() && s.PageBusy() && s.PageIndex()==3u);

    auto image=std::make_shared<fasticc::DecodedImage>();
    image->width=1800u; image->height=1200u;
    s.StorePageCache(3u,image);
    assert(s.FindPageCache(3u)==image);
    assert(!s.ReservePagePrefetch(3u,1200u));
    assert(s.ReservePagePrefetch(4u,1200u));
    s.FinishPagePrefetch(4u);
    assert(s.ReservePagePrefetch(4u,1200u));
    s.FinishPagePrefetch(4u);

    s.AbortPageRequestStart();
    const auto work=s.BeginPageRequest(4u);
    assert(work.operationGeneration>0u && work.cancel && s.PageBusy());
    s.QueuePageRequest({5u,2200u,false});
    assert(work.cancel->load(std::memory_order_relaxed));
    const auto completion=s.FinishPageRequest(4u);
    assert(completion.queued && completion.queued->pageIndex==5u);

    const auto text=s.BeginTextExtraction();
    assert(s.SearchBusy() && text.cancel);
    std::vector<std::wstring> pages{L"hello"};
    assert(s.CompleteTextExtraction(text.searchGeneration,std::move(pages),true,L"",false));
    assert(!s.SearchBusy() && s.HasText() && s.TextPages().size()==1u);

    s.ExitDocumentSession();
    assert(!s.DocumentActive() && !s.PageBusy() && !s.HasText() && !s.FindPageCache(3u));
}
