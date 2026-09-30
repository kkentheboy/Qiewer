#include "pdf_text_search.h"

#include "ai_pdfium_runtime.h"

#include <windows.h>
#include <filter.h>
#include <filterr.h>
#include <cierror.h>

#include <algorithm>
#include <array>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string_view>
#include <vector>

namespace fasticc {
namespace {

using LoadIFilterFn = HRESULT (WINAPI*)(LPCWSTR, IUnknown*, void**);
using qiewer::aiedit::detail::FPDF_DOCUMENT;
using qiewer::aiedit::detail::FPDF_PAGE;
using qiewer::aiedit::detail::FPDF_TEXTPAGE;
using qiewer::aiedit::detail::PdfiumApi;

constexpr std::size_t kMaxExtractedCharacters = 8u * 1024u * 1024u;
constexpr std::uint64_t kMaxPdfSearchBytes = 512ull * 1024ull * 1024ull;

bool Cancelled(const std::atomic<bool>* cancel) noexcept {
    return cancel && cancel->load(std::memory_order_relaxed);
}

std::wstring Lowercase(std::wstring text) {
    std::transform(text.begin(), text.end(), text.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(c));
    });
    return text;
}

std::wstring CleanSnippet(std::wstring_view text) {
    std::wstring result;
    result.reserve(text.size());
    bool previousSpace = false;
    for (wchar_t c : text) {
        const bool space = std::iswspace(c) != 0;
        if (space) {
            if (!previousSpace) result.push_back(L' ');
        } else {
            result.push_back(c);
        }
        previousSpace = space;
    }
    while (!result.empty() && result.front() == L' ') result.erase(result.begin());
    while (!result.empty() && result.back() == L' ') result.pop_back();
    return result;
}

void AppendUnicode(std::wstring& out, unsigned int codePoint) {
    if (codePoint == 0u || codePoint > 0x10ffffu ||
        (codePoint >= 0xd800u && codePoint <= 0xdfffu)) return;
    if (codePoint <= 0xffffu) {
        out.push_back(static_cast<wchar_t>(codePoint));
        return;
    }
    codePoint -= 0x10000u;
    out.push_back(static_cast<wchar_t>(0xd800u + (codePoint >> 10u)));
    out.push_back(static_cast<wchar_t>(0xdc00u + (codePoint & 0x3ffu)));
}

bool ExtractTextPage(
    const PdfiumApi& api,
    FPDF_TEXTPAGE textPage,
    std::wstring& out,
    std::size_t maximumCharacters,
    bool probeOnly) {
    out.clear();
    if (!textPage || !api.textCountChars) return true;
    const int count = std::max(0, api.textCountChars(textPage));
    if (count <= 0) return true;

    if (api.textGetUnicode) {
        const int limit = probeOnly ? count : std::min<int>(
            count, static_cast<int>(std::min<std::size_t>(maximumCharacters, INT_MAX)));
        for (int i = 0; i < limit; ++i) {
            const unsigned int cp = api.textGetUnicode(textPage, i);
            if (probeOnly) {
                if (cp != 0u && (cp > 0xffffu || std::iswspace(static_cast<wchar_t>(cp)) == 0)) {
                    out.push_back(L'x');
                    return true;
                }
            } else {
                AppendUnicode(out, cp);
            }
        }
        return true;
    }

    // Some PDFium binary distributions omit FPDFText_GetUnicode but still
    // export FPDFText_GetText. Accept either public text API so normal PDF text
    // processing does not accidentally depend on a specific PDFium build.
    if (api.textGetText) {
        const int requested = probeOnly ? std::min(count, 256) : std::min<int>(
            count, static_cast<int>(std::min<std::size_t>(maximumCharacters, INT_MAX - 1)));
        if (requested <= 0) return true;
        std::vector<unsigned short> buffer(static_cast<std::size_t>(requested) + 1u, 0u);
        const int written = api.textGetText(textPage, 0, requested, buffer.data());
        const int usable = std::max(0, std::min<int>(written, static_cast<int>(buffer.size())));
        for (int i = 0; i < usable; ++i) {
            const unsigned short unit = buffer[static_cast<std::size_t>(i)];
            if (unit == 0u) break;
            if (probeOnly) {
                if (std::iswspace(static_cast<wchar_t>(unit)) == 0) {
                    out.push_back(L'x');
                    return true;
                }
            } else {
                out.push_back(static_cast<wchar_t>(unit));
            }
        }
        return true;
    }
    return false;
}

