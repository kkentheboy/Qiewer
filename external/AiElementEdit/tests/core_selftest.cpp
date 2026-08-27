#include "ai_document_source.h"
#include "ai_element_model.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstring>

namespace {
std::filesystem::path TempFile(const wchar_t* name, const char* bytes) {
    auto path = std::filesystem::temp_directory_path() / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes, static_cast<std::streamsize>(strlen(bytes)));
    return path;
}
}

int main() {
    using namespace qiewer::aiedit;
    bool ok = true;
    const auto pdf = TempFile(L"QiewerAiElementEdit_pdf.ai", "%!PS-Adobe-3.0\nabc\n%PDF-1.7\nrest");
    const auto legacy = TempFile(L"QiewerAiElementEdit_legacy.ai", "%!PS-Adobe-3.0\n%%Creator: Adobe Illustrator\n");
    const auto invalid = TempFile(L"QiewerAiElementEdit_invalid.ai", "not illustrator");
    const auto a = InspectAiDocument(pdf.wstring());
    const auto b = InspectAiDocument(legacy.wstring());
    const auto c = InspectAiDocument(invalid.wstring());
    ok = ok && a.kind == AiDocumentKind::PdfCompatible && a.pdfOffset > 0 && a.HasEmbeddedPdf();
    ok = ok && b.kind == AiDocumentKind::LegacyPostScript && !b.HasEmbeddedPdf();
    ok = ok && c.kind == AiDocumentKind::Invalid;
    AiElementAdjustment adjustment;
    ok = ok && adjustment.IsIdentity();
    adjustment.saturation = 0.5f;
    ok = ok && !adjustment.IsIdentity();
    std::error_code ec;
    std::filesystem::remove(pdf, ec); std::filesystem::remove(legacy, ec); std::filesystem::remove(invalid, ec);
    if (!ok) {
        std::wcerr << L"QiewerAiElementEdit core self-test failed\n";
        return 1;
    }
    std::wcout << L"QiewerAiElementEdit core self-test passed\n";
    return 0;
}
