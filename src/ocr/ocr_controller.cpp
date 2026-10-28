#include "ocr_controller.h"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cwctype>
#include <filesystem>
#include <mutex>
#include <new>
#include <sstream>
#include <string_view>
#include <utility>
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

bool IsHan(wchar_t character) noexcept {
    return (character >= L'\u3400' && character <= L'\u4DBF') ||
        (character >= L'\u4E00' && character <= L'\u9FFF') ||
        (character >= L'\uF900' && character <= L'\uFAFF');
}

bool IsChineseOpeningPunctuation(wchar_t character) noexcept {
    return std::wstring_view(L"（《〈【〔〖「『“‘").find(character) != std::wstring_view::npos;
}

bool IsChineseClosingPunctuation(wchar_t character) noexcept {
    return std::wstring_view(L"，。！？；：、）》〉】〕〗」』”’").find(character) != std::wstring_view::npos;
}


winrt::Windows::Media::Ocr::OcrEngine CachedWindowsOcrEngine() {
    // Every local OCR worker joins COM's MTA before reaching this cache.
    // OcrEngine is an agile Windows Runtime object, so the process-local cache
    // may be copied between worker apartments.  The per-call local copy still
    // has to die before its ApartmentScope releases that worker's MTA.
    static std::mutex mutex;
    static winrt::Windows::Media::Ocr::OcrEngine engine{nullptr};
    std::lock_guard<std::mutex> lock(mutex);
    if (!engine) engine = winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromUserProfileLanguages();
    return engine;
}

OcrResult RecognizeWindowsLocalSync(const std::wstring& imagePath, const std::atomic<bool>& cancelled) {
    OcrResult result;
    if (cancelled.load(std::memory_order_acquire)) { result.errorKind = OcrErrorKind::Cancelled; return result; }
    struct ApartmentScope {
        bool initialized = false;
        ~ApartmentScope() {
            if (initialized) winrt::uninit_apartment();
        }
    } scope;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        scope.initialized = true;
        const auto engine = CachedWindowsOcrEngine();
        if (!engine) {
            result.errorKind = OcrErrorKind::LocalLanguageUnavailable;
            result.errorMessage = L"Windows OCR 没有可用的识别语言，请在 Windows 语言设置中安装 OCR 语言组件。";
            return result;
        }
        const auto file = winrt::Windows::Storage::StorageFile::GetFileFromPathAsync(imagePath).get();
        if (cancelled.load(std::memory_order_acquire)) { result.errorKind = OcrErrorKind::Cancelled; return result; }
        const auto stream = file.OpenAsync(winrt::Windows::Storage::FileAccessMode::Read).get();
        const auto decoder = winrt::Windows::Graphics::Imaging::BitmapDecoder::CreateAsync(stream).get();
        const auto bitmap = decoder.GetSoftwareBitmapAsync(
            winrt::Windows::Graphics::Imaging::BitmapPixelFormat::Bgra8,
            winrt::Windows::Graphics::Imaging::BitmapAlphaMode::Ignore).get();
        if (cancelled.load(std::memory_order_acquire)) { result.errorKind = OcrErrorKind::Cancelled; return result; }

        auto recognition = engine.RecognizeAsync(bitmap);
        while (recognition.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
            if (cancelled.load(std::memory_order_acquire)) {
                recognition.Cancel();
                // Cancel() is cooperative and does not promise a bounded
                // terminal transition. Do not add another wait here. Local
                // WinRT wrappers are released
                // by normal scope unwinding before the apartment is uninitialized.
                result.errorKind = OcrErrorKind::Cancelled;
                return result;
            }
            Sleep(8u);
        }
        if (cancelled.load(std::memory_order_acquire)) {
            result.errorKind = OcrErrorKind::Cancelled;
            return result;
        }
        const auto recognized = recognition.GetResults();
        std::wstringstream joined;
        for (const auto& line : recognized.Lines()) {
            const std::wstring text = NormalizeWindowsOcrSpacing(line.Text().c_str());
            if (text.empty()) continue;
            if (!result.lines.empty()) joined << L"\r\n";
            result.lines.push_back(text);
            joined << text;
        }
        result.text = NormalizeOcrLineBreaks(joined.str());
        result.success = true;
        result.errorKind = OcrErrorKind::None;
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
    return result;
}

}  // namespace

std::wstring NormalizeWindowsOcrSpacing(const std::wstring& text) {
    std::wstring normalized;
    normalized.reserve(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == L' ' && index > 0 && index + 1 < text.size()) {
            const wchar_t before = text[index - 1];
            const wchar_t after = text[index + 1];
            // Windows inserts word separators even between Han characters.
            // Only compact a single separator with Chinese context; tabs,
            // repeated spaces and full-width spaces may encode table columns.
            if ((IsHan(before) && (IsHan(after) || IsChineseClosingPunctuation(after) ||
                    IsChineseOpeningPunctuation(after))) ||
                (IsHan(after) && (IsChineseOpeningPunctuation(before) ||
                    IsChineseClosingPunctuation(before))) ||
                (IsChineseClosingPunctuation(before) && IsChineseOpeningPunctuation(after))) {
                continue;
            }
        }
        normalized.push_back(text[index]);
    }
    return normalized;
}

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

