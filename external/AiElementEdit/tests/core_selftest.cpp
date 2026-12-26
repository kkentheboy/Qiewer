#include "ai_document_source.h"
#include "ai_element_edit.h"
#include "ai_element_document.h"
#include "ai_element_model.h"
#include "ai_neutral_document_adapter.h"
#include "ai_neutral_normalizer.h"
#include "ai_pdfium_runtime.h"

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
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

std::string BuildSyntheticAiPdf(bool includeGroup = false) {
    std::vector<std::string> objects;
    objects.push_back("<< /Type /Catalog /Pages 2 0 R >>");
    objects.push_back(
        "<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 160 80] >>");
    objects.push_back(
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 160 80] /CropBox [0 0 160 80] "
        + std::string(includeGroup ? "/Resources << /XObject << /Fm1 5 0 R >> >> " : "/Resources << /ProcSet [/PDF] >> ")
        + "/Contents 4 0 R >>");
    const std::string content = includeGroup
        ? "q /Fm1 Do Q\n0.95 0.55 0.08 rg\n90 10 60 60 re f\n"
        : "0.95 0.55 0.08 rg\n20 10 120 60 re f\n";
    objects.push_back(
        "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" +
        content + "endstream");
    if (includeGroup) {
        const std::string form = "0.1 0.4 0.8 rg\n10 10 60 60 re f\n";
        objects.push_back("<< /Type /XObject /Subtype /Form /BBox [0 0 80 80] "
            "/Resources << >> /Length " + std::to_string(form.size()) + " >>\nstream\n" + form + "endstream");
    }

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

std::filesystem::path WriteSyntheticAiSample(bool includeGroup = false) {
    const auto path = TestArtifactRoot() / (includeGroup ? L"synthetic-group-interaction.ai" : L"synthetic-pdf-compatible.ai");
    const std::string bytes = BuildSyntheticAiPdf(includeGroup);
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

constexpr int kAiTreeControlId = 1101;
constexpr int kAiUndoControlId = 1105;
constexpr int kAiColorFormatControlId = 1126;
constexpr int kAiColorValueControlId = 1127;
constexpr UINT_PTR kAiCloseProbeSubclassId = 0x51A1;

struct AiKeyboardHostProbe {
    bool closed = false;
    std::uint64_t closedGeneration = 0;
};

LRESULT CALLBACK AiKeyboardHostWindowProc(HWND hwnd, UINT message,
    WPARAM wParam, LPARAM lParam) {
    auto* probe = reinterpret_cast<AiKeyboardHostProbe*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        probe = create ? reinterpret_cast<AiKeyboardHostProbe*>(create->lpCreateParams) : nullptr;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(probe));
    }
    if (probe && message == qiewer::aiedit::kMessageAiEditClosed) {
        probe->closed = true;
        probe->closedGeneration = static_cast<std::uint64_t>(wParam);
        return 0;
    }
    if (message == WM_NCDESTROY) SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

struct AiCloseRouteProbe {
    unsigned int closeCount = 0;
};

LRESULT CALLBACK AiCloseRouteSubclassProc(HWND hwnd, UINT message,
    WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    auto* probe = reinterpret_cast<AiCloseRouteProbe*>(refData);
    if (message == WM_CLOSE && probe) {
        ++probe->closeCount;
        // The committed-color case normally opens the existing unsaved-edit
        // warning. Intercept only the close request so this self-test can
        // assert the keyboard route without a user-facing modal dialog.
        return 0;
    }
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, AiCloseRouteSubclassProc, subclassId);
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

std::wstring AiControlText(HWND control) {
    if (!control) return {};
    const int length = GetWindowTextLengthW(control);
    if (length <= 0) return {};
    std::wstring text(static_cast<std::size_t>(length) + 1u, L'\0');
    GetWindowTextW(control, text.data(), length + 1);
    text.resize(static_cast<std::size_t>(length));
    return text;
}

