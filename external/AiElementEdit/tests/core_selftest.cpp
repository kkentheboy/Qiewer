#include "ai_document_source.h"
#include "ai_element_document.h"
#include "ai_element_model.h"
#include "ai_neutral_document_adapter.h"
#include "ai_neutral_normalizer.h"
#include "ai_pdfium_runtime.h"

#include <windows.h>
#include <objbase.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

std::string Utf8(const std::wstring& text) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(),
        static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string encoded(static_cast<std::size_t>(size), '\0');
    if (size != 0) WideCharToMultiByte(CP_UTF8, 0, text.data(),
        static_cast<int>(text.size()), encoded.data(), size, nullptr, nullptr);
    return encoded;
}

std::filesystem::path ProjectRoot() {
    std::error_code ec;
    auto current = std::filesystem::absolute(std::filesystem::current_path(), ec);
    if (ec) return std::filesystem::current_path();
    for (unsigned int depth = 0u; depth != 8u && !current.empty(); ++depth) {
        if (std::filesystem::exists(current / L"CMakeLists.txt", ec) &&
            std::filesystem::is_directory(current / L"tools", ec)) return current;
        const auto parent = current.parent_path();
        if (parent == current) break;
        current = parent;
    }
    return std::filesystem::current_path();
}

std::filesystem::path TestArtifactRoot() {
    const auto root = ProjectRoot() / L"out" / L"test_artifacts" / L"ai-file-safety";
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    return root;
}

std::filesystem::path TempFile(const wchar_t* name, const char* bytes) {
    auto path = TestArtifactRoot() / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes, static_cast<std::streamsize>(std::strlen(bytes)));
    return path;
}

std::string BuildSyntheticAiPdf() {
    std::vector<std::string> objects;
    objects.push_back("<< /Type /Catalog /Pages 2 0 R >>");
    objects.push_back(
        "<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 160 80] >>");
    objects.push_back(
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 160 80] /CropBox [0 0 160 80] "
        "/Resources << /ProcSet [/PDF] >> "
        "/Contents 4 0 R >>");
    const std::string content = "0.95 0.55 0.08 rg\n20 10 120 60 re f\n";
    objects.push_back(
        "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" +
        content + "endstream");

    std::string pdf = "%PDF-1.4\n";
    std::vector<std::size_t> offsets(objects.size() + 1u, 0u);
    for (std::size_t i = 0u; i < objects.size(); ++i) {
        offsets[i + 1u] = pdf.size();
        pdf += std::to_string(i + 1u) + " 0 obj\n" + objects[i] + "\nendobj\n";
    }
    const std::size_t xref = pdf.size();
    pdf += "xref\n0 " + std::to_string(objects.size() + 1u) +
        "\n0000000000 65535 f \n";
    char row[32]{};
    for (std::size_t i = 1u; i < offsets.size(); ++i) {
        sprintf_s(row, "%010llu 00000 n \n",
            static_cast<unsigned long long>(offsets[i]));
        pdf += row;
    }
    pdf += "trailer\n<< /Size " + std::to_string(objects.size() + 1u) +
        " /Root 1 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n";
    // Keep the PDF-compatible payload behind the same Illustrator marker used
    // by real .ai files, while naming this fixture explicitly synthetic.
    return "%!PS-Adobe-3.0\n%%Creator: Adobe Illustrator\n" + pdf;
}

std::filesystem::path WriteSyntheticAiSample() {
    const auto path = TestArtifactRoot() / L"synthetic-pdf-compatible.ai";
    const std::string bytes = BuildSyntheticAiPdf();
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return out.good() ? path : std::filesystem::path{};
}

std::filesystem::path FindExplicitRealAiSample() {
    const DWORD count = GetEnvironmentVariableW(L"QIEWER_AI_EXPORT_SAMPLE", nullptr, 0u);
    if (count != 0u) {
        std::vector<wchar_t> supplied(count, L'\0');
        const DWORD copied = GetEnvironmentVariableW(L"QIEWER_AI_EXPORT_SAMPLE", supplied.data(), count);
        if (copied != 0u && copied < count) return std::filesystem::path(supplied.data());
    }
    const auto root = ProjectRoot();
    // Do not scan the whole output tree.  A real sample may be supplied under
    // these explicit fixture names by the corpus owner; this test does not
    // promote a generated fixture to real-sample evidence.
    const std::array<std::filesystem::path, 2> candidates = {
        root / L"tools" / L"test_assets" / L"ai_export_real.ai",
        root / L"tools" / L"test_assets" / L"ai_export_sample.ai"};
    std::error_code ec;
    for (const auto& candidate : candidates) {
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
    }
    return {};
}

