#include "ai_document_source.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string_view>

namespace qiewer::aiedit {
namespace {
constexpr std::uint64_t kPdfMarkerScanBytes = 8ull * 1024ull * 1024ull;
constexpr std::string_view kPdfMarker = "%PDF-";

bool FindPdfOffset(const std::wstring& path, std::uint64_t& offset) {
    offset = 0;
    std::ifstream stream(std::filesystem::path(path), std::ios::binary);
    if (!stream) return false;
    constexpr std::size_t kChunkBytes = 64u * 1024u;
    std::array<char, kChunkBytes> buffer{};
    std::string tail;
    tail.reserve(kPdfMarker.size() - 1u);
    std::uint64_t consumed = 0;
    while (stream && consumed < kPdfMarkerScanBytes) {
        const std::uint64_t remaining = kPdfMarkerScanBytes - consumed;
        const std::streamsize request = static_cast<std::streamsize>(
            std::min<std::uint64_t>(buffer.size(), remaining));
        stream.read(buffer.data(), request);
        const std::streamsize read = stream.gcount();
        if (read <= 0) break;
        std::string window;
        window.reserve(tail.size() + static_cast<std::size_t>(read));
        window.append(tail);
        window.append(buffer.data(), static_cast<std::size_t>(read));
        const std::size_t found = window.find(kPdfMarker);
        if (found != std::string::npos) {
            offset = consumed - static_cast<std::uint64_t>(tail.size()) + found;
            return true;
        }
        const std::size_t keep = std::min<std::size_t>(kPdfMarker.size() - 1u, window.size());
        tail.assign(window.data() + (window.size() - keep), keep);
        consumed += static_cast<std::uint64_t>(read);
    }
    return false;
}

bool HasIllustratorPostScriptHeader(const std::wstring& path) {
    std::ifstream stream(std::filesystem::path(path), std::ios::binary);
    if (!stream) return false;
    std::array<char, 4096> header{};
    stream.read(header.data(), static_cast<std::streamsize>(header.size()));
    const std::streamsize count = stream.gcount();
    if (count <= 0) return false;
    const std::string_view view(header.data(), static_cast<std::size_t>(count));
    return view.find("%!PS-Adobe-") != std::string_view::npos ||
        view.find("Adobe Illustrator") != std::string_view::npos;
}
}

AiDocumentSource InspectAiDocument(const std::wstring& path) {
    AiDocumentSource result;
    result.path = path;
    if (path.empty()) return result;
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(std::filesystem::path(path), ec);
    if (ec || bytes == 0) return result;
    result.fileBytes = static_cast<std::uint64_t>(bytes);
    std::uint64_t offset = 0;
    if (FindPdfOffset(path, offset) && offset < result.fileBytes) {
        result.kind = AiDocumentKind::PdfCompatible;
        result.pdfOffset = offset;
        return result;
    }
    if (HasIllustratorPostScriptHeader(path)) result.kind = AiDocumentKind::LegacyPostScript;
    return result;
}

bool ReadEmbeddedPdf(const AiDocumentSource& source, std::vector<std::uint8_t>& out, std::wstring& error) {
    out.clear();
    error.clear();
    if (!source.HasEmbeddedPdf() || source.path.empty() || source.pdfOffset >= source.fileBytes) {
        error = L"此 AI 文件没有可用的 PDF 兼容数据";
        return false;
    }
    const std::uint64_t bytes = source.fileBytes - source.pdfOffset;
    if (bytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        error = L"AI 内嵌 PDF 过大";
        return false;
    }
    std::ifstream stream(std::filesystem::path(source.path), std::ios::binary);
    if (!stream) {
        error = L"无法打开 AI 文件";
        return false;
    }
    stream.seekg(static_cast<std::streamoff>(source.pdfOffset), std::ios::beg);
    if (!stream) {
        error = L"AI 内嵌 PDF 偏移无效";
        return false;
    }
    try {
        out.resize(static_cast<std::size_t>(bytes));
    } catch (...) {
        error = L"内存不足，无法读取 AI 元素数据";
        return false;
    }
    if (!out.empty()) stream.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    if (!stream || static_cast<std::size_t>(stream.gcount()) != out.size()) {
        out.clear();
        error = L"AI 内嵌 PDF 读取不完整";
        return false;
    }
    return true;
}

} // namespace qiewer::aiedit