bool ReadPdfBytes(const std::wstring& path, std::vector<std::uint8_t>& bytes, std::wstring& error) {
    bytes.clear();
    std::error_code ec;
    const std::uint64_t fileBytes = std::filesystem::file_size(std::filesystem::path(path), ec);
    if (ec || fileBytes == 0u) {
        error = L"无法读取 PDF 文件";
        return false;
    }
    if (fileBytes > kMaxPdfSearchBytes || fileBytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        error = L"PDF 文件过大，无法在受控内存范围内搜索";
        return false;
    }
    std::ifstream stream(std::filesystem::path(path), std::ios::binary);
    if (!stream) {
        error = L"无法读取 PDF 文件";
        return false;
    }
    bytes.resize(static_cast<std::size_t>(fileBytes));
    stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!stream || static_cast<std::size_t>(stream.gcount()) != bytes.size()) {
        bytes.clear();
        error = L"PDF 文件读取不完整";
        return false;
    }
    return true;
}

// Prefer Qiewer's bundled PDFium. Windows IFilter is only a compatibility
// fallback: many otherwise searchable PDFs have no registered PDF IFilter on a
// clean Windows installation, which previously left the Search button disabled.
bool ExtractWithPdfium(
    const std::wstring& path,
    std::wstring& text,
    bool& truncated,
    bool& available,
    std::wstring& error,
    const std::atomic<bool>* cancel,
    bool probeOnly) {
    text.clear();
    truncated = false;
    available = false;
    if (Cancelled(cancel)) {
        error = L"PDF 搜索已取消";
        return false;
    }

    std::wstring runtimeError;
    auto api = PdfiumApi::Load(runtimeError);
    if (!api || !api->HasTextExtraction()) {
        error = std::move(runtimeError);
        return false;
    }
    available = true;

    std::vector<std::uint8_t> bytes;
    if (!ReadPdfBytes(path, bytes, error)) return false;
    FPDF_DOCUMENT document = api->loadMemDocument64(bytes.data(), bytes.size(), nullptr);
    if (!document) {
        error = qiewer::aiedit::detail::DescribePdfiumError(*api, L"无法读取 PDF 文本层");
        return false;
    }

    const int pageCount = std::max(0, api->getPageCount(document));
    bool ok = true;
    for (int pageIndex = 0; pageIndex < pageCount && !Cancelled(cancel); ++pageIndex) {
        FPDF_PAGE page = api->loadPage(document, pageIndex);
        if (!page) continue;
        FPDF_TEXTPAGE textPage = api->textLoadPage(page);
        if (textPage) {
            std::wstring pageText;
            const std::size_t room = kMaxExtractedCharacters > text.size()
                ? kMaxExtractedCharacters - text.size() : 0u;
            if (!ExtractTextPage(*api, textPage, pageText, room, probeOnly)) {
                api->textClosePage(textPage);
                api->closePage(page);
                error = L"当前 pdfium.dll 没有可用的 PDF 文字提取接口";
                ok = false;
                break;
            }
            if (probeOnly) {
                if (!pageText.empty()) text.push_back(L'x');
            } else if (room > 0u) {
                if (pageText.size() > room) {
                    text.append(pageText.data(), room);
                    truncated = true;
                } else {
                    text += pageText;
                }
            } else {
                truncated = true;
            }
            api->textClosePage(textPage);
        }
        api->closePage(page);
        if (probeOnly && !text.empty()) break;
        if (truncated) break;
    }
    if (Cancelled(cancel)) {
        error = L"PDF 搜索已取消";
        ok = false;
    }
    api->closeDocument(document);
    if (ok && !probeOnly && !text.empty() && text.back() != L'\n') text.push_back(L'\n');
    return ok;
}

