#include "ai_element_document.h"
#include "ai_native_pdf_bridge.h"

#include "../../../src/file_commit_transaction.h"
#include "../../../src/file_handle_stream.h"

#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <limits>
#include <new>
#include <set>
#include <unordered_set>

namespace qiewer::aiedit {

const wchar_t* AiElementTypeLabel(AiElementType type) noexcept {
    switch (type) {
        case AiElementType::Group: return L"组";
        case AiElementType::Path: return L"路径";
        case AiElementType::Text: return L"文字";
        case AiElementType::Image: return L"图片";
        case AiElementType::Shading: return L"渐变";
        default: return L"元素";
    }
}

} // namespace qiewer::aiedit

namespace qiewer::aiedit::detail {
namespace {

bool RenderCancelled(const std::atomic<std::uint64_t>* generation, std::uint64_t expected,
    const std::function<bool()>* cancelProbe = nullptr) noexcept {
    if (generation && generation->load(std::memory_order_acquire) != expected) return true;
    return cancelProbe && *cancelProbe && (*cancelProbe)();
}

struct ProgressivePauseContext {
    FPDF_IFSDK_PAUSE pause{};
    const std::atomic<std::uint64_t>* generation = nullptr;
    std::uint64_t expected = 0;
    const std::function<bool()>* cancelProbe = nullptr;
};

FPDF_BOOL NeedToPauseProgressiveRender(FPDF_IFSDK_PAUSE* raw) {
    auto* ctx = raw ? static_cast<ProgressivePauseContext*>(raw->user) : nullptr;
    return ctx && RenderCancelled(ctx->generation, ctx->expected, ctx->cancelProbe) ? 1 : 0;
}

AiElementType ConvertType(int type) {
    switch (type) {
        case FPDF_PAGEOBJ_FORM: return AiElementType::Group;
        case FPDF_PAGEOBJ_PATH: return AiElementType::Path;
        case FPDF_PAGEOBJ_TEXT: return AiElementType::Text;
        case FPDF_PAGEOBJ_IMAGE: return AiElementType::Image;
        case FPDF_PAGEOBJ_SHADING: return AiElementType::Shading;
        default: return AiElementType::Unknown;
    }
}

std::wstring BuildElementName(AiElementType type, std::uint64_t id) {
    return std::wstring(AiElementTypeLabel(type)) + L" " + std::to_wstring(id);
}

bool Contains(const AiRectF& r, float x, float y) {
    return r.Valid() && x >= r.left && x <= r.right && y >= r.bottom && y <= r.top;
}

AiRectF UnionRect(const AiRectF& a, const AiRectF& b) {
    if (!a.Valid()) return b;
    if (!b.Valid()) return a;
    return AiRectF{std::min(a.left, b.left), std::min(a.bottom, b.bottom),
        std::max(a.right, b.right), std::max(a.top, b.top)};
}

bool SameRect(const AiRectF& a, const AiRectF& b) noexcept {
    constexpr float eps = 0.001f;
    return a.Valid() && b.Valid() && std::fabs(a.left-b.left)<eps &&
        std::fabs(a.bottom-b.bottom)<eps && std::fabs(a.right-b.right)<eps &&
        std::fabs(a.top-b.top)<eps;
}

struct ScopedExportHandle final {
    HANDLE value = INVALID_HANDLE_VALUE;

    ScopedExportHandle() = default;
    explicit ScopedExportHandle(HANDLE handle) noexcept : value(handle) {}
    ScopedExportHandle(const ScopedExportHandle&) = delete;
    ScopedExportHandle& operator=(const ScopedExportHandle&) = delete;
    ~ScopedExportHandle() {
        if (value != INVALID_HANDLE_VALUE && value != nullptr) CloseHandle(value);
    }
    HANDLE release() noexcept {
        const HANDLE result = value;
        value = INVALID_HANDLE_VALUE;
        return result;
    }
};

std::atomic<std::uint64_t> g_exportStageSequence{0u};

bool MarkExportHandleForDelete(HANDLE file) noexcept {
    if (file == INVALID_HANDLE_VALUE || file == nullptr) return false;
    FILE_DISPOSITION_INFO disposition{};
    disposition.DeleteFile = TRUE;
    return SetFileInformationByHandle(
        file, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
}

std::filesystem::path ExportStagePath(const std::wstring& destination, std::uint32_t attempt) {
    const std::filesystem::path finalPath(destination);
    const std::wstring name = finalPath.filename().wstring() + L".qiewer-ai-stage-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(GetTickCount64()) + L"-" +
        std::to_wstring(g_exportStageSequence.fetch_add(1u, std::memory_order_relaxed)) +
        L"-" + std::to_wstring(attempt) + L".tmp";
    return finalPath.parent_path() / name;
}

HRESULT VerifyPngOnOwnedHandle(
    IWICImagingFactory* factory, HANDLE file,
    std::uint32_t expectedWidth, std::uint32_t expectedHeight) noexcept {
    if (!factory || file == INVALID_HANDLE_VALUE || file == nullptr) return E_INVALIDARG;
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN))
        return HRESULT_FROM_WIN32(GetLastError());
    auto* fileStream = new (std::nothrow) fasticc::FileHandleStream(file);
    if (!fileStream) return E_OUTOFMEMORY;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    HRESULT hr = factory->CreateDecoderFromStream(
        fileStream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder);
    if (SUCCEEDED(hr)) {
        UINT frameCount = 0u;
        hr = decoder->GetFrameCount(&frameCount);
        if (SUCCEEDED(hr) && frameCount == 0u) hr = WINCODEC_ERR_BADIMAGE;
    }
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0u, &frame);
    UINT width = 0u, height = 0u;
    if (SUCCEEDED(hr)) hr = frame->GetSize(&width, &height);
    if (SUCCEEDED(hr) && (width != expectedWidth || height != expectedHeight))
        hr = WINCODEC_ERR_BADIMAGE;
    if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&converter);
    if (SUCCEEDED(hr)) hr = converter->Initialize(
        frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
        WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(hr)) {
        WICRect firstPixel{0, 0, 1, 1};
        std::array<BYTE, 4u> pixel{};
        hr = converter->CopyPixels(&firstPixel, 4u, static_cast<UINT>(pixel.size()), pixel.data());
    }
    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    fileStream->Release();
    return hr;
}

void RetainOwnedStageIfPresent(
    const std::filesystem::path& stagePath,
    const fasticc::FileIdentityRecord& expected,
    AiExportFileResult* result) noexcept {
    if (!result || stagePath.empty() || !expected.valid || !expected.hasStableFileId) return;
    const auto current = fasticc::QueryFileIdentity(stagePath.wstring(), false);
    if (fasticc::SameFileIdentity(expected, current))
        result->retainedStagePath = stagePath.wstring();
}

void RetainUnknownStage(
    const std::filesystem::path& stagePath, AiExportFileResult* result) noexcept {
    if (!result || stagePath.empty() || !result->retainedStagePath.empty()) return;
    const DWORD attributes = GetFileAttributesW(stagePath.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return;
    }
    result->retainedStagePath = stagePath.wstring();
    result->retainedStageIdentityUnknown = true;
}

std::wstring ExportHresultText(HRESULT hr) {
    wchar_t code[32]{};
    swprintf_s(code, L"0x%08X", static_cast<unsigned>(hr));
    return L"PNG 导出失败：" + std::wstring(code);
}

bool SamePhysicalFileObject(
    const fasticc::FileIdentityRecord& left,
    const fasticc::FileIdentityRecord& right) noexcept {
    return left.valid && right.valid && left.hasStableFileId && right.hasStableFileId &&
        left.volumeSerialNumber == right.volumeSerialNumber &&
        left.fileIndex == right.fileIndex;
}

float Clamp01(float v) { return std::max(0.0f, std::min(1.0f, v)); }

void RgbToHsv(float r, float g, float b, float& h, float& s, float& v) {
    const float mx = std::max({r, g, b});
    const float mn = std::min({r, g, b});
    const float d = mx - mn;
    v = mx;
    s = mx <= 0.0f ? 0.0f : d / mx;
    if (d <= 1e-6f) { h = 0.0f; return; }
    if (mx == r) h = std::fmod((g - b) / d, 6.0f);
    else if (mx == g) h = (b - r) / d + 2.0f;
    else h = (r - g) / d + 4.0f;
    h *= 60.0f;
    if (h < 0.0f) h += 360.0f;
}

void HsvToRgb(float h, float s, float v, float& r, float& g, float& b) {
    h = std::fmod(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    const float c = v * s;
    const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = v - c;
    float rr = 0.0f, gg = 0.0f, bb = 0.0f;
    if (h < 60.0f) { rr = c; gg = x; }
    else if (h < 120.0f) { rr = x; gg = c; }
    else if (h < 180.0f) { gg = c; bb = x; }
    else if (h < 240.0f) { gg = x; bb = c; }
    else if (h < 300.0f) { rr = x; bb = c; }
    else { rr = c; bb = x; }
    r = rr + m; g = gg + m; b = bb + m;
}

} // namespace

