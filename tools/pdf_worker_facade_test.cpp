#include "pdf_document.h"
#include "pdf_text_search.h"
#include <Windows.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
namespace {
std::string BuildPdf() {
    std::vector<std::string> objects;
    objects.push_back("<< /Type /Catalog /Pages 2 0 R >>"); objects.push_back("<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    objects.push_back("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 240 180] /Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>");
    const std::string stream = "BT /F1 16 Tf 32 100 Td (Facade Fallback) Tj ET\n";
    objects.push_back("<< /Length " + std::to_string(stream.size()) + " >>\nstream\n" + stream + "endstream"); objects.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    std::string pdf = "%PDF-1.4\n"; std::vector<std::size_t> offsets(objects.size() + 1u, 0u);
    for (std::size_t i = 0; i < objects.size(); ++i) { offsets[i + 1u] = pdf.size(); pdf += std::to_string(i + 1u) + " 0 obj\n" + objects[i] + "\nendobj\n"; }
    const std::size_t xref = pdf.size(); pdf += "xref\n0 " + std::to_string(objects.size() + 1u) + "\n0000000000 65535 f \n"; char row[32]{};
    for (std::size_t i = 1; i < offsets.size(); ++i) { sprintf_s(row, "%010llu 00000 n \n", static_cast<unsigned long long>(offsets[i])); pdf += row; }
    pdf += "trailer\n<< /Size " + std::to_string(objects.size() + 1u) + " /Root 1 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n"; return pdf;
}
bool WriteFixture(const std::filesystem::path& path) { const auto bytes = BuildPdf(); std::ofstream out(path, std::ios::binary | std::ios::trunc); out.write(bytes.data(), static_cast<std::streamsize>(bytes.size())); return out.good(); }
int Fail(const wchar_t* message, const std::wstring& detail = {}) { std::wcerr << L"FAIL: " << message; if (!detail.empty()) std::wcerr << L": " << detail; std::wcerr << L"\n"; return 1; }
}
int wmain() {
    const auto fixture = std::filesystem::temp_directory_path() / L"qiewer_pr13_pdf_facade_fixture.pdf"; std::error_code ignored; std::filesystem::remove(fixture, ignored); if (!WriteFixture(fixture)) return Fail(L"could not write fixture");
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", L"0")) return Fail(L"could not disable worker for fallback test");
    std::wstring error; auto fallback = fasticc::PdfDocumentSession::Open(fixture.wstring(), error, nullptr); std::shared_ptr<fasticc::DecodedImage> fallbackImage;
    if (!fallback || fallback->PageCount() != 1u || !fallback->RenderPreview(0u, 192u, fallbackImage, error, nullptr, true) || !fallbackImage) return Fail(L"in-process facade fallback failed", error);
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", nullptr)) return Fail(L"could not re-enable worker");
    auto remote = fasticc::PdfDocumentSession::Open(fixture.wstring(), error, nullptr); std::shared_ptr<fasticc::DecodedImage> remoteImage;
    if (!remote || remote->PageCount() != fallback->PageCount() || !remote->RenderPreview(0u, 192u, remoteImage, error, nullptr, true) || !remoteImage || remoteImage->width != fallbackImage->width || remoteImage->height != fallbackImage->height || remoteImage->srgbPixels != fallbackImage->srgbPixels) return Fail(L"worker-backed facade parity failed", error);
    std::vector<std::wstring> pages; if (!fasticc::ExtractPdfTextPages(fixture.wstring(), pages, error, nullptr) || pages.empty()) return Fail(L"worker-backed public text facade failed", error);
    std::filesystem::remove(fixture, ignored); std::wcout << L"PASS: PR13 public facade worker path and in-process rollback\n"; return 0;
}
