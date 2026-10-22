#pragma once

#include "ocr/tencent_ocr_client.h"
#include "settings.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace fasticc::ocr {

enum class OcrEngine : std::uint8_t {
    WindowsLocal = 0,
    TencentCloud = 1
};

struct OcrConfiguration {
    OcrEngine engine = OcrEngine::WindowsLocal;
    TencentOcrCredentials credentials;
};

enum class OcrConfigState : std::uint8_t {
    Ready,
    MissingSecretId,
    MissingSecretKey,
    MissingBoth,
    Invalid
};

OcrConfiguration LoadOcrConfiguration(const AppSettings& settings);
OcrConfigState CheckOcrConfiguration(const OcrConfiguration& configuration) noexcept;

// Remove single ASCII separators inside Chinese text returned by Windows OCR.
// Keep Latin/numeric spacing, mixed-script boundaries and layout whitespace.
std::wstring NormalizeWindowsOcrSpacing(const std::wstring& text);

enum class OcrState : std::uint8_t {
    Idle,
    CheckingConfiguration,
    PreparingImage,
    Requesting,
    ShowingResult,
    Failed
};

struct OcrRequestContext {
    std::wstring imagePath;
    std::wstring sourcePath;
    std::uint64_t imageGeneration = 0u;
    bool deleteImageAfterRequest = false;
};

enum class OcrRequestStart : std::uint8_t {
    Started,
    Busy,
    InvalidImage,
    UnsupportedImage,
    NotConfigured,
    Failed
};

class OcrController final {
public:
    using Completion = std::function<void(
        std::uint64_t requestId,
        OcrRequestContext context,
        OcrResult result)>;

    // The production controller leaves these hooks empty and uses the Windows
    // OCR adapter.  Tests can provide a finite recognizer and failure hooks so
    // registration/launch/terminal paths are exercised without WinRT or
    // network work.  The hooks do not own controller state or worker threads.
    struct TestingHooks {
        std::function<OcrResult(
            const std::wstring& imagePath,
            const std::atomic<bool>& cancelled)> localRecognize;
        std::function<void()> beforeLocalWorkerRegistration;
        std::function<void()> beforeLocalWorkerLaunch;
        std::function<void()> afterLocalWorkerLaunch;
    };

    explicit OcrController(TestingHooks hooks = {});
    ~OcrController();

    OcrController(const OcrController&) = delete;
    OcrController& operator=(const OcrController&) = delete;

    OcrRequestStart Start(
        OcrRequestContext context,
        const OcrConfiguration& configuration,
        Completion completion,
        std::uint64_t* requestId = nullptr);
    void Cancel();
    void InvalidateConfiguration();


private:
    struct LocalWorkerRecord {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> cancel;
        std::shared_ptr<std::atomic<bool>> done;
    };

    void ReapLocalWorkers();

    TencentOcrClient client_;
    std::vector<LocalWorkerRecord> localWorkers_;
    std::shared_ptr<std::atomic<bool>> currentLocalCancel_;
    std::function<OcrResult(
        const std::wstring& imagePath,
        const std::atomic<bool>& cancelled)> localRecognize_;
    std::function<void()> beforeLocalWorkerRegistration_;
    std::function<void()> beforeLocalWorkerLaunch_;
    std::function<void()> afterLocalWorkerLaunch_;
    std::atomic<bool> running_{false};
    std::atomic<OcrState> state_{OcrState::Idle};
    std::atomic<std::uint64_t> requestEpoch_{0u};
};

}  // namespace fasticc::ocr