bool ExtractWithIFilter(
    const std::wstring& path,
    std::wstring& text,
    bool& truncated,
    std::wstring& error,
    const std::atomic<bool>* cancel,
    bool probeOnly) {
    text.clear();
    truncated = false;
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitialize = SUCCEEDED(comHr);
    if (FAILED(comHr) && comHr != RPC_E_CHANGED_MODE) {
        error = L"无法初始化 PDF 文本搜索";
        return false;
    }

    HMODULE queryModule = LoadLibraryW(L"query.dll");
    if (!queryModule) {
        if (uninitialize) CoUninitialize();
        error = L"Windows 文本筛选服务不可用";
        return false;
    }
    const auto loadIFilter = reinterpret_cast<LoadIFilterFn>(GetProcAddress(queryModule, "LoadIFilter"));
    if (!loadIFilter) {
        FreeLibrary(queryModule);
        if (uninitialize) CoUninitialize();
        error = L"Windows 文本筛选服务不可用";
        return false;
    }

    IFilter* filter = nullptr;
    const HRESULT loadHr = loadIFilter(path.c_str(), nullptr, reinterpret_cast<void**>(&filter));
    if (FAILED(loadHr) || !filter) {
        FreeLibrary(queryModule);
        if (uninitialize) CoUninitialize();
        error = L"当前系统没有可用的 PDF 文本层筛选器";
        return false;
    }

    ULONG outputFlags = 0u;
    const HRESULT initHr = filter->Init(
        IFILTER_INIT_CANON_PARAGRAPHS | IFILTER_INIT_HARD_LINE_BREAKS |
            IFILTER_INIT_APPLY_INDEX_ATTRIBUTES,
        0u, nullptr, &outputFlags);
    if (FAILED(initHr)) {
        filter->Release();
        FreeLibrary(queryModule);
        if (uninitialize) CoUninitialize();
        error = L"无法读取 PDF 文本层";
        return false;
    }

    while (!Cancelled(cancel)) {
        STAT_CHUNK chunk{};
        const SCODE chunkResult = filter->GetChunk(&chunk);
        if (chunkResult == FILTER_E_END_OF_CHUNKS) break;
        if (FAILED(chunkResult)) break;
        if ((chunk.flags & CHUNK_TEXT) == 0u) continue;

        for (;;) {
            std::array<wchar_t, 4096> buffer{};
            ULONG characters = static_cast<ULONG>(probeOnly ? 255u : buffer.size() - 1u);
            const SCODE textResult = filter->GetText(&characters, buffer.data());
            if (characters > 0u) {
                if (probeOnly) {
                    for (ULONG i = 0; i < characters; ++i) {
                        if (std::iswspace(buffer[i]) == 0) {
                            text.push_back(L'x');
                            break;
                        }
                    }
                } else {
                    const std::size_t room = kMaxExtractedCharacters > text.size()
                        ? kMaxExtractedCharacters - text.size() : 0u;
                    const std::size_t appendCount = std::min<std::size_t>(room, characters);
                    if (appendCount > 0u) text.append(buffer.data(), appendCount);
                    if (appendCount < characters || text.size() >= kMaxExtractedCharacters) truncated = true;
                }
            }
            if ((probeOnly && !text.empty()) || truncated ||
                textResult == FILTER_S_LAST_TEXT || textResult == FILTER_E_NO_MORE_TEXT || FAILED(textResult)) break;
        }
        if ((probeOnly && !text.empty()) || truncated) break;
        if (!probeOnly) text.push_back(L'\n');
    }

    filter->Release();
    FreeLibrary(queryModule);
    if (uninitialize) CoUninitialize();
    if (Cancelled(cancel)) {
        error = L"PDF 搜索已取消";
        return false;
    }
    return true;
}

bool ExtractPdfText(
    const std::wstring& path,
    std::wstring& text,
    bool& truncated,
    std::wstring& error,
    const std::atomic<bool>* cancel,
    bool probeOnly) {
    bool pdfiumAvailable = false;
    std::wstring pdfiumError;
    if (ExtractWithPdfium(path, text, truncated, pdfiumAvailable, pdfiumError, cancel, probeOnly)) return true;
    if (Cancelled(cancel)) {
        error = L"PDF 搜索已取消";
        return false;
    }

    // If PDFium is unavailable or could not open this particular document, keep
    // the older Windows Search filter path as a compatibility fallback.
    std::wstring filterError;
    if (ExtractWithIFilter(path, text, truncated, filterError, cancel, probeOnly)) return true;
    error = pdfiumAvailable && !pdfiumError.empty() ? pdfiumError : filterError;
    if (error.empty()) error = !pdfiumError.empty() ? pdfiumError : L"无法读取 PDF 文本层";
    return false;
}

