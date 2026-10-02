#include "pdf_document.h"
#include "pdf_session_runtime.h"
#include "pdf_text_search.h"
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
    std::wcout << L"PASS: PR13 public facade worker path and in-process rollback\n"; return 0;
}
