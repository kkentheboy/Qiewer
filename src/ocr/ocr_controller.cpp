#include "ocr_controller.h"

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <mutex>
#include <sstream>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>

namespace fasticc::ocr {
namespace {

bool IsBlank(const std::wstring& value) noexcept {
    return value.empty() || std::all_of(value.begin(), value.end(), [](wchar_t character) {
        return std::iswspace(character) != 0;
    });
}


winrt::Windows::Media::Ocr::OcrEngine CachedWindowsOcrEngine() {
    // Every local OCR worker joins COM's MTA.  Keeping one engine in the MTA
    // avoids paying language/profile discovery on every request while preserving
    // the OcrController as the single lifecycle authority.
    static std::mutex mutex;
    static winrt::Windows::Media::Ocr::OcrEngine engine{nullptr};
    std::lock_guard<std::mutex> lock(mutex);
    if (!engine) engine = winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromUserProfileLanguages();
    return engine;
}

OcrResult RecognizeWindowsLocalSync(const std::wstring& imagePath, const std::atomic<bool>& cancelled) {
    OcrResult result;
    if (cancelled.load(std::memory_order_acquire)) { result.errorKind = OcrErrorKind::Cancelled; return result; }
    bool apartmentInitialized = false;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        apartmentInitialized = true;
        const auto engine = CachedWindowsOcrEngine();
        if (!engine) {
            result.errorKind = OcrErrorKind::LocalLanguageUnavailable;
            result.errorMessage = L"Windows OCR 没有可用的识别语言，请在 Windows 语言设置中安装 OCR 语言组件。";
            winrt::uninit_apartment();
            return result;
        }
        const auto file = winrt::Windows::Storage::StorageFile::GetFileFromPathAsync(imagePath).get();
        if (cancelled.load(std::memory_order_acquire)) { result.errorKind = OcrErrorKind::Cancelled; winrt::uninit_apartment(); return result; }
        const auto stream = file.OpenAsync(winrt::Windows::Storage::FileAccessMode::Read).get();
        const auto decoder = winrt::Windows::Graphics::Imaging::BitmapDecoder::CreateAsync(stream).get();
        const auto bitmap = decoder.GetSoftwareBitmapAsync(
            winrt::Windows::Graphics::Imaging::BitmapPixelFormat::Bgra8,
            winrt::Windows::Graphics::Imaging::BitmapAlphaMode::Ignore).get();
        if (cancelled.load(std::memory_order_acquire)) { result.errorKind = OcrErrorKind::Cancelled; winrt::uninit_apartment(); return result; }

        auto recognition = engine.RecognizeAsync(bitmap);
        while (recognition.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
            if (cancelled.load(std::memory_order_acquire)) {
                recognition.Cancel();
                result.errorKind = OcrErrorKind::Cancelled;
                winrt::uninit_apartment();
                return result;
            }
            Sleep(8u);
        }
        const auto recognized = recognition.GetResults();
        std::wstringstream joined;
        for (const auto& line : recognized.Lines()) {
            const std::wstring text = line.Text().c_str();
            if (text.empty()) continue;
            if (!result.lines.empty()) joined << L'\n';
            result.lines.push_back(text);
            joined << text;
        }
        result.text = joined.str();
        result.success = true;
        result.errorKind = OcrErrorKind::None;
        winrt::uninit_apartment();
        return result;
    } catch (const winrt::hresult_canceled&) {
        result.errorKind = OcrErrorKind::Cancelled;
    } catch (const winrt::hresult_error& error) {
        result.errorKind = OcrErrorKind::Internal;
        result.errorCode = std::to_wstring(static_cast<unsigned long>(error.code().value));
        result.errorMessage = error.message().c_str();
    } catch (...) {
        result.errorKind = OcrErrorKind::Internal;
        result.errorMessage = L"Windows 本地 OCR 初始化或识别失败。";
    }
    if (apartmentInitialized) winrt::uninit_apartment();
    return result;
}

}  // namespace