bool SearchWithPdfiumGeometry(
    const std::wstring& path,
    const std::wstring& query,
    PdfTextSearchReport& report,
    bool& available,
    std::wstring& error,
    const std::atomic<bool>* cancel) {
    available = false;
    std::wstring runtimeError;
    auto api = PdfiumApi::Load(runtimeError);
    if (!api || !api->HasTextExtraction()) {
        error = std::move(runtimeError);
        return false;
    }
    available = true;

    std::vector<std::uint8_t> bytes;
    if (!ReadPdfBytes(path, bytes, error)) return false;
    FPDF_DOCUMENT document = api->loadMemDocument64(bytes.data(), bytes.size(), nullptr);
    if (!document) {
        error = qiewer::aiedit::detail::DescribePdfiumError(*api, L"无法读取 PDF 文本层");
        return false;
    }

    constexpr std::size_t kMaximumCountedMatches = 10000u;
    constexpr std::size_t kMaximumGeometryMatches = 512u;
    constexpr std::size_t kMaximumSnippets = 12u;
    const std::wstring lowerQuery = Lowercase(query);
    const int pageCount = std::max(0, api->getPageCount(document));
    bool ok = true;
    for (int pageIndex = 0; pageIndex < pageCount && report.matchCount < kMaximumCountedMatches; ++pageIndex) {
        if (Cancelled(cancel)) {
            error = L"PDF 搜索已取消";
            ok = false;
            break;
        }
        FPDF_PAGE page = api->loadPage(document, pageIndex);
        if (!page) continue;
        FPDF_TEXTPAGE textPage = api->textLoadPage(page);
        if (!textPage) {
            api->closePage(page);
            continue;
        }
        const int charCount = std::max(0, api->textCountChars(textPage));
        std::wstring pageText;
        std::vector<int> textUnitToPdfChar;
        pageText.reserve(static_cast<std::size_t>(charCount));
        textUnitToPdfChar.reserve(static_cast<std::size_t>(charCount));
        if (api->textGetUnicode) {
            for (int charIndex = 0; charIndex < charCount; ++charIndex) {
                const unsigned int cp = api->textGetUnicode(textPage, charIndex);
                const std::size_t before = pageText.size();
                AppendUnicode(pageText, cp);
                while (textUnitToPdfChar.size() < pageText.size()) textUnitToPdfChar.push_back(charIndex);
                if (pageText.size() == before && cp == 0u) {
                    // Keep PDF character indexing monotonic without adding an
                    // invisible searchable code unit.
                }
            }
        } else if (api->textGetText && charCount > 0) {
            std::vector<unsigned short> buffer(static_cast<std::size_t>(charCount) + 1u, 0u);
            const int written = api->textGetText(textPage, 0, charCount, buffer.data());
            const int usable = std::max(0, std::min<int>(written, charCount));
            for (int i = 0; i < usable && buffer[static_cast<std::size_t>(i)] != 0u; ++i) {
                pageText.push_back(static_cast<wchar_t>(buffer[static_cast<std::size_t>(i)]));
                textUnitToPdfChar.push_back(std::min(i, charCount - 1));
            }
        }

        const std::wstring lowerText = Lowercase(pageText);
        std::size_t position = 0u;
        while (position < lowerText.size() && report.matchCount < kMaximumCountedMatches) {
            const std::size_t found = lowerText.find(lowerQuery, position);
            if (found == std::wstring::npos) break;
            ++report.matchCount;
            const std::size_t snippetStart = found > 48u ? found - 48u : 0u;
            const std::size_t snippetEnd = std::min(pageText.size(), found + query.size() + 72u);
            std::wstring snippet = CleanSnippet(std::wstring_view(pageText).substr(snippetStart, snippetEnd - snippetStart));
            if (snippetStart > 0u) snippet.insert(0u, L"…");
            if (snippetEnd < pageText.size()) snippet += L"…";
            if (report.snippets.size() < kMaximumSnippets) report.snippets.push_back(snippet);

            if (report.matches.size() < kMaximumGeometryMatches && !textUnitToPdfChar.empty() && found < textUnitToPdfChar.size()) {
                const std::size_t lastUnit = std::min(
                    textUnitToPdfChar.size() - 1u,
                    found + std::max<std::size_t>(1u, lowerQuery.size()) - 1u);
                const int firstPdfChar = std::max(0, textUnitToPdfChar[found]);
                const int lastPdfChar = std::max(firstPdfChar, textUnitToPdfChar[lastUnit]);
                PdfTextMatch match{};
                match.pageIndex = static_cast<std::uint32_t>(pageIndex);
                match.startChar = static_cast<std::uint32_t>(firstPdfChar);
                match.charCount = static_cast<std::uint32_t>(lastPdfChar - firstPdfChar + 1);
                match.snippet = std::move(snippet);

                if (api->textGetCharBox && api->getPageWidthF && api->getPageHeightF) {
                    const double pageWidth = std::max(1.0, static_cast<double>(api->getPageWidthF(page)));
                    const double pageHeight = std::max(1.0, static_cast<double>(api->getPageHeightF(page)));
                    double unionLeft = pageWidth;
                    double unionRight = 0.0;
                    double unionBottom = pageHeight;
                    double unionTop = 0.0;
                    bool haveBox = false;
                    for (int charIndex = firstPdfChar; charIndex <= lastPdfChar; ++charIndex) {
                        double left = 0.0, right = 0.0, bottom = 0.0, top = 0.0;
                        if (!api->textGetCharBox(textPage, charIndex, &left, &right, &bottom, &top)) continue;
                        if (!(right > left && top > bottom)) continue;
                        unionLeft = std::min(unionLeft, left);
                        unionRight = std::max(unionRight, right);
                        unionBottom = std::min(unionBottom, bottom);
                        unionTop = std::max(unionTop, top);
                        haveBox = true;
                    }
                    if (haveBox) {
                        PdfTextMatchRect rect{};
                        rect.left = static_cast<float>(std::clamp(unionLeft / pageWidth, 0.0, 1.0));
                        rect.right = static_cast<float>(std::clamp(unionRight / pageWidth, 0.0, 1.0));
                        rect.top = static_cast<float>(std::clamp(1.0 - unionTop / pageHeight, 0.0, 1.0));
                        rect.bottom = static_cast<float>(std::clamp(1.0 - unionBottom / pageHeight, 0.0, 1.0));
                        if (rect.right > rect.left && rect.bottom > rect.top) match.rects.push_back(rect);
                    }
                }
                report.matches.push_back(std::move(match));
            }
            position = found + std::max<std::size_t>(1u, lowerQuery.size());
        }
        api->textClosePage(textPage);
        api->closePage(page);
    }
    api->closeDocument(document);
    return ok;
}