AiElementDocument::AffineMatrix AiElementDocument::Compose(
    const AffineMatrix& outer, const AffineMatrix& inner) {
    // Compose for PDF matrices using x' = a*x + c*y + e and
    // y' = b*x + d*y + f. The returned matrix applies inner first,
    // then outer.
    return AffineMatrix{
        outer.a * inner.a + outer.c * inner.b,
        outer.b * inner.a + outer.d * inner.b,
        outer.a * inner.c + outer.c * inner.d,
        outer.b * inner.c + outer.d * inner.d,
        outer.a * inner.e + outer.c * inner.f + outer.e,
        outer.b * inner.e + outer.d * inner.f + outer.f};
}

bool AiElementDocument::Invert(const AffineMatrix& matrix, AffineMatrix& inverse) {
    const double determinant = matrix.a * matrix.d - matrix.b * matrix.c;
    if (!std::isfinite(determinant) || std::fabs(determinant) < 1e-12) return false;
    const double invDet = 1.0 / determinant;
    inverse.a = matrix.d * invDet;
    inverse.b = -matrix.b * invDet;
    inverse.c = -matrix.c * invDet;
    inverse.d = matrix.a * invDet;
    inverse.e = -(inverse.a * matrix.e + inverse.c * matrix.f);
    inverse.f = -(inverse.b * matrix.e + inverse.d * matrix.f);
    return std::isfinite(inverse.a) && std::isfinite(inverse.b) &&
        std::isfinite(inverse.c) && std::isfinite(inverse.d) &&
        std::isfinite(inverse.e) && std::isfinite(inverse.f);
}

AiRectF AiElementDocument::TransformRect(const AiRectF& rect, const AffineMatrix& matrix) {
    if (!rect.Valid()) return rect;
    const auto tx = [&](double x, double y) { return matrix.a * x + matrix.c * y + matrix.e; };
    const auto ty = [&](double x, double y) { return matrix.b * x + matrix.d * y + matrix.f; };
    const double x0 = tx(rect.left, rect.bottom), y0 = ty(rect.left, rect.bottom);
    const double x1 = tx(rect.right, rect.bottom), y1 = ty(rect.right, rect.bottom);
    const double x2 = tx(rect.left, rect.top), y2 = ty(rect.left, rect.top);
    const double x3 = tx(rect.right, rect.top), y3 = ty(rect.right, rect.top);
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1) ||
        !std::isfinite(x2) || !std::isfinite(y2) || !std::isfinite(x3) || !std::isfinite(y3)) return {};
    return AiRectF{
        static_cast<float>(std::min({x0, x1, x2, x3})),
        static_cast<float>(std::min({y0, y1, y2, y3})),
        static_cast<float>(std::max({x0, x1, x2, x3})),
        static_cast<float>(std::max({y0, y1, y2, y3}))};
}

AiElementDocument::~AiElementDocument() {
    ClosePdfDocument();
}

void AiElementDocument::ClosePdfDocument() noexcept {
    PdfiumExecutionGuard execution;
    if (api_) {
        for (auto& page : pages_) {
            if (page.page) api_->closePage(page.page);
            page.page = nullptr;
        }
        if (document_) api_->closeDocument(document_);
    }
    pages_.clear();
    document_ = nullptr;
}

bool AiElementDocument::HasPageObjects() const {
    PdfiumExecutionGuard execution;
    if (!api_ || !api_->pageCountObjects) return false;
    for (const auto& page : pages_) {
        if (page.page && api_->pageCountObjects(page.page) > 0) return true;
    }
    return false;
}

std::unique_ptr<AiElementDocument> AiElementDocument::Open(
    const std::wstring& path, std::wstring& error, bool enumerateElements) {
    error.clear();
    auto doc = std::unique_ptr<AiElementDocument>(new AiElementDocument());
    doc->source_ = InspectAiDocument(path);
    if (doc->source_.kind == AiDocumentKind::Invalid) {
        error = L"当前文件不是可拆解的 Illustrator 文档";
        return {};
    }

    doc->api_ = PdfiumApi::Load(error);
    if (!doc->api_) return {};

    const auto loadPdfBytes = [&](const wchar_t* failurePrefix) -> bool {
        PdfiumExecutionGuard execution;
        doc->document_ = doc->api_->loadMemDocument64(
            doc->pdfBytes_.data(), doc->pdfBytes_.size(), nullptr);
        if (!doc->document_) {
            error = DescribePdfiumError(*doc->api_, failurePrefix);
            return false;
        }
        if (!doc->ParsePages(error)) return false;
        return true;
    };

    bool needNativeRecovery = !doc->source_.HasEmbeddedPdf();
    if (!needNativeRecovery) {
        if (!ReadEmbeddedPdf(doc->source_, doc->pdfBytes_, error)) return {};
        if (!loadPdfBytes(L"无法打开 AI 内嵌 PDF")) return {};
        // Some modern Illustrator files are nominally PDF-compatible but the
        // public page contains no drawable object at all. Their real artwork is
        // in /PieceInfo/Illustrator/AIPrivateData. Treating that empty page as
        // authoritative is what produced a blank editor and a 67px-style
        // thumbnail fallback on real user files.
        needNativeRecovery = !doc->HasPageObjects();
    }

    if (needNativeRecovery) {
        AiNativePdfResult native;
        std::wstring nativeError;
        if (!BuildNativeIllustratorPdf(path, native, nativeError)) {
            if (doc->source_.HasEmbeddedPdf()) {
                doc->ClosePdfDocument();
                error = nativeError.empty()
                    ? L"AI 的 PDF 页面为空，且 Illustrator 私有矢量恢复失败"
                    : L"AI 的 PDF 页面为空；" + nativeError;
            } else {
                error = nativeError.empty()
                    ? L"旧式 Illustrator 矢量恢复失败"
                    : nativeError;
            }
            return {};
        }
        doc->ClosePdfDocument();
        doc->pdfBytes_ = std::move(native.pdfBytes);
        doc->initialArtworkBounds_ = native.artworkBounds;
        if (!loadPdfBytes(L"无法打开恢复后的 Illustrator 矢量源")) return {};
        if (!doc->HasPageObjects()) {
            error = L"Illustrator 私有矢量已恢复，但没有生成可编辑对象";
            return {};
        }
    }

    if (enumerateElements && !doc->EnumerateElements(error)) return {};
    return doc;
}

bool AiElementDocument::ParsePages(std::wstring& error) {
    PdfiumExecutionGuard execution;
    snapshot_ = {};
    snapshot_.path = source_.path;
    snapshot_.runtimePath = api_->DllPath();
    snapshot_.supportsIsolation = api_->HasObjectActivation();
    snapshot_.supportsFillColorEditing = api_->HasFillColorEditing();
    snapshot_.supportsTransform = api_->HasObjectTransform();
    const int pageCount = api_->getPageCount(document_);
    if (pageCount <= 0 || pageCount > 4096) {
        error = L"AI 内嵌 PDF 没有有效画板";
        return false;
    }
    pages_.reserve(static_cast<std::size_t>(pageCount));
    snapshot_.pages.reserve(static_cast<std::size_t>(pageCount));
    for (int i = 0; i < pageCount; ++i) {
        FPDF_PAGE rawPage = api_->loadPage(document_, i);
        if (!rawPage) {
            error = DescribePdfiumError(*api_, L"无法读取 AI 画板");
            return false;
        }
        PageRecord page;
        page.page = rawPage;
        AiPageSnapshot pageSnapshot;
        pageSnapshot.pageIndex = static_cast<std::uint32_t>(i);
        pageSnapshot.widthPoints = api_->getPageWidthF(rawPage);
        pageSnapshot.heightPoints = api_->getPageHeightF(rawPage);
        if (pageSnapshot.widthPoints <= 0.0f || pageSnapshot.heightPoints <= 0.0f) {
            api_->closePage(rawPage);
            error = L"AI 画板尺寸无效";
            return false;
        }
        pageSnapshot.artboardBounds = AiRectF{0.0f, 0.0f, pageSnapshot.widthPoints, pageSnapshot.heightPoints};
        bool gotPageBox = false;
        if (api_->pageGetCropBox) {
            AiRectF box{};
            if (api_->pageGetCropBox(rawPage, &box.left, &box.bottom, &box.right, &box.top) && box.Valid()) {
                pageSnapshot.artboardBounds = box;
                gotPageBox = true;
            }
        }
        if (!gotPageBox && api_->pageGetMediaBox) {
            AiRectF box{};
            if (api_->pageGetMediaBox(rawPage, &box.left, &box.bottom, &box.right, &box.top) && box.Valid())
                pageSnapshot.artboardBounds = box;
        }
        if (i == 0 && initialArtworkBounds_.Valid())
            pageSnapshot.initialArtworkBounds = initialArtworkBounds_;
        pages_.push_back(std::move(page));
        snapshot_.pages.push_back(std::move(pageSnapshot));
    }
    return true;
}