bool PumpAiKeyboardMessages(DWORD milliseconds) {
    const ULONGLONG deadline = GetTickCount64() + milliseconds;
    for (;;) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) return false;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (GetTickCount64() >= deadline) return true;
        Sleep(1);
    }
}

bool PumpAiKeyboardUntil(const std::function<bool()>& predicate, DWORD timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        if (predicate()) return true;
        if (!PumpAiKeyboardMessages(1)) return false;
        if (GetTickCount64() >= deadline) return predicate();
    }
}

void CollectAiTreeItems(HWND tree, HTREEITEM parent, std::vector<HTREEITEM>& items) {
    HTREEITEM item = parent ? TreeView_GetChild(tree, parent) : TreeView_GetRoot(tree);
    for (; item; item = TreeView_GetNextSibling(tree, item)) {
        items.push_back(item);
        CollectAiTreeItems(tree, item, items);
    }
}

bool SelectAiColorElement(HWND tree, HWND colorEdit) {
    if (!tree || !colorEdit) return false;
    for (unsigned int pass = 0; pass != 20u; ++pass) {
        std::vector<HTREEITEM> items;
        CollectAiTreeItems(tree, nullptr, items);
        for (const auto item : items) {
            TreeView_SelectItem(tree, item);
            if (!PumpAiKeyboardMessages(4)) return false;
            if (IsWindowEnabled(colorEdit) && !AiControlText(colorEdit).empty()) return true;
        }
        if (!PumpAiKeyboardMessages(20)) return false;
    }
    return false;
}

bool ReplaceAiColorEditByKeyboard(HWND colorEdit, const std::wstring& text) {
    if (!colorEdit || text.empty()) return false;
    SetFocus(colorEdit);
    SendMessageW(colorEdit, EM_SETSEL, 0, static_cast<LPARAM>(-1));
    // WM_CHAR is the character stream delivered by the native Edit control;
    // unlike WM_SETTEXT this exercises its EN_CHANGE notification to the
    // actual AI workspace parent and arms the production debounce timer.
    for (const wchar_t character : text)
        SendMessageW(colorEdit, WM_CHAR, static_cast<WPARAM>(character), 1);
    return AiControlText(colorEdit) == text;
}

// The picker is a native modal popup. Close only the popup owned by this
// test thread after observing that the real swatch opened it.
bool aiTestPickerObserved = false;
void CALLBACK CloseAiTestPicker(HWND, UINT, UINT_PTR timer, DWORD) {
    EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
        wchar_t name[128]{};
        if (GetClassNameW(window, name, 128) &&
            std::wcscmp(name, L"QiewerHslColorPickerPopup") == 0) {
            aiTestPickerObserved = true;
            PostMessageW(window, WM_KEYDOWN, VK_ESCAPE, 0);
            return FALSE;
        }
        return TRUE;
    }, 0);
    if (aiTestPickerObserved) KillTimer(nullptr, timer);
}