void BuildSearchReport(
    const std::wstring& text,
    const std::wstring& query,
    PdfTextSearchReport& report) {
    const std::wstring lowerText = Lowercase(text);
    const std::wstring lowerQuery = Lowercase(query);
    constexpr std::size_t kMaximumCountedMatches = 10000u;
    constexpr std::size_t kMaximumSnippets = 12u;
    std::size_t position = 0u;
    while (position < lowerText.size() && report.matchCount < kMaximumCountedMatches) {
        const std::size_t found = lowerText.find(lowerQuery, position);
        if (found == std::wstring::npos) break;
        ++report.matchCount;
        if (report.snippets.size() < kMaximumSnippets) {
            const std::size_t start = found > 48u ? found - 48u : 0u;
            const std::size_t end = std::min(text.size(), found + query.size() + 72u);
            std::wstring snippet = CleanSnippet(std::wstring_view(text).substr(start, end - start));
            if (start > 0u) snippet.insert(0u, L"…");
            if (end < text.size()) snippet += L"…";
            report.snippets.push_back(std::move(snippet));
        }
        position = found + std::max<std::size_t>(1u, lowerQuery.size());
    }
}

}  // namespace

bool ExtractPdfTextPages(
    const std::wstring& path,
    std::vector<std::wstring>& pages,
    std::wstring& error,
    const std::atomic<bool>* cancel) {
    pages.clear();
    error.clear();
    if (path.empty()) {
        error = L"PDF 路径为空";
        return false;
    }
    if (Cancelled(cancel)) {
        error = L"PDF 文字读取已取消";
        return false;
    }

    std::wstring runtimeError;
    auto api = PdfiumApi::Load(runtimeError);
    if (!api) {
        error = runtimeError.empty() ? L"PDF 文字组件不可用" : runtimeError;
        return false;
    }
    if (!api->HasTextExtraction()) {
        error = L"当前 pdfium.dll 没有可用的 PDF 文字提取接口";
        return false;
    }

    std::vector<std::uint8_t> bytes;
    if (!ReadPdfBytes(path, bytes, error)) return false;
    FPDF_DOCUMENT document = api->loadMemDocument64(bytes.data(), bytes.size(), nullptr);
    if (!document) {
        error = qiewer::aiedit::detail::DescribePdfiumError(*api, L"无法读取 PDF 文字内容");
        return false;
    }

    const int pageCount = std::max(0, api->getPageCount(document));
    pages.resize(static_cast<std::size_t>(pageCount));
    std::size_t totalCharacters = 0u;
    bool ok = true;
    for (int pageIndex = 0; pageIndex < pageCount; ++pageIndex) {
        if (Cancelled(cancel)) {
            error = L"PDF 文字读取已取消";
            ok = false;
            break;
        }
        FPDF_PAGE page = api->loadPage(document, pageIndex);
        if (!page) continue;
        FPDF_TEXTPAGE textPage = api->textLoadPage(page);
        if (textPage) {
            const std::size_t room = kMaxExtractedCharacters > totalCharacters
                ? kMaxExtractedCharacters - totalCharacters : 0u;
            std::wstring pageText;
            if (!ExtractTextPage(*api, textPage, pageText, room, false)) {
                api->textClosePage(textPage);
                api->closePage(page);
                error = L"当前 pdfium.dll 没有可用的 PDF 文字提取接口";
                ok = false;
                break;
            }
            if (pageText.size() > room) pageText.resize(room);
            pages[static_cast<std::size_t>(pageIndex)] = std::move(pageText);
            totalCharacters += pages[static_cast<std::size_t>(pageIndex)].size();
            api->textClosePage(textPage);
        }
        api->closePage(page);
        if (totalCharacters >= kMaxExtractedCharacters) break;
    }
    api->closeDocument(document);
    if (!ok) pages.clear();
    return ok;
}