bool AiElementDocument::EnumerateElements(std::wstring& error) {
    PdfiumExecutionGuard execution;
    error.clear();
    if (pages_.size() != snapshot_.pages.size()) {
        error = L"AI 画板元数据尚未准备好";
        return false;
    }
    std::uint64_t nextId = 1;
    std::uint64_t paintOrder = 1;
    // Indexing is deliberately separate from opening/rendering. A pathological
    // Illustrator Form tree may delay this secondary model, but it can no longer
    // prevent the PDF vector source from producing the first visible frame.
    constexpr ULONGLONG kInteractiveParseBudgetMs = 3500;
    const ULONGLONG parseDeadline = GetTickCount64() + kInteractiveParseBudgetMs;
    bool truncated = false;
    for (std::size_t pageIndex = 0; pageIndex < pages_.size(); ++pageIndex) {
        auto& page = pages_[pageIndex];
        page.elements.clear();
        page.byId.clear();
        const int objectCount = api_->pageCountObjects(page.page);
        if (objectCount < 0) {
            error = L"无法枚举 AI 画板元素";
            return false;
        }
        for (int objectIndex = 0; objectIndex < objectCount; ++objectIndex) {
            if (GetTickCount64() >= parseDeadline) {
                truncated = true;
                break;
            }
            if (FPDF_PAGEOBJECT obj = api_->pageGetObject(page.page, objectIndex)) {
                ParseObject(page, obj, 0, 0, nextId, paintOrder,
                    AffineMatrix{}, parseDeadline, truncated);
            }
            if (truncated) break;
        }
        auto& pageSnapshot = snapshot_.pages[pageIndex];
        pageSnapshot.elements.clear();
        pageSnapshot.elements.reserve(page.elements.size());
        for (const auto& element : page.elements) pageSnapshot.elements.push_back(element.state);
        if (truncated) break;
    }
    return true;
}

void AiElementDocument::ParseObject(PageRecord& page, FPDF_PAGEOBJECT object, std::uint64_t parentId,
    std::uint32_t depth, std::uint64_t& nextId, std::uint64_t& paintOrder,
    const AffineMatrix& containerToPage, ULONGLONG deadline, bool& truncated) {
    // Malformed PDFs can contain pathological Form nesting or enormous object trees.
    // Keep the interactive element view bounded instead of risking stack/heap exhaustion.
    constexpr std::uint32_t kMaximumElementDepth = 96u;
    constexpr std::size_t kMaximumElementsPerPage = 25000u;
    if (!object || truncated || depth > kMaximumElementDepth) return;
    if (page.elements.size() >= kMaximumElementsPerPage || GetTickCount64() >= deadline) {
        truncated = true;
        return;
    }
    ElementRecord record;
    record.object = object;
    record.containerToPage = containerToPage;
    record.state.id = nextId++;
    record.state.parentId = parentId;
    record.state.depth = depth;
    record.state.paintOrder = paintOrder++;
    record.state.type = ConvertType(api_->pageObjGetType(object));
    record.state.name = BuildElementName(record.state.type, record.state.id);
    float left = 0.0f, bottom = 0.0f, right = 0.0f, top = 0.0f;
    if (api_->pageObjGetBounds(object, &left, &bottom, &right, &top)) {
        // PDFium reports a nested object's bounds in its containing Form's
        // coordinate system. Always expose page-space bounds to the UI/model.
        record.state.bounds = TransformRect(AiRectF{left, bottom, right, top}, containerToPage);
    }
    if (api_->pageObjGetFillColor) {
        unsigned int r = 0, g = 0, b = 0, a = 255;
        if (api_->pageObjGetFillColor(object, &r, &g, &b, &a)) {
            record.state.fillColor.r = static_cast<std::uint8_t>(std::min(r, 255u));
            record.state.fillColor.g = static_cast<std::uint8_t>(std::min(g, 255u));
            record.state.fillColor.b = static_cast<std::uint8_t>(std::min(b, 255u));
            record.state.fillColor.a = static_cast<std::uint8_t>(std::min(a, 255u));
            record.state.fillColor.valid = true;
            record.state.originalFillColor = record.state.fillColor;
        }
    }
    const std::uint64_t id = record.state.id;
    const std::size_t recordIndex = page.elements.size();
    page.byId[id] = recordIndex;
    page.elements.push_back(std::move(record));
    if (parentId) {
        const auto parentIt = page.byId.find(parentId);
        if (parentIt != page.byId.end()) page.elements[parentIt->second].children.push_back(id);
    }
    if (api_->pageObjGetType(object) == FPDF_PAGEOBJ_FORM) {
        AffineMatrix childContainerToPage = containerToPage;
        if (api_->pageObjGetMatrix) {
            FS_MATRIX formMatrix{};
            if (api_->pageObjGetMatrix(object, &formMatrix)) {
                const AffineMatrix formToContainer{formMatrix.a, formMatrix.b, formMatrix.c,
                    formMatrix.d, formMatrix.e, formMatrix.f};
                childContainerToPage = Compose(containerToPage, formToContainer);
            }
        }
        const int childCount = api_->formObjCountObjects(object);
        if (childCount > 0) {
            for (int i = 0; i < childCount; ++i) {
                if (FPDF_PAGEOBJECT child = api_->formObjGetObject(object, static_cast<unsigned long>(i))) {
                    ParseObject(page, child, id, depth + 1u, nextId, paintOrder,
                        childContainerToPage, deadline, truncated);
                }
                if (truncated) break;
            }
            page.elements[recordIndex].state.hasChildren = !page.elements[recordIndex].children.empty();
        }
    }
}

AiElementDocument::ElementRecord* AiElementDocument::Find(std::uint32_t pageIndex, std::uint64_t id) {
    if (pageIndex >= pages_.size()) return nullptr;
    auto& page = pages_[pageIndex];
    const auto it = page.byId.find(id);
    return it == page.byId.end() ? nullptr : &page.elements[it->second];
}

const AiElementDocument::ElementRecord* AiElementDocument::Find(std::uint32_t pageIndex, std::uint64_t id) const {
    if (pageIndex >= pages_.size()) return nullptr;
    const auto& page = pages_[pageIndex];
    const auto it = page.byId.find(id);
    return it == page.byId.end() ? nullptr : &page.elements[it->second];
}

bool AiElementDocument::IsEffectivelyVisible(
    std::uint32_t pageIndex, const ElementRecord& element) const {
    if (pageIndex >= pages_.size() || !element.state.visible) return false;
    const auto& page = pages_[pageIndex];
    std::uint64_t parentId = element.state.parentId;
    const std::size_t maximumHops = page.elements.size();
    for (std::size_t hops = 0; parentId && hops < maximumHops; ++hops) {
        const auto parentIt = page.byId.find(parentId);
        if (parentIt == page.byId.end() || parentIt->second >= page.elements.size()) return false;
        const auto& parent = page.elements[parentIt->second];
        if (!parent.state.visible) return false;
        parentId = parent.state.parentId;
    }
    // A cycle or an overlong malformed chain is conservatively invisible.
    return parentId == 0;
}

bool AiElementDocument::SetVisibility(std::uint32_t pageIndex, std::uint64_t id, bool visible) {
    auto* element = Find(pageIndex, id);
    if (!element || pageIndex >= snapshot_.pages.size()) return false;
    element->state.visible = visible;
    const auto it = pages_[pageIndex].byId.find(id);
    if (it != pages_[pageIndex].byId.end() && it->second < snapshot_.pages[pageIndex].elements.size())
        snapshot_.pages[pageIndex].elements[it->second].visible = visible;
    return true;
}

bool AiElementDocument::SetAdjustment(std::uint32_t pageIndex, std::uint64_t id,
    const AiElementAdjustment& adjustment) {
    auto* element = Find(pageIndex, id);
    if (!element || pageIndex >= snapshot_.pages.size()) return false;
    AiElementAdjustment clamped = adjustment;
    clamped.exposure = std::clamp(clamped.exposure, -2.0f, 2.0f);
    clamped.contrast = std::clamp(clamped.contrast, -1.0f, 1.0f);
    clamped.saturation = std::clamp(clamped.saturation, 0.0f, 2.0f);
    clamped.hueDegrees = std::clamp(clamped.hueDegrees, -180.0f, 180.0f);
    clamped.opacity = std::clamp(clamped.opacity, 0.0f, 1.0f);
    element->state.adjustment = clamped;
    const auto it = pages_[pageIndex].byId.find(id);
    if (it != pages_[pageIndex].byId.end() && it->second < snapshot_.pages[pageIndex].elements.size())
        snapshot_.pages[pageIndex].elements[it->second].adjustment = clamped;
    return true;
}


bool AiElementDocument::SetFillColor(std::uint32_t pageIndex, std::uint64_t id, const AiColorRgba8& color) {
    PdfiumExecutionGuard execution;
    auto* element = Find(pageIndex, id);
    if (!element || pageIndex >= snapshot_.pages.size() || !color.valid || !api_->pageObjSetFillColor) return false;
    if (!api_->pageObjSetFillColor(element->object, color.r, color.g, color.b, color.a)) return false;
    element->state.fillColor = color;
    const auto it = pages_[pageIndex].byId.find(id);
    if (it != pages_[pageIndex].byId.end() && it->second < snapshot_.pages[pageIndex].elements.size())
        snapshot_.pages[pageIndex].elements[it->second].fillColor = color;
    // Rendering loaded page objects normally observes edits immediately. GenerateContent is
    // optional and only used when the runtime exports it, keeping older bundled PDFium builds compatible.
    if (api_->pageGenerateContent) api_->pageGenerateContent(pages_[pageIndex].page);
    return true;
}