bool CheckAiMixedSelectionAndTreeNavigation() {
    const auto sample = WriteSyntheticAiSample(true);
    if (sample.empty()) {
        std::wcerr << L"AI mixed GUI: fixture write failed\n";
        return false;
    }
    const wchar_t* stage = L"register host";
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_STANDARD_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&common);
    constexpr wchar_t hostClass[] = L"QiewerAiMixedSelectionTestHost";
    WNDCLASSW wc{};
    wc.lpfnWndProc = AiKeyboardHostWindowProc;
    wc.hInstance = instance;
    wc.lpszClassName = hostClass;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (SUCCEEDED(com)) CoUninitialize();
        return false;
    }
    AiKeyboardHostProbe probe;
    stage = L"create host";
    HWND host = CreateWindowExW(WS_EX_TOOLWINDOW, hostClass, L"AI selection regression",
        WS_OVERLAPPEDWINDOW, 60, 60, 1100, 800, nullptr, nullptr, instance, &probe);
    HWND workspace = nullptr;
    bool ok = host != nullptr;
    qiewer::aiedit::OpenOptions options;
    options.parent = host;
    options.instance = instance;
    options.path = sample.wstring();
    options.generation = 74u;
    options.animateEntry = false;
    if (ok) {
        stage = L"open workspace";
        workspace = qiewer::aiedit::Open(options);
        ok = workspace != nullptr;
    }
    HWND tree = ok ? GetDlgItem(workspace, kAiTreeControlId) : nullptr;
    HWND edit = ok ? GetDlgItem(workspace, kAiColorValueControlId) : nullptr;
    HWND swatch = ok ? GetDlgItem(workspace, 1128) : nullptr;
    HWND undo = ok ? GetDlgItem(workspace, kAiUndoControlId) : nullptr;
    HTREEITEM group = nullptr, leaf = nullptr;
    if (ok) {
        stage = L"wait for group and leaf root items";
        ok = PumpAiKeyboardUntil([&] {
            group = TreeView_GetRoot(tree);
            leaf = group ? TreeView_GetNextSibling(tree, group) : nullptr;
            return group && leaf;
        }, 12000u);
    }
    if (ok) {
        ShowWindow(host, SW_SHOWNOACTIVATE);
        ShowWindow(workspace, SW_SHOWNA);
        stage = L"select leaf and initialize color controls";
        SendMessageW(workspace, WM_KEYDOWN, 'C', 0);
        TreeView_SelectItem(tree, leaf);
        const std::wstring leafColor = AiControlText(edit);
        ok = IsWindowEnabled(swatch) && !leafColor.empty();
        auto ctrlSelect = [&](HTREEITEM item) {
            BYTE original[256]{}, pressed[256]{};
            if (!GetKeyboardState(original)) return false;
            std::copy(std::begin(original), std::end(original), std::begin(pressed));
            pressed[VK_CONTROL] |= 0x80;
            pressed[VK_LCONTROL] |= 0x80;
            if (!SetKeyboardState(pressed)) return false;
            const BOOL selected = TreeView_SelectItem(tree, item);
            SetKeyboardState(original);
            return selected != FALSE;
        };
        // Both insertion orders must use the eligible leaf's color.
        if (ok) {
            stage = L"group then Ctrl-leaf selection";
            ok = TreeView_SelectItem(tree, group) && ctrlSelect(leaf) &&
                IsWindowEnabled(swatch) && AiControlText(edit) == leafColor;
        }
        if (ok) {
            stage = L"open and cancel native picker";
            aiTestPickerObserved = false;
            const UINT_PTR timer = SetTimer(nullptr, 0, 50, CloseAiTestPicker);
            if (!timer) ok = false;
            else {
                SendMessageW(workspace, WM_COMMAND, MAKEWPARAM(1128, BN_CLICKED),
                    reinterpret_cast<LPARAM>(swatch));
                KillTimer(nullptr, timer);
                ok = aiTestPickerObserved;
            }
        }
        const std::wstring changed = leafColor == L"#112233" ? L"#445566" : L"#112233";
        if (ok) {
            stage = L"enter changed color";
            ok = ReplaceAiColorEditByKeyboard(edit, changed);
        }
        if (ok) {
            stage = L"wait for color batch history";
            ok = PumpAiKeyboardUntil([&] { return IsWindowEnabled(undo) != FALSE; }, 3000u);
        }
        if (ok) {
            stage = L"undo color batch";
            SendMessageW(workspace, WM_COMMAND, MAKEWPARAM(kAiUndoControlId, BN_CLICKED),
                reinterpret_cast<LPARAM>(undo));
            ok = AiControlText(edit) == leafColor;
        }
        if (ok) {
            stage = L"leaf then Ctrl-group selection";
            ok = TreeView_SelectItem(tree, group) && TreeView_SelectItem(tree, leaf) &&
                ctrlSelect(group) && IsWindowEnabled(swatch) && AiControlText(edit) == leafColor;
        }
        if (!ok) {
            std::wcerr << L"AI mixed GUI color: leaf=[" << leafColor << L"] current=["
                << AiControlText(edit) << L"] swatch=" << IsWindowEnabled(swatch)
                << L" undo=" << IsWindowEnabled(undo) << L" picker=" << aiTestPickerObserved << L"\n";
        }
    }
    if (ok) {
        // Position only the test host so its row actions lie under the
        // existing cursor. No cursor movement or global input is required.
        stage = L"measure tree and cursor";
        POINT cursor{};
        ok = GetCursorPos(&cursor) != FALSE;
        if (ok) {
            TreeView_Expand(tree, group, TVE_COLLAPSE);
            RECT row{};
            auto positionHost = [&](int index, POINT& action) {
                // Selecting the other root can scroll the group out of view.
                // Measure its actual row after scrolling, just as the
                // production row-action geometry does.
                TreeView_EnsureVisible(tree, group);
                RECT client{};
                if (!TreeView_GetItemRect(tree, group, &row, FALSE) ||
                    !GetClientRect(tree, &client)) {
                    std::wcerr << L"AI position: row/client unavailable\n";
                    return false;
                }
                const UINT dpi = GetDpiForWindow(tree);
                const auto px = [dpi](int n) { return MulDiv(n, static_cast<int>(dpi), 96); };
                const int size = std::max(20, px(22));
                const int inset = std::max(5, px(7));
                const int gap = std::max(2, px(2));
                RECT target{};
                if (index == 0) {
                    const int chevronSize = std::max(14, px(16));
                    const int left = static_cast<int>(row.left) + px(8);
                    const int top = static_cast<int>(row.top) +
                        std::max(1, static_cast<int>(row.bottom - row.top - chevronSize) / 2);
                    target = RECT{left, top, left + chevronSize, top + chevronSize};
                } else {
                    const int top = static_cast<int>(row.top) +
                        std::max(1, static_cast<int>(row.bottom - row.top - size) / 2);
                    const int right = static_cast<int>(client.right) - inset -
                        (index == 1 ? size + gap : 0);
                    target = RECT{right - size, top, right, top + size};
                }
                action = POINT{(target.left + target.right) / 2, (target.top + target.bottom) / 2};
                POINT screen = action;
                RECT bounds{};
                if (!ClientToScreen(tree, &screen) || !GetWindowRect(host, &bounds) ||
                    !SetWindowPos(host, nullptr, bounds.left + cursor.x - screen.x,
                        bounds.top + cursor.y - screen.y, 0, 0,
                        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)) {
                    std::wcerr << L"AI position: host move failed " << GetLastError() << L"\n";
                    return false;
                }
                constexpr UINT marker = WM_APP + 87;
                MSG msg{};
                if (!PostMessageW(tree, marker, 0, 0) ||
                    GetMessageW(&msg, tree, marker, marker) <= 0) {
                    std::wcerr << L"AI position: marker failed " << GetLastError() << L"\n";
                    return false;
                }
                POINT actual = msg.pt;
                ScreenToClient(tree, &actual);
                TVHITTESTINFO hit{};
                hit.pt = actual;
                TreeView_HitTest(tree, &hit);
                // DPI rounding and a moving cursor can shift the queued
                // position. The real hit must still be inside this action.
                const bool matched = hit.hItem == group && PtInRect(&target, actual);
                if (!matched) {
                    std::wcerr << L"AI position " << index
                        << L" cursor=(" << cursor.x << L"," << cursor.y << L")"
                        << L" marker=(" << msg.pt.x << L"," << msg.pt.y << L")"
                        << L" target=(" << action.x << L"," << action.y << L")"
                        << L" actual=(" << actual.x << L"," << actual.y << L")"
                        << L" targetRect=(" << target.left << L"," << target.top << L"," << target.right << L"," << target.bottom << L")"
                        << L" row=(" << row.left << L"," << row.top << L"," << row.right << L"," << row.bottom << L")"
                        << L" hit=" << hit.hItem << L" group=" << group << L" flags=" << hit.flags << L"\n";
                }
                return matched;
            };
            for (int index = 0; ok && index != 3; ++index) {
                stage = index == 0 ? L"chevron keyboard navigation" :
                    (index == 1 ? L"visibility keyboard navigation" : L"export keyboard navigation");
                POINT action{};
                const bool selected = TreeView_SelectItem(tree, group) != FALSE;
                ok = selected && positionHost(index, action);
                if (!ok) {
                    std::wcerr << L"AI position: group selection=" << selected
                        << L" current=" << TreeView_GetSelection(tree) << L"\n";
                    break;
                }
                SendMessageW(tree, WM_KEYDOWN, VK_DOWN, 0);
                ok = TreeView_GetSelection(tree) == leaf;
                if (ok) ok = TreeView_SelectItem(tree, group) && TreeView_GetSelection(tree) == group;
            }
            // Exercise the production selection gate with its real workspace
            // and message position. Native mouse button dispatch is not
            // asserted because queued mouse messages can change that position.
            constexpr UINT sources[] = {TVC_BYMOUSE, TVC_BYKEYBOARD, TVC_UNKNOWN};
            for (int index = 0; ok && index != 3; ++index) {
                stage = index == 0 ? L"chevron selection gate" :
                    (index == 1 ? L"visibility selection gate" : L"export selection gate");
                POINT action{};
                ok = TreeView_SelectItem(tree, leaf) && positionHost(index, action);
                if (!ok) break;
                const HTREEITEM selectedBefore = TreeView_GetSelection(tree);
                for (const UINT source : sources) {
                    NMTREEVIEWW change{};
                    change.hdr.hwndFrom = tree;
                    change.hdr.idFrom = static_cast<UINT_PTR>(GetDlgCtrlID(tree));
                    change.hdr.code = TVN_SELCHANGINGW;
                    change.action = source;
                    change.itemOld.hItem = leaf;
                    change.itemNew.hItem = group;
                    const LRESULT result = SendMessageW(workspace, WM_NOTIFY, change.hdr.idFrom,
                        reinterpret_cast<LPARAM>(&change));
                    const HTREEITEM selectedAfter = TreeView_GetSelection(tree);
                    const LRESULT expected = source == TVC_BYMOUSE ? TRUE : FALSE;
                    if (result != expected || selectedBefore != leaf || selectedAfter != leaf) {
                        std::wcerr << L"AI selection gate " << index << L" action=" << source
                            << L" result=" << result << L" expected=" << expected
                            << L" selection=" << selectedBefore << L"->" << selectedAfter << L"\n";
                        ok = false;
                        break;
                    }
                }
            }
            std::wcout << L"AI mouse button dispatch: NOT_RUN (queued mouse message position is unstable)\n";
        }
    }
    if (workspace && qiewer::aiedit::IsWorkspace(workspace)) qiewer::aiedit::ForceClose(workspace);
    PumpAiKeyboardMessages(100);
    qiewer::aiedit::ShutdownNativeExecution();
    if (host && IsWindow(host)) DestroyWindow(host);
    if (SUCCEEDED(com)) CoUninitialize();
    if (!ok) std::wcerr << L"AI mixed GUI failed at: " << stage << L"\n";
    std::wcout << L"QiewerAiElementEdit mixed selection/tree navigation: " << (ok ? L"OK" : L"FAILED") << L"\n";
    return ok;
}