OcrController::OcrController(TestingHooks hooks)
    : localRecognize_(std::move(hooks.localRecognize)),
      beforeLocalWorkerRegistration_(std::move(hooks.beforeLocalWorkerRegistration)),
      beforeLocalWorkerLaunch_(std::move(hooks.beforeLocalWorkerLaunch)),
      afterLocalWorkerLaunch_(std::move(hooks.afterLocalWorkerLaunch)) {}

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
        const std::uint64_t id = epoch;
        if (requestId) *requestId = id;
        const std::size_t registrationIndex = localWorkers_.size();
        std::shared_ptr<std::atomic<bool>> cancel;
        std::shared_ptr<std::atomic<bool>> done;
        std::shared_ptr<OcrRequestContext> cleanupContext;
        try {
            // Claim a vector slot before starting the thread.  If this
            // allocation fails, no joinable local object is left on the stack
            // for unwinding to destroy (which would call std::terminate()).
            if (beforeLocalWorkerRegistration_) beforeLocalWorkerRegistration_();
            cancel = std::make_shared<std::atomic<bool>>(false);
            done = std::make_shared<std::atomic<bool>>(false);
            // Keep a pre-registered owning copy for exceptional completion
            // and no-callback paths. The worker never allocates while trying
            // to retire a temporary input file.
            cleanupContext = std::make_shared<OcrRequestContext>(context);
            currentLocalCancel_ = cancel;
            state_.store(OcrState::Requesting, std::memory_order_release);
            localWorkers_.emplace_back();
            LocalWorkerRecord& worker = localWorkers_.back();
            worker.cancel = cancel;
            worker.done = done;

            if (beforeLocalWorkerLaunch_) beforeLocalWorkerLaunch_();
            worker.thread = std::thread([this, id, epoch, cancel, done, cleanupContext,
                context = std::move(context), completion = std::move(completion)]() mutable {
                auto finishCurrentRequest = [this, epoch]() noexcept {
                    if (requestEpoch_.load(std::memory_order_acquire) == epoch) {
                        state_.store(OcrState::ShowingResult, std::memory_order_release);
                        running_.store(false, std::memory_order_release);
                        state_.store(OcrState::Idle, std::memory_order_release);
                    }
                };
                const auto cleanupTemporaryImage = [cleanupContext]() noexcept {
                    if (cleanupContext && cleanupContext->deleteImageAfterRequest &&
                        !cleanupContext->imagePath.empty()) {
                        DeleteFileW(cleanupContext->imagePath.c_str());
                    }
                };

                try {
                    OcrResult result;
                    try {
                        if (localRecognize_) {
                            result = localRecognize_(context.imagePath, *cancel);
                        } else {
                            result = RecognizeWindowsLocalSync(context.imagePath, *cancel);
                        }
                    } catch (const std::bad_alloc&) {
                        result.errorKind = OcrErrorKind::Internal;
                        result.errorCode = L"OutOfMemory";
                        result.errorMessage = L"Windows 本地 OCR 请求内存不足。";
                    } catch (...) {
                        result.errorKind = OcrErrorKind::Internal;
                        result.errorCode = L"InternalError";
                        result.errorMessage = L"Windows 本地 OCR 初始化或识别失败。";
                    }

                    finishCurrentRequest();
                    if (completion) {
                        try {
                            completion(id, std::move(context), std::move(result));
                        } catch (...) {
                            // A completion is a transport boundary.  Its
                            // exception must not terminate this worker or
                            // strand a temporary OCR image; the controller
                            // performs the same cleanup the normal callback
                            // owns, then marks the worker terminal below.
                            cleanupTemporaryImage();
                        }
                    } else {
                        cleanupTemporaryImage();
                    }
                } catch (...) {
                    // Cover allocation and adapter exceptions that occur while
                    // constructing a fallback result or invoking cleanup.
                    // The worker still has to retire its request and become
                    // joinable for the owner to reap safely.
                    cleanupTemporaryImage();
                    finishCurrentRequest();
                }
                done->store(true, std::memory_order_release);
            });
            // This hook deliberately runs after launch.  A thrown registration
            // failure therefore exercises cancel+join of an already-running
            // worker, rather than relying on a reserve-size guess.
            if (afterLocalWorkerLaunch_) afterLocalWorkerLaunch_();
            return OcrRequestStart::Started;
        } catch (...) {
            if (cancel) cancel->store(true, std::memory_order_release);
            if (registrationIndex < localWorkers_.size()) {
                LocalWorkerRecord& worker = localWorkers_[registrationIndex];
                if (worker.thread.joinable()) worker.thread.join();
                localWorkers_.erase(localWorkers_.begin() + static_cast<std::ptrdiff_t>(registrationIndex));
            }
            currentLocalCancel_.reset();
            running_.store(false, std::memory_order_release);
            state_.store(OcrState::Idle, std::memory_order_release);
            if (requestId) *requestId = 0u;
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