OcrConfiguration LoadOcrConfiguration(const AppSettings& settings) {
    OcrConfiguration configuration;
    configuration.engine = settings.ocrEngine == 1 ? OcrEngine::TencentCloud : OcrEngine::WindowsLocal;
    configuration.credentials.secretId = settings.ocrSecretId;
    configuration.credentials.secretKey = settings.ocrSecretKey;
    return configuration;
}

OcrConfigState CheckOcrConfiguration(const OcrConfiguration& configuration) noexcept {
    if (configuration.engine == OcrEngine::WindowsLocal) return OcrConfigState::Ready;
    const bool missingSecretId = IsBlank(configuration.credentials.secretId);
    const bool missingSecretKey = IsBlank(configuration.credentials.secretKey);
    if (missingSecretId && missingSecretKey) return OcrConfigState::MissingBoth;
    if (missingSecretId) return OcrConfigState::MissingSecretId;
    if (missingSecretKey) return OcrConfigState::MissingSecretKey;
    return OcrConfigState::Ready;
}

OcrController::OcrController() = default;

void OcrController::ReapLocalWorkers() {
    for (auto it = localWorkers_.begin(); it != localWorkers_.end();) {
        if (!it->done || !it->done->load(std::memory_order_acquire)) {
            ++it;
            continue;
        }
        if (it->thread.joinable()) it->thread.join();
        it = localWorkers_.erase(it);
    }
}

OcrController::~OcrController() {
    // Join all OCR workers while every controller member is still alive.
    // Cancel each request independently: a newer local request must never clear
    // the cancellation flag of an older worker that is still unwinding WinRT.
    requestEpoch_.fetch_add(1u, std::memory_order_acq_rel);
    if (currentLocalCancel_) currentLocalCancel_->store(true, std::memory_order_release);
    for (auto& worker : localWorkers_) {
        if (worker.cancel) worker.cancel->store(true, std::memory_order_release);
    }
    client_.cancelAllAndJoin();
    for (auto& worker : localWorkers_) {
        if (worker.thread.joinable()) worker.thread.join();
    }
    localWorkers_.clear();
    currentLocalCancel_.reset();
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
    const std::uint64_t epoch = requestEpoch_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    if (configuration.engine == OcrEngine::WindowsLocal) {
        ReapLocalWorkers();
        auto cancel = std::make_shared<std::atomic<bool>>(false);
        auto done = std::make_shared<std::atomic<bool>>(false);
        currentLocalCancel_ = cancel;
        state_.store(OcrState::Requesting, std::memory_order_release);
        const std::uint64_t id = epoch;
        if (requestId) *requestId = id;
        try {
            LocalWorkerRecord worker{};
            worker.cancel = cancel;
            worker.done = done;
            worker.thread = std::thread([this, id, epoch, cancel, done,
                context = std::move(context), completion = std::move(completion)]() mutable {
                OcrResult result = RecognizeWindowsLocalSync(context.imagePath, *cancel);
                if (requestEpoch_.load(std::memory_order_acquire) == epoch) {
                    state_.store(OcrState::ShowingResult, std::memory_order_release);
                    running_.store(false, std::memory_order_release);
                    state_.store(OcrState::Idle, std::memory_order_release);
                }
                if (completion) completion(id, std::move(context), std::move(result));
                done->store(true, std::memory_order_release);
            });
            localWorkers_.push_back(std::move(worker));
            return OcrRequestStart::Started;
        } catch (...) {
            cancel->store(true, std::memory_order_release);
            currentLocalCancel_.reset();
            running_.store(false, std::memory_order_release);
            state_.store(OcrState::Idle, std::memory_order_release);
            return OcrRequestStart::Failed;
        }
    }
    if (!TencentOcrClient::isSupportedImagePath(context.imagePath)) {
        running_.store(false, std::memory_order_release);
        state_.store(OcrState::Idle, std::memory_order_release);
        return OcrRequestStart::UnsupportedImage;
    }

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
    if (currentLocalCancel_) currentLocalCancel_->store(true, std::memory_order_release);
    currentLocalCancel_.reset();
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