bool CheckAiEscKeyboardBehavior() {
    const auto sample = WriteSyntheticAiSample();
    if (sample.empty()) {
        std::wcerr << L"QiewerAiElementEdit Esc behavior: fixture write failed\n";
        return false;
    }

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitialize = SUCCEEDED(com);
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    INITCOMMONCONTROLSEX commonControls{sizeof(commonControls),
        ICC_STANDARD_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&commonControls);

    constexpr wchar_t kHostClass[] = L"QiewerAiEscKeyboardTestHost";
    WNDCLASSEXW hostClass{sizeof(hostClass)};
    hostClass.lpfnWndProc = AiKeyboardHostWindowProc;
    hostClass.hInstance = instance;
    hostClass.lpszClassName = kHostClass;
    hostClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    if (!RegisterClassExW(&hostClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (uninitialize) CoUninitialize();
        return false;
    }

    AiKeyboardHostProbe hostProbe;
    HWND parent = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, L"AI Esc behavior host",
        WS_OVERLAPPEDWINDOW, 0, 0, 1100, 800, nullptr, nullptr, instance, &hostProbe);
    if (!parent) {
        if (uninitialize) CoUninitialize();
        return false;
    }

    qiewer::aiedit::OpenOptions options;
    options.parent = parent;
    options.instance = instance;
    options.path = sample.wstring();
    options.generation = 73u;
    options.animateEntry = false;
    options.hostImageRectValid = false;
    HWND workspace = nullptr;
    HWND tree = nullptr;
    HWND undo = nullptr;
    HWND colorEdit = nullptr;
    HWND colorCombo = nullptr;
    auto cleanup = [&] {
        if (workspace && qiewer::aiedit::IsWorkspace(workspace))
            qiewer::aiedit::ForceClose(workspace);
        PumpAiKeyboardMessages(100);
        qiewer::aiedit::ShutdownNativeExecution();
        if (parent && IsWindow(parent)) DestroyWindow(parent);
        if (uninitialize) CoUninitialize();
    };
    auto openWorkspace = [&] {
        workspace = qiewer::aiedit::Open(options);
        if (!workspace) return false;
        tree = GetDlgItem(workspace, kAiTreeControlId);
        undo = GetDlgItem(workspace, kAiUndoControlId);
        colorEdit = GetDlgItem(workspace, kAiColorValueControlId);
        colorCombo = GetDlgItem(workspace, kAiColorFormatControlId);
        return PumpAiKeyboardUntil([&] {
            return qiewer::aiedit::IsWorkspace(workspace) && tree &&
                TreeView_GetRoot(tree) != nullptr;
        }, 12000u);
    };
    bool ok = openWorkspace();
    if (ok) {
        SendMessageW(workspace, WM_KEYDOWN, static_cast<WPARAM>('C'), 0);
        ok = SelectAiColorElement(tree, colorEdit) && IsWindowEnabled(colorCombo);
    }
    if (ok) {
        const HWND swatch = GetDlgItem(workspace, 1128);
        const HWND status = GetDlgItem(workspace, 1116);
        RECT valueRect{}, swatchRect{};
        const LRESULT margins = SendMessageW(colorEdit, EM_GETMARGINS, 0, 0);
        ok = swatch && status && GetWindowRect(colorEdit, &valueRect) &&
            GetWindowRect(swatch, &swatchRect) &&
            valueRect.top == swatchRect.top && valueRect.bottom == swatchRect.bottom &&
            swatchRect.right < valueRect.left && valueRect.right > valueRect.left &&
            LOWORD(margins) > 0 && HIWORD(margins) > 0 &&
            (GetWindowLongPtrW(status, GWL_STYLE) & SS_CENTERIMAGE) == 0 &&
            (GetWindowLongPtrW(tree, GWL_STYLE) & TVS_INFOTIP) != 0;
        if (!ok) {
            std::wcerr << L"AI property row / tree presentation layout failed"
                << L" value=(" << valueRect.left << L"," << valueRect.top << L"," << valueRect.right << L"," << valueRect.bottom << L")"
                << L" swatch=(" << swatchRect.left << L"," << swatchRect.top << L"," << swatchRect.right << L"," << swatchRect.bottom << L")"
                << L" margins=(" << LOWORD(margins) << L"," << HIWORD(margins) << L")"
                << L" statusStyle=" << std::hex << GetWindowLongPtrW(status, GWL_STYLE)
                << L" treeStyle=" << GetWindowLongPtrW(tree, GWL_STYLE) << std::dec << L"\n";
        }
    }
    std::wstring original = ok ? AiControlText(colorEdit) : std::wstring{};
    std::wstring changed = original == L"#112233" ? L"#445566" : L"#112233";

    // Parent route: pending color input is cancelled in place, controls are
    // restored, the queued timer is harmless, and the workspace stays open.
    if (ok) ok = ReplaceAiColorEditByKeyboard(colorEdit, changed);
    if (ok) {
        SendMessageW(workspace, WM_KEYDOWN, VK_ESCAPE, 0);
        ok = qiewer::aiedit::IsWorkspace(workspace) &&
            AiControlText(colorEdit) == original && !IsWindowEnabled(undo);
    }
    if (ok) {
        PumpAiKeyboardMessages(350);
        ok = qiewer::aiedit::IsWorkspace(workspace) &&
            AiControlText(colorEdit) == original && !IsWindowEnabled(undo);
    }

    // A second Escape, now with no pending transaction and no history, takes
    // the normal close path. The entry options disable the reverse animation,
    // so this is a real workspace destruction and parent close notification.
    if (ok) {
        SendMessageW(colorEdit, WM_KEYDOWN, VK_ESCAPE, 0);
        PumpAiKeyboardMessages(100);
        ok = !qiewer::aiedit::IsWorkspace(workspace) && hostProbe.closed;
    }

    // Reopen the same synthetic document for the child, native-combo,
    // transform-priority and committed-close cases below.
    if (ok) {
        hostProbe.closed = false;
        ok = openWorkspace();
        if (ok) {
            SendMessageW(workspace, WM_KEYDOWN, static_cast<WPARAM>('C'), 0);
            ok = SelectAiColorElement(tree, colorEdit) && IsWindowEnabled(colorCombo);
            original = ok ? AiControlText(colorEdit) : std::wstring{};
            changed = original == L"#112233" ? L"#445566" : L"#112233";
        }
    }

    // Native Edit route: the same pending transaction is cancelled through
    // the child subclass, not by relying on focus to reach the parent.
    if (ok) ok = ReplaceAiColorEditByKeyboard(colorEdit, changed);
    if (ok) {
        // Synthetic native composition boundaries verify input ownership;
        // this does not claim a real IME candidate-window acceptance test.
        SendMessageW(colorEdit, WM_IME_STARTCOMPOSITION, 0, 0);
        SendMessageW(colorEdit, WM_KEYDOWN, VK_ESCAPE, 0);
        ok = qiewer::aiedit::IsWorkspace(workspace) &&
            AiControlText(colorEdit) == changed && !IsWindowEnabled(undo);
        SendMessageW(colorEdit, WM_IME_ENDCOMPOSITION, 0, 0);
    }
    if (ok) {
        SendMessageW(colorEdit, WM_KEYDOWN, VK_ESCAPE, 0);
        ok = qiewer::aiedit::IsWorkspace(workspace) &&
            AiControlText(colorEdit) == original && !IsWindowEnabled(undo);
    }
    if (ok) {
        PumpAiKeyboardMessages(350);
        ok = qiewer::aiedit::IsWorkspace(workspace) &&
            AiControlText(colorEdit) == original && !IsWindowEnabled(undo);
    }

    // The native format combo owns the first Escape while its list is open;
    // the second Escape reaches the pending-color cancellation path.
    if (ok) ok = ReplaceAiColorEditByKeyboard(colorEdit, changed);
    if (ok) {
        SetFocus(colorCombo);
        SendMessageW(colorCombo, CB_SHOWDROPDOWN, TRUE, 0);
        ok = SendMessageW(colorCombo, CB_GETDROPPEDSTATE, 0, 0) != FALSE;
    }
    if (ok) {
        SendMessageW(colorCombo, WM_KEYDOWN, VK_ESCAPE, 0);
        ok = SendMessageW(colorCombo, CB_GETDROPPEDSTATE, 0, 0) == FALSE &&
            qiewer::aiedit::IsWorkspace(workspace) && AiControlText(colorEdit) == changed;
    }
    if (ok) {
        SendMessageW(colorCombo, WM_KEYDOWN, VK_ESCAPE, 0);
        ok = qiewer::aiedit::IsWorkspace(workspace) &&
            AiControlText(colorEdit) == original && !IsWindowEnabled(undo);
    }

    // Transform capture remains higher priority than color cancellation. A
    // non-identity live move is cancelled by Escape sent to the Edit child;
    // it must release capture without closing the workspace.
    if (ok) {
        SendMessageW(workspace, WM_KEYDOWN, static_cast<WPARAM>('T'), 0);
        SetFocus(colorEdit);
        RECT client{};
        GetClientRect(workspace, &client);
        POINT dragPoint{};
        bool captured = false;
        for (int y = client.top; y < client.bottom && !captured; y += 8) {
            for (int x = client.left; x < client.right; x += 8) {
                SendMessageW(workspace, WM_LBUTTONDOWN, 0,
                    MAKELPARAM(static_cast<short>(x), static_cast<short>(y)));
                if (GetCapture() == workspace) {
                    dragPoint = POINT{x, y};
                    captured = true;
                    break;
                }
            }
        }
        if (captured) {
            SendMessageW(workspace, WM_MOUSEMOVE, 0,
                MAKELPARAM(static_cast<short>(dragPoint.x + 24),
                    static_cast<short>(dragPoint.y + 16)));
            SendMessageW(colorEdit, WM_KEYDOWN, VK_ESCAPE, 0);
        }
        ok = captured && GetCapture() != workspace &&
            qiewer::aiedit::IsWorkspace(workspace) && !IsWindowEnabled(undo);
    }

    // After debounce has committed, Escape must take the existing close route
    // instead of undoing or silently cancelling the committed history step.
    if (ok) {
        SendMessageW(workspace, WM_KEYDOWN, static_cast<WPARAM>('C'), 0);
        if (ReplaceAiColorEditByKeyboard(colorEdit, changed))
            PumpAiKeyboardMessages(400);
        ok = AiControlText(colorEdit) == changed && IsWindowEnabled(undo);
    }
    AiCloseRouteProbe closeProbe;
    if (ok) {
        ok = SetWindowSubclass(workspace, AiCloseRouteSubclassProc,
            kAiCloseProbeSubclassId, reinterpret_cast<DWORD_PTR>(&closeProbe)) != FALSE;
        if (ok) {
            SendMessageW(colorEdit, WM_KEYDOWN, VK_ESCAPE, 0);
            ok = closeProbe.closeCount == 1u &&
                qiewer::aiedit::IsWorkspace(workspace);
            RemoveWindowSubclass(workspace, AiCloseRouteSubclassProc,
                kAiCloseProbeSubclassId);
        }
    }

    if (ok)
        std::wcout << L"QiewerAiElementEdit Esc behavior: OK\n";
    else
        std::wcerr << L"QiewerAiElementEdit Esc behavior: FAILED\n";
    cleanup();
    return ok;
}

} // namespace

int main(int argc, char** argv) {
    const bool runAll = argc == 1;
    const bool runCore = runAll || (argc == 2 && std::string(argv[1]) == "--core");
    const bool runGui = runAll || (argc == 2 && std::string(argv[1]) == "--gui");
    if (!runCore && !runGui) {
        std::wcerr << L"usage: QiewerAiElementEditTests [--core|--gui]\n";
        return 2;
    }

    bool ok = true;
    if (runCore) {
        using namespace qiewer::aiedit;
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
    }
    if (runGui) ok = CheckAiEscKeyboardBehavior() && ok;
    if (runGui) ok = CheckAiMixedSelectionAndTreeNavigation() && ok;

    if (!ok) {
        std::wcerr << L"QiewerAiElementEdit self-test failed\n";
        return 1;
    }
    const wchar_t* scope = runAll ? L"full" : (runGui ? L"GUI" : L"core");
    std::wcout << L"QiewerAiElementEdit " << scope << L" self-test passed\n";
    return 0;
}