bool SearchPdfTextLayer(
    const std::wstring& path,
    const std::wstring& query,
    PdfTextSearchReport& report,
    std::wstring& error,
    const std::atomic<bool>* cancel) {
    report = {};
    error.clear();
    if (path.empty() || query.empty()) {
        error = L"请输入要搜索的文字";
        return false;
    }
    if (Cancelled(cancel)) {
        error = L"PDF 搜索已取消";
        return false;
    }

    bool pdfiumAvailable = false;
    std::wstring pdfiumError;
    if (SearchWithPdfiumGeometry(path, query, report, pdfiumAvailable, pdfiumError, cancel)) {
        return true;
    }
    if (Cancelled(cancel)) {
        error = L"PDF 搜索已取消";
        return false;
    }

    // Geometry is available only from PDFium. Keep Windows IFilter as the
    // compatibility fallback for searchable documents whose bundled PDFium
    // cannot open the text layer. Such results retain snippets/count but have
    // no synthetic rectangles.
    std::wstring text;
    bool truncated = false;
    std::wstring fallbackError;
    if (!ExtractWithIFilter(path, text, truncated, fallbackError, cancel, false)) {
        error = pdfiumAvailable && !pdfiumError.empty() ? pdfiumError : fallbackError;
        if (error.empty()) error = L"无法读取 PDF 文本层";
        return false;
    }
    if (text.empty()) {
        error = L"PDF 没有可搜索的文本层；扫描件请使用内容识别";
        return false;
    }
    BuildSearchReport(text, query, report);
    if (truncated && report.matchCount == 0u) {
        error = L"PDF 文本层过大，已在受控范围内搜索；未找到匹配";
    }
    return true;
}

bool CheckPdfHasTextLayer(
    const std::wstring& path,
    const std::atomic<bool>* cancel) {
    if (path.empty() || Cancelled(cancel)) return false;
    std::wstring text;
    std::wstring error;
    bool truncated = false;
    return ExtractPdfText(path, text, truncated, error, cancel, true) && !text.empty();
}

}  // namespace fasticc
