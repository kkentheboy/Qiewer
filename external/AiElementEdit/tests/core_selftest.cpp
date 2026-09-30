#include "ai_document_source.h"
#include "ai_element_model.h"
#include "ai_neutral_document_adapter.h"
#include "ai_neutral_normalizer.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <utility>

namespace {

std::filesystem::path TempFile(const wchar_t* name, const char* bytes) {
    auto path = std::filesystem::temp_directory_path() / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes, static_cast<std::streamsize>(std::strlen(bytes)));
    return path;
}

qiewer::aiedit::AiNeutralNode MakePath(
    std::uint64_t id, std::uint64_t order, bool fill, bool stroke) {
    using namespace qiewer::aiedit;
    AiNeutralNode node;
    node.id = id;
    node.kind = AiNeutralNodeKind::Path;
    node.name = L"path";
    node.bounds = {0.0f, 0.0f, 10.0f, 10.0f};
    node.provenance.pageIndex = 0;
    node.provenance.backendObjectId = id;
    node.provenance.paintOrder = order;
    node.provenance.contributingObjectIds.push_back(id);
    node.path.points = {
        {AiNeutralPathVerb::MoveTo, 0.0, 0.0, false},
        {AiNeutralPathVerb::LineTo, 10.0, 0.0, false},
        {AiNeutralPathVerb::LineTo, 10.0, 10.0, false},
        {AiNeutralPathVerb::LineTo, 0.0, 10.0, true},
    };
    node.style.fillEnabled = fill;
    node.style.strokeEnabled = stroke;
    if (fill) {
        node.style.fillColor = {20, 30, 40, 255, true};
        node.style.fillMode = 1;
    }
    if (stroke) {
        node.style.strokeColor = {200, 210, 220, 255, true};
        node.style.strokeWidth = 2.0f;
    }
    return node;
}

bool CheckNeutralModel() {
    using namespace qiewer::aiedit;

    AiNeutralDocument document;
    document.sourcePath = L"fixture.ai";

    AiNeutralPage page;
    page.pageIndex = 0;
    page.widthPoints = 100.0f;
    page.heightPoints = 80.0f;
    page.artboardBounds = {0.0f, 0.0f, 100.0f, 80.0f};
    page.stats.sourceObjectCount = 4;

    AiNeutralNode emptyGroup;
    emptyGroup.id = 1;
    emptyGroup.kind = AiNeutralNodeKind::Group;
    emptyGroup.provenance.backendObjectId = 1;
    emptyGroup.provenance.paintOrder = 1;
    emptyGroup.provenance.contributingObjectIds.push_back(1);
    page.roots.push_back(std::move(emptyGroup));
    page.roots.push_back(MakePath(2, 2, true, false));
    page.roots.push_back(MakePath(3, 3, false, true));

    AiNeutralNode text;
    text.id = 4;
    text.kind = AiNeutralNodeKind::Text;
    text.name = L"text";
    text.bounds = {20.0f, 10.0f, 40.0f, 30.0f};
    text.provenance.backendObjectId = 4;
    text.provenance.paintOrder = 4;
    text.provenance.contributingObjectIds.push_back(4);
    text.textRuns.push_back({L"Hello", 12.0f, 0});
    page.roots.push_back(std::move(text));

    AiNeutralNormalizer::Normalize(page);
    if (page.roots.size() != 2u ||
        page.stats.removedEmptyGroupCount != 1u ||
        page.stats.mergedDuplicatePathCount != 1u ||
        page.stats.normalizedObjectCount != 2u) return false;

    const auto& merged = page.roots[0];
    if (!merged.style.fillEnabled || !merged.style.strokeEnabled ||
        merged.provenance.contributingObjectIds.size() != 2u ||
        merged.provenance.contributingObjectIds[0] != 2u ||
        merged.provenance.contributingObjectIds[1] != 3u) return false;

    document.pages.push_back(std::move(page));
    fasticc::QiewerDocument shadow;
    if (!BuildQiewerDocumentShadow(document, 0, shadow) ||
        !shadow.Active() || shadow.Roots().size() != 2u) return false;
    if (shadow.Roots()[0].id.value != 2u ||
        shadow.Roots()[0].kind != fasticc::DocumentObjectKind::Vector ||
        shadow.Roots()[1].id.value != 4u ||
        shadow.Roots()[1].kind != fasticc::DocumentObjectKind::Text) return false;

    return true;
}

} // namespace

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
    ok = ok && CheckNeutralModel();

    std::error_code ec;
    std::filesystem::remove(pdf, ec);
    std::filesystem::remove(legacy, ec);
    std::filesystem::remove(invalid, ec);
    if (!ok) {
        std::wcerr << L"QiewerAiElementEdit core self-test failed\n";
        return 1;
    }
    std::wcout << L"QiewerAiElementEdit core self-test passed\n";
    return 0;
}
