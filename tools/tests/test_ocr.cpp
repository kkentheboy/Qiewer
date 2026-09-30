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

namespace {

    using fasticc::ocr::OcrErrorKind;
    using fasticc::ocr::OcrConfigState;
    using fasticc::ocr::OcrResult;
using fasticc::ocr::TencentOcrClient;

bool Check(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "[FAIL] " << message << '\n';
    return false;
}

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

}  // namespace

int main(int argc, char** argv) {
    bool ok = true;
    using namespace fasticc::ocr;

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

    const std::filesystem::path temp =
        std::filesystem::temp_directory_path() / L"qiewer_ocr_test.jpg";
    {
        std::ofstream output(temp, std::ios::binary | std::ios::trunc);
        output << "test";
    }

    TencentOcrClient client;
    if (argc > 1 && (std::string(argv[1]) == "--live-errors" ||
        std::string(argv[1]) == "--live-timeout")) {
        client.setCredentials({L"AKID-invalid-for-test", L"SECRET-invalid-for-test"});
        client.setTimeout(std::string(argv[1]) == "--live-timeout" ? 1000u : 3000u);
        const OcrResult live = WaitForResult(client, temp.wstring());
        std::wcout << L"live error kind=" << static_cast<unsigned int>(live.errorKind)
            << L" code=" << live.errorCode << L" message=" << live.errorMessage << L"\n";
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

    const std::filesystem::path large =
        std::filesystem::temp_directory_path() / L"qiewer_ocr_test_large.jpg";
    {
        std::ofstream output(large, std::ios::binary | std::ios::trunc);
        output.seekp(static_cast<std::streamoff>((10u * 1024u * 1024u / 4u) * 3u));
        output.put('\0');
    }
    client.setCredentials(credentials);
    OcrResult tooLarge = WaitForResult(client, large.wstring());
    ok &= Check(tooLarge.errorKind == OcrErrorKind::ImageTooLarge,
        "oversized image has explicit error");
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

    client.cancelAll();
    std::error_code error;
    std::filesystem::remove(temp, error);
    if (ok) std::cout << "[OK] OCR native client tests passed\n";
    return ok ? 0 : 1;
}