bool AiElementDocument::SetFillColors(std::uint32_t pageIndex,
    const std::vector<std::pair<std::uint64_t, AiColorRgba8>>& colors) {
    PdfiumExecutionGuard execution;
    if (pageIndex >= pages_.size() || pageIndex >= snapshot_.pages.size() || !api_->pageObjSetFillColor) return false;
    bool changed = false;
    for (const auto& [id, color] : colors) {
        if (!color.valid) continue;
        auto* element = Find(pageIndex, id);
        if (!element) continue;
        if (!api_->pageObjSetFillColor(element->object, color.r, color.g, color.b, color.a)) continue;
        element->state.fillColor = color;
        const auto it = pages_[pageIndex].byId.find(id);
        if (it != pages_[pageIndex].byId.end() && it->second < snapshot_.pages[pageIndex].elements.size())
            snapshot_.pages[pageIndex].elements[it->second].fillColor = color;
        changed = true;
    }
    if (changed && api_->pageGenerateContent) api_->pageGenerateContent(pages_[pageIndex].page);
    return changed;
}

bool AiElementDocument::TransformElements(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids,
    double a, double b, double c, double d, double e, double f) {
    PdfiumExecutionGuard execution;
    if (pageIndex >= pages_.size() || pageIndex >= snapshot_.pages.size() || !api_->HasObjectTransform()) return false;
    if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(c) || !std::isfinite(d) ||
        !std::isfinite(e) || !std::isfinite(f)) return false;
    const auto roots = NormalizeSelection(pageIndex, ids);
    if (roots.empty()) return false;

    const AffineMatrix pageTransform{a, b, c, d, e, f};

    // Preflight: Validate all roots and compute local transforms before mutating any object.
    struct PlannedTransform {
        FPDF_PAGEOBJECT object = nullptr;
        AffineMatrix localTransform{};
    };
    std::vector<PlannedTransform> planned;
    planned.reserve(roots.size());

    for (const auto id : roots) {
        auto* element = Find(pageIndex, id);
        if (!element || !element->object) return false;
        AffineMatrix pageToContainer{};
        if (!Invert(element->containerToPage, pageToContainer)) return false;
        const AffineMatrix localTransform = Compose(pageToContainer,
            Compose(pageTransform, element->containerToPage));
        if (!std::isfinite(localTransform.a) || !std::isfinite(localTransform.b) ||
            !std::isfinite(localTransform.c) || !std::isfinite(localTransform.d) ||
            !std::isfinite(localTransform.e) || !std::isfinite(localTransform.f)) {
            return false;
        }
        planned.push_back({element->object, localTransform});
    }

    // Atomic Apply: All roots passed preflight; execute transformations together.
    for (const auto& item : planned) {
        api_->pageObjTransform(item.object, item.localTransform.a, item.localTransform.b,
            item.localTransform.c, item.localTransform.d, item.localTransform.e, item.localTransform.f);
    }

    // Keep model coordinates synchronized for hit testing, Fit Artwork and export.
    // Bounds are page-space. A moved Form also changes the coordinate system of all
    // descendants, so their container-to-page matrices receive the same page edit.
    const std::unordered_set<std::uint64_t> rootSet(roots.begin(), roots.end());
    auto belongsToRoot = [&](const ElementRecord& record) {
        std::uint64_t current = record.state.id;
        std::size_t hops = 0;
        while (current && hops++ < pages_[pageIndex].elements.size()) {
            if (rootSet.find(current) != rootSet.end()) return true;
            const auto* node = Find(pageIndex, current);
            if (!node) break;
            current = node->state.parentId;
        }
        return false;
    };
    auto& page = pages_[pageIndex];
    auto& snap = snapshot_.pages[pageIndex];
    for (std::size_t i = 0; i < page.elements.size() && i < snap.elements.size(); ++i) {
        auto& record = page.elements[i];
        if (!belongsToRoot(record)) continue;
        const AiRectF transformed = TransformRect(record.state.bounds, pageTransform);
        record.state.bounds = transformed;
        snap.elements[i].bounds = transformed;
        if (rootSet.find(record.state.id) == rootSet.end()) {
            record.containerToPage = Compose(pageTransform, record.containerToPage);
        }
    }
    if (api_->pageGenerateContent) api_->pageGenerateContent(page.page);
    return true;
}

void AiElementDocument::SetAllActive(PageRecord& page, bool active) {
    if (!api_->pageObjSetIsActive) return;
    for (auto& element : page.elements) api_->pageObjSetIsActive(element.object, active ? 1 : 0);
}

void AiElementDocument::ApplyBaseVisibility(PageRecord& page) {
    if (!api_->pageObjSetIsActive) return;
    const auto pageIndex = static_cast<std::uint32_t>(&page - pages_.data());
    for (auto& element : page.elements)
        api_->pageObjSetIsActive(element.object, IsEffectivelyVisible(pageIndex, element) ? 1 : 0);
}

void AiElementDocument::RestoreBaseVisibility(PageRecord& page) { ApplyBaseVisibility(page); }

void AiElementDocument::ActivateAncestors(PageRecord& page, std::uint64_t id) {
    if (!api_->pageObjSetIsActive) return;
    const auto pageIndex = static_cast<std::uint32_t>(&page - pages_.data());
    auto* current = Find(pageIndex, id);
    if (!current || !IsEffectivelyVisible(pageIndex, *current)) return;
    for (std::size_t hops = 0; current && current->state.parentId && hops++ < page.elements.size();) {
        auto* parent = Find(pageIndex, current->state.parentId);
        if (!parent || !parent->state.visible) break;
        api_->pageObjSetIsActive(parent->object, 1);
        current = parent;
    }
}

void AiElementDocument::ActivateSubtree(PageRecord& page, std::uint64_t id) {
    if (!api_->pageObjSetIsActive) return;
    const auto it = page.byId.find(id);
    if (it == page.byId.end()) return;
    auto& element = page.elements[it->second];
    const auto pageIndex = static_cast<std::uint32_t>(&page - pages_.data());
    if (!IsEffectivelyVisible(pageIndex, element)) return;
    api_->pageObjSetIsActive(element.object, 1);
    for (const auto child : element.children) ActivateSubtree(page, child);
}

std::vector<std::uint64_t> AiElementDocument::NormalizeSelection(std::uint32_t pageIndex,
    const std::vector<std::uint64_t>& ids) const {
    std::unordered_set<std::uint64_t> selected;
    for (const auto id : ids) if (Find(pageIndex, id)) selected.insert(id);
    std::vector<std::uint64_t> normalized;
    normalized.reserve(selected.size());
    for (const auto id : ids) {
        if (!selected.count(id)) continue;
        const auto* element = Find(pageIndex, id);
        bool covered = false;
        std::size_t hops = 0;
        while (element && element->state.parentId && hops++ < pages_[pageIndex].elements.size()) {
            if (selected.count(element->state.parentId)) { covered = true; break; }
            element = Find(pageIndex, element->state.parentId);
        }
        if (!covered && std::find(normalized.begin(), normalized.end(), id) == normalized.end())
            normalized.push_back(id);
    }
    return normalized;
}

AiRectF AiElementDocument::UnionBounds(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids) const {
    if (pageIndex >= pages_.size()) return {};
    const auto& page = pages_[pageIndex];
    const auto subtreeBounds = [&](auto&& self, std::uint64_t id) -> AiRectF {
        const auto it = page.byId.find(id);
        if (it == page.byId.end()) return {};
        const auto& record = page.elements[it->second];
        if (!record.state.visible) return {};
        AiRectF out = record.state.bounds;
        for (const auto child : record.children) out = UnionRect(out, self(self, child));
        // Keep the Form's own page-space bounds in the union. Besides being the
        // authoritative fallback when an older PDFium cannot expose object
        // matrices, this prevents transformed Illustrator artwork from collapsing
        // back to local Form coordinates.
        return out;
    };
    AiRectF out{};
    for (const auto id : ids) out = UnionRect(out, subtreeBounds(subtreeBounds, id));
    return out;
}

