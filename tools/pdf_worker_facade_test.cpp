#include "pdf_document.h"
#include "pdf_session_runtime.h"
#include "pdf_text_search.h"
#include "ipc/pdf_worker_client_win.h"
#include <Windows.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
namespace {
std::string BuildPdf(std::uint32_t pageCount) {
    std::vector<std::string> objects;
    objects.push_back("<< /Type /Catalog /Pages 2 0 R >>"); objects.emplace_back();
    std::string kids;
    const auto font=std::to_string(3u+2u*pageCount);
    for (std::uint32_t page=0; page<pageCount; ++page) {
        const auto object=3u+2u*page;
        kids+=std::to_string(object)+" 0 R ";
        objects.push_back("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 240 180] /Resources << /Font << /F1 "+font+" 0 R >> >> /Contents "+std::to_string(object+1u)+" 0 R >>");
        const std::string stream="BT /F1 16 Tf 32 100 Td (Facade Page "+std::to_string(page+1u)+") Tj ET\n";
        objects.push_back("<< /Length "+std::to_string(stream.size())+" >>\nstream\n"+stream+"endstream");
    }
    objects[1]="<< /Type /Pages /Kids ["+kids+"] /Count "+std::to_string(pageCount)+" >>";
    objects.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    std::string pdf = "%PDF-1.4\n"; std::vector<std::size_t> offsets(objects.size() + 1u, 0u);
    for (std::size_t i = 0; i < objects.size(); ++i) { offsets[i + 1u] = pdf.size(); pdf += std::to_string(i + 1u) + " 0 obj\n" + objects[i] + "\nendobj\n"; }
    const std::size_t xref = pdf.size(); pdf += "xref\n0 " + std::to_string(objects.size() + 1u) + "\n0000000000 65535 f \n"; char row[32]{};
    for (std::size_t i = 1; i < offsets.size(); ++i) { sprintf_s(row, "%010llu 00000 n \n", static_cast<unsigned long long>(offsets[i])); pdf += row; }
    pdf += "trailer\n<< /Size " + std::to_string(objects.size() + 1u) + " /Root 1 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n"; return pdf;
}
bool WriteFixture(const std::filesystem::path& path, std::uint32_t pageCount=1u) { const auto bytes = BuildPdf(pageCount); std::ofstream out(path, std::ios::binary | std::ios::trunc); out.write(bytes.data(), static_cast<std::streamsize>(bytes.size())); return out.good(); }
int Fail(const wchar_t* message, const std::wstring& detail = {}) { std::wcerr << L"FAIL: " << message; if (!detail.empty()) std::wcerr << L": " << detail; std::wcerr << L"\n"; return 1; }

bool TestPageCacheNavigation(const std::filesystem::path& path) {
    // The in-process rollback uses Windows.Data.Pdf without a backend page
    // cache, so every RenderPreview call below is a real page render.
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER",L"0")) return false;
    std::wstring error;
    auto session=fasticc::PdfDocumentSession::Open(path.wstring(),error);
    if (!session || session->PageCount()<33u) return false;
    const auto pageCount=session->PageCount();
    fasticc::PdfSessionRuntime runtime;
    auto generation=runtime.BeginDocumentOpen(path.wstring(),0u);
    fasticc::PdfDocumentDescriptor document{path.wstring(),std::vector<fasticc::PdfPageDescriptor>(pageCount)};
    for (std::uint32_t page=0; page<pageCount; ++page)
        if (!session->PageDescriptor(page,document.pages[page],error)) return false;
    runtime.CompleteDocumentOpen(session,document,0u);
    std::uint32_t renders=0u, hits=0u;
    const auto navigate=[&](std::uint32_t page, std::uint32_t edge) {
        auto image=runtime.FindPageCache(page);
        if (image && fasticc::PdfSessionRuntime::PageImageMeetsPreview(*image,edge,document.pages[page])) {
            ++hits;
            runtime.CommitCachedPage(page);
        } else {
            ++renders;
            if (!session->RenderPreview(page,edge,image,error,nullptr,true) || !image) return false;
            runtime.CommitPageIndex(page);
            runtime.StorePageCache(page,image,generation);
        }
        return fasticc::PdfSessionRuntime::PageImageMeetsPreview(*image,edge,document.pages[page]);
    };
    for (std::uint32_t page=0; page<=32u; ++page) if (!navigate(page,192u)) return false;
    if (renders!=33u || hits!=0u || runtime.FindPageCache(0u)) return false;
    for (std::uint32_t page=32u; page>0u; --page) if (!navigate(page,192u)) return false;
    if (renders!=33u || hits!=32u) return false;
    if (!navigate(0u,192u) || renders!=34u) return false;
    if (!navigate(16u,384u) || renders!=35u) return false;
    const auto high=runtime.FindPageCache(16u);
    std::shared_ptr<fasticc::DecodedImage> low;
    if (!session->RenderPreview(16u,192u,low,error,nullptr,true) || !low) return false;
    ++renders;
    runtime.StorePageCache(16u,low,generation);
    if (runtime.FindPageCache(16u)!=high || !navigate(16u,384u) || renders!=36u || hits!=33u) return false;
    // A new open of the same path is a new document generation, not a cache hit.
    const auto oldGeneration=generation;
    generation=runtime.BeginDocumentOpen(path.wstring(),0u);
    runtime.CompleteDocumentOpen(session,document,0u);
    runtime.StorePageCache(0u,high,oldGeneration);
    if (runtime.FindPageCache(0u) || !navigate(0u,192u) || renders!=37u || hits!=33u) return false;
    runtime.ExitDocumentSession();
    if (runtime.FindPageCache(0u)) return false;
    std::wcout << L"PASS: " << pageCount << L"-page real PDF, pages 1-33 forward: 33 renders; 33-2 back: 32 cache hits / 0 renders; evicted page: 1 render; quality upgrade/downgrade and reopen: total " << renders << L" renders / " << hits << L" hits\n";
    return true;
}

bool TestPdfShortReturnReuse(const std::filesystem::path& fixtureA, const std::filesystem::path& fixtureB) {
    for (int useWorker : {0, 1}) {
        if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", useWorker ? nullptr : L"0")) return false;

        fasticc::FileIdentityRecord idA = fasticc::QueryFileIdentity(fixtureA.wstring());
        if (!idA.valid) return false;

        std::wstring error;
        std::uint32_t openCountA = 0u, renderCountA = 0u;

        fasticc::PdfSessionRuntime runtime;

        // 1. Open PDF A at page 17, non-default zoom/pan
        auto genA = runtime.BeginDocumentOpen(fixtureA.wstring(), 17u);
        auto sessionA = fasticc::PdfDocumentSession::Open(fixtureA.wstring(), error);
        if (!sessionA || sessionA->PageCount() <= 17u) return false;
        ++openCountA;

        fasticc::PdfDocumentDescriptor docA{fixtureA.wstring(), std::vector<fasticc::PdfPageDescriptor>(sessionA->PageCount())};
        for (std::uint32_t p = 0; p < sessionA->PageCount(); ++p) {
            if (!sessionA->PageDescriptor(p, docA.pages[p], error)) return false;
        }
        runtime.CompleteDocumentOpen(sessionA, docA, 17u, idA);
        runtime.SetFit(false);
        runtime.SetZoom(2.25f);

        // Render page 17
        std::shared_ptr<fasticc::DecodedImage> img17;
        if (!sessionA->RenderPreview(17u, 192u, img17, error, nullptr, true) || !img17) return false;
        ++renderCountA;
        runtime.StorePageCache(17u, img17, genA);

        // 2. Navigate away from PDF A -> saves inactive record with identity and pan
        runtime.ExitDocumentSession(true, &idA, 120.0f, -60.0f);
        sessionA.reset();
        if (runtime.DocumentActive() || runtime.Session()) return false;
        if (runtime.InactiveRecordCount() != 1u) return false;

        // 3. Open PDF B
        auto genB = runtime.BeginDocumentOpen(fixtureB.wstring(), 0u);
        auto sessionB = fasticc::PdfDocumentSession::Open(fixtureB.wstring(), error);
        if (!sessionB) return false;
        fasticc::PdfDocumentDescriptor docB{fixtureB.wstring(), std::vector<fasticc::PdfPageDescriptor>(sessionB->PageCount())};
        runtime.CompleteDocumentOpen(sessionB, docB, 0u, fasticc::QueryFileIdentity(fixtureB.wstring()));
        std::shared_ptr<fasticc::DecodedImage> imgB0;
        if (!sessionB->RenderPreview(0u, 192u, imgB0, error, nullptr, true) || !imgB0) return false;
        runtime.StorePageCache(0u, imgB0, genB);
        runtime.ExitDocumentSession(false);
        sessionB.reset();

        // 4. Return to PDF A!
        auto peeked = runtime.PeekInactiveRecord(fixtureA.wstring(), idA);
        if (!peeked.has_value()) {
            std::wcerr << L"DEBUG: peeked is nullopt! idA.valid=" << idA.valid
                       << L" idA.key=" << idA.logicalPathKey.Value()
                       << L" resolveKey=" << fasticc::PdfSessionRuntime::ResolvePathKey(fixtureA.wstring()).Value() << L"\n";
        }
        if (!peeked.has_value() || peeked->pageIndex != 17u) return false;

        // Backend re-opens PDF A
        auto sessionA2 = fasticc::PdfDocumentSession::Open(fixtureA.wstring(), error);
        if (!sessionA2) return false;
        ++openCountA;

        auto candIt = peeked->pages.find(17u);
        if (candIt == peeked->pages.end() || !candIt->second.image) return false;

        std::shared_ptr<fasticc::DecodedImage> reusedImage;
        if (fasticc::PdfSessionRuntime::PageImageMeetsPreview(*candIt->second.image, 192u, docA.pages[17u])) {
            reusedImage = candIt->second.image;
            // SKIPPED RenderPreview! renderCountA does not increase!
        } else {
            if (!sessionA2->RenderPreview(17u, 192u, reusedImage, error, nullptr, true)) return false;
            ++renderCountA;
        }

        if (renderCountA != 1u || openCountA != 2u) return false;

        runtime.BeginDocumentOpen(fixtureA.wstring(), 17u);
        runtime.CompleteDocumentOpen(sessionA2, docA, 17u, idA);

        std::uint32_t rPage = 0u; float rZoom = 1.0f; bool rFit = true; float rPanX = 0.0f, rPanY = 0.0f;
        if (!runtime.RestoreInactiveDocument(fixtureA.wstring(), idA, sessionA2->PageCount(),
            rPage, rZoom, rFit, rPanX, rPanY)) return false;

        if (rPage != 17u || rZoom != 2.25f || rFit != false || rPanX != 120.0f || rPanY != -60.0f) return false;
        if (runtime.FindPageCache(17u) != img17) return false;
        if (runtime.FindPageCache(0u)) return false;

        runtime.ExitDocumentSession(false);
    }
    std::wcout << L"PASS: B5 short-return page/view/CPU reuse verified (open count increased, render count stayed 1)\n";
    return true;
}

bool TestFreshWorkerOpenAndLateRelease(const std::filesystem::path& path) {
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER",nullptr) || !WriteFixture(path,25u)) return false;
    std::wstring error;
    auto old=fasticc::PdfDocumentSession::Open(path.wstring(),error);
    if (!old || old->PageCount()!=25u) return false;
    // An explicit open of the same path must obtain fresh backend metadata.
    // Resetting the prior backend releases its handle before replacing the fixture.
    auto other=fasticc::PdfDocumentSession::Open(path.wstring(),error);
    if (!other || other->PageCount()!=25u) return false;
    other.reset();
    const auto before=fasticc::QueryFileIdentity(path.wstring());
    const auto replacement=path.wstring()+L".replacement";
    if (!WriteFixture(replacement,5u) || !MoveFileExW(replacement.c_str(),path.c_str(),
        MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return false;
    const auto after=fasticc::QueryFileIdentity(path.wstring());
    if (fasticc::SameFileIdentity(before,after)) return false;
    auto fresh=fasticc::PdfDocumentSession::Open(path.wstring(),error);
    if (!fresh || fresh->PageCount()!=5u) return false;
    old.reset(); // Releasing an older wrapper cannot close the fresh document's transport.
    std::atomic<bool> cancelledOpen{true};
    std::uint32_t cancelledPageCount=0u;
    if (fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Open(
        path.wstring(),cancelledPageCount,error,&cancelledOpen) !=
        fasticc::ipc::pdfworker::CallStatus::Cancelled) return false;
    // C5: Verify PdfCancellationProbe directly cancels Open and RenderPreview without mirror thread.
    fasticc::PdfCancellationProbe cancellingProbe([]() { return true; });
    std::uint32_t probeCancelledPageCount = 0u;
    if (fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Open(
        path.wstring(), probeCancelledPageCount, error, cancellingProbe) !=
        fasticc::ipc::pdfworker::CallStatus::Cancelled) return false;
    std::shared_ptr<fasticc::DecodedImage> cancelledProbeImage;
    std::wstring probeError;
    if (fresh->RenderPreview(0u, 192u, cancelledProbeImage, probeError, cancellingProbe, true)) return false;
    std::shared_ptr<fasticc::DecodedImage> image;
    if (!fresh->RenderPreview(4u,192u,image,error,nullptr,true) || !image) return false;
    if (!fasticc::ipc::pdfworker::PdfWorkerClient::Shared().CrashProbeForTest(error)) return false;
    if (!fresh->RenderPreview(4u,192u,image,error,nullptr,true) || !image) return false;
    fresh.reset();
    if (!WriteFixture(replacement,3u) || !MoveFileExW(replacement.c_str(),path.c_str(),
        MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return false;
    fresh=fasticc::PdfDocumentSession::Open(path.wstring(),error);
    if (!fresh || fresh->PageCount()!=3u) return false;
    std::wcout << L"PASS: same-path worker reopen sees replaced PDF; final release frees file; late old release preserves current session\n";
    return true;
}
}
int wmain(int argc, wchar_t** argv) {
    const auto artifacts=std::filesystem::current_path()/L"test_artifacts"/L"pdf_facade";
    std::filesystem::create_directories(artifacts);
    const auto fixture = artifacts / L"qiewer_pdf_facade_fixture.pdf";
    if (!WriteFixture(fixture)) return Fail(L"could not write fixture");
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", L"0")) return Fail(L"could not disable worker for fallback test");
    std::wstring error; auto fallback = fasticc::PdfDocumentSession::Open(fixture.wstring(), error, nullptr); std::shared_ptr<fasticc::DecodedImage> fallbackImage;
    if (!fallback || fallback->PageCount() != 1u || !fallback->RenderPreview(0u, 192u, fallbackImage, error, nullptr, true) || !fallbackImage) return Fail(L"in-process facade fallback failed", error);
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", nullptr)) return Fail(L"could not re-enable worker");
    auto remote = fasticc::PdfDocumentSession::Open(fixture.wstring(), error, nullptr); std::shared_ptr<fasticc::DecodedImage> remoteImage;
    if (!remote || remote->PageCount() != fallback->PageCount() || !remote->RenderPreview(0u, 192u, remoteImage, error, nullptr, true) || !remoteImage || remoteImage->width != fallbackImage->width || remoteImage->height != fallbackImage->height || remoteImage->srgbPixels != fallbackImage->srgbPixels) return Fail(L"worker-backed facade parity failed", error);
    std::vector<std::wstring> pages; if (!fasticc::ExtractPdfTextPages(fixture.wstring(), pages, error, nullptr) || pages.empty()) return Fail(L"worker-backed public text facade failed", error);
    const auto navigation=artifacts/L"qiewer_pdf_navigation_40.pdf";
    if (!WriteFixture(navigation,40u) || !TestPageCacheNavigation(navigation)) return Fail(L"real PDF LRU navigation failed");
    if (argc>1 && !TestPageCacheNavigation(std::filesystem::path(argv[1]))) return Fail(L"supplied PDF LRU navigation failed");
    const auto fixtureA = artifacts / L"qiewer_pdf_return_a.pdf";
    const auto fixtureB = artifacts / L"qiewer_pdf_return_b.pdf";
    if (!WriteFixture(fixtureA, 25u) || !WriteFixture(fixtureB, 5u) || !TestPdfShortReturnReuse(fixtureA, fixtureB))
        return Fail(L"B5 PDF short-return reuse failed");
    if (!TestFreshWorkerOpenAndLateRelease(artifacts/L"qiewer_pdf_replaced.pdf"))
        return Fail(L"PDF worker fresh open / release failed");
    std::wcout << L"PASS: PR13 public facade worker path and in-process rollback\n"; return 0;
}
