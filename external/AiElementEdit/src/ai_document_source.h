#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace qiewer::aiedit {

enum class AiDocumentKind : std::uint8_t {
    Invalid = 0,
    PdfCompatible,
    LegacyPostScript,
};

struct AiDocumentSource {
    std::wstring path;
    AiDocumentKind kind = AiDocumentKind::Invalid;
    std::uint64_t pdfOffset = 0;
    std::uint64_t fileBytes = 0;

    bool HasEmbeddedPdf() const noexcept { return kind == AiDocumentKind::PdfCompatible; }
};

AiDocumentSource InspectAiDocument(const std::wstring& path);
bool ReadEmbeddedPdf(const AiDocumentSource& source, std::vector<std::uint8_t>& out, std::wstring& error);

} // namespace qiewer::aiedit