AiRectF AiElementDocument::VisibleWorkspaceBounds(std::uint32_t pageIndex) const {
    if (pageIndex >= snapshot_.pages.size() || pageIndex >= pages_.size()) return {};
    // Preview/edit rendering follows the actual artwork envelope.  The artboard
    // is metadata, not visible content, and must not enlarge the viewport just
    // because it is empty or far away from the vectors.
    AiRectF out = snapshot_.pages[pageIndex].initialArtworkBounds;
    const auto& page = pages_[pageIndex];
    const auto subtreeBounds = [&](auto&& self, const ElementRecord& element) -> AiRectF {
        if (!element.state.visible) return {};
        AiRectF out = element.state.bounds;
        for (const auto childId : element.children) {
            const auto it = page.byId.find(childId);
            if (it != page.byId.end()) out = UnionRect(out, self(self, page.elements[it->second]));
        }
        return out;
    };
    for (const auto& element : page.elements) {
        if (element.state.parentId == 0) out = UnionRect(out, subtreeBounds(subtreeBounds, element));
    }

    // Keep the renderer's workspace contract identical to the UI's bounds
    // calculation. PDFium may omit an intermediate form/group wrapper; in that
    // case a real visible leaf can otherwise fall outside every discovered root
    // and disappear from both the initial preview and Fit Artwork. Only union
    // visible leaves, and still honor any ancestors that are present.
    for (const auto& element : page.elements) {
        if (!element.state.visible || !element.state.bounds.Valid() || !element.children.empty()) continue;
        bool effectivelyVisible = true;
        std::uint64_t parentId = element.state.parentId;
        std::size_t guard = 0;
        while (parentId && guard++ < page.elements.size()) {
            const auto parentIt = page.byId.find(parentId);
            if (parentIt == page.byId.end()) break;
            const auto& parent = page.elements[parentIt->second];
            if (!parent.state.visible) { effectivelyVisible = false; break; }
            parentId = parent.state.parentId;
        }
        if (effectivelyVisible) out = UnionRect(out, element.state.bounds);
    }
    if (out.Valid()) return out;
    return snapshot_.pages[pageIndex].artboardBounds;
}

bool AiElementDocument::RenderConfigured(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
    std::uint32_t pixelWidth, std::uint32_t pixelHeight, bool transparent, AiBitmap& out, std::wstring& error) {
    return RenderConfiguredRegion(pageIndex, workspaceBounds, pixelWidth, pixelHeight, 0, 0, pixelWidth, pixelHeight,
        transparent, out, error, nullptr, 0);
}

bool AiElementDocument::RenderConfiguredRegion(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
    std::uint32_t pagePixelWidth,
    std::uint32_t pagePixelHeight, std::uint32_t viewX, std::uint32_t viewY,
    std::uint32_t viewWidth, std::uint32_t viewHeight, bool transparent, AiBitmap& out,
    std::wstring& error, const std::atomic<std::uint64_t>* cancelGeneration,
    std::uint64_t expectedGeneration,
    const std::function<bool()>& shouldCancel) {
    out = {};
    const std::function<bool()>* const cancelProbePtr = shouldCancel ? &shouldCancel : nullptr;
    if (pageIndex >= pages_.size() || pageIndex >= snapshot_.pages.size() || !workspaceBounds.Valid() ||
        pagePixelWidth == 0 || pagePixelHeight == 0 ||
        viewWidth == 0 || viewHeight == 0 || viewX >= pagePixelWidth || viewY >= pagePixelHeight ||
        viewWidth > pagePixelWidth - viewX || viewHeight > pagePixelHeight - viewY ||
        pagePixelWidth > 1000000u || pagePixelHeight > 1000000u ||
        viewWidth > 24000u || viewHeight > 24000u) {
        error = L"AI 渲染尺寸无效或过大";
        return false;
    }
    if (RenderCancelled(cancelGeneration, expectedGeneration, cancelProbePtr)) return false;
    const std::uint64_t stride64 = static_cast<std::uint64_t>(viewWidth) * 4ull;
    const std::uint64_t bytes64 = stride64 * static_cast<std::uint64_t>(viewHeight);
    if (bytes64 > 1024ull * 1024ull * 1024ull || bytes64 > std::numeric_limits<std::size_t>::max()) {
        error = L"AI 渲染需要的内存过大";
        return false;
    }
    PdfiumExecutionGuard execution;
    out.width = viewWidth;
    out.height = viewHeight;
    try { out.bgra.assign(static_cast<std::size_t>(bytes64), std::uint8_t{0}); }
    catch (...) { error = L"内存不足，无法渲染 AI"; out = {}; return false; }
    const int stride = static_cast<int>(stride64);
    FPDF_BITMAP bitmap = api_->bitmapCreateEx(static_cast<int>(viewWidth), static_cast<int>(viewHeight),
        FPDF_BITMAP_BGRA, out.bgra.data(), stride);
    if (!bitmap) { error = L"PDFium 无法创建 AI 渲染缓冲区"; out = {}; return false; }
    api_->bitmapFillRect(bitmap, 0, 0, static_cast<int>(viewWidth), static_cast<int>(viewHeight),
        transparent ? 0x00000000u : 0xFFFFFFFFu);

    const AiRectF artboard = snapshot_.pages[pageIndex].artboardBounds;
    AiRectF oldMedia{}, oldCrop{};
    bool pageBoxesChanged = false;
    if (!SameRect(workspaceBounds, artboard)) {
        if (!api_->HasPageBoxEditing()) {
            api_->bitmapDestroy(bitmap);
            out = {};
            error = L"当前 pdfium.dll 不支持渲染画板外 AI 内容；请更新随程序附带的 PDFium";
            return false;
        }
        if (!api_->pageGetMediaBox(pages_[pageIndex].page, &oldMedia.left, &oldMedia.bottom, &oldMedia.right, &oldMedia.top) ||
            !oldMedia.Valid()) {
            api_->bitmapDestroy(bitmap);
            out = {};
            error = L"无法读取 AI 画板边界，不能安全扩展画板外渲染";
            return false;
        }
        if (!api_->pageGetCropBox(pages_[pageIndex].page, &oldCrop.left, &oldCrop.bottom, &oldCrop.right, &oldCrop.top) ||
            !oldCrop.Valid()) oldCrop = artboard.Valid() ? artboard : oldMedia;
        api_->pageSetMediaBox(pages_[pageIndex].page, workspaceBounds.left, workspaceBounds.bottom,
            workspaceBounds.right, workspaceBounds.top);
        api_->pageSetCropBox(pages_[pageIndex].page, workspaceBounds.left, workspaceBounds.bottom,
            workspaceBounds.right, workspaceBounds.top);
        pageBoxesChanged = true;
    }
    const auto restorePageBoxes = [&] {
        if (!pageBoxesChanged) return;
        api_->pageSetMediaBox(pages_[pageIndex].page, oldMedia.left, oldMedia.bottom, oldMedia.right, oldMedia.top);
        api_->pageSetCropBox(pages_[pageIndex].page, oldCrop.left, oldCrop.bottom, oldCrop.right, oldCrop.top);
    };
    bool ok = true;
    const bool useProgressive = api_->renderPageBitmapStart && api_->renderPageContinue &&
        api_->renderPageClose && (cancelGeneration != nullptr || cancelProbePtr != nullptr);
    if (useProgressive) {
        ProgressivePauseContext pause{};
        pause.pause.version = 1;
        pause.pause.NeedToPauseNow = NeedToPauseProgressiveRender;
        pause.pause.user = &pause;
        pause.generation = cancelGeneration;
        pause.expected = expectedGeneration;
        pause.cancelProbe = cancelProbePtr;
        int status = api_->renderPageBitmapStart(bitmap, pages_[pageIndex].page,
            -static_cast<int>(viewX), -static_cast<int>(viewY),
            static_cast<int>(pagePixelWidth), static_cast<int>(pagePixelHeight), 0, 0, &pause.pause);
        while (status == FPDF_RENDER_TOBECONTINUED &&
               !RenderCancelled(cancelGeneration, expectedGeneration, cancelProbePtr)) {
            status = api_->renderPageContinue(pages_[pageIndex].page, &pause.pause);
        }
        api_->renderPageClose(pages_[pageIndex].page);
        ok = !RenderCancelled(cancelGeneration, expectedGeneration, cancelProbePtr) &&
            status != FPDF_RENDER_FAILED;
    } else {
        api_->renderPageBitmap(bitmap, pages_[pageIndex].page,
            -static_cast<int>(viewX), -static_cast<int>(viewY),
            static_cast<int>(pagePixelWidth), static_cast<int>(pagePixelHeight), 0, 0);
        ok = !RenderCancelled(cancelGeneration, expectedGeneration, cancelProbePtr);
    }
    restorePageBoxes();
    api_->bitmapDestroy(bitmap);
    if (!ok) {
        if (error.empty() && RenderCancelled(cancelGeneration, expectedGeneration, cancelProbePtr)) {
            error = L"AI 渲染已取消";
        }
        out = {};
        return false;
    }
    return true;
}

bool AiElementDocument::RenderIsolatedFullPage(std::uint32_t pageIndex,
    const std::vector<std::uint64_t>& ids, const AiRectF& workspaceBounds,
    std::uint32_t pixelWidth, std::uint32_t pixelHeight,
    AiBitmap& out, std::wstring& error) {
    return RenderIsolatedRegion(pageIndex, ids, workspaceBounds, pixelWidth, pixelHeight, 0, 0, pixelWidth, pixelHeight,
        out, error, nullptr, 0);
}

