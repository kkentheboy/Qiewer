#pragma once

#include "ai_element_model.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace qiewer::aiedit {

// Illustrator can legally save a PDF-compatible .ai whose public PDF page is
// empty while the editable artwork survives only in /PieceInfo/Illustrator
// AIPrivateData. Newer Illustrator versions Zstandard-compress that private
// PostScript stream. This bridge recovers the native vector paths into a small
// in-memory PDF so the existing PDFium viewport/edit/export pipeline remains
// vector based instead of falling back to a low-resolution XMP thumbnail.
struct AiNativePdfResult {
    std::vector<std::uint8_t> pdfBytes;
    AiRectF artboardBounds{};
    AiRectF artworkBounds{};
    std::size_t pathCount = 0;
    bool usedZstdPrivateData = false;

    bool Valid() const noexcept {
        return !pdfBytes.empty() && artboardBounds.Valid() && artworkBounds.Valid() && pathCount > 0;
    }
};

bool BuildNativeIllustratorPdf(
    const std::wstring& path, AiNativePdfResult& out, std::wstring& error,
    bool fitArtworkForPreview = false);

} // namespace qiewer::aiedit
