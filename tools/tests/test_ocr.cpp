#include "ocr/tencent_ocr_auth.h"
#include "ocr/tencent_ocr_client.h"
#include "ocr/ocr_controller.h"

#include <windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <string>
#include <stdexcept>
#include <thread>
#include <utility>

namespace {

    using fasticc::ocr::OcrErrorKind;
    using fasticc::ocr::OcrConfigState;
    using fasticc::ocr::OcrRequestStart;
    using fasticc::ocr::OcrResult;
using fasticc::ocr::TencentOcrClient;

struct LocalCompletion {
    std::uint64_t requestId = 0u;
    fasticc::ocr::OcrRequestContext context;
    OcrResult result;
};

std::filesystem::path FindProjectImage() {
    std::filesystem::path directory = std::filesystem::current_path();
    for (int level = 0; level < 8; ++level) {
        const auto candidate = directory / L"tools/test_assets/jpeg_exif/left01.jpg";
        std::error_code error;
        if (std::filesystem::is_regular_file(candidate, error)) return candidate;
        const auto parent = directory.parent_path();
        if (parent == directory) break;
        directory = parent;
    }
    return {};
}

bool Check(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "[FAIL] " << message << '\n';
    return false;
}

// All ordinary tests use the real configured TEMP, but never share fixed
// fixture paths with another test process or truncate an existing directory.
struct OcrTestTempDirectory {
    std::filesystem::path path;
    bool Create(std::error_code& error) {
        const auto root = std::filesystem::temp_directory_path(error);
        if (error) return false;
        const auto prefix = L"qiewer_ocr_test_" + std::to_wstring(GetCurrentProcessId()) +
            L"_" + std::to_wstring(GetTickCount64()) + L"_";
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            auto candidate = root / (prefix + std::to_wstring(attempt));
            if (std::filesystem::create_directory(candidate, error)) {
                path = std::move(candidate);
                return true;
            }
            if (error && error != std::errc::file_exists) return false;
            error.clear();
        }
        error = std::make_error_code(std::errc::file_exists);
        return false;
    }
    ~OcrTestTempDirectory() {
        // Never recursively delete a directory: only its own fixture paths are
        // removed explicitly by the tests, then the empty directory is removed.
        if (!path.empty()) {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    }
};

OcrResult WaitForResult(TencentOcrClient& client, const std::wstring& path) {
    auto promise = std::make_shared<std::promise<OcrResult>>();
    std::future<OcrResult> future = promise->get_future();
    client.recognizeGeneral(path, [promise](std::uint64_t, OcrResult result) {
        promise->set_value(std::move(result));
    });
    if (future.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
        return OcrResult{false, {}, {}, OcrErrorKind::Timeout, L"TestTimeout", L"test timeout", {}};
    }
    return future.get();
}

OcrResult FiniteLocalResult(
    const std::wstring&,
    const std::atomic<bool>& cancelled) {
    OcrResult result;
    if (cancelled.load(std::memory_order_acquire)) {
        result.errorKind = OcrErrorKind::Cancelled;
        return result;
    }
    result.success = true;
    result.errorKind = OcrErrorKind::None;
    result.text = L"finite local worker";
    result.lines.push_back(result.text);
    return result;
}

OcrResult CancelAwareLocalResult(
    const std::wstring& path,
    const std::atomic<bool>& cancelled) {
    while (!cancelled.load(std::memory_order_acquire)) {
        Sleep(1u);
    }
    OcrResult result;
    result.errorKind = OcrErrorKind::Cancelled;
    result.errorCode = path;
    return result;
}

const wchar_t* OcrErrorKindName(OcrErrorKind kind) noexcept {
    switch (kind) {
    case OcrErrorKind::None: return L"None";
    case OcrErrorKind::CredentialsMissing: return L"CredentialsMissing";
    case OcrErrorKind::UnsupportedFormat: return L"UnsupportedFormat";
    case OcrErrorKind::ImageTooLarge: return L"ImageTooLarge";
    case OcrErrorKind::Network: return L"Network";
    case OcrErrorKind::Timeout: return L"Timeout";
    case OcrErrorKind::Http: return L"Http";
    case OcrErrorKind::Signature: return L"Signature";
    case OcrErrorKind::QuotaExceeded: return L"QuotaExceeded";
    case OcrErrorKind::Api: return L"Api";
    case OcrErrorKind::Cancelled: return L"Cancelled";
    case OcrErrorKind::InvalidResponse: return L"InvalidResponse";
    case OcrErrorKind::LocalLanguageUnavailable: return L"LocalLanguageUnavailable";
    case OcrErrorKind::Internal: return L"Internal";
    }
    return L"Unknown";
}

const wchar_t* OcrRequestStartName(OcrRequestStart start) noexcept {
    switch (start) {
    case OcrRequestStart::Started: return L"Started";
    case OcrRequestStart::Busy: return L"Busy";
    case OcrRequestStart::InvalidImage: return L"InvalidImage";
    case OcrRequestStart::UnsupportedImage: return L"UnsupportedImage";
    case OcrRequestStart::NotConfigured: return L"NotConfigured";
    case OcrRequestStart::Failed: return L"Failed";
    }
    return L"Unknown";
}

void PrintLocalCompletion(const wchar_t* label, const LocalCompletion& completion) {
    std::wcout << L"[windows-local] " << label
        << L" callback request=" << completion.requestId
        << L" success=" << (completion.result.success ? L"true" : L"false")
        << L" error=" << OcrErrorKindName(completion.result.errorKind)
        << L" lines=" << completion.result.lines.size()
        << L" textLength=" << completion.result.text.size();
    if (!completion.result.errorCode.empty()) {
        std::wcout << L" code=" << completion.result.errorCode;
    }
    std::wcout << L" messageLength=" << completion.result.errorMessage.size();
    std::wcout << L"\n";
}

bool WaitForLocalCompletion(
    std::future<LocalCompletion>& future,
    const wchar_t* label,
    LocalCompletion& completion,
    std::chrono::milliseconds timeout) {
    if (future.wait_for(timeout) != std::future_status::ready) {
        std::wcerr << L"[windows-local] " << label << L" timeout after "
            << timeout.count() << L"ms\n";
        return false;
    }
    completion = future.get();
    PrintLocalCompletion(label, completion);
    return true;
}

bool CheckWindowsLocal(bool condition, const wchar_t* message) {
    if (condition) return true;
    std::wcerr << L"[windows-local][FAIL] " << message << L"\n";
    return false;
}

int RunWindowsLocalMode(const std::filesystem::path& imagePath) {
    using namespace fasticc::ocr;
    constexpr auto kWait = std::chrono::seconds(15);
    constexpr auto kCancelGrace = std::chrono::seconds(3);

    std::error_code imageError;
    if (imagePath.empty() || !std::filesystem::is_regular_file(imagePath, imageError)) {
        std::wcerr << L"[windows-local] input must be an existing project-local image: "
            << imagePath.wstring() << L"\n";
        return 2;
    }
    std::wcout << L"[windows-local] image=" << imagePath.wstring() << L"\n";
    std::wcout << L"[windows-local] engine=WindowsLocal network=false credentials=unused\n";

    const OcrConfiguration configuration{OcrEngine::WindowsLocal, {}};
    OcrController controller;
    bool ok = true;
    bool environmentUnavailable = false;

    auto runRequest = [&](const wchar_t* label, const OcrRequestContext& context,
        LocalCompletion& completion, std::uint64_t* requestId) {
        auto promise = std::make_shared<std::promise<LocalCompletion>>();
        std::future<LocalCompletion> future = promise->get_future();
        const OcrRequestStart start = controller.Start(
            context, configuration,
            [promise](std::uint64_t id, OcrRequestContext callbackContext, OcrResult result) {
                promise->set_value(LocalCompletion{
                    id, std::move(callbackContext), std::move(result)});
            },
            requestId);
        std::wcout << L"[windows-local] " << label << L" start="
            << OcrRequestStartName(start);
        if (requestId != nullptr) std::wcout << L" request=" << *requestId;
        std::wcout << L"\n";
        if (start != OcrRequestStart::Started) return false;
        if (!WaitForLocalCompletion(future, label, completion, kWait)) {
            controller.Cancel();
            return WaitForLocalCompletion(future, L"cancel-after-timeout", completion, kCancelGrace);
        }
        return true;
    };

    LocalCompletion first;
    std::uint64_t firstRequestId = 0u;
    const bool firstCompleted = runRequest(
        L"success", OcrRequestContext{imagePath.wstring(), imagePath.wstring(), 1u, false},
        first, &firstRequestId);
    ok &= CheckWindowsLocal(firstCompleted, L"production local OCR success request completed");
    if (firstCompleted) {
        const bool localUnavailable =
            first.result.errorKind == OcrErrorKind::LocalLanguageUnavailable;
        environmentUnavailable |= localUnavailable;
        if (!localUnavailable) {
            ok &= CheckWindowsLocal(
                first.result.success && first.result.errorKind == OcrErrorKind::None,
                L"production local OCR success request returned recognized data");
        }
    }

    LocalCompletion repeat;
    std::uint64_t repeatRequestId = 0u;
    const bool repeatCompleted = runRequest(
        L"repeat", OcrRequestContext{imagePath.wstring(), imagePath.wstring(), 2u, false},
        repeat, &repeatRequestId);
    ok &= CheckWindowsLocal(repeatCompleted, L"production local OCR repeat request completed");
    if (repeatCompleted) {
        const bool localUnavailable =
            repeat.result.errorKind == OcrErrorKind::LocalLanguageUnavailable;
        environmentUnavailable |= localUnavailable;
        ok &= CheckWindowsLocal(
            repeatRequestId != 0u && repeatRequestId != firstRequestId,
            L"repeat request uses a new local worker/request id");
        if (!localUnavailable) {
            ok &= CheckWindowsLocal(
                repeat.result.success && repeat.result.errorKind == OcrErrorKind::None,
                L"production local OCR repeat request returned recognized data");
        }
    }

    std::uint64_t invalidRequestId = 999u;
    const OcrRequestStart emptyInput = controller.Start(
        OcrRequestContext{L"", imagePath.wstring(), 3u, false}, configuration, {}, &invalidRequestId);
    std::wcout << L"[windows-local] invalid-input start="
        << OcrRequestStartName(emptyInput) << L" request=" << invalidRequestId << L"\n";
    ok &= CheckWindowsLocal(
        emptyInput == OcrRequestStart::InvalidImage && invalidRequestId == 999u,
        L"empty input is rejected before a production worker starts");

    const auto missingPath = imagePath.parent_path() /
        (L"qiewer_missing_ocr_input_" +
            std::to_wstring(static_cast<unsigned long>(GetCurrentProcessId())) + imagePath.extension().wstring());
    LocalCompletion invalidPath;
    std::uint64_t invalidPathRequestId = 0u;
    const bool invalidPathCompleted = runRequest(
        L"invalid-path",
        OcrRequestContext{missingPath.wstring(), imagePath.wstring(), 4u, false},
        invalidPath, &invalidPathRequestId);
    ok &= CheckWindowsLocal(invalidPathCompleted, L"invalid path request completed");
    if (invalidPathCompleted) {
        const bool localUnavailable =
            invalidPath.result.errorKind == OcrErrorKind::LocalLanguageUnavailable;
        environmentUnavailable |= localUnavailable;
        ok &= CheckWindowsLocal(
            !invalidPath.result.success && invalidPath.result.errorKind != OcrErrorKind::None,
            L"invalid path never reports OCR success");
    }

    LocalCompletion cancelled;
    std::uint64_t cancelledRequestId = 0u;
    auto cancelPromise = std::make_shared<std::promise<LocalCompletion>>();
    std::future<LocalCompletion> cancelFuture = cancelPromise->get_future();
    const OcrRequestStart cancelStart = controller.Start(
        OcrRequestContext{imagePath.wstring(), imagePath.wstring(), 5u, false}, configuration,
        [cancelPromise](std::uint64_t id, OcrRequestContext callbackContext, OcrResult result) {
            cancelPromise->set_value(LocalCompletion{
                id, std::move(callbackContext), std::move(result)});
        }, &cancelledRequestId);
    if (cancelStart == OcrRequestStart::Started) {
        // Signal cancellation before diagnostic I/O can give a tiny image time
        // to finish, while still using the production WinRT recognizer.
        controller.Cancel();
    }
    std::wcout << L"[windows-local] cancel start=" << OcrRequestStartName(cancelStart)
        << L" request=" << cancelledRequestId << L"\n";
    ok &= CheckWindowsLocal(
        cancelStart == OcrRequestStart::Started,
        L"production local OCR cancellation request starts");
    if (cancelStart == OcrRequestStart::Started) {
        const bool cancelCompleted = WaitForLocalCompletion(
            cancelFuture, L"cancel", cancelled, kWait);
        ok &= CheckWindowsLocal(cancelCompleted, L"production local OCR cancellation completes");
        if (cancelCompleted) {
            const bool localUnavailable =
                cancelled.result.errorKind == OcrErrorKind::LocalLanguageUnavailable;
            environmentUnavailable |= localUnavailable;
            if (!localUnavailable) {
                ok &= CheckWindowsLocal(
                    !cancelled.result.success && cancelled.result.errorKind == OcrErrorKind::Cancelled,
                    L"production local OCR cancellation returns explicit cancellation");
            }
        }
    }

    if (environmentUnavailable) {
        std::wcerr << L"[windows-local] SKIP: Windows OCR language component is unavailable; "
            L"no local recognition result was counted as success\n";
        return 77;
    }
    std::wcout << L"[windows-local] " << (ok ? L"PASS" : L"FAIL") << L"\n";
    return ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    bool ok = true;
    using namespace fasticc::ocr;
    if (argc > 1 && std::string(argv[1]) == "--windows-local") {
        if (argc != 3) {
            std::wcerr << L"usage: QiewerOcrTests --windows-local <project-image>\n";
            return 2;
        }
        return RunWindowsLocalMode(std::filesystem::absolute(argv[2]).make_preferred());
    }
    OcrTestTempDirectory tempDirectory;
    std::error_code tempDirectoryError;
    if (!tempDirectory.Create(tempDirectoryError)) {
        std::cerr << "[FAIL] Cannot create test-owned directory under configured TEMP: "
                  << tempDirectoryError.message() << '\n';
        return 1;
    }
    // Prove that another allocation cannot claim the first live directory.
    {
        OcrTestTempDirectory peer;
        std::error_code peerError;
        if (!Check(peer.Create(peerError) && peer.path != tempDirectory.path,
                   "concurrent OCR fixtures have distinct directories")) return 1;
    }
    ok &= Check(NormalizeWindowsOcrSpacing(L"文 字 识 别") == L"文字识别",
        "Windows OCR compacts single separators between Han characters");
    ok &= Check(NormalizeWindowsOcrSpacing(L"中 文 ， 标 点 。 （ 测 试 ）") ==
            L"中文，标点。（测试）",
        "Windows OCR compacts Chinese punctuation boundaries");
    ok &= Check(NormalizeWindowsOcrSpacing(L"Windows OCR 识 别 BaseColor 文 本 100%") ==
            L"Windows OCR 识别 BaseColor 文本 100%",
        "Windows OCR preserves English words, numbers and mixed-script boundaries");
    ok &= Check(NormalizeWindowsOcrSpacing(L"Hello, world! 123 456 3.14 x = y “ quoted text ”") ==
            L"Hello, world! 123 456 3.14 x = y “ quoted text ”",
        "Windows OCR preserves Latin punctuation, numeric spacing and expressions");
    const std::wstring layoutText = L"  中  文\t表\u3000格\u00A0列\r\n另 一 行\n\n";
    const auto normalizedLayout = NormalizeWindowsOcrSpacing(layoutText);
    ok &= Check(normalizedLayout == L"  中  文\t表\u3000格\u00A0列\r\n另一行\n\n",
        "Windows OCR preserves columns, indentation, tabs and line breaks");
    ok &= Check(NormalizeWindowsOcrSpacing(normalizedLayout) == normalizedLayout &&
            NormalizeWindowsOcrSpacing(L"").empty() &&
            NormalizeWindowsOcrSpacing(L" ") == L" " &&
            NormalizeWindowsOcrSpacing(L"中 文 ") == L"中文 ",
        "Windows OCR spacing is idempotent and safe at string boundaries");
    ok &= Check(NormalizeOcrLineBreaks(L"Alpha\nBeta\r\nGamma\rDelta") ==
            L"Alpha\r\nBeta\r\nGamma\r\nDelta",
        "mixed OCR line breaks preserve four Win32 EDIT lines");
    ok &= Check(NormalizeOcrLineBreaks(NormalizeOcrLineBreaks(L"Alpha\n\nBeta\n")) ==
            L"Alpha\r\n\r\nBeta\r\n",
        "cached and composed OCR text retains blank/trailing lines without doubling CR");

    fasticc::AppSettings emptySettings;
    const OcrConfiguration defaultConfiguration = LoadOcrConfiguration(emptySettings);
    ok &= Check(defaultConfiguration.engine == OcrEngine::WindowsLocal,
        "default settings use Windows local OCR");
    ok &= Check(CheckOcrConfiguration(defaultConfiguration) == OcrConfigState::Ready,
        "Windows local OCR does not require Tencent credentials");
    emptySettings.ocrEngine = 1;
    const OcrConfiguration emptyTencentConfiguration = LoadOcrConfiguration(emptySettings);
    ok &= Check(CheckOcrConfiguration(emptyTencentConfiguration) == OcrConfigState::MissingBoth,
        "Tencent Cloud settings report both OCR credentials missing");
    emptySettings.ocrSecretId = L"AKID-example";
    ok &= Check(CheckOcrConfiguration(LoadOcrConfiguration(emptySettings)) ==
            OcrConfigState::MissingSecretKey,
        "settings reports missing OCR secret key");
    emptySettings.ocrSecretKey = L"secret-example";
    ok &= Check(CheckOcrConfiguration(LoadOcrConfiguration(emptySettings)) == OcrConfigState::Ready,
        "settings reports complete OCR credentials");

    const OcrConfiguration localConfiguration{OcrEngine::WindowsLocal, {}};
    const auto projectImage = FindProjectImage();
    ok &= Check(!projectImage.empty(),
        "local OCR regression uses a project image fixture");
    const std::wstring projectImagePath = projectImage.wstring();
    const OcrRequestContext localContext{projectImagePath, L"source.jpg", 1u, false};
    {
        // Exercise the public controller path with a project-local image and a
        // finite recognizer.  This is injection evidence, not Windows OCR
        // engine evidence.
        auto completionPromise = std::make_shared<std::promise<LocalCompletion>>();
        auto completionFuture = completionPromise->get_future();
        OcrController::TestingHooks hooks;
        hooks.localRecognize = FiniteLocalResult;
        OcrController controller(std::move(hooks));
        const OcrRequestStart start = controller.Start(
            localContext, localConfiguration,
            [completionPromise](std::uint64_t requestId, OcrRequestContext context,
                OcrResult result) {
                completionPromise->set_value(LocalCompletion{
                    requestId, std::move(context), std::move(result)});
            });
        ok &= Check(start == OcrRequestStart::Started,
            "public local OCR success request starts");
        const bool completed = completionFuture.wait_for(std::chrono::seconds(2)) ==
            std::future_status::ready;
        ok &= Check(completed, "public local OCR success request completes");
        if (completed) {
            const LocalCompletion completion = completionFuture.get();
            ok &= Check(completion.requestId != 0u &&
                    completion.context.imagePath == projectImagePath &&
                    completion.result.success &&
                    completion.result.errorKind == OcrErrorKind::None &&
                    completion.result.text == L"finite local worker",
                "public local OCR success publishes result and request context");
        }
    }
    {
        // Cancellation uses the controller's public Cancel() and waits for the
        // injected worker's terminal callback; no WinRT or network call runs.
        auto completionPromise = std::make_shared<std::promise<LocalCompletion>>();
        auto completionFuture = completionPromise->get_future();
        std::atomic<bool> recognizerEntered{false};
        OcrController::TestingHooks hooks;
        hooks.localRecognize = [&recognizerEntered](
            const std::wstring& imagePath, const std::atomic<bool>& cancelled) {
            recognizerEntered.store(true, std::memory_order_release);
            return CancelAwareLocalResult(imagePath, cancelled);
        };
        OcrController controller(std::move(hooks));
        const OcrRequestStart start = controller.Start(
            OcrRequestContext{projectImagePath, L"source.jpg", 2u, false},
            localConfiguration,
            [completionPromise](std::uint64_t requestId, OcrRequestContext context,
                OcrResult result) {
                completionPromise->set_value(LocalCompletion{
                    requestId, std::move(context), std::move(result)});
            });
        ok &= Check(start == OcrRequestStart::Started,
            "public local OCR cancellation request starts");
        for (int attempt = 0; attempt < 200 &&
                !recognizerEntered.load(std::memory_order_acquire); ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ok &= Check(recognizerEntered.load(std::memory_order_acquire),
            "public local OCR cancellation reaches the worker");
        controller.Cancel();
        const bool completed = completionFuture.wait_for(std::chrono::seconds(2)) ==
            std::future_status::ready;
        ok &= Check(completed, "public local OCR cancellation completes");
        if (completed) {
            const LocalCompletion completion = completionFuture.get();
            ok &= Check(completion.context.imagePath == projectImagePath &&
                    !completion.result.success &&
                    completion.result.errorKind == OcrErrorKind::Cancelled,
                "public local OCR cancellation publishes terminal cancellation");
        }
    }
    {
        // Empty image input is rejected before worker registration and can be
        // followed by a valid request on the same controller.
        std::atomic<bool> recognizerCalled{false};
        OcrController::TestingHooks hooks;
        hooks.localRecognize = [&recognizerCalled](
            const std::wstring& imagePath, const std::atomic<bool>& cancelled) {
            recognizerCalled.store(true, std::memory_order_release);
            return FiniteLocalResult(imagePath, cancelled);
        };
        OcrController controller(std::move(hooks));
        std::atomic<bool> callbackCalled{false};
        const OcrRequestStart invalid = controller.Start(
            OcrRequestContext{L"", L"source.jpg", 3u, false},
            localConfiguration,
            [&callbackCalled](std::uint64_t, OcrRequestContext, OcrResult) {
                callbackCalled.store(true, std::memory_order_release);
            });
        ok &= Check(invalid == OcrRequestStart::InvalidImage &&
                !recognizerCalled.load(std::memory_order_acquire) &&
                !callbackCalled.load(std::memory_order_acquire),
            "public local OCR rejects an empty image before worker launch");
    }
    {
        OcrController::TestingHooks hooks;
        hooks.localRecognize = FiniteLocalResult;
        hooks.beforeLocalWorkerRegistration = [] {
            throw std::runtime_error("injected registration allocation failure");
        };
        OcrController controller(std::move(hooks));
        std::uint64_t requestId = 0u;
        const OcrRequestStart start = controller.Start(localContext, localConfiguration, {}, &requestId);
        ok &= Check(start == OcrRequestStart::Failed && requestId == 0u,
            "local worker registration failure returns Failed without a joinable stack thread");
    }
    {
        OcrController::TestingHooks hooks;
        hooks.localRecognize = FiniteLocalResult;
        hooks.beforeLocalWorkerLaunch = [] {
            throw std::runtime_error("injected worker launch failure");
        };
        OcrController controller(std::move(hooks));
        const OcrRequestStart start = controller.Start(localContext, localConfiguration, {});
        ok &= Check(start == OcrRequestStart::Failed,
            "local worker launch failure rolls back the registered slot");
    }
    {
        OcrController::TestingHooks hooks;
        hooks.localRecognize = CancelAwareLocalResult;
        hooks.afterLocalWorkerLaunch = [] {
            throw std::runtime_error("injected post-launch registration failure");
        };
        OcrController controller(std::move(hooks));
        const OcrRequestStart start = controller.Start(localContext, localConfiguration, {});
        ok &= Check(start == OcrRequestStart::Failed,
            "post-launch registration failure cancels and joins the finite worker");
    }
    {
        OcrController::TestingHooks hooks;
        hooks.localRecognize = FiniteLocalResult;
        OcrController controller(std::move(hooks));
        std::atomic<bool> callbackEntered{false};
        const std::filesystem::path callbackCleanupPath =
            tempDirectory.path / L"local_worker.tmp";
        {
            std::ofstream output(callbackCleanupPath, std::ios::binary | std::ios::trunc);
            output << "temporary OCR input";
            output.close();
            if (!Check(output.good(), "local worker fixture created")) return 1;
        }
        const OcrRequestStart first = controller.Start(
            OcrRequestContext{callbackCleanupPath.wstring(), L"source.jpg", 1u, true},
            localConfiguration,
            [&callbackEntered](std::uint64_t, OcrRequestContext, OcrResult) {
                callbackEntered.store(true, std::memory_order_release);
                throw std::runtime_error("injected completion failure");
            });
        ok &= Check(first == OcrRequestStart::Started,
            "finite local adapter starts before completion failure injection");
        for (int attempt = 0; attempt < 200 &&
                !callbackEntered.load(std::memory_order_acquire); ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ok &= Check(callbackEntered.load(std::memory_order_acquire),
            "completion failure injection reaches the worker callback");
        for (int attempt = 0; attempt < 200 &&
                std::filesystem::exists(callbackCleanupPath); ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ok &= Check(!std::filesystem::exists(callbackCleanupPath),
            "completion exception still retires the temporary OCR image");
        std::error_code callbackCleanupError;
        std::filesystem::remove(callbackCleanupPath, callbackCleanupError);
        const OcrRequestStart retry = controller.Start(localContext, localConfiguration, {});
        ok &= Check(retry == OcrRequestStart::Started,
            "completion exception does not leave the controller Busy or terminate the process");
        controller.Cancel();
    }
    {
        OcrController::TestingHooks hooks;
        hooks.localRecognize = CancelAwareLocalResult;
        OcrController controller(std::move(hooks));
        const OcrRequestStart first = controller.Start(
            OcrRequestContext{L"cancel-first.jpg", L"source.jpg", 2u, false},
            localConfiguration, {});
        ok &= Check(first == OcrRequestStart::Started, "cancel/new-request first local worker starts");
        controller.Cancel();
        const OcrRequestStart second = controller.Start(
            OcrRequestContext{L"cancel-second.jpg", L"source.jpg", 3u, false},
            localConfiguration, {});
        ok &= Check(second == OcrRequestStart::Started,
            "a new local request starts after cancellation while the old worker unwinds");
        const OcrRequestStart overlap = controller.Start(localContext, localConfiguration, {});
        ok &= Check(overlap == OcrRequestStart::Busy,
            "a stale local callback cannot clear Busy for the replacement epoch");
        controller.Cancel();
    }

    TencentOcrCredentials credentials{L"AKIDEXAMPLE", L"SECRETEXAMPLE"};
    std::string authorization;
    ok &= Check(BuildTencentOcrAuthorization(
        credentials, "ocr.tencentcloudapi.com", "GeneralBasicOCR", "2018-11-19", "ocr",
        1535959980, R"({"ImageBase64":"AQI="})", authorization), "TC3 authorization builds");
    ok &= Check(authorization.find("TC3-HMAC-SHA256 Credential=AKIDEXAMPLE/") == 0,
        "TC3 authorization has credential");
    ok &= Check(authorization.find("SignedHeaders=content-type;host") != std::string::npos,
        "TC3 authorization has signed headers");

    ok &= Check(TencentOcrClient::isSupportedImagePath(L"sample.JPG"), "JPG is supported");
    ok &= Check(TencentOcrClient::isSupportedImagePath(L"sample.pdf"), "PDF is supported");
    ok &= Check(!TencentOcrClient::isSupportedImagePath(L"sample.psd"), "PSD is rejected");

    const auto successResponse = ParseTencentOcrResponseForTesting(200u,
        R"({"Response":{"TextDetections":[{"DetectedText":"第一行"},{"DetectedText":"second"}]},"RequestId":"req-1"})");
    ok &= Check(successResponse.success && successResponse.lines.size() == 2u &&
        successResponse.text == L"第一行\r\nsecond", "valid OCR JSON succeeds");
    const auto emptyTextResponse = ParseTencentOcrResponseForTesting(200u,
        R"({"Response":{"TextDetections":[]},"RequestId":"req-empty"})");
    ok &= Check(emptyTextResponse.success && emptyTextResponse.text.empty(),
        "valid OCR response with no detections is an empty result");
    const auto errorResponse = ParseTencentOcrResponseForTesting(200u,
        R"({"Response":{"Error":{"Code":"AuthFailure","Message":"bad key"}}})");
    ok &= Check(!errorResponse.success && errorResponse.errorKind == OcrErrorKind::Signature,
        "Response.Error is a failure");
    const auto truncatedResponse = ParseTencentOcrResponseForTesting(200u,
        R"({"Response":{"TextDetections":[{"DetectedText":"x"}]}")");
    ok &= Check(!truncatedResponse.success && truncatedResponse.errorKind == OcrErrorKind::InvalidResponse,
        "truncated JSON fails");
    const auto htmlResponse = ParseTencentOcrResponseForTesting(200u, "<html>ok</html>");
    ok &= Check(!htmlResponse.success && htmlResponse.errorKind == OcrErrorKind::InvalidResponse,
        "HTML 200 response fails");
    const auto emptyResponse = ParseTencentOcrResponseForTesting(200u, "");
    ok &= Check(!emptyResponse.success && emptyResponse.errorKind == OcrErrorKind::InvalidResponse,
        "empty response fails");
    const auto nullResponse = ParseTencentOcrResponseForTesting(200u,
        R"({"Response":null})");
    ok &= Check(!nullResponse.success && nullResponse.errorKind == OcrErrorKind::InvalidResponse,
        "Response null fails");
    const auto missingCode = ParseTencentOcrResponseForTesting(200u,
        R"({"Response":{"Error":{"Message":"bad key"}}})");
    ok &= Check(!missingCode.success && missingCode.errorKind == OcrErrorKind::InvalidResponse,
        "missing error code fails");

    const std::filesystem::path temp = tempDirectory.path / L"input.jpg";
    {
        std::ofstream output(temp, std::ios::binary | std::ios::trunc);
        output << "test";
        output.close();
        if (!Check(output.good(), "OCR input fixture created")) return 1;
    }

    TencentOcrClient client;
    if (argc > 1 && (std::string(argv[1]) == "--live-errors" ||
        std::string(argv[1]) == "--live-timeout")) {
        client.setCredentials({L"AKID-invalid-for-test", L"SECRET-invalid-for-test"});
        client.setTimeout(std::string(argv[1]) == "--live-timeout" ? 1000u : 3000u);
        const OcrResult live = WaitForResult(client, temp.wstring());
        std::wcout << L"live error kind=" << static_cast<unsigned int>(live.errorKind)
            << L" code=" << live.errorCode << L" message=" << live.errorMessage << L"\n";
        client.cancelAllAndJoin();
        std::error_code liveError;
        std::filesystem::remove(temp, liveError);
        return 0;
    }
    OcrResult unsupported = WaitForResult(client, L"qiewer_test.raw");
    ok &= Check(unsupported.errorKind == OcrErrorKind::UnsupportedFormat,
        "unsupported format has explicit error");
    OcrResult missingCredentials = WaitForResult(client, temp.wstring());
    ok &= Check(missingCredentials.errorKind == OcrErrorKind::CredentialsMissing,
        "missing credentials do not start network I/O");

    const std::filesystem::path large = tempDirectory.path / L"large.jpg";
    {
        std::ofstream output(large, std::ios::binary | std::ios::trunc);
        output.seekp(static_cast<std::streamoff>((10u * 1024u * 1024u / 4u) * 3u));
        output.put('\0');
        output.close();
        if (!Check(output.good(), "oversized OCR fixture created")) return 1;
    }
    client.setCredentials(credentials);
    OcrResult tooLarge = WaitForResult(client, large.wstring());
    ok &= Check(tooLarge.errorKind == OcrErrorKind::ImageTooLarge,
        "oversized image has explicit error");
    // Reuse the test-owned oversized fixture; an empty file must fail before
    // any request is sent, and must not be reported as an upload-size error.
    {
        std::ofstream output(large, std::ios::binary | std::ios::trunc);
        output.close();
        const bool emptied = output.good();
        ok &= Check(emptied, "empty OCR fixture created");
        if (emptied) {
            const OcrResult emptyImage = WaitForResult(client, large.wstring());
            ok &= Check(!emptyImage.success && emptyImage.errorKind == OcrErrorKind::UnsupportedFormat &&
                emptyImage.errorCode == L"EmptyImage", "zero-byte image is not oversized");
        }
    }
    client.setCredentials({});
    std::error_code largeError;
    std::filesystem::remove(large, largeError);

    client.setCredentials(credentials);
    client.setTimeout(1000);
    auto cancelledPromise = std::make_shared<std::promise<OcrResult>>();
    std::future<OcrResult> cancelledFuture = cancelledPromise->get_future();
    const std::uint64_t requestId = client.recognizeGeneral(
        temp.wstring(), [cancelledPromise](std::uint64_t, OcrResult result) {
            cancelledPromise->set_value(std::move(result));
        });
    client.cancel(requestId);
    ok &= Check(cancelledFuture.wait_for(std::chrono::seconds(5)) == std::future_status::ready,
        "cancelled request completes");
    if (cancelledFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        ok &= Check(cancelledFuture.get().errorKind == OcrErrorKind::Cancelled,
            "cancelled request returns explicit cancellation");
    }

    client.cancelAllAndJoin();
    std::error_code error;
    std::filesystem::remove(temp, error);
    if (ok) std::cout << "[OK] OCR native client tests passed\n";
    return ok ? 0 : 1;
}