bool AiElementDocument::RenderIsolatedRegion(std::uint32_t pageIndex,
    const std::vector<std::uint64_t>& ids, const AiRectF& workspaceBounds,
    std::uint32_t pagePixelWidth, std::uint32_t pagePixelHeight,
    std::uint32_t viewX, std::uint32_t viewY, std::uint32_t viewWidth, std::uint32_t viewHeight,
    AiBitmap& out, std::wstring& error, const std::atomic<std::uint64_t>* cancelGeneration,
    std::uint64_t expectedGeneration) {
    PdfiumExecutionGuard execution;
    if (pageIndex >= pages_.size()) return false;
    if (!api_->HasObjectActivation()) {
        error = L"当前 pdfium.dll 不支持元素隔离渲染";
        return false;
    }
    auto normalized = NormalizeSelection(pageIndex, ids);
    if (normalized.empty()) { error = L"没有可导出的 AI 元素"; return false; }
    auto& page = pages_[pageIndex];
    SetAllActive(page, false);
    for (const auto id : normalized) {
        ActivateAncestors(page, id);
        ActivateSubtree(page, id);
    }
    const bool ok = RenderConfiguredRegion(pageIndex, workspaceBounds, pagePixelWidth, pagePixelHeight, viewX, viewY,
        viewWidth, viewHeight, true, out, error, cancelGeneration, expectedGeneration);
    RestoreBaseVisibility(page);
    return ok;
}

void AiElementDocument::ApplyAdjustment(AiBitmap& bitmap, const AiElementAdjustment& adjustment) {
    if (bitmap.Empty() || adjustment.IsIdentity()) return;
    const float exposureScale = std::pow(2.0f, adjustment.exposure);
    const float contrastScale = adjustment.contrast >= 0.0f
        ? 1.0f + adjustment.contrast * 2.0f
        : 1.0f + adjustment.contrast * 0.8f;
    for (std::size_t i = 0; i + 3 < bitmap.bgra.size(); i += 4) {
        const std::uint8_t a8 = bitmap.bgra[i + 3];
        if (!a8) continue;
        float b = bitmap.bgra[i + 0] / 255.0f;
        float g = bitmap.bgra[i + 1] / 255.0f;
        float r = bitmap.bgra[i + 2] / 255.0f;
        r = Clamp01(r * exposureScale); g = Clamp01(g * exposureScale); b = Clamp01(b * exposureScale);
        r = Clamp01((r - 0.5f) * contrastScale + 0.5f);
        g = Clamp01((g - 0.5f) * contrastScale + 0.5f);
        b = Clamp01((b - 0.5f) * contrastScale + 0.5f);
        const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        r = Clamp01(luma + (r - luma) * adjustment.saturation);
        g = Clamp01(luma + (g - luma) * adjustment.saturation);
        b = Clamp01(luma + (b - luma) * adjustment.saturation);
        if (std::fabs(adjustment.hueDegrees) > 0.001f) {
            float h = 0.0f, s = 0.0f, v = 0.0f;
            RgbToHsv(r, g, b, h, s, v);
            HsvToRgb(h + adjustment.hueDegrees, s, v, r, g, b);
        }
        bitmap.bgra[i + 0] = static_cast<std::uint8_t>(std::lround(Clamp01(b) * 255.0f));
        bitmap.bgra[i + 1] = static_cast<std::uint8_t>(std::lround(Clamp01(g) * 255.0f));
        bitmap.bgra[i + 2] = static_cast<std::uint8_t>(std::lround(Clamp01(r) * 255.0f));
        bitmap.bgra[i + 3] = static_cast<std::uint8_t>(std::lround(a8 * adjustment.opacity));
    }
}

void AiElementDocument::CompositeOver(AiBitmap& dst, const AiBitmap& src) {
    if (dst.width != src.width || dst.height != src.height || dst.bgra.size() != src.bgra.size()) return;
    for (std::size_t i = 0; i + 3 < dst.bgra.size(); i += 4) {
        const float sa = src.bgra[i + 3] / 255.0f;
        if (sa <= 0.0f) continue;
        const float da = dst.bgra[i + 3] / 255.0f;
        const float oa = sa + da * (1.0f - sa);
        for (int c = 0; c < 3; ++c) {
            const float sc = src.bgra[i + c] / 255.0f;
            const float dc = dst.bgra[i + c] / 255.0f;
            const float out = oa > 1e-6f ? (sc * sa + dc * da * (1.0f - sa)) / oa : 0.0f;
            dst.bgra[i + c] = static_cast<std::uint8_t>(std::lround(Clamp01(out) * 255.0f));
        }
        dst.bgra[i + 3] = static_cast<std::uint8_t>(std::lround(Clamp01(oa) * 255.0f));
    }
}

bool AiElementDocument::RenderAdjustedPreview(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
    std::uint32_t pixelWidth,
    std::uint32_t pixelHeight, AiBitmap& out, std::wstring& error) {
    return RenderAdjustedRegion(pageIndex, workspaceBounds, pixelWidth, pixelHeight, 0, 0, pixelWidth, pixelHeight,
        out, error, nullptr, 0);
}

bool AiElementDocument::RenderAdjustedRegion(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
    std::uint32_t pagePixelWidth,
    std::uint32_t pagePixelHeight, std::uint32_t viewX, std::uint32_t viewY,
    std::uint32_t viewWidth, std::uint32_t viewHeight, AiBitmap& out, std::wstring& error,
    const std::atomic<std::uint64_t>* cancelGeneration, std::uint64_t expectedGeneration) {
    PdfiumExecutionGuard execution;
    if (pageIndex >= pages_.size()) return false;
    if (RenderCancelled(cancelGeneration, expectedGeneration)) return false;
    auto& page = pages_[pageIndex];
    ApplyBaseVisibility(page);
    std::vector<std::uint64_t> adjusted;
    for (const auto& e : page.elements) {
        if (IsEffectivelyVisible(pageIndex, e) && !e.state.adjustment.IsIdentity())
            adjusted.push_back(e.state.id);
    }
    adjusted = NormalizeSelection(pageIndex, adjusted);
    if (adjusted.empty() || !api_->HasObjectActivation()) {
        return RenderConfiguredRegion(pageIndex, workspaceBounds, pagePixelWidth, pagePixelHeight, viewX, viewY,
            viewWidth, viewHeight, true, out, error, cancelGeneration, expectedGeneration);
    }
    std::sort(adjusted.begin(), adjusted.end(), [this, pageIndex](std::uint64_t a, std::uint64_t b) {
        const auto* ea = Find(pageIndex, a); const auto* eb = Find(pageIndex, b);
        return ea && eb ? ea->state.paintOrder < eb->state.paintOrder : a < b;
    });
    ApplyBaseVisibility(page);
    for (const auto id : adjusted) {
        if (auto* e = Find(pageIndex, id)) api_->pageObjSetIsActive(e->object, 0);
    }
    if (!RenderConfiguredRegion(pageIndex, workspaceBounds, pagePixelWidth, pagePixelHeight, viewX, viewY,
        viewWidth, viewHeight, true, out, error, cancelGeneration, expectedGeneration)) {
        RestoreBaseVisibility(page);
        return false;
    }
    RestoreBaseVisibility(page);
    for (const auto id : adjusted) {
        if (RenderCancelled(cancelGeneration, expectedGeneration)) return false;
        AiBitmap layer;
        if (!RenderIsolatedRegion(pageIndex, {id}, workspaceBounds, pagePixelWidth, pagePixelHeight, viewX, viewY,
            viewWidth, viewHeight, layer, error, cancelGeneration, expectedGeneration)) return false;
        const auto* e = Find(pageIndex, id);
        if (e) ApplyAdjustment(layer, e->state.adjustment);
        CompositeOver(out, layer);
    }
    RestoreBaseVisibility(page);
    return true;
}

bool AiElementDocument::RenderPreview(std::uint32_t pageIndex, std::uint32_t maximumEdge,
    AiBitmap& out, std::wstring& error) {
    error.clear();
    if (pageIndex >= snapshot_.pages.size() || maximumEdge == 0) { error = L"AI 画板索引无效"; return false; }
    const AiRectF workspace = VisibleWorkspaceBounds(pageIndex);
    if (!workspace.Valid()) { error = L"AI 工作区边界无效"; return false; }
    const float workspaceWidth = workspace.right - workspace.left;
    const float workspaceHeight = workspace.top - workspace.bottom;
    const float longest = std::max(workspaceWidth, workspaceHeight);
    const float scale = longest > 0.0f ? maximumEdge / longest : 1.0f;
    const std::uint32_t width = std::max(1u, static_cast<std::uint32_t>(std::lround(workspaceWidth * scale)));
    const std::uint32_t height = std::max(1u, static_cast<std::uint32_t>(std::lround(workspaceHeight * scale)));
    return RenderAdjustedPreview(pageIndex, workspace, width, height, out, error);
}

bool AiElementDocument::RenderViewport(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
    std::uint32_t pagePixelWidth,
    std::uint32_t pagePixelHeight, std::uint32_t viewX, std::uint32_t viewY,
    std::uint32_t viewWidth, std::uint32_t viewHeight, AiBitmap& out, std::wstring& error,
    const std::atomic<std::uint64_t>* cancelGeneration, std::uint64_t expectedGeneration) {
    error.clear();
    return RenderAdjustedRegion(pageIndex, workspaceBounds, pagePixelWidth, pagePixelHeight, viewX, viewY,
        viewWidth, viewHeight, out, error, cancelGeneration, expectedGeneration);
}

