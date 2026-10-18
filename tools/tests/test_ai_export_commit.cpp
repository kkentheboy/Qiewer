// Exercise the production AI export path against a real Illustrator fixture.
// Every file this test creates is below the project test_artifacts directory;
// the input fixture is copied there before it is opened.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

// Keep this source-local include so the test can call the anonymous production
// helpers that guard an export and publish its PNG.  The static AI library
// still supplies AiElementDocument and the shared transaction implementation.
#include "../../external/AiElementEdit/src/ai_element_worker.cpp"

namespace {

using qiewer::aiedit::AiDocumentSnapshot;
using qiewer::aiedit::detail::AiElementDocument;
using qiewer::aiedit::detail::AiExportAuthorization;

constexpr char kPngSignature[] = "\x89PNG\r\n\x1a\n";

bool Check(bool condition, const char* expression, const std::wstring& detail = {}) {
    if (condition) return true;
    std::wcerr << L"FAIL: " << expression;
    if (!detail.empty()) std::wcerr << L" (" << detail << L")";
    std::wcerr << L"\n";
    return false;
}

std::filesystem::path ProjectRoot() {
    std::error_code error;
    auto current = std::filesystem::absolute(std::filesystem::current_path(), error);
    if (error) return std::filesystem::current_path();
    for (;;) {
        if (std::filesystem::exists(current / L"external" / L"AiElementEdit" / L"CMakeLists.txt"))
            return current;
        const auto parent = current.parent_path();
        if (parent == current || parent.empty()) break;
        current = parent;
    }
    return std::filesystem::current_path();
}

std::filesystem::path FixturePath() {
    wchar_t* configured = nullptr;
    std::size_t configuredLength = 0;
    const errno_t result = _wdupenv_s(&configured, &configuredLength,
        L"QIEWER_AI_EXPORT_FIXTURE");
    const std::filesystem::path fixture = result == 0 && configured && *configured
        ? std::filesystem::path(configured) : std::filesystem::path();
    std::free(configured);
    return fixture;
}

bool IsRegularFile(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) && !error;
}

bool WriteNewFile(const std::filesystem::path& path, const std::string& bytes) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = (bytes.size() <= MAXDWORD) &&
        WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) != FALSE &&
        written == bytes.size() && FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    return ok;
}

std::vector<std::uint8_t> ReadBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    return std::vector<std::uint8_t>(
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

bool IsPng(const std::vector<std::uint8_t>& bytes) {
    return bytes.size() > sizeof(kPngSignature) - 1u &&
        std::equal(bytes.begin(), bytes.begin() + (sizeof(kPngSignature) - 1u),
            reinterpret_cast<const std::uint8_t*>(kPngSignature));
}

bool HasOwnedStage(const std::filesystem::path& root) {
    std::error_code error;
    for (std::filesystem::directory_iterator it(root, error), end; !error && it != end;
        it.increment(error)) {
        const auto name = it->path().filename().wstring();
        if (name.find(L".qiewer-ai-stage-") != std::wstring::npos) return true;
    }
    return false;
}

AiExportAuthorization AuthorizationFor(
    const std::filesystem::path& source,
    const fasticc::FileIdentityRecord& sourceIdentity,
    const std::filesystem::path& target,
    bool targetExists) {
    AiExportAuthorization authorization;
    authorization.sourcePath = source.wstring();
    authorization.sourceIdentity = sourceIdentity;
    authorization.targetPath = target.wstring();
    authorization.targetExists = targetExists;
    if (targetExists) authorization.targetIdentity = fasticc::QueryFileIdentity(target.wstring());
    return authorization;
}

bool OpenEnumeratedDocument(
    const std::filesystem::path& source,
    std::unique_ptr<AiElementDocument>& document) {
    std::wstring error;
    document = AiElementDocument::Open(source.wstring(), error, true);
    if (document) return true;
    std::wcerr << L"AI fixture open failed: " << error << L"\n";
    return false;
}

bool HasExpectedPngPath(const std::vector<std::wstring>& paths, const std::filesystem::path& target) {
    for (const auto& path : paths) {
        if (_wcsicmp(path.c_str(), target.wstring().c_str()) == 0) return true;
    }
    return false;
}

} // namespace

