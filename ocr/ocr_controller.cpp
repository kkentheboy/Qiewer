#include "ocr_controller.h"

#include <algorithm>
#include <cwctype>
#include <filesystem>

namespace fasticc::ocr {
namespace {

bool IsBlank(const std::wstring& value) noexcept {
    return value.empty() || std::all_of(value.begin(), value.end(), [](wchar_t character) {
        return std::iswspace(character) != 0;
    });
}

}  // namespace

OcrConfiguration LoadOcrConfiguration(const AppSettings& settings) {
    OcrConfiguration configuration;
    configuration.credentials.secretId = settings.ocrSecretId;
    configuration.credentials.secretKey = settings.ocrSecretKey;
    return configuration;
}

OcrConfigState CheckOcrConfiguration(const OcrConfiguration& configuration) noexcept {
    const bool missingSecretId = IsBlank(configuration.credentials.secretId);
    const bool missingSecretKey = IsBlank(configuration.credentials.secretKey);
    if (missingSecretId && missingSecretKey) return OcrConfigState::MissingBoth;
    if (missingSecretId) return OcrConfigState::MissingSecretId;
    if (missingSecretKey) return OcrConfigState::MissingSecretKey;
    return OcrConfigState::Ready;
}

OcrController::OcrController() = default;

OcrController::~OcrController() {
    // Join all OCR workers while every controller member is still alive.
    // TencentOcrClient is declared before the atomics and would otherwise be
    // destroyed after them, allowing a late callback to touch dead state.
    requestEpoch_.fetch_add(1u, std::memory_order_acq_rel);
    client_.cancelAllAndJoin();
    running_.store(false, std::memory_order_release);
    state_.store(OcrState::Idle, std::memory_order_release);
}

OcrRequestStart OcrController::Start(
    OcrRequestContext context,
    const OcrConfiguration& configuration,
    Completion completion,
    std::uint64_t* requestId) {
    if (running_.exchange(true, std::memory_order_acq_rel)) {
        return OcrRequestStart::Busy;
    }
    state_.store(OcrState::CheckingConfiguration, std::memory_order_release);

    const OcrConfigState configurationState = CheckOcrConfiguration(configuration);
    if (configurationState != OcrConfigState::Ready) {
        running_.store(false, std::memory_order_release);
        state_.store(OcrState::Idle, std::memory_order_release);
        return OcrRequestStart::NotConfigured;
    }
    if (context.imagePath.empty()) {
        running_.store(false, std::memory_order_release);
        state_.store(OcrState::Idle, std::memory_order_release);
        return OcrRequestStart::InvalidImage;
    }
    if (!TencentOcrClient::isSupportedImagePath(context.imagePath)) {
        running_.store(false, std::memory_order_release);
        state_.store(OcrState::Idle, std::memory_order_release);
        return OcrRequestStart::UnsupportedImage;
    }

    const std::uint64_t epoch = requestEpoch_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    state_.store(OcrState::PreparingImage, std::memory_order_release);
    client_.setCredentials(configuration.credentials);
    // Keep the first-attempt budget short enough for the client-side fallback
    // retry to recover a transiently stalled OCR connection.
    client_.setTimeout(8000u);
    state_.store(OcrState::Requesting, std::memory_order_release);
    try {
        // Keep the client input independent from the context moved into the
        // completion lambda. Function-argument evaluation order must not be
        // allowed to move context before its imagePath is copied.
        const std::wstring imagePath = context.imagePath;
        const std::uint64_t id = client_.recognizeGeneral(
            imagePath,
            [this, epoch, context = std::move(context), completion = std::move(completion)](
                std::uint64_t id, OcrResult result) mutable {
                // A cancelled request may finish after a newer request has started.
                // It may still run the caller completion (for temp-file cleanup), but
                // it must never clear the newer request's Busy/State flags.
                if (requestEpoch_.load(std::memory_order_acquire) == epoch) {
                    state_.store(OcrState::ShowingResult, std::memory_order_release);
                    running_.store(false, std::memory_order_release);
                    state_.store(OcrState::Idle, std::memory_order_release);
                }
                if (completion) completion(id, std::move(context), std::move(result));
            });
        if (requestId) *requestId = id;
        return OcrRequestStart::Started;
    } catch (...) {
        running_.store(false, std::memory_order_release);
        state_.store(OcrState::Failed, std::memory_order_release);
        state_.store(OcrState::Idle, std::memory_order_release);
        return OcrRequestStart::Failed;
    }
}

void OcrController::Cancel() {
    // Invalidate callbacks before signalling the worker so an old cancellation
    // completion cannot reset the state of a request started immediately after it.
    requestEpoch_.fetch_add(1u, std::memory_order_acq_rel);
    client_.cancelAll();
    running_.store(false, std::memory_order_release);
    state_.store(OcrState::Idle, std::memory_order_release);
}

void OcrController::InvalidateConfiguration() {
    // The UI reloads settings for every request. Clear the client-side snapshot
    // after a successful settings save so an old credential cannot be reused by
    // a later request accidentally.
    client_.setCredentials({});
}

}  // namespace fasticc::ocr