bool AiElementDocument::RenderArtboardForExport(std::uint32_t pageIndex, const AiRectF& artboardBounds,
    std::uint32_t pixelWidth, std::uint32_t pixelHeight, bool transparent,
    AiBitmap& out, std::wstring& error, const std::function<bool()>& shouldCancel) {
    error.clear();
    return RenderConfiguredRegion(pageIndex, artboardBounds, pixelWidth, pixelHeight, 0, 0,
        pixelWidth, pixelHeight, transparent, out, error, nullptr, 0, shouldCancel);
}

bool AiElementDocument::CropToBounds(const AiBitmap& full, float pageWidth, float pageHeight,
    const AiRectF& bounds, AiBitmap& cropped) {
    cropped = {};
    if (full.Empty() || pageWidth <= 0.0f || pageHeight <= 0.0f || !bounds.Valid()) return false;
    const long maxX = static_cast<long>(full.width);
    const long maxY = static_cast<long>(full.height);
    const auto clampX = [maxX](long v) { return std::clamp(v, 0L, maxX); };
    const auto clampY = [maxY](long v) { return std::clamp(v, 0L, maxY); };
    const long x0 = clampX(static_cast<long>(std::floor(bounds.left / pageWidth * full.width)));
    const long x1 = clampX(static_cast<long>(std::ceil(bounds.right / pageWidth * full.width)));
    const long y0 = clampY(static_cast<long>(std::floor((pageHeight - bounds.top) / pageHeight * full.height)));
    const long y1 = clampY(static_cast<long>(std::ceil((pageHeight - bounds.bottom) / pageHeight * full.height)));
    if (x1 <= x0 || y1 <= y0) return false;
    cropped.width = static_cast<std::uint32_t>(x1 - x0);
    cropped.height = static_cast<std::uint32_t>(y1 - y0);
    cropped.bgra.resize(static_cast<std::size_t>(cropped.width) * cropped.height * 4u);
    const std::size_t srcStride = static_cast<std::size_t>(full.width) * 4u;
    const std::size_t dstStride = static_cast<std::size_t>(cropped.width) * 4u;
    for (std::uint32_t y = 0; y < cropped.height; ++y) {
        const auto* src = full.bgra.data() + static_cast<std::size_t>(y0 + y) * srcStride + static_cast<std::size_t>(x0) * 4u;
        auto* dst = cropped.bgra.data() + static_cast<std::size_t>(y) * dstStride;
        std::copy_n(src, dstStride, dst);
    }
    return true;
}

bool AiElementDocument::RenderSelection(std::uint32_t pageIndex, const std::vector<std::uint64_t>& ids,
    std::uint32_t dpi, bool transparent, AiBitmap& out, AiRectF* selectionBounds, std::wstring& error) {
    PdfiumExecutionGuard execution;
    error.clear(); out = {};
    if (pageIndex >= snapshot_.pages.size() || dpi < 36u || dpi > 1200u) {
        error = L"AI 导出参数无效"; return false;
    }
    auto normalized = NormalizeSelection(pageIndex, ids);
    if (normalized.empty()) { error = L"请先选择要导出的元素"; return false; }
    for (const auto id : normalized) {
        const auto* element = Find(pageIndex, id);
        if (!element || !IsEffectivelyVisible(pageIndex, *element)) {
            error = L"不能导出隐藏或不存在的 AI 元素";
            return false;
        }
    }
    const AiRectF bounds = UnionBounds(pageIndex, normalized);
    if (selectionBounds) *selectionBounds = bounds;
    if (!bounds.Valid()) {
        error = L"无法计算 AI 元素导出边界"; return false;
    }
    const double pointsToPixels = static_cast<double>(dpi) / 72.0;
    const double exactW = (bounds.right - bounds.left) * pointsToPixels;
    const double exactH = (bounds.top - bounds.bottom) * pointsToPixels;
    if (!(exactW > 0.0) || !(exactH > 0.0) || exactW > 24000.0 || exactH > 24000.0) {
        error = L"AI 元素导出尺寸无效或过大"; return false;
    }
    const std::uint32_t width = std::max(1u, static_cast<std::uint32_t>(std::ceil(exactW)));
    const std::uint32_t height = std::max(1u, static_cast<std::uint32_t>(std::ceil(exactH)));
    const std::uint32_t regionW = width;
    const std::uint32_t regionH = height;
    // Software-only exposure/contrast/saturation/hue/opacity adjustments can live
    // on descendants of a selected Group.  Export must match the editor preview:
    // looking only at the selected root IDs would silently drop adjusted children.
    const std::unordered_set<std::uint64_t> selectedRoots(normalized.begin(), normalized.end());
    const auto belongsToSelection = [&](const ElementRecord& record) {
        std::uint64_t current = record.state.id;
        std::size_t hops = 0;
        while (current && hops++ < pages_[pageIndex].elements.size()) {
            if (selectedRoots.find(current) != selectedRoots.end()) return true;
            const auto* node = Find(pageIndex, current);
            if (!node) break;
            current = node->state.parentId;
        }
        return false;
    };
    std::vector<std::uint64_t> adjusted;
    if (api_->HasObjectActivation()) {
        for (const auto& record : pages_[pageIndex].elements) {
            if (IsEffectivelyVisible(pageIndex, record) && belongsToSelection(record) &&
                !record.state.adjustment.IsIdentity())
                adjusted.push_back(record.state.id);
        }
        adjusted = NormalizeSelection(pageIndex, adjusted);
    }

    if (adjusted.empty()) {
        if (!RenderIsolatedRegion(pageIndex, normalized, bounds, width, height, 0, 0, regionW, regionH,
            out, error, nullptr, 0)) return false;
    } else {
        auto& page = pages_[pageIndex];
        // Render selected content once with adjusted roots suppressed, then composite
        // each adjusted root back in paint order after applying its software adjustment.
        SetAllActive(page, false);
        for (const auto id : normalized) {
            ActivateAncestors(page, id);
            ActivateSubtree(page, id);
        }
        for (const auto id : adjusted) {
            if (auto* element = Find(pageIndex, id)) api_->pageObjSetIsActive(element->object, 0);
        }
        const bool baseOk = RenderConfiguredRegion(pageIndex, bounds, width, height, 0, 0, regionW, regionH,
            true, out, error, nullptr, 0);
        RestoreBaseVisibility(page);
        if (!baseOk) return false;

        std::sort(adjusted.begin(), adjusted.end(), [this, pageIndex](std::uint64_t a, std::uint64_t b) {
            const auto* left = Find(pageIndex, a); const auto* right = Find(pageIndex, b);
            return (left ? left->state.paintOrder : 0u) < (right ? right->state.paintOrder : 0u);
        });
        for (const auto id : adjusted) {
            AiBitmap layer;
            if (!RenderIsolatedRegion(pageIndex, {id}, bounds, width, height, 0, 0, regionW, regionH,
                layer, error, nullptr, 0)) return false;
            if (const auto* element = Find(pageIndex, id)) ApplyAdjustment(layer, element->state.adjustment);
            CompositeOver(out, layer);
        }
    }
    if (!transparent) {
        for (std::size_t i = 0; i + 3 < out.bgra.size(); i += 4) {
            const float a = out.bgra[i + 3] / 255.0f;
            for (int c = 0; c < 3; ++c) {
                const float v = out.bgra[i + c] / 255.0f;
                out.bgra[i + c] = static_cast<std::uint8_t>(std::lround((v * a + (1.0f - a)) * 255.0f));
            }
            out.bgra[i + 3] = 255;
        }
    }
    return true;
}

