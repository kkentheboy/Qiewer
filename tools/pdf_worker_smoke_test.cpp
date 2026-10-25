#include "pdf_document.h"
#include "pdf_text_search.h"
#include "file_identity.h"
#include "ipc/pdf_worker_client_win.h"
#include <Windows.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>
namespace {
std::string BuildPdf() {
    std::vector<std::string> objects;
    objects.push_back("<< /Type /Catalog /Pages 2 0 R >>");
    objects.push_back("<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    objects.push_back("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 200] /Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>");
    const std::string stream = "BT /F1 18 Tf 40 120 Td (Hello PR13 PDF Worker) Tj ET\n";
    objects.push_back("<< /Length " + std::to_string(stream.size()) + " >>\nstream\n" + stream + "endstream");
    objects.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    std::string pdf = "%PDF-1.4\n";
    std::vector<std::size_t> offsets(objects.size() + 1u, 0u);
    for (std::size_t i = 0; i < objects.size(); ++i) { offsets[i + 1u] = pdf.size(); pdf += std::to_string(i + 1u) + " 0 obj\n" + objects[i] + "\nendobj\n"; }
    const std::size_t xref = pdf.size();
    pdf += "xref\n0 " + std::to_string(objects.size() + 1u) + "\n0000000000 65535 f \n";
    char row[32]{};
    for (std::size_t i = 1; i < offsets.size(); ++i) { sprintf_s(row, "%010llu 00000 n \n", static_cast<unsigned long long>(offsets[i])); pdf += row; }
    pdf += "trailer\n<< /Size " + std::to_string(objects.size() + 1u) + " /Root 1 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n";
    return pdf;
}
bool WriteFixture(const std::filesystem::path& path) { const std::string bytes = BuildPdf(); std::ofstream out(path, std::ios::binary | std::ios::trunc); out.write(bytes.data(), static_cast<std::streamsize>(bytes.size())); return out.good(); }
std::vector<char> ReadBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::vector<char>(std::istreambuf_iterator<char>(input), {});
}
int Fail(const wchar_t* message, const std::wstring& detail = {}) { std::wcerr << L"FAIL: " << message; if (!detail.empty()) std::wcerr << L": " << detail; std::wcerr << L"\n"; return 1; }
}
int wmain() {
    using fasticc::ipc::pdfworker::CallStatus; using fasticc::ipc::pdfworker::PdfWorkerClient;
    const auto fixture = std::filesystem::temp_directory_path() / L"qiewer_pr13_pdf_worker_fixture.pdf";
    const auto exportPath = std::filesystem::temp_directory_path() / L"qiewer_pr13_pdf_worker_export.png";
    std::error_code ignored; std::filesystem::remove(fixture, ignored); std::filesystem::remove(exportPath, ignored);
    if (!WriteFixture(fixture)) return Fail(L"could not write fixture");
    std::wstring error; auto local = fasticc::PdfDocumentSession::Open(fixture.wstring(), error, nullptr);
    if (!local || local->PageCount() != 1u) return Fail(L"in-process baseline open failed", error);
    auto& client = PdfWorkerClient::Shared();
    if (!client.SetCacheQuota(16ull * 1024ull * 1024ull, error)) return Fail(L"worker cache quota request failed", error);
    std::uint32_t remotePages = 0u;
    if (client.Open(fixture.wstring(), remotePages, error, nullptr, 41u) != CallStatus::Success || remotePages != local->PageCount()) return Fail(L"worker open parity failed", error);
    fasticc::PdfPageDescriptor localDescriptor{}, remoteDescriptor{};
    if (!local->PageDescriptor(0u, localDescriptor, error, nullptr, true)) return Fail(L"local descriptor failed", error);
    if (client.PageDescriptor(fixture.wstring(), 0u, remoteDescriptor, error, nullptr, 42u) != CallStatus::Success || std::fabs(localDescriptor.widthDip - remoteDescriptor.widthDip) > 0.01f || std::fabs(localDescriptor.heightDip - remoteDescriptor.heightDip) > 0.01f) return Fail(L"worker descriptor parity failed", error);
    std::shared_ptr<fasticc::DecodedImage> localImage, remoteImage;
    if (!local->RenderPreview(0u, 256u, localImage, error, nullptr, true) || !localImage) return Fail(L"local render failed", error);
    if (client.RenderPreview(fixture.wstring(), 0u, 256u, remoteImage, error, nullptr, 43u) != CallStatus::Success || !remoteImage || remoteImage->width != localImage->width || remoteImage->height != localImage->height || remoteImage->srgbPixels != localImage->srgbPixels) return Fail(L"worker SharedSurface render parity failed", error);
    std::shared_ptr<fasticc::DecodedImage> cachedImage;
    if (client.RenderPreview(fixture.wstring(), 0u, 256u, cachedImage, error, nullptr, 44u) != CallStatus::Success || !cachedImage || cachedImage->srgbPixels != remoteImage->srgbPixels) return Fail(L"worker render-cache replay failed", error);
    fasticc::FileIdentityRecord exportIdentity{};
    if (client.RenderPng(fixture.wstring(), 0u, exportPath.wstring(), 96u, error, nullptr, 45u,
            &exportIdentity) != CallStatus::Success || !std::filesystem::exists(exportPath) ||
        std::filesystem::file_size(exportPath) == 0u || !exportIdentity.valid ||
        !exportIdentity.hasStableFileId ||
        !fasticc::SameFileIdentity(exportIdentity,
            fasticc::QueryFileIdentity(exportPath.wstring(), false)))
        return Fail(L"worker PNG export identity failed", error);
    const auto exportedBytes = ReadBytes(exportPath);
    error.clear();
    if (client.RenderPng(fixture.wstring(), 0u, exportPath.wstring(), 96u, error, nullptr, 45u) == CallStatus::Success ||
        ReadBytes(exportPath) != exportedBytes) return Fail(L"worker PNG export overwrote existing target", error);
    std::vector<std::wstring> localPages, remoteTextPages;
    if (!fasticc::ExtractPdfTextPages(fixture.wstring(), localPages, error, nullptr)) return Fail(L"local text extraction failed", error);
    if (client.ExtractTextPages(fixture.wstring(), remoteTextPages, error, nullptr, 46u) != CallStatus::Success || remoteTextPages != localPages) return Fail(L"worker text extraction parity failed", error);
    fasticc::PdfTextSearchReport localSearch{}, remoteSearch{};
    if (!fasticc::SearchPdfTextLayer(fixture.wstring(), L"Hello", localSearch, error, nullptr)) return Fail(L"local search failed", error);
    if (client.SearchText(fixture.wstring(), L"Hello", remoteSearch, error, nullptr, 47u) != CallStatus::Success || remoteSearch.matchCount != localSearch.matchCount || remoteSearch.snippets != localSearch.snippets) return Fail(L"worker search parity failed", error);
    bool remoteHasText = false; const bool localHasText = fasticc::CheckPdfHasTextLayer(fixture.wstring(), error, nullptr);
    if (client.HasText(fixture.wstring(), remoteHasText, error, nullptr, 48u) != CallStatus::Success || remoteHasText != localHasText) return Fail(L"worker text-layer parity failed", error);
    error.clear(); if (!client.CrashProbeForTest(error)) return Fail(L"worker crash probe did not isolate failure", error);
    error.clear(); remotePages = 0u;
    if (client.Open(fixture.wstring(), remotePages, error, nullptr, 49u) != CallStatus::Success || remotePages != 1u) return Fail(L"worker did not recover after crash", error);
    client.Shutdown(); std::filesystem::remove(fixture, ignored); std::filesystem::remove(exportPath, ignored);
    std::wcout << L"PASS: PR13 PDF worker open/render/text/cache/crash-restart parity\n"; return 0;
}