struct ScopedHandle final {
    HANDLE value = INVALID_HANDLE_VALUE;
    explicit ScopedHandle(HANDLE handle = INVALID_HANDLE_VALUE) noexcept : value(handle) {}
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    ~ScopedHandle() {
        if (value != INVALID_HANDLE_VALUE && value != nullptr) CloseHandle(value);
    }
};

bool WriteSentinel(const std::filesystem::path& path, const char* text,
    fasticc::FileIdentityRecord& identity) {
    identity = {};
    ScopedHandle file(CreateFileW(path.c_str(),
        GENERIC_READ | GENERIC_WRITE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (file.value == INVALID_HANDLE_VALUE) return false;
    const DWORD size = static_cast<DWORD>(std::strlen(text));
    DWORD written = 0u;
    if (!WriteFile(file.value, text, size, &written, nullptr) || written != size ||
        !FlushFileBuffers(file.value)) return false;
    identity = fasticc::QueryFileHandleIdentity(file.value);
    return identity.valid && identity.hasStableFileId;
}

bool ReadBytes(const std::filesystem::path& path, std::string& bytes) {
    bytes.clear();
    ScopedHandle file(CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (file.value == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.value, &size) || size.QuadPart < 0 ||
        size.QuadPart > static_cast<LONGLONG>(1u << 20)) return false;
    bytes.resize(static_cast<std::size_t>(size.QuadPart));
    DWORD read = 0u;
    return bytes.empty() ||
        (ReadFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) &&
         static_cast<std::size_t>(read) == bytes.size());
}

bool MutateSentinel(const std::filesystem::path& path, const char* text) {
    ScopedHandle file(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (file.value == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(file.value, zero, nullptr, FILE_BEGIN)) return false;
    const DWORD size = static_cast<DWORD>(std::strlen(text));
    DWORD written = 0u;
    return WriteFile(file.value, text, size, &written, nullptr) && written == size &&
        FlushFileBuffers(file.value);
}

bool RunAiExportSafetyCase(const std::filesystem::path& sample, const wchar_t* label) {
    const std::wstring labelText = label ? label : L"sample";
    const std::wstring prefix = L"QiewerAiElementEdit export safety [" + labelText + L"]";
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitialize = SUCCEEDED(com);
    std::wstring openError;
    auto document = qiewer::aiedit::detail::AiElementDocument::Open(
        sample.wstring(), openError, true);
    if (!document || document->Snapshot().pages.empty()) {
        std::wcerr << prefix << L": sample open failed: " << openError << L"\n";
        if (uninitialize) CoUninitialize();
        return false;
    }
    std::uint32_t pageIndex = 0u;
    std::uint64_t elementId = 0u;
    for (std::uint32_t page = 0u; page < document->Snapshot().pages.size() && !elementId; ++page) {
        for (const auto& element : document->Snapshot().pages[page].elements) {
            if (element.visible) {
                pageIndex = page;
                elementId = element.id;
                break;
            }
        }
    }
    if (!elementId) {
        std::wcerr << prefix << L": sample has no visible element\n";
        if (uninitialize) CoUninitialize();
        return false;
    }

    const auto sourceIdentity = fasticc::QueryFileIdentity(sample.wstring(), false);
    if (!sourceIdentity.valid || !sourceIdentity.hasStableFileId) {
        std::wcerr << prefix << L": source identity could not be captured\n";
        if (uninitialize) CoUninitialize();
        return false;
    }
    qiewer::aiedit::detail::AiExportTarget sourceTarget;
    sourceTarget.destination = sample.wstring();
    sourceTarget.expectedIdentity = sourceIdentity;
    sourceTarget.allowReplace = true;
    qiewer::aiedit::detail::AiExportFileResult sourceArtifact;
    std::wstring sourceError;
    if (document->SaveSelectionPng(pageIndex, {elementId}, 72u,
        sourceTarget, &sourceArtifact, sourceError) || sourceArtifact.committed) {
        std::wcerr << prefix << L": source-object replacement was not rejected\n";
        if (uninitialize) CoUninitialize();
        return false;
    }

    const auto outputRoot = TestArtifactRoot() /
        (L"ai-export-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(GetTickCount64()));
    std::error_code ec;
    std::filesystem::create_directories(outputRoot, ec);
    if (ec) {
        if (uninitialize) CoUninitialize();
        return false;
    }

    std::wstring error;
    qiewer::aiedit::detail::AiExportTarget freshTarget;
    freshTarget.destination = (outputRoot / L"fresh.png").wstring();
    qiewer::aiedit::detail::AiExportFileResult artifact;
    if (!document->SaveSelectionPng(pageIndex, {elementId}, 72u,
        freshTarget, &artifact, error) || !artifact.committed) {
        std::cerr << Utf8(prefix) << ": fresh publication failed; code=" << artifact.errorCode
            << " detail=" << Utf8(error) << '\n';
        if (uninitialize) CoUninitialize();
        return false;
    }

    const auto collisionPath = outputRoot / L"collision.png";
    fasticc::FileIdentityRecord collisionIdentity;
    if (!WriteSentinel(collisionPath, "sentinel", collisionIdentity)) {
        if (uninitialize) CoUninitialize();
        return false;
    }
    std::string before;
    if (!ReadBytes(collisionPath, before)) {
        if (uninitialize) CoUninitialize();
        return false;
    }
    qiewer::aiedit::detail::AiExportTarget noReplace;
    noReplace.destination = collisionPath.wstring();
    artifact = {};
    error.clear();
    const bool collisionRejected = !document->SaveSelectionPng(
        pageIndex, {elementId}, 72u, noReplace, &artifact, error);
    std::string after;
    const auto collisionAfter = fasticc::QueryFileIdentity(collisionPath.wstring(), false);
    if (!collisionRejected || !ReadBytes(collisionPath, after) || after != before ||
        !fasticc::SameFileIdentity(collisionIdentity, collisionAfter) ||
        !artifact.retainedStagePath.empty()) {
        std::wcerr << prefix << L": collision changed the pre-existing target\n";
        if (uninitialize) CoUninitialize();
        return false;
    }

    qiewer::aiedit::detail::AiExportTarget replaceTarget;
    replaceTarget.destination = collisionPath.wstring();
    replaceTarget.expectedIdentity = collisionIdentity;
    replaceTarget.allowReplace = true;
    artifact = {};
    error.clear();
    if (!document->SaveSelectionPng(pageIndex, {elementId}, 72u,
        replaceTarget, &artifact, error) || !artifact.committed) {
        std::cerr << "AI authorized replacement failed; code=" << artifact.errorCode
                  << " error=" << Utf8(error) << " staged="
                  << Utf8(artifact.retainedStagePath) << " recovery="
                  << Utf8(artifact.recoveryPath) << " warning="
                  << Utf8(artifact.warning) << '\n';
        if (uninitialize) CoUninitialize();
        return false;
    }

    const auto changedPath = outputRoot / L"changed.png";
    fasticc::FileIdentityRecord changedIdentity;
    if (!WriteSentinel(changedPath, "before", changedIdentity) ||
        !MutateSentinel(changedPath, "changed")) {
        if (uninitialize) CoUninitialize();
        return false;
    }
    qiewer::aiedit::detail::AiExportTarget staleTarget;
    staleTarget.destination = changedPath.wstring();
    staleTarget.expectedIdentity = changedIdentity;
    staleTarget.allowReplace = true;
    artifact = {};
    error.clear();
    const bool staleRejected = !document->SaveSelectionPng(
        pageIndex, {elementId}, 72u, staleTarget, &artifact, error);
    std::string changedBytes;
    if (!staleRejected || !ReadBytes(changedPath, changedBytes) || changedBytes != "changed") {
        std::wcerr << prefix << L": stale target identity was not rejected\n";
        if (uninitialize) CoUninitialize();
        return false;
    }
    if (uninitialize) CoUninitialize();
    std::wcout << prefix << L": OK\n";
    return true;
}

bool CheckAiExportSafety() {
    const auto synthetic = WriteSyntheticAiSample();
    if (synthetic.empty()) {
        std::wcerr << L"QiewerAiElementEdit export safety [synthetic]: fixture write failed\n";
        return false;
    }
    bool ok = RunAiExportSafetyCase(synthetic, L"synthetic regression PDF-compatible AI");
    const auto real = FindExplicitRealAiSample();
    if (real.empty()) {
        std::wcout << L"QiewerAiElementEdit export safety [real sample]: NOT_RUN "
                       L"(no explicit fixture under tools/test_assets)\n";
    } else {
        ok = RunAiExportSafetyCase(real, L"real AI sample") && ok;
    }
    return ok;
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

bool CheckPdfiumExecutionLock() {
    std::atomic<bool> start{false};
    std::atomic<int> active{0};
    std::atomic<bool> overlap{false};
    const auto run = [&] {
        while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        for (int i = 0; i != 64; ++i) {
            qiewer::aiedit::detail::PdfiumExecutionGuard outer;
            // Nested document helpers must be able to share the same execution
            // scope without weakening the cross-document exclusion.
            qiewer::aiedit::detail::PdfiumExecutionGuard nested;
            if (active.fetch_add(1, std::memory_order_acq_rel) != 0)
                overlap.store(true, std::memory_order_release);
            Sleep(0);
            active.fetch_sub(1, std::memory_order_acq_rel);
        }
    };
    std::thread first(run);
    std::thread second(run);
    start.store(true, std::memory_order_release);
    first.join();
    second.join();
    return !overlap.load(std::memory_order_acquire);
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
    ok = ok && CheckPdfiumExecutionLock();
    ok = ok && CheckNeutralModel();
    ok = ok && CheckAiExportSafety();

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