bool AiElementDocument::SavePng(const AiBitmap& bitmap, const AiExportTarget& target,
    AiExportFileResult* result, std::wstring& error,
    const std::atomic<std::uint64_t>* cancelGeneration, std::uint64_t expectedGeneration) {
    error.clear();
    if (result) *result = {};
    if (bitmap.Empty() || target.destination.empty()) {
        error = L"PNG 导出参数无效";
        return false;
    }
    if (target.allowReplace &&
        (!target.expectedIdentity.valid || !target.expectedIdentity.hasStableFileId)) {
        error = L"PNG 覆盖目标身份无效，已拒绝覆盖";
        return false;
    }
    if (!target.allowReplace && target.expectedIdentity.valid) {
        error = L"PNG 新建目标携带了未经授权的覆盖身份";
        return false;
    }
    if (RenderCancelled(cancelGeneration, expectedGeneration)) {
        if (result) result->errorCode = ERROR_CANCELLED;
        error = L"AI PNG 导出已取消";
        return false;
    }

    if (target.allowReplace && !source_.path.empty()) {
        const auto sourceIdentity = fasticc::QueryFileIdentity(source_.path, false);
        if (!sourceIdentity.valid || !sourceIdentity.hasStableFileId) {
            if (result) result->errorCode = ERROR_INVALID_DATA;
            error = L"PNG 覆盖前无法确认当前 AI 源文件身份，已拒绝覆盖";
            return false;
        }
        if (SamePhysicalFileObject(sourceIdentity, target.expectedIdentity)) {
            if (result) result->errorCode = ERROR_INVALID_DATA;
            error = L"PNG 覆盖目标与当前 AI 源文件是同一个文件，已拒绝覆盖";
            return false;
        }
    }

    IWICImagingFactory* factory = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        if (result) result->errorCode = static_cast<unsigned long>(hr);
        error = ExportHresultText(hr);
        return false;
    }

    std::filesystem::path stagePath;
    ScopedExportHandle creator;
    DWORD createError = ERROR_SUCCESS;
    for (std::uint32_t attempt = 0u; attempt != 64u; ++attempt) {
        stagePath = ExportStagePath(target.destination, attempt);
        creator.value = CreateFileW(
            stagePath.c_str(),
            GENERIC_READ | GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (creator.value != INVALID_HANDLE_VALUE) break;
        createError = GetLastError();
        if (createError != ERROR_FILE_EXISTS && createError != ERROR_ALREADY_EXISTS) break;
    }
    if (creator.value == INVALID_HANDLE_VALUE) {
        factory->Release();
        hr = HRESULT_FROM_WIN32(createError == ERROR_SUCCESS ? ERROR_FILE_EXISTS : createError);
        if (result) result->errorCode = static_cast<unsigned long>(hr);
        error = ExportHresultText(hr);
        return false;
    }

    const fasticc::FileIdentityRecord createdIdentity =
        fasticc::QueryFileHandleIdentity(creator.value);
    const auto abandonStage = [&](HRESULT failure) {
        if (result) result->errorCode = static_cast<unsigned long>(failure);
        const auto currentIdentity = fasticc::QueryFileHandleIdentity(creator.value);
        const bool disposed = MarkExportHandleForDelete(creator.value);
        const HANDLE handle = creator.release();
        if (handle != INVALID_HANDLE_VALUE && handle != nullptr) CloseHandle(handle);
        if (!disposed) {
            if (currentIdentity.valid && currentIdentity.hasStableFileId)
                RetainOwnedStageIfPresent(stagePath, currentIdentity, result);
            if (result && result->retainedStagePath.empty())
                RetainUnknownStage(stagePath, result);
        }
        error = ExportHresultText(failure);
    };

    if (!createdIdentity.valid || !createdIdentity.hasStableFileId) {
        abandonStage(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        factory->Release();
        return false;
    }

    IWICStream* stream = nullptr;
    IStream* fileStream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;
    hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) {
        fileStream = new (std::nothrow) fasticc::FileHandleStream(creator.value);
        if (!fileStream) hr = E_OUTOFMEMORY;
    }
    if (SUCCEEDED(hr)) hr = stream->InitializeFromIStream(fileStream);
    if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, &props);
    if (SUCCEEDED(hr)) hr = frame->Initialize(props);
    if (SUCCEEDED(hr)) hr = frame->SetSize(bitmap.width, bitmap.height);
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
    if (SUCCEEDED(hr) && format != GUID_WICPixelFormat32bppBGRA)
        hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    const std::uint64_t byteCount = static_cast<std::uint64_t>(bitmap.bgra.size());
    const std::uint64_t stride64 = static_cast<std::uint64_t>(bitmap.width) * 4u;
    if (SUCCEEDED(hr) && (stride64 > UINT_MAX || byteCount > UINT_MAX)) hr = E_INVALIDARG;
    if (SUCCEEDED(hr)) hr = frame->WritePixels(
        bitmap.height, static_cast<UINT>(stride64), static_cast<UINT>(byteCount),
        const_cast<BYTE*>(bitmap.bgra.data()));
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (SUCCEEDED(hr)) hr = stream->Commit(STGC_DEFAULT);
    if (props) props->Release();
    if (frame) frame->Release();
    if (encoder) encoder->Release();
    if (stream) stream->Release();
    if (fileStream) fileStream->Release();

    if (SUCCEEDED(hr) && !FlushFileBuffers(creator.value))
        hr = HRESULT_FROM_WIN32(GetLastError());
    if (SUCCEEDED(hr) && RenderCancelled(cancelGeneration, expectedGeneration))
        hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (SUCCEEDED(hr)) hr = VerifyPngOnOwnedHandle(
        factory, creator.value, bitmap.width, bitmap.height);
    fasticc::FileIdentityRecord stagedIdentity = {};
    if (SUCCEEDED(hr)) {
        stagedIdentity = fasticc::QueryFileHandleIdentity(creator.value);
        if (!stagedIdentity.valid || !stagedIdentity.hasStableFileId || stagedIdentity.fileSize == 0u)
            hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    if (FAILED(hr)) {
        abandonStage(hr);
        factory->Release();
        return false;
    }
    const HANDLE completedHandle = creator.release();
    if (completedHandle != INVALID_HANDLE_VALUE && completedHandle != nullptr)
        CloseHandle(completedHandle);
    factory->Release();

    if (RenderCancelled(cancelGeneration, expectedGeneration)) {
        if (!fasticc::FileCommitTransaction::DeleteOwnedFile(
            stagePath.wstring(), stagedIdentity)) {
            RetainOwnedStageIfPresent(stagePath, stagedIdentity, result);
            if (result && result->retainedStagePath.empty())
                RetainUnknownStage(stagePath, result);
        }
        if (result) result->errorCode = ERROR_CANCELLED;
        error = L"AI PNG 导出已取消";
        return false;
    }

    const fasticc::FileIdentityRecord* expected =
        target.allowReplace ? &target.expectedIdentity : nullptr;
    const fasticc::FileCommitPublishResult publication = target.allowReplace
        ? fasticc::FileCommitTransaction::ReplaceSource(
            target.destination, stagePath.wstring(), expected, true, &stagedIdentity)
        : fasticc::FileCommitTransaction::PublishNew(
            stagePath.wstring(), target.destination, &stagedIdentity);
    if (!publication.committed) {
        if (result) {
            result->errorCode = publication.errorCode;
            result->recoveryPath = publication.recoveryPath;
            if (publication.recoveryPath.empty()) {
                const auto& staged = publication.retainedStagedIdentity.valid
                    ? publication.retainedStagedIdentity : stagedIdentity;
                RetainOwnedStageIfPresent(stagePath, staged, result);
                if (result->retainedStagePath.empty())
                    RetainUnknownStage(stagePath, result);
            }
        }
        error = publication.error.empty() ? L"PNG 发布失败" : publication.error;
        return false;
    }
    if (result) {
        result->committed = true;
        result->committedPath = publication.committedPath.empty()
            ? target.destination : publication.committedPath;
        result->committedIdentity = publication.committedIdentity;
        if (!publication.error.empty() || !publication.recoveryPath.empty()) {
            result->warning = publication.error.empty()
                ? L"PNG 已发布，但恢复/清理仍需检查" : publication.error;
            if (!publication.recoveryPath.empty()) {
                result->recoveryPath = publication.recoveryPath;
                result->warning += L" · 恢复对象已保留：" + publication.recoveryPath;
            }
        }
    }
    return true;
}

bool AiElementDocument::SaveSelectionPng(std::uint32_t pageIndex,
    const std::vector<std::uint64_t>& ids, std::uint32_t dpi,
    const AiExportTarget& target, AiExportFileResult* result, std::wstring& error,
    const std::atomic<std::uint64_t>* cancelGeneration, std::uint64_t expectedGeneration) {
    if (RenderCancelled(cancelGeneration, expectedGeneration)) {
        if (result) *result = {};
        error = L"AI PNG 导出已取消";
        return false;
    }
    AiBitmap bitmap;
    if (!RenderSelection(pageIndex, ids, dpi, true, bitmap, nullptr, error)) return false;
    return SavePng(bitmap, target, result, error, cancelGeneration, expectedGeneration);
}

bool AiElementDocument::SaveSelectionPng(std::uint32_t pageIndex,
    const std::vector<std::uint64_t>& ids, std::uint32_t dpi,
    const std::wstring& outputPath, std::wstring& error) {
    AiExportTarget target;
    target.destination = outputPath;
    return SaveSelectionPng(pageIndex, ids, dpi, target, nullptr, error);
}

std::uint64_t AiElementDocument::HitTest(std::uint32_t pageIndex, float pageX, float pageY) const {
    if (pageIndex >= pages_.size()) return 0;
    const auto& page = pages_[pageIndex];
    std::vector<const ElementRecord*> candidates;
    candidates.reserve(page.elements.size());
    for (const auto& element : page.elements) {
        if (IsEffectivelyVisible(pageIndex, element) && Contains(element.state.bounds, pageX, pageY))
            candidates.push_back(&element);
    }
    if (candidates.empty()) return 0;
    std::sort(candidates.begin(), candidates.end(), [](const auto* a, const auto* b) {
        if (a->state.depth != b->state.depth) return a->state.depth > b->state.depth;
        return a->state.paintOrder > b->state.paintOrder;
    });
    return candidates.front()->state.id;
}

} // namespace qiewer::aiedit::detail
