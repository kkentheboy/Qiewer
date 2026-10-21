#pragma once

#include "tencent_ocr_auth.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace fasticc::ocr {

enum class OcrErrorKind : std::uint8_t {
    None,
    CredentialsMissing,
    UnsupportedFormat,
    ImageTooLarge,
    Network,
    Timeout,
    Http,
    Signature,
    QuotaExceeded,
    Api,
    Cancelled,
    InvalidResponse,
    LocalLanguageUnavailable,
    Internal
};

struct OcrResult {
    bool success = false;
    std::wstring text;
    std::vector<std::wstring> lines;
    OcrErrorKind errorKind = OcrErrorKind::Internal;
    std::wstring errorCode;
    std::wstring errorMessage;
    std::wstring requestId;
};

// Win32 multiline EDIT controls consume CRLF as the line boundary. Keep the
// OCR result contract normalized at the result boundary so local, cloud,
// cached and composed document results share the same text semantics.
std::wstring NormalizeOcrLineBreaks(const std::wstring& text);

// Kept small and side-effect free so native tests can validate server-response
// handling without making network requests.
OcrResult ParseTencentOcrResponseForTesting(
    std::uint32_t httpStatus,
    std::string_view body);

class TencentOcrClient {
public:
    using Completion = std::function<void(std::uint64_t requestId, OcrResult result)>;

    TencentOcrClient();
    ~TencentOcrClient();

    TencentOcrClient(const TencentOcrClient&) = delete;
    TencentOcrClient& operator=(const TencentOcrClient&) = delete;

    void setCredentials(TencentOcrCredentials credentials);
    void setTimeout(std::uint32_t timeoutMs);

    std::uint64_t recognizeGeneral(const std::wstring& imagePath, Completion completion);
    void cancel(std::uint64_t requestId);
    void cancelAll();
    void cancelAllAndJoin();

    static bool isSupportedImagePath(const std::wstring& imagePath) noexcept;

    // Private implementation state is exposed only as an incomplete type so
    // the WinHTTP worker can remain ABI-independent from the UI.
    struct RequestState;

private:
    struct PendingRequest {
        std::shared_ptr<RequestState> state;
        std::thread worker;
    };

    void reapFinished();
    static OcrResult recognizeGeneralSync(
        const std::wstring& imagePath,
        const TencentOcrCredentials& credentials,
        std::uint32_t timeoutMs,
        const std::shared_ptr<RequestState>& state);

    mutable std::mutex mutex_;
    TencentOcrCredentials credentials_;
    std::vector<PendingRequest> pending_;
    std::uint64_t nextRequestId_ = 1;
    // A single request gets an eight-second response budget.  The worker makes
    // one fresh signed request after a timeout or transient WinHTTP transport
    // failure so a cold connection does not require a second user action.
    std::uint32_t timeoutMs_ = 8000;
};

}  // namespace fasticc::ocr