int main() {
    std::error_code error;
    const auto artifactParent = ProjectRoot() / L"test_artifacts";
    std::filesystem::create_directories(artifactParent, error);
    if (!Check(!error, "create project test_artifacts", error.message().empty()
            ? L"" : std::filesystem::path(error.message()).wstring())) return 1;

    const auto root = artifactParent / (L"ai-export-commit-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    std::filesystem::create_directories(root, error);
    if (!Check(!error, "create unique AI export artifact directory")) return 1;

    const auto fixture = FixturePath();
    if (fixture.empty()) {
        std::wcout << L"SKIP: QIEWER_AI_EXPORT_FIXTURE is not set; a real AI fixture is required\n";
        return 77;
    }
    if (!Check(IsRegularFile(fixture), "real AI fixture exists", fixture.wstring())) return 1;
    const auto source = root / L"qiwer_logo2.ai";
    if (!Check(CopyFileW(fixture.c_str(), source.c_str(), TRUE) != FALSE,
            "copy read-only AI fixture into test_artifacts", fixture.wstring())) return 1;

    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (!Check(SUCCEEDED(apartment) || apartment == RPC_E_CHANGED_MODE,
            "initialize COM apartment for WIC exports")) return 1;
    const bool uninitializeApartment = SUCCEEDED(apartment);

    std::unique_ptr<AiElementDocument> document;
    if (!OpenEnumeratedDocument(source, document)) {
        if (uninitializeApartment) CoUninitialize();
        return 1;
    }
    const AiDocumentSnapshot& snapshot = document->Snapshot();
    if (!Check(!snapshot.pages.empty(), "real AI fixture has a page")) {
        if (uninitializeApartment) CoUninitialize();
        return 1;
    }
    const std::uint32_t pageIndex = snapshot.pages.front().pageIndex;
    if (!Check(!snapshot.pages.front().elements.empty(), "real AI fixture has indexed elements")) {
        if (uninitializeApartment) CoUninitialize();
        return 1;
    }
    const std::vector<std::uint64_t> ids{snapshot.pages.front().elements.front().id};
    const auto sourceIdentity = fasticc::QueryFileIdentity(source.wstring());
    if (!Check(sourceIdentity.valid && sourceIdentity.hasStableFileId,
            "copied AI source has stable identity")) {
        if (uninitializeApartment) CoUninitialize();
        return 1;
    }

    bool ok = true;

    // A WIC factory call from a thread with no COM apartment must fail after
    // stage creation, and the pre-existing target must remain byte-for-byte.
    const auto failedTarget = root / L"com-failure.png";
    const std::string failedSentinel = "existing-target-must-survive-com-failure";
    ok = ok && Check(WriteNewFile(failedTarget, failedSentinel),
        "create existing target sentinel");
    auto failureDocument = std::unique_ptr<AiElementDocument>();
    ok = ok && OpenEnumeratedDocument(source, failureDocument);
    const auto failureAuthorization = AuthorizationFor(
        source, sourceIdentity, failedTarget, true);
    bool failureResult = true;
    std::vector<std::wstring> failurePaths;
    std::wstring failureWarning;
    std::wstring failureError;
    std::exception_ptr failureException;
    if (failureDocument) {
        std::thread noApartment([&] {
            try {
                failureResult = qiewer::aiedit::detail::ExportPngWithAuthorization(
                    *failureDocument, pageIndex, ids, 96u, failureAuthorization,
                    failurePaths, failureWarning, failureError);
            } catch (...) {
                failureException = std::current_exception();
            }
        });
        noApartment.join();
    }
    ok = ok && Check(!failureException, "no-apartment export does not throw");
    ok = ok && Check(!failureResult, "no-apartment WIC export fails");
    const auto failedBytes = ReadBytes(failedTarget);
    ok = ok && Check(std::string(failedBytes.begin(), failedBytes.end()) == failedSentinel,
        "COM failure preserves existing target contents");
    ok = ok && Check(!HasOwnedStage(root), "COM failure cleans only its owned stage");

    // An explicitly authorized existing target is replaced only after a real
    // PNG has been encoded to the sibling stage.
    const auto replaceAuthorization = AuthorizationFor(
        source, sourceIdentity, failedTarget, true);
    std::vector<std::wstring> replacePaths;
    std::wstring replaceWarning;
    std::wstring replaceError;
    const bool replaced = qiewer::aiedit::detail::ExportPngWithAuthorization(
        *document, pageIndex, ids, 96u, replaceAuthorization,
        replacePaths, replaceWarning, replaceError);
    ok = ok && Check(replaced, "authorized existing target is replaced", replaceError);
    const auto replacedBytes = ReadBytes(failedTarget);
    ok = ok && Check(IsPng(replacedBytes), "replaced target contains PNG bytes");
    ok = ok && Check(HasExpectedPngPath(replacePaths, failedTarget),
        "replacement reports the committed target path");
    ok = ok && Check(!HasOwnedStage(root), "successful replacement leaves no stage");

    // An absent destination is published with CREATE_NEW semantics.
    const auto newTarget = root / L"new-target.png";
    const auto newAuthorization = AuthorizationFor(source, sourceIdentity, newTarget, false);
    std::vector<std::wstring> newPaths;
    std::wstring newWarning;
    std::wstring newError;
    const bool published = qiewer::aiedit::detail::ExportPngWithAuthorization(
        *document, pageIndex, ids, 96u, newAuthorization, newPaths, newWarning, newError);
    ok = ok && Check(published, "authorized new target is published", newError);
    ok = ok && Check(IsPng(ReadBytes(newTarget)), "new target contains PNG bytes");
    ok = ok && Check(HasExpectedPngPath(newPaths, newTarget),
        "new publication reports the committed target path");
    ok = ok && Check(!HasOwnedStage(root), "successful new publication leaves no stage");

    // Claim an absent destination after the stage is created.  The worker
    // must reject the stale authorization and preserve that outsider object.
    const auto racedTarget = root / L"raced-target.png";
    const auto racePrefix = L"." + racedTarget.filename().wstring() + L".qiewer-ai-stage-";
    const std::string outsiderBytes = "third-party-claim-must-survive";
    std::atomic_bool stopClaimant{false};
    std::atomic_bool claimed{false};
    std::thread claimant([&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (!stopClaimant.load(std::memory_order_acquire) &&
            std::chrono::steady_clock::now() < deadline) {
            std::error_code scanError;
            for (std::filesystem::directory_iterator it(root, scanError), end;
                !scanError && it != end; it.increment(scanError)) {
                if (it->path().filename().wstring().rfind(racePrefix, 0) != 0) continue;
                if (WriteNewFile(racedTarget, outsiderBytes)) {
                    claimed.store(true, std::memory_order_release);
                    stopClaimant.store(true, std::memory_order_release);
                }
                return;
            }
            std::this_thread::yield();
        }
    });
    const auto raceAuthorization = AuthorizationFor(source, sourceIdentity, racedTarget, false);
    std::vector<std::wstring> racePaths;
    std::wstring raceWarning;
    std::wstring raceError;
    const bool raceResult = qiewer::aiedit::detail::ExportPngWithAuthorization(
        *document, pageIndex, ids, 600u, raceAuthorization, racePaths, raceWarning, raceError);
    stopClaimant.store(true, std::memory_order_release);
    claimant.join();
    ok = ok && Check(claimed.load(std::memory_order_acquire),
        "race claimant observed the production stage");
    ok = ok && Check(!raceResult, "stale absent-target authorization is rejected", raceError);
    const auto racedBytes = ReadBytes(racedTarget);
    ok = ok && Check(std::string(racedBytes.begin(), racedBytes.end()) == outsiderBytes,
        "new-target race preserves outsider bytes");
    ok = ok && Check(!HasOwnedStage(root), "new-target race cleans only owned stage");

    // The source itself and a hard-link alias are both physical aliases and
    // must be rejected before any stage is created.
    std::wstring aliasError;
    auto samePathAuthorization = AuthorizationFor(
        source, sourceIdentity, source, true);
    ok = ok && Check(!qiewer::aiedit::detail::ValidateExportAuthorization(
        samePathAuthorization, aliasError), "source path is rejected as export target", aliasError);

    const auto hardlink = root / L"source-hardlink.ai";
    const BOOL hardlinkCreated = CreateHardLinkW(hardlink.c_str(), source.c_str(), nullptr);
    const DWORD hardlinkError = hardlinkCreated ? ERROR_SUCCESS : GetLastError();
    if (!hardlinkCreated && (hardlinkError == ERROR_ACCESS_DENIED ||
            hardlinkError == ERROR_NOT_SUPPORTED || hardlinkError == ERROR_PRIVILEGE_NOT_HELD)) {
        if (!ok) {
            if (uninitializeApartment) CoUninitialize();
            return 1;
        }
        std::wcout << L"SKIP: this Windows test volume does not permit hard-link creation (error "
            << hardlinkError << L"); executed scenarios: COM failure preserves target, authorized "
            L"replacement, new-target publication, new-target claim race, and source-path rejection\n";
        if (uninitializeApartment) CoUninitialize();
        return 77;
    }
    ok = ok && Check(hardlinkCreated != FALSE, "create real hard-link alias in test_artifacts");
    if (hardlinkCreated && IsRegularFile(hardlink)) {
        const auto currentSourceIdentity = fasticc::QueryFileIdentity(source.wstring());
        auto hardlinkAuthorization = AuthorizationFor(
            source, currentSourceIdentity, hardlink, true);
        aliasError.clear();
        ok = ok && Check(!qiewer::aiedit::detail::ValidateExportAuthorization(
            hardlinkAuthorization, aliasError),
            "physical hard-link alias is rejected as export target", aliasError);
    }

    ok = ok && Check(!HasOwnedStage(root), "all export paths leave no owned stage");
    if (uninitializeApartment) CoUninitialize();
    if (!ok) return 1;
    std::wcout << L"AI export commit runtime test passed; artifacts: " << root.wstring() << L"\n";
    return 0;
}
