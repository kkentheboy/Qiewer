#include "ai_element_document.h"

#include "ai_neutral_document_adapter.h"
#include "ai_neutral_normalizer.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <utility>

namespace qiewer::aiedit::detail {
namespace {

AiNeutralNodeKind ToNeutralKind(AiElementType type) noexcept {
    switch (type) {
        case AiElementType::Group: return AiNeutralNodeKind::Group;
        case AiElementType::Path: return AiNeutralNodeKind::Path;
        case AiElementType::Text: return AiNeutralNodeKind::Text;
        case AiElementType::Image: return AiNeutralNodeKind::Image;
        case AiElementType::Shading: return AiNeutralNodeKind::Gradient;
        default: return AiNeutralNodeKind::Unknown;
    }
}

AiNeutralPathVerb ToPathVerb(int type) noexcept {
    switch (type) {
        case FPDF_SEGMENT_MOVETO: return AiNeutralPathVerb::MoveTo;
        case FPDF_SEGMENT_LINETO: return AiNeutralPathVerb::LineTo;
        case FPDF_SEGMENT_BEZIERTO: return AiNeutralPathVerb::BezierTo;
        default: return AiNeutralPathVerb::Unknown;
    }
}

void AppendFallback(AiNeutralNode& node, const wchar_t* reason) {
    node.localRasterFallback = true;
    if (!reason || !*reason) return;
    if (!node.fallbackReason.empty()) node.fallbackReason += L"; ";
    node.fallbackReason += reason;
}

AiColorRgba8 ReadRgba(
    FPDF_PAGEOBJECT object,
    PdfiumApi::PageObjGetStrokeColorFn getter) noexcept {
    AiColorRgba8 color;
    if (!getter || !object) return color;
    unsigned int r = 0, g = 0, b = 0, a = 255;
    if (!getter(object, &r, &g, &b, &a)) return color;
    color.r = static_cast<std::uint8_t>(std::min(r, 255u));
    color.g = static_cast<std::uint8_t>(std::min(g, 255u));
    color.b = static_cast<std::uint8_t>(std::min(b, 255u));
    color.a = static_cast<std::uint8_t>(std::min(a, 255u));
    color.valid = true;
    return color;
}

std::wstring OpaqueResourceKey(std::uint32_t pageIndex, std::uint64_t id) {
    return L"pdfium-object://page/" + std::to_wstring(pageIndex) +
        L"/object/" + std::to_wstring(id);
}

struct ScopedTextPage {
    PdfiumApi* api = nullptr;
    FPDF_TEXTPAGE page = nullptr;
    ~ScopedTextPage() {
        if (api && page && api->textClosePage) api->textClosePage(page);
    }
};

} // namespace

void AiElementDocument::EnsureNeutralShadow() const noexcept {
    if (neutralShadowBuilt_) return;

    bool hasIndexedObjects = false;
    for (const auto& page : pages_) {
        if (!page.elements.empty()) {
            hasIndexedObjects = true;
            break;
        }
    }
    // Open() deliberately creates an unindexed first-frame document. Do not
    // freeze an empty shadow there; the existing index worker will call
    // Snapshot() again after EnumerateElements() and build the neutral tree.
    if (!hasIndexedObjects) return;

    try {
        AiNeutralDocument neutral;
        neutral.sourcePath = source_.path;
        neutral.pages.reserve(pages_.size());

        const AiNeutralSourceKind sourceKind =
            (source_.kind == AiDocumentKind::LegacyPostScript || initialArtworkBounds_.Valid())
            ? AiNeutralSourceKind::NativeRecovery
            : AiNeutralSourceKind::EmbeddedPdf;

        for (std::size_t pageIndex = 0; pageIndex < pages_.size(); ++pageIndex) {
            const auto& sourcePage = pages_[pageIndex];
            if (pageIndex >= snapshot_.pages.size()) break;
            const auto& pageSnapshot = snapshot_.pages[pageIndex];

            AiNeutralPage page;
            page.pageIndex = pageSnapshot.pageIndex;
            page.widthPoints = pageSnapshot.widthPoints;
            page.heightPoints = pageSnapshot.heightPoints;
            page.artboardBounds = pageSnapshot.artboardBounds;
            page.stats.sourceObjectCount = sourcePage.elements.size();

            ScopedTextPage textPageGuard;
            textPageGuard.api = api_.get();
            if (api_ && api_->HasNeutralTextExtraction())
                textPageGuard.page = api_->textLoadPage(sourcePage.page);
            const FPDF_TEXTPAGE textPage = textPageGuard.page;

            const bool clipDetectionAvailable =
                api_ && api_->pageObjGetClipPath && api_->clipPathCountPaths;

            const auto buildNode = [&](const auto& self, std::uint64_t id) -> AiNeutralNode {
                AiNeutralNode node;
                const auto it = sourcePage.byId.find(id);
                if (it == sourcePage.byId.end() || it->second >= sourcePage.elements.size()) {
                    node.localRasterFallback = true;
                    node.fallbackReason = L"missing indexed source object";
                    return node;
                }
                const auto& record = sourcePage.elements[it->second];
                node.id = record.state.id;
                node.kind = ToNeutralKind(record.state.type);
                node.name = record.state.name;
                node.bounds = record.state.bounds;
                node.visible = record.state.visible;
                node.provenance.source = sourceKind;
                node.provenance.pageIndex = page.pageIndex;
                node.provenance.backendObjectId = record.state.id;
                node.provenance.paintOrder = record.state.paintOrder;
                node.provenance.contributingObjectIds.push_back(record.state.id);

                AffineMatrix objectToPage = record.containerToPage;
                if (api_ && api_->pageObjGetMatrix && record.object) {
                    FS_MATRIX matrix{};
                    if (api_->pageObjGetMatrix(record.object, &matrix)) {
                        objectToPage = Compose(record.containerToPage,
                            AffineMatrix{matrix.a, matrix.b, matrix.c, matrix.d, matrix.e, matrix.f});
                    }
                }
                node.objectToPage = AiNeutralAffineTransform{
                    objectToPage.a, objectToPage.b, objectToPage.c,
                    objectToPage.d, objectToPage.e, objectToPage.f};

                node.style.fillColor = record.state.fillColor;
                if (record.state.type == AiElementType::Path) {
                    int fillMode = 0;
                    FPDF_BOOL stroke = 0;
                    if (api_ && api_->pathGetDrawMode &&
                        api_->pathGetDrawMode(record.object, &fillMode, &stroke)) {
                        node.style.fillMode = fillMode;
                        node.style.fillEnabled = fillMode != 0;
                        node.style.strokeEnabled = stroke != 0;
                    } else {
                        // A neutral path without draw-mode semantics is not safe
                        // for PR10 to render independently, even if geometry is known.
                        node.style.fillEnabled = record.state.fillColor.valid;
                        AppendFallback(node, L"path draw mode unavailable");
                    }

                    if (node.style.strokeEnabled && api_) {
                        node.style.strokeColor = ReadRgba(record.object, api_->pageObjGetStrokeColor);
                        if (!node.style.strokeColor.valid)
                            AppendFallback(node, L"path stroke color unavailable");
                        if (!api_->pageObjGetStrokeWidth ||
                            !api_->pageObjGetStrokeWidth(record.object, &node.style.strokeWidth))
                            AppendFallback(node, L"path stroke width unavailable");
                    }

                    if (api_ && api_->HasNeutralPathExtraction()) {
                        const int segmentCount = api_->pathCountSegments(record.object);
                        constexpr int kMaximumNeutralPathSegments = 250000;
                        if (segmentCount < 0 || segmentCount > kMaximumNeutralPathSegments) {
                            AppendFallback(node, L"path segment count unsupported");
                        } else {
                            node.path.points.reserve(static_cast<std::size_t>(segmentCount));
                            for (int segmentIndex = 0; segmentIndex < segmentCount; ++segmentIndex) {
                                FPDF_PATHSEGMENT segment =
                                    api_->pathGetPathSegment(record.object, segmentIndex);
                                float x = 0.0f, y = 0.0f;
                                if (!segment || !api_->pathSegmentGetPoint(segment, &x, &y)) {
                                    AppendFallback(node, L"path segment read failed");
                                    node.path.points.clear();
                                    break;
                                }
                                node.path.points.push_back(AiNeutralPathPoint{
                                    ToPathVerb(api_->pathSegmentGetType(segment)),
                                    static_cast<double>(x),
                                    static_cast<double>(y),
                                    api_->pathSegmentGetClose(segment) != 0});
                            }
                        }
                    } else {
                        AppendFallback(node, L"path geometry API unavailable");
                    }
                } else if (record.state.type == AiElementType::Text) {
                    if (api_ && textPage && api_->textObjGetText) {
                        const unsigned long required =
                            api_->textObjGetText(record.object, textPage, nullptr, 0);
                        constexpr unsigned long kMaximumTextUnits = 1u << 20;
                        if (required > 0 && required <= kMaximumTextUnits) {
                            const std::size_t units =
                                (static_cast<std::size_t>(required) + 1u) / 2u;
                            std::vector<unsigned short> buffer(units, 0);
                            const unsigned long written =
                                api_->textObjGetText(record.object, textPage, buffer.data(), required);
                            if (written > 0) {
                                AiNeutralTextRun run;
                                const std::size_t writtenUnits =
                                    (static_cast<std::size_t>(written) + 1u) / 2u;
                                const std::size_t limit = std::min(buffer.size(), writtenUnits);
                                run.text.reserve(limit);
                                for (std::size_t i = 0; i < limit && buffer[i] != 0; ++i)
                                    run.text.push_back(static_cast<wchar_t>(buffer[i]));
                                if (api_->textObjGetFontSize) {
                                    float fontSize = 0.0f;
                                    if (api_->textObjGetFontSize(record.object, &fontSize))
                                        run.fontSize = fontSize;
                                }
                                if (api_->textObjGetTextRenderMode)
                                    run.renderMode = api_->textObjGetTextRenderMode(record.object);
                                node.textRuns.push_back(std::move(run));
                            } else {
                                AppendFallback(node, L"text extraction failed");
                            }
                        } else {
                            AppendFallback(node, L"text extraction unavailable or oversized");
                        }
                    } else {
                        AppendFallback(node, L"text object API unavailable");
                    }
                } else if (record.state.type == AiElementType::Image) {
                    node.image.key = OpaqueResourceKey(page.pageIndex, record.state.id);
                    AppendFallback(node, L"image resource retained as backend-local fallback");
                } else if (record.state.type == AiElementType::Shading) {
                    node.style.gradient = true;
                    AppendFallback(node, L"gradient shading retained as backend-local fallback");
                } else if (record.state.type == AiElementType::Unknown) {
                    AppendFallback(node, L"unsupported PDF page object");
                }

                node.clipMask.detectionAvailable = clipDetectionAvailable;
                if (clipDetectionAvailable) {
                    FPDF_CLIPPATH clip = api_->pageObjGetClipPath(record.object);
                    if (clip) {
                        const int pathCount = api_->clipPathCountPaths(clip);
                        if (pathCount > 0) {
                            node.clipMask.clipKey = OpaqueResourceKey(
                                page.pageIndex, record.state.id) + L"/clip";
                            node.clipMask.knownUnsupported = true;
                            AppendFallback(node, L"clip path requires local PDFium fallback");
                        }
                    }
                }

                node.children.reserve(record.children.size());
                for (const auto childId : record.children)
                    node.children.push_back(self(self, childId));
                return node;
            };

            for (const auto& record : sourcePage.elements) {
                if (record.state.parentId == 0)
                    page.roots.push_back(buildNode(buildNode, record.state.id));
            }

            AiNeutralNormalizer::Normalize(page);
            neutral.pages.push_back(std::move(page));
        }

        std::vector<fasticc::QiewerDocument> qiewerDocuments(neutral.pages.size());
        for (std::size_t pageIndex = 0; pageIndex < neutral.pages.size(); ++pageIndex)
            BuildQiewerDocumentShadow(
                neutral, static_cast<std::uint32_t>(pageIndex), qiewerDocuments[pageIndex]);

        neutralDocument_ = std::move(neutral);
        neutralQiewerDocuments_ = std::move(qiewerDocuments);
        neutralShadowBuilt_ = true;
    } catch (...) {
        neutralDocument_ = {};
        neutralQiewerDocuments_.clear();
        neutralShadowBuilt_ = true;
    }
}

} // namespace qiewer::aiedit::detail
