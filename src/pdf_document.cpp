#include "test_hooks.h"
#include "pdf_document.h"

#include "file_commit_transaction.h"
#include "file_identity.h"
#include "diagnostics.h"

#include <windows.h>
#include <shcore.h>
#include <roapi.h>
#include <wincodec.h>
#include <winrt/base.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cwctype>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <mutex>
#include <thread>

namespace fasticc {
namespace {

constexpr DWORD kPdfLoadTimeoutMs = 12000u;
constexpr DWORD kPdfRenderTimeoutMs = 18000u;
constexpr DWORD kPdfOperationCancelDrainGraceMs = 2000u;
constexpr std::uint32_t kPdfPreviewMaxEdge = 4096u;
constexpr std::uint64_t kPdfExportPixelBudget = 64ull * 1024ull * 1024ull;
constexpr std::uint32_t kPdfExportMaxEdge = 12288u;
constexpr wchar_t kPdfWorkerExportEnvelopeMarker[] = L".qiewer-pdf-worker-tmp-";
constexpr wchar_t kPdfWorkerExportInnerSuffix[] = L".qiewer-pdf-inner-tmp";
std::atomic<std::uint64_t> gPdfExportTempSerial{0u};
// Execution lifetime only; document/page/generation authority stays with the
// existing sessions. A closing owner must not wait for another live session.
std::atomic<std::uint32_t> gPdfApartmentOwners{0u};

bool PdfPhaseVerboseDiagnosticsEnabled() noexcept {
    return VerboseDiagnosticsEnabled();
}

std::int64_t PdfPhaseQueryPerformanceTicks() noexcept {
    LARGE_INTEGER value{};
    return QueryPerformanceCounter(&value) ? value.QuadPart : 0;
}

double PdfPhaseMilliseconds(std::int64_t started, std::int64_t finished) noexcept {
    if (started == 0 || finished == 0 || finished < started) return 0.0;
    static const double frequency = []() noexcept {
        LARGE_INTEGER value{};
        return QueryPerformanceFrequency(&value) && value.QuadPart > 0
            ? static_cast<double>(value.QuadPart) : 1.0;
    }();
    return static_cast<double>(finished - started) * 1000.0 / frequency;
}

void EmitPdfPhaseDiagnostic(const std::wstring& message) noexcept {
    AppendDiagnosticLogVerbose(L"PDF_PHASE", message);
}

bool ControlledPdfTestHooksEnabled() noexcept {
    wchar_t value[8]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_CONTROLLED_GUI_TEST", value, static_cast<DWORD>(std::size(value)));
    return length == 1u && value[0] == L'1';
}

DWORD TestEnvironmentMilliseconds(const wchar_t* name, DWORD maximum) noexcept {
    if (!ControlledPdfTestHooksEnabled()) return 0u;
    wchar_t value[16]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(name, value, static_cast<DWORD>(std::size(value)));
    if (length == 0u || length >= std::size(value)) return 0u;
    wchar_t* end = nullptr;
    const unsigned long parsed = std::wcstoul(value, &end, 10);
    if (end == value || *end != L'\0' || parsed > maximum) return 0u;
    return static_cast<DWORD>(parsed);
}

void SignalPdfTestWriteStartedAndHold() noexcept {
    if (!ControlledPdfTestHooksEnabled()) return;
    wchar_t eventName[512]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_PDF_TEST_WRITE_STARTED_EVENT", eventName,
        static_cast<DWORD>(std::size(eventName)));
    if (length == 0u || length >= std::size(eventName)) return;
    HANDLE signal = OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName);
    if (!signal) {
        signal = CreateEventW(nullptr, TRUE, FALSE, eventName);
    }
    if (signal) {
        SetEvent(signal);
        CloseHandle(signal);
    }
    const DWORD hold = TestEnvironmentMilliseconds(
        L"QIEWER_PDF_TEST_WRITE_HOLD_MS", 60000u);
    if (hold != 0u) Sleep(hold);
}

void SignalPdfTestRenderStarted() noexcept {
    if (!ControlledPdfTestHooksEnabled()) return;
    wchar_t eventName[512]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_PDF_TEST_RENDER_STARTED_EVENT", eventName,
        static_cast<DWORD>(std::size(eventName)));
    if (length == 0u || length >= std::size(eventName)) return;
    HANDLE signal = OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName);
    if (!signal) signal = CreateEventW(nullptr, TRUE, FALSE, eventName);
    if (signal) {
        SetEvent(signal);
        CloseHandle(signal);
    }
}

DWORD TestPdfRenderTimeoutMilliseconds() noexcept {
    const DWORD configured = TestEnvironmentMilliseconds(
        L"QIEWER_PDF_TEST_RESPONSE_TIMEOUT_MS", kPdfRenderTimeoutMs);
    return configured >= 30u ? configured : kPdfRenderTimeoutMs;
}

struct RoScope {
    std::function<void()> onDeferred;
    explicit RoScope(std::function<void()> deferred = {}) : onDeferred(std::move(deferred)) {
        result = RoInitialize(RO_INIT_MULTITHREADED);
        if (usable()) gPdfApartmentOwners.fetch_add(1u, std::memory_order_acq_rel);
    }
    HRESULT result = E_FAIL;
    ~RoScope() {
        const bool lastOwner = usable() && gPdfApartmentOwners.fetch_sub(
            1u, std::memory_order_acq_rel) == 1u;
        if (result == S_OK || result == S_FALSE) {
            // A terminal WinRT operation can still have native completion-tail
            // references. One reclaim attempt can therefore see S_FALSE even
            // after every caller-owned page/document/factory was released.
            // Let COM retry its own unload protocol before this final MTA ends;
            // DLL presence is observed without acquiring/pinning a module or
            // calling its exports. Active references always retain the veto.
            const ULONGLONG started = GetTickCount64();
            CoFreeUnusedLibrariesEx(0u, 0u);
            unsigned retries = 0u;
            while (lastOwner && gPdfApartmentOwners.load(std::memory_order_acquire) == 0u &&
                GetModuleHandleW(L"Windows.Data.Pdf.dll") &&
                GetTickCount64() - started < kPdfOperationCancelDrainGraceMs) {
                Sleep(10u);
                CoFreeUnusedLibrariesEx(0u, 0u);
                ++retries;
            }
            if (lastOwner && (retries != 0u || ControlledPdfTestHooksEnabled())) {
                AppendDiagnosticLog(L"PDF_NATIVE_RETIRE", L"retries=" +
                    std::to_wstring(retries) + L" elapsedMs=" +
                    std::to_wstring(GetTickCount64() - started) + L" moduleLoaded=" +
                    std::to_wstring(GetModuleHandleW(L"Windows.Data.Pdf.dll") ? 1 : 0) +
                    L" otherOwners=" + std::to_wstring(
                        gPdfApartmentOwners.load(std::memory_order_acquire)));
            }
            // A deadline limits the caller's wait, not the native lifetime.
            // Keep this existing executor/MTA alive until COM can retire the
            // server, or another initialized PDF owner takes over that duty.
            if (lastOwner && gPdfApartmentOwners.load(std::memory_order_acquire) == 0u &&
                GetModuleHandleW(L"Windows.Data.Pdf.dll")) {
                if (onDeferred) onDeferred();
                while (gPdfApartmentOwners.load(std::memory_order_acquire) == 0u &&
                    GetModuleHandleW(L"Windows.Data.Pdf.dll")) {
                    Sleep(50u);
                    CoFreeUnusedLibrariesEx(0u, 0u);
                }
            }
            RoUninitialize();
        }
    }
    bool usable() const noexcept { return SUCCEEDED(result) || result == RPC_E_CHANGED_MODE; }
};

struct WaitEventState {
    HANDLE handle = nullptr;
    bool registered = false;
    WaitEventState() : handle(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~WaitEventState() { if (handle) CloseHandle(handle); }
};

// One native operation at a time belongs to the existing document executor.
// Its retirement closure owns only native resources, never caller references,
// output paths, session decisions or generation authority.
struct PdfNativeRetirement {
    std::atomic<bool> pending{false};
    std::function<void()> drain;
    std::function<void()> onDeferred;

    template <typename TAsync>
    static bool Finished(const TAsync& operation,
        const std::shared_ptr<WaitEventState>& event) noexcept {
        try {
            // A terminal status cannot replace missing notification proof when
            // event creation or completion registration failed. Retain native
            // resources on that unobservable path, just as for unknown status.
            return event->registered && event->handle &&
                operation.Status() != winrt::Windows::Foundation::AsyncStatus::Started &&
                WaitForSingleObject(event->handle, 0u) == WAIT_OBJECT_0;
        } catch (...) { return false; }
    }

    template <typename TAsync>
    void Retain(const TAsync& operation, std::shared_ptr<WaitEventState> event,
        std::function<void()> releaseResources) {
        drain = [operation, event = std::move(event),
            releaseResources = std::move(releaseResources)]() mutable {
            // Unknown status is not proof of completion. Do not close a page,
            // stream or apartment while native execution can still use it.
            while (!Finished(operation, event)) Sleep(50u);
            try { operation.Close(); } catch (...) {}
            if (releaseResources) releaseResources();
        };
        pending.store(true, std::memory_order_release);
        if (onDeferred) onDeferred();
    }

    void Drain() {
        if (drain) {
            auto retained = std::move(drain);
            retained();
        }
    }
};

template <typename TAsync>
HRESULT WaitForOperationUntilReturn(const TAsync& operation, DWORD timeoutMilliseconds,
    const std::atomic<bool>* cancel, const std::shared_ptr<WaitEventState>& event) {
    // The completion delegate may run after a timeout/cancel return. Keep the
    // event alive through the delegate capture instead of closing a raw HANDLE
    // while WinRT can still call SetEvent on it.
    if (!event->handle) return HRESULT_FROM_WIN32(GetLastError());
    try {
        const DWORD completionHold = timeoutMilliseconds == kPdfRenderTimeoutMs
            ? TestEnvironmentMilliseconds(L"QIEWER_PDF_TEST_COMPLETION_HOLD_MS", 10000u) : 0u;
        operation.Completed([event, completionHold](auto const&, auto const&) noexcept {
            if (completionHold != 0u) {
                // Controlled regression models a native completion delegate
                // that does not return/notify within the drain grace. Avoid
                // blocking registration when WinRT invokes Completed inline.
                try {
                    std::thread([event, completionHold]() {
                        Sleep(completionHold);
                        SetEvent(event->handle);
                    }).detach();
                    return;
                } catch (...) {}
            }
            if (event && event->handle) SetEvent(event->handle);
        });
        event->registered = true;
    } catch (const winrt::hresult_error& e) {
        return e.code();
    }

    const DWORD effectiveTimeout = timeoutMilliseconds == kPdfRenderTimeoutMs
        ? TestPdfRenderTimeoutMilliseconds() : timeoutMilliseconds;
    const ULONGLONG deadline = GetTickCount64() + effectiveTimeout;
    const auto cancelAndDrain = [&](HRESULT result) noexcept {
        try { operation.Cancel(); } catch (...) {}

        // Cancel() only requests cancellation.  Keep the operation alive and
        // wait for its terminal status before the caller releases PdfPage,
        // the document and the worker apartment.  Retain the normal operation
        // deadline when cancellation happens early; a timeout gets a short
        // post-deadline grace so an in-flight WinRT render can retire too.
        const ULONGLONG graceDeadline = GetTickCount64() +
            static_cast<ULONGLONG>(kPdfOperationCancelDrainGraceMs);
        const ULONGLONG drainDeadline = std::max(deadline, graceDeadline);
        for (;;) {
            try {
                using winrt::Windows::Foundation::AsyncStatus;
                if (operation.Status() != AsyncStatus::Started &&
                    WaitForSingleObject(event->handle, 0u) == WAIT_OBJECT_0) return result;
            } catch (...) {
                return result;
            }
            const ULONGLONG now = GetTickCount64();
            if (now >= drainDeadline) return result;
            const DWORD wait = WaitForSingleObject(event->handle,
                static_cast<DWORD>(std::min<ULONGLONG>(50u, drainDeadline - now)));
            if (wait != WAIT_TIMEOUT && wait != WAIT_OBJECT_0) return result;
            // A manual-reset completion event can be signalled before the
            // status accessor observes the terminal state.  Avoid a hot loop.
            if (wait == WAIT_OBJECT_0) Sleep(1u);
        }
    };
    // Controlled facade-test injection for the in-process timeout branch. It
    // is deliberately opt-in and only applies to page rendering, leaving PDF
    // load and ordinary production timing unchanged.
    if (timeoutMilliseconds == kPdfRenderTimeoutMs) {
        SignalPdfTestRenderStarted();
        const DWORD delay = TestEnvironmentMilliseconds(
            L"QIEWER_PDF_TEST_INPROCESS_DELAY_MS", 60000u);
        if (delay != 0u) {
            const ULONGLONG delayDeadline = GetTickCount64() + delay;
            for (;;) {
                if (cancel && cancel->load(std::memory_order_relaxed)) {
                    return cancelAndDrain(HRESULT_FROM_WIN32(ERROR_CANCELLED));
                }
                const ULONGLONG now = GetTickCount64();
                if (now >= deadline) {
                    return cancelAndDrain(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
                }
                if (now >= delayDeadline) {
                    // The controlled delay only keeps the real render in
                    // flight long enough for the caller-cancellation probe.
                    // Once it expires, resume the ordinary completion wait;
                    // the delay is not itself a timeout when the configured
                    // operation deadline is longer.
                    break;
                }
                const ULONGLONG remaining = std::min(delayDeadline - now, deadline - now);
                Sleep(static_cast<DWORD>(std::min<ULONGLONG>(10u, remaining)));
            }
        }
    }
    for (;;) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            return cancelAndDrain(HRESULT_FROM_WIN32(ERROR_CANCELLED));
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            return cancelAndDrain(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        }
        const DWORD wait = WaitForSingleObject(event->handle,
            static_cast<DWORD>(std::min<ULONGLONG>(50u, deadline - now)));
        if (wait == WAIT_OBJECT_0) {
            try {
                using winrt::Windows::Foundation::AsyncStatus;
                const auto status = operation.Status();
                if (status == AsyncStatus::Completed) return S_OK;
                if (status == AsyncStatus::Canceled) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
                return operation.ErrorCode();
            } catch (const winrt::hresult_error& e) {
                return e.code();
            }
        }
        if (wait != WAIT_TIMEOUT) return HRESULT_FROM_WIN32(GetLastError());
    }
}


template <typename TAsync>
HRESULT WaitForOperation(const TAsync& operation, DWORD timeoutMilliseconds,
    const std::atomic<bool>* cancel, PdfNativeRetirement& retirement,
    std::function<void()> releaseResources = {}) {
    auto event = std::make_shared<WaitEventState>();
    const HRESULT hr = WaitForOperationUntilReturn(operation, timeoutMilliseconds, cancel, event);
    if (FAILED(hr) && !PdfNativeRetirement::Finished(operation, event)) {
        retirement.Retain(operation, std::move(event), std::move(releaseResources));
    }
    return hr;
}

bool OpenPdf(const std::wstring& path,
    winrt::Windows::Storage::Streams::IRandomAccessStream& input,
    winrt::Windows::Data::Pdf::PdfDocument& document,
    std::wstring& error, const std::atomic<bool>* cancel, PdfNativeRetirement& retirement) {
    HRESULT hr = CreateRandomAccessStreamOnFile(path.c_str(), 0u,
        winrt::guid_of<winrt::Windows::Storage::Streams::IRandomAccessStream>(),
        winrt::put_abi(input));
    if (FAILED(hr) || !input) {
        error = L"无法打开 PDF 文件";
        return false;
    }
    try {
        auto load = winrt::Windows::Data::Pdf::PdfDocument::LoadFromStreamAsync(input);
        hr = WaitForOperation(load, kPdfLoadTimeoutMs, cancel, retirement);
        if (FAILED(hr)) {
            error = hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? L"已取消" : L"PDF 文档加载失败";
            return false;
        }
        document = load.GetResults();
        load.Close();
        if (!document || document.PageCount() == 0u) {
            error = L"PDF 没有可浏览页面";
            return false;
        }
        return true;
    } catch (const winrt::hresult_error&) {
        error = L"PDF 文档加载失败";
        return false;
    }
}

bool ReadPageDescriptor(const winrt::Windows::Data::Pdf::PdfDocument& document,
    std::uint32_t pageIndex, PdfPageDescriptor& out, std::wstring& error) {
    out = {};
    if (!document || pageIndex >= document.PageCount()) {
        error = L"PDF 页码无效";
        return false;
    }
    try {
        auto page = document.GetPage(pageIndex);
        const auto size = page.Size();
        page.Close();
        if (!(size.Width > 0.0f && size.Height > 0.0f)) {
            error = L"PDF 页面尺寸无效";
            return false;
        }
        out.widthDip = size.Width;
        out.heightDip = size.Height;
        return true;
    } catch (...) {
        error = L"读取 PDF 页面尺寸失败";
        return false;
    }
}

bool RenderPageToMemory(const winrt::Windows::Data::Pdf::PdfDocument& document,
    std::uint32_t pageIndex, std::uint32_t width, std::uint32_t height,
    winrt::Windows::Storage::Streams::InMemoryRandomAccessStream& rendered,
    std::wstring& error, const std::atomic<bool>* cancel, PdfNativeRetirement& retirement,
    const winrt::Windows::Foundation::Rect* sourceRect = nullptr) {
    if (!document || pageIndex >= document.PageCount() || width == 0u || height == 0u) return false;
    const bool trace = PdfPhaseVerboseDiagnosticsEnabled();
    std::int64_t renderStarted = 0;
    try {
        auto page = document.GetPage(pageIndex);
        winrt::Windows::Data::Pdf::PdfPageRenderOptions options;
        if (sourceRect) options.SourceRect(*sourceRect);
        options.DestinationWidth(width);
        options.DestinationHeight(height);
        renderStarted = trace ? PdfPhaseQueryPerformanceTicks() : 0;
        auto operation = page.RenderToStreamAsync(rendered, options);
        const HRESULT hr = WaitForOperation(operation, kPdfRenderTimeoutMs, cancel, retirement,
            [page, rendered]() mutable {
                try { page.Close(); } catch (...) {}
                // The stream remains owned by this closure until native completion.
                rendered = nullptr;
            });
        const std::int64_t renderDone = trace ? PdfPhaseQueryPerformanceTicks() : 0;
        std::uint64_t renderedBytes = 0u;
        if (trace && SUCCEEDED(hr)) {
            try { renderedBytes = rendered.Size(); } catch (...) {}
        }
        if (trace) {
            const double renderMs = PdfPhaseMilliseconds(renderStarted, renderDone);
            EmitPdfPhaseDiagnostic(
                L"phase=render pageZero=" + std::to_wstring(pageIndex) +
                L" width=" + std::to_wstring(width) +
                L" height=" + std::to_wstring(height) +
                L" bytes=" + std::to_wstring(renderedBytes) +
                L" renderMs=" + std::to_wstring(renderMs) +
                L" completed=" + std::to_wstring(SUCCEEDED(hr) ? 1 : 0) +
                L" hr=" + std::to_wstring(static_cast<long>(hr)));
        }
        if (FAILED(hr)) {
            error = hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? L"已取消" :
                (hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT) ? L"PDF 页面渲染超时" : L"PDF 页面渲染失败");
            if (!retirement.pending.load(std::memory_order_acquire)) {
                operation.Close();
                page.Close();
            }
            return false;
        }
        operation.GetResults();
        operation.Close();
        page.Close();
        rendered.Seek(0u);
        return true;
    } catch (const winrt::hresult_error&) {
        error = L"PDF 页面渲染失败";
        return false;
    }
}

bool DecodeRenderedPng(const winrt::Windows::Storage::Streams::InMemoryRandomAccessStream& rendered,
    std::uint32_t pageIndex, std::shared_ptr<DecodedImage>& out, std::wstring& error) {
    const bool trace = PdfPhaseVerboseDiagnosticsEnabled();
    const std::int64_t decodeStarted = trace ? PdfPhaseQueryPerformanceTicks() : 0;
    IStream* stream = nullptr;
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    bool ok = false;
    do {
        if (FAILED(CreateStreamOverRandomAccessStream(winrt::get_unknown(rendered), IID_PPV_ARGS(&stream))) || !stream) break;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) || !factory) break;
        if (FAILED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) || !decoder) break;
        if (FAILED(decoder->GetFrame(0u, &frame)) || !frame) break;
        UINT width = 0, height = 0;
        if (FAILED(frame->GetSize(&width, &height)) || !width || !height) break;
        const std::uint64_t bytes = static_cast<std::uint64_t>(width) * height * 4ull;
        if (bytes > std::numeric_limits<std::size_t>::max() || bytes > std::numeric_limits<UINT>::max()) break;
        if (FAILED(factory->CreateFormatConverter(&converter)) || !converter) break;
        if (FAILED(converter->Initialize(frame, GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) break;
        auto image = std::make_shared<DecodedImage>();
        image->width = width;
        image->height = height;
        image->sourceWidth = width;
        image->sourceHeight = height;
        image->maximumDecodedEdge = std::max(width, height);
        image->displayProxy = true;
        image->srgbPixels.resize(static_cast<std::size_t>(bytes));
        if (FAILED(converter->CopyPixels(nullptr, width * 4u, static_cast<UINT>(bytes), image->srgbPixels.data()))) break;
        out = std::move(image);
        ok = true;
    } while (false);
    const std::int64_t decodeDone = trace ? PdfPhaseQueryPerformanceTicks() : 0;
    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    if (stream) stream->Release();
    if (!ok && error.empty()) error = L"PDF 预览解码失败";
    if (trace) {
        const std::uint32_t width = out ? out->width : 0u;
        const std::uint32_t height = out ? out->height : 0u;
        const std::uint64_t bytes = out ? static_cast<std::uint64_t>(out->srgbPixels.size()) : 0u;
        const double decodeMs = PdfPhaseMilliseconds(decodeStarted, decodeDone);
        EmitPdfPhaseDiagnostic(
            L"phase=wic_decode pageZero=" + std::to_wstring(pageIndex) +
            L" width=" + std::to_wstring(width) +
            L" height=" + std::to_wstring(height) +
            L" bytes=" + std::to_wstring(bytes) +
            L" wicMs=" + std::to_wstring(decodeMs) +
            L" ok=" + std::to_wstring(ok ? 1 : 0));
    }
    return ok;
}

void FitLongestEdge(float pageWidth, float pageHeight, std::uint32_t edge,
    std::uint32_t& width, std::uint32_t& height) {
    edge = std::clamp(edge, 32u, kPdfPreviewMaxEdge);
    if (pageWidth >= pageHeight) {
        width = edge;
        height = std::max(1u, static_cast<std::uint32_t>(std::lround(edge * pageHeight / pageWidth)));
    } else {
        height = edge;
        width = std::max(1u, static_cast<std::uint32_t>(std::lround(edge * pageWidth / pageHeight)));
    }
}

void FitDpi(float pageWidthDip, float pageHeightDip, std::uint32_t dpi,
    std::uint32_t& width, std::uint32_t& height) {
    const double scale = static_cast<double>(std::clamp(dpi, 96u, 600u)) / 96.0;
    double w = std::max(1.0, pageWidthDip * scale);
    double h = std::max(1.0, pageHeightDip * scale);
    const double longest = std::max(w, h);
    if (longest > kPdfExportMaxEdge) {
        const double f = kPdfExportMaxEdge / longest;
        w *= f;
        h *= f;
    }
    const double pixels = w * h;
    if (pixels > static_cast<double>(kPdfExportPixelBudget)) {
        const double f = std::sqrt(static_cast<double>(kPdfExportPixelBudget) / pixels);
        w *= f;
        h *= f;
    }
    width = std::max(1u, static_cast<std::uint32_t>(std::lround(w)));
    height = std::max(1u, static_cast<std::uint32_t>(std::lround(h)));
}

bool CopyRandomAccessStreamToFile(
    winrt::Windows::Storage::Streams::InMemoryRandomAccessStream& rendered,
    const std::wstring& outputPath, std::wstring& error,
    const std::atomic<bool>* cancel,
    FileIdentityRecord* committedIdentity = nullptr) {
    if (committedIdentity) *committedIdentity = {};
    rendered.Seek(0u);
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOverRandomAccessStream(winrt::get_unknown(rendered), IID_PPV_ARGS(&stream))) || !stream) {
        error = L"无法读取 PDF 渲染结果";
        return false;
    }

    // Write to a request-owned sibling and publish only after the complete
    // stream has been flushed.  A cancelled/terminated render therefore
    // cannot truncate an existing user file at the final path.
    HANDLE output = INVALID_HANDLE_VALUE;
    std::wstring temporaryPath;
    // The worker supplies a request-specific envelope path.  Use a second
    // deterministic sibling inside that envelope.  The worker owns both
    // creator handles; if the host terminates the process before identity is
    // returned, the host retains the unknown layers instead of deleting by
    // pathname.
    const bool workerEnvelope =
        outputPath.find(kPdfWorkerExportEnvelopeMarker) != std::wstring::npos;
    if (workerEnvelope) {
        temporaryPath = outputPath + kPdfWorkerExportInnerSuffix;
        output = CreateFileW(temporaryPath.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE,
            FILE_SHARE_READ, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_WRITE_THROUGH, nullptr);
    }
    if (!workerEnvelope) {
        for (unsigned attempt = 0u; attempt != 8u && output == INVALID_HANDLE_VALUE; ++attempt) {
            const auto serial = gPdfExportTempSerial.fetch_add(1u, std::memory_order_relaxed) + 1u;
            temporaryPath = outputPath + L".qiewer-pdf-tmp-" +
                std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(serial);
            output = CreateFileW(temporaryPath.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE,
                FILE_SHARE_READ, nullptr,
                CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_WRITE_THROUGH, nullptr);
        }
    }
    if (output == INVALID_HANDLE_VALUE) {
        stream->Release();
        error = L"无法创建 PDF 临时 PNG";
        return false;
    }
    std::array<char, 64 * 1024> buffer{};
    bool ok = true;
    bool writeStartedSignalled = false;
    for (;;) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            error = L"已取消";
            ok = false;
            break;
        }
        ULONG read = 0;
        const HRESULT hr = stream->Read(buffer.data(), static_cast<ULONG>(buffer.size()), &read);
        if (FAILED(hr)) { ok = false; break; }
        if (read) {
            DWORD written = 0u;
            if (!WriteFile(output, buffer.data(), read, &written, nullptr) || written != read) {
                ok = false;
                break;
            }
            if (!writeStartedSignalled) {
                writeStartedSignalled = true;
                SignalPdfTestWriteStartedAndHold();
            }
        }
        if (read == 0 || hr == S_FALSE) break;
    }
    stream->Release();
    if (ok && (!FlushFileBuffers(output) || (cancel && cancel->load(std::memory_order_relaxed)))) {
        if (cancel && cancel->load(std::memory_order_relaxed)) error = L"已取消";
        ok = false;
    }
    const auto deleteOwnedStage = [&]() noexcept {
        FILE_DISPOSITION_INFO disposition{};
        disposition.DeleteFile = TRUE;
        return SetFileInformationByHandle(
            output, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
    };
    if (!ok) {
        if (error.empty()) error = L"写入 PDF 临时 PNG 失败";
        if (!deleteOwnedStage()) {
            if (!error.empty()) error += L"；";
            error += L"PDF 暂存对象的创建句柄清理失败，暂存路径已保留：" + temporaryPath;
        }
        CloseHandle(output);
        return false;
    }
    const FileIdentityRecord stagedIdentity = QueryFileHandleIdentity(output);
    if (!stagedIdentity.valid || !stagedIdentity.hasStableFileId) {
        if (!deleteOwnedStage()) {
            error = L"PDF 暂存对象身份查询失败且创建句柄清理失败，暂存路径已保留：" + temporaryPath;
        } else {
            error = L"PDF 暂存对象没有稳定身份";
        }
        CloseHandle(output);
        return false;
    }
    CloseHandle(output);

    const FileCommitPublishResult published = FileCommitTransaction::PublishNew(
        temporaryPath, outputPath, &stagedIdentity);
    if (!published.committed) {
        error = published.error.empty() ? L"提交 PDF PNG 失败" : published.error;
        return false;
    }
    if (committedIdentity) *committedIdentity = published.committedIdentity;
    return true;
}

} // namespace

struct PdfDocumentSession::Impl {
    explicit Impl(std::wstring p) : path(std::move(p)) {}

    std::wstring path;
    std::thread worker;
    mutable std::mutex mutex;
    std::condition_variable condition;
    std::deque<std::function<void()>> tasks;
    bool stopping = false;
    bool exited = false;
    PdfNativeRetirement retirement;
    bool ready = false;
    bool openOk = false;
    std::wstring openError;
    std::atomic<bool> openCancel{false};
    std::uint32_t pageCount = 0u;
    winrt::Windows::Storage::Streams::IRandomAccessStream input{nullptr};
    winrt::Windows::Data::Pdf::PdfDocument document{nullptr};

    bool Enqueue(std::function<void()> task, bool highPriority = false) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (stopping || retirement.pending.load(std::memory_order_acquire)) return false;
            if (highPriority) tasks.push_front(std::move(task));
            else tasks.push_back(std::move(task));
        }
        condition.notify_one();
        return true;
    }

    bool Invoke(const PdfCancellationProbe& probe,
        std::function<bool(const std::atomic<bool>*)> work,
        bool highPriority = false) {
        // A pre-cancelled caller must not race the owner or wait behind its queue.
        if (probe && probe()) return false;
        auto localCancel = std::make_shared<std::atomic<bool>>(false);
        auto promise = std::make_shared<std::promise<bool>>();
        auto future = promise->get_future();
        if (!Enqueue([this, localCancel, promise, work = std::move(work)]() mutable {
                bool value = false;
                // A request can be cancelled while it waits behind another
                // document operation.  Do not start backend work after that
                // terminal decision; the caller still waits for this small
                // task to retire so captured result references remain valid.
                if (!localCancel->load(std::memory_order_relaxed) &&
                    !retirement.pending.load(std::memory_order_acquire)) {
                    try { value = work(localCancel.get()); } catch (...) { value = false; }
                }
                try { promise->set_value(value); } catch (...) {}
            }, highPriority)) {
            return false;
        }
        for (;;) {
            if (probe && probe()) {
                localCancel->store(true, std::memory_order_relaxed);
            }
            if (future.wait_for(std::chrono::milliseconds(25)) == std::future_status::ready) {
                return future.get();
            }
        }
    }

    void Stop() {
        openCancel.store(true, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
        }
        condition.notify_all();
        if (worker.joinable()) {
            if (worker.get_id() == std::this_thread::get_id()) worker.detach();
            else {
                std::unique_lock<std::mutex> lock(mutex);
                condition.wait(lock, [this] {
                    return exited || retirement.pending.load(std::memory_order_acquire);
                });
                const bool deferred = retirement.pending.load(std::memory_order_acquire);
                lock.unlock();
                // The thread's shared Impl keeps document/input/MTA and native
                // retirement alive. It cannot publish any more caller work.
                if (deferred) worker.detach();
                else worker.join();
            }
        }
    }
};

PdfDocumentSession::PdfDocumentSession(std::shared_ptr<Impl> impl) : impl_(std::move(impl)) {}
PdfDocumentSession::~PdfDocumentSession() { if (impl_) impl_->Stop(); }

std::shared_ptr<PdfDocumentSession> PdfDocumentSession::Open(
    const std::wstring& path, std::wstring& error, const PdfCancellationProbe& probe) {
    error.clear();
    if (!IsPdfDocumentPath(path)) {
        error = L"不是 PDF 文件";
        return {};
    }
    auto impl = std::make_shared<Impl>(path);
    Impl* raw = impl.get();
    try {
        raw->retirement.onDeferred = [raw]() {
            {
                std::lock_guard<std::mutex> lock(raw->mutex);
                raw->retirement.pending.store(true, std::memory_order_release);
            }
            raw->condition.notify_all();
        };
        raw->worker = std::thread([owner = impl, raw]() {
            struct NotifyExit {
                Impl* state;
                ~NotifyExit() {
                    {
                        std::lock_guard<std::mutex> lock(state->mutex);
                        state->exited = true;
                    }
                    state->condition.notify_all();
                }
            } notifyExit{raw};
            RoScope ro(raw->retirement.onDeferred);
            // Windows.Data.Pdf caches its activation factory in the
            // process-wide C++/WinRT factory cache.  Release the document
            // objects and flush that cache while this worker still owns
            // its initialized MTA; otherwise the cached PDF/DXGI factory
            // can survive into CRT process teardown after its apartment
            // and graphics dependencies have gone away.
            const auto releasePdfWinRt = [raw]() noexcept {
                raw->document = nullptr;
                if (raw->input) { try { raw->input.Close(); } catch (...) {} }
                raw->input = nullptr;
                winrt::clear_factory_cache();
            };
            std::wstring localError;
            bool ok = false;
            if (!ro.usable()) {
                localError = L"Windows PDF 运行时不可用";
            } else {
                ok = OpenPdf(raw->path, raw->input, raw->document, localError, &raw->openCancel, raw->retirement);
            }
            {
                std::lock_guard<std::mutex> lock(raw->mutex);
                raw->openOk = ok;
                raw->openError = localError;
                raw->pageCount = ok && raw->document ? raw->document.PageCount() : 0u;
                raw->ready = true;
            }
            raw->condition.notify_all();
            if (!ok) {
                raw->retirement.Drain();
                releasePdfWinRt();
                return;
            }

            for (;;) {
                std::function<void()> task;
                {
                    std::unique_lock<std::mutex> lock(raw->mutex);
                    raw->condition.wait(lock, [raw] {
                        return raw->stopping || !raw->tasks.empty() ||
                            raw->retirement.pending.load(std::memory_order_acquire);
                    });
                    if ((raw->stopping || raw->retirement.pending.load(std::memory_order_acquire)) &&
                        raw->tasks.empty()) break;
                    task = std::move(raw->tasks.front());
                    raw->tasks.pop_front();
                }
                if (task) task();
            }
            raw->retirement.Drain();
            releasePdfWinRt();
        });
    } catch (...) {
        error = L"无法启动 PDF 文档线程";
        return {};
    }

    {
        std::unique_lock<std::mutex> lock(raw->mutex);
        while (!raw->ready) {
            if (probe && probe()) raw->openCancel.store(true);
            raw->condition.wait_for(lock, std::chrono::milliseconds(25));
        }
        if (!raw->openOk) {
            error = raw->openError.empty() ? L"PDF 文档加载失败" : raw->openError;
            lock.unlock();
            impl->Stop();
            return {};
        }
    }
    return std::shared_ptr<PdfDocumentSession>(new PdfDocumentSession(std::move(impl)));
}

std::shared_ptr<PdfDocumentSession> PdfDocumentSession::Open(
    const std::wstring& path, std::wstring& error, const std::atomic<bool>* cancel) {
    if (!cancel) return Open(path, error, PdfCancellationProbe{});
    return Open(path, error, PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

std::uint32_t PdfDocumentSession::PageCount() const noexcept {
    return impl_ ? impl_->pageCount : 0u;
}

const std::wstring& PdfDocumentSession::Path() const noexcept {
    static const std::wstring empty;
    return impl_ ? impl_->path : empty;
}

bool PdfDocumentSession::PageDescriptor(std::uint32_t pageIndex, PdfPageDescriptor& out,
    std::wstring& error, const PdfCancellationProbe& probe, bool highPriority) {
    out = {};
    error.clear();
    if (!impl_ || pageIndex >= PageCount()) { error = L"PDF 页码无效"; return false; }
    return impl_->Invoke(probe, [this, pageIndex, &out, &error](const std::atomic<bool>* localCancel) {
        if (localCancel && localCancel->load()) { error = L"已取消"; return false; }
        return ReadPageDescriptor(impl_->document, pageIndex, out, error);
    }, highPriority);
}

bool PdfDocumentSession::PageDescriptor(std::uint32_t pageIndex, PdfPageDescriptor& out,
    std::wstring& error, const std::atomic<bool>* cancel, bool highPriority) {
    if (!cancel) return PageDescriptor(pageIndex, out, error, PdfCancellationProbe{}, highPriority);
    return PageDescriptor(pageIndex, out, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), highPriority);
}

bool PdfDocumentSession::RenderPreview(std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& out, std::wstring& error, const PdfCancellationProbe& probe,
    bool highPriority) {
    out.reset();
    error.clear();
    if (!impl_ || pageIndex >= PageCount()) { error = L"PDF 页码无效"; return false; }
    return impl_->Invoke(probe, [this, pageIndex, maximumEdge, &out, &error](const std::atomic<bool>* localCancel) {
        PdfPageDescriptor descriptor{};
        if (!ReadPageDescriptor(impl_->document, pageIndex, descriptor, error)) return false;
        std::uint32_t w = 0u, h = 0u;
        FitLongestEdge(descriptor.widthDip, descriptor.heightDip, maximumEdge, w, h);
        winrt::Windows::Storage::Streams::InMemoryRandomAccessStream rendered;
        if (!RenderPageToMemory(impl_->document, pageIndex, w, h, rendered, error, localCancel, impl_->retirement)) return false;
        return DecodeRenderedPng(rendered, pageIndex, out, error);
    }, highPriority);
}

bool PdfDocumentSession::RenderPreview(std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& out, std::wstring& error, const std::atomic<bool>* cancel,
    bool highPriority) {
    if (!cancel) return RenderPreview(pageIndex, maximumEdge, out, error, PdfCancellationProbe{}, highPriority);
    return RenderPreview(pageIndex, maximumEdge, out, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), highPriority);
}

bool PdfDocumentSession::RenderPreviewRegion(std::uint32_t pageIndex,
    const PdfPageRegionSpec& region, std::shared_ptr<DecodedImage>& out,
    std::wstring& error, const PdfCancellationProbe& probe, bool highPriority) {
    out.reset();
    error.clear();
    if (!impl_ || pageIndex >= PageCount()) { error = L"PDF 页码无效"; return false; }
    if (!region.Valid()) { error = L"PDF 局部渲染区域无效"; return false; }
    return impl_->Invoke(probe, [this, pageIndex, region, &out, &error](const std::atomic<bool>* localCancel) {
        PdfPageDescriptor descriptor{};
        if (!ReadPageDescriptor(impl_->document, pageIndex, descriptor, error)) return false;
        const float rightEdge = region.sourceX + region.sourceW;
        const float bottomEdge = region.sourceY + region.sourceH;
        if (!std::isfinite(rightEdge) || !std::isfinite(bottomEdge)) {
            error = L"PDF 局部渲染区域无效";
            return false;
        }
        const float clampedLeft = std::clamp(region.sourceX, 0.0f, descriptor.widthDip);
        const float clampedTop = std::clamp(region.sourceY, 0.0f, descriptor.heightDip);
        const float clampedRight = std::clamp(rightEdge, 0.0f, descriptor.widthDip);
        const float clampedBottom = std::clamp(bottomEdge, 0.0f, descriptor.heightDip);
        const float clampedW = clampedRight - clampedLeft;
        const float clampedH = clampedBottom - clampedTop;
        if (!(clampedW > 0.0f && clampedH > 0.0f)) {
            error = L"PDF 局部渲染区域超出页面范围";
            return false;
        }
        const winrt::Windows::Foundation::Rect sourceRect{
            clampedLeft, clampedTop, clampedW, clampedH};
        const std::uint32_t width = std::clamp(region.targetWidth, 1u, kPdfPreviewMaxEdge);
        const std::uint32_t height = std::clamp(region.targetHeight, 1u, kPdfPreviewMaxEdge);
        winrt::Windows::Storage::Streams::InMemoryRandomAccessStream rendered;
        if (!RenderPageToMemory(
                impl_->document, pageIndex, width, height, rendered, error, localCancel, impl_->retirement, &sourceRect)) {
            return false;
        }
        return DecodeRenderedPng(rendered, pageIndex, out, error);
    }, highPriority);
}

bool PdfDocumentSession::RenderPreviewRegion(std::uint32_t pageIndex,
    const PdfPageRegionSpec& region, std::shared_ptr<DecodedImage>& out,
    std::wstring& error, const std::atomic<bool>* cancel, bool highPriority) {
    if (!cancel) return RenderPreviewRegion(pageIndex, region, out, error, PdfCancellationProbe{}, highPriority);
    return RenderPreviewRegion(pageIndex, region, out, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), highPriority);
}

bool PdfDocumentSession::RenderPreviewBatch(const std::vector<std::uint32_t>& pageIndices,
    std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>* descriptors,
    std::wstring& error, const PdfCancellationProbe& probe) {
    out.clear();
    if (descriptors) descriptors->clear();
    error.clear();
    if (pageIndices.empty()) return true;
    if (!impl_) { error = L"PDF 文档会话不可用"; return false; }
    return impl_->Invoke(probe, [this, &pageIndices, maximumEdge, &out, descriptors, &error](const std::atomic<bool>* localCancel) {
        out.reserve(pageIndices.size());
        if (descriptors) descriptors->reserve(pageIndices.size());
        for (const auto pageIndex : pageIndices) {
            if (localCancel && localCancel->load(std::memory_order_relaxed)) { error = L"已取消"; return false; }
            if (pageIndex >= impl_->pageCount) continue;
            PdfPageDescriptor descriptor{};
            if (!ReadPageDescriptor(impl_->document, pageIndex, descriptor, error)) return false;
            std::uint32_t w = 0u, h = 0u;
            FitLongestEdge(descriptor.widthDip, descriptor.heightDip, maximumEdge, w, h);
            winrt::Windows::Storage::Streams::InMemoryRandomAccessStream rendered;
            if (!RenderPageToMemory(impl_->document, pageIndex, w, h, rendered, error, localCancel, impl_->retirement)) return false;
            std::shared_ptr<DecodedImage> image;
            if (!DecodeRenderedPng(rendered, pageIndex, image, error)) return false;
            if (descriptors) descriptors->emplace_back(pageIndex, descriptor);
            out.emplace_back(pageIndex, std::move(image));
        }
        return true;
    });
}

bool PdfDocumentSession::RenderPreviewBatch(const std::vector<std::uint32_t>& pageIndices,
    std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::vector<std::pair<std::uint32_t, PdfPageDescriptor>>* descriptors,
    std::wstring& error, const std::atomic<bool>* cancel) {
    if (!cancel) return RenderPreviewBatch(pageIndices, maximumEdge, out, descriptors, error, PdfCancellationProbe{});
    return RenderPreviewBatch(pageIndices, maximumEdge, out, descriptors, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

bool PdfDocumentSession::RenderPng(std::uint32_t pageIndex, const std::wstring& outputPath,
    std::uint32_t targetDpi, std::wstring& error, const PdfCancellationProbe& probe,
    FileIdentityRecord* committedIdentity) {
    error.clear();
    if (!impl_ || pageIndex >= PageCount()) { error = L"PDF 页码无效"; return false; }
    return impl_->Invoke(probe, [this, pageIndex, &outputPath, targetDpi, &error, committedIdentity](const std::atomic<bool>* localCancel) {
        PdfPageDescriptor descriptor{};
        if (!ReadPageDescriptor(impl_->document, pageIndex, descriptor, error)) return false;
        std::uint32_t w = 0u, h = 0u;
        FitDpi(descriptor.widthDip, descriptor.heightDip, targetDpi, w, h);
        winrt::Windows::Storage::Streams::InMemoryRandomAccessStream rendered;
        if (!RenderPageToMemory(impl_->document, pageIndex, w, h, rendered, error, localCancel, impl_->retirement)) return false;
        return CopyRandomAccessStreamToFile(
            rendered, outputPath, error, localCancel, committedIdentity);
    });
}

bool PdfDocumentSession::RenderPng(std::uint32_t pageIndex, const std::wstring& outputPath,
    std::uint32_t targetDpi, std::wstring& error, const std::atomic<bool>* cancel) {
    if (!cancel) return RenderPng(pageIndex, outputPath, targetDpi, error, PdfCancellationProbe{});
    return RenderPng(pageIndex, outputPath, targetDpi, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

bool PdfDocumentSession::RenderPagesPng(
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const PdfCancellationProbe& probe,
    const std::function<void(std::size_t, std::size_t)>& progress) {
    error.clear();
    if (pagesAndOutputs.empty()) return true;
    if (!impl_) { error = L"PDF 文档会话不可用"; return false; }
    return impl_->Invoke(probe, [this, &pagesAndOutputs, targetDpi, &error, &progress](const std::atomic<bool>* localCancel) {
        for (std::size_t i = 0; i < pagesAndOutputs.size(); ++i) {
            if (localCancel && localCancel->load(std::memory_order_relaxed)) { error = L"已取消"; return false; }
            const auto pageIndex = pagesAndOutputs[i].first;
            if (pageIndex >= impl_->pageCount) { error = L"PDF 页码无效"; return false; }
            PdfPageDescriptor descriptor{};
            if (!ReadPageDescriptor(impl_->document, pageIndex, descriptor, error)) return false;
            std::uint32_t w = 0u, h = 0u;
            FitDpi(descriptor.widthDip, descriptor.heightDip, targetDpi, w, h);
            winrt::Windows::Storage::Streams::InMemoryRandomAccessStream rendered;
            if (!RenderPageToMemory(impl_->document, pageIndex, w, h, rendered, error, localCancel, impl_->retirement)) return false;
            if (!CopyRandomAccessStreamToFile(rendered, pagesAndOutputs[i].second, error, localCancel)) return false;
            if (progress) progress(i + 1u, pagesAndOutputs.size());
        }
        return true;
    });
}

bool PdfDocumentSession::RenderPagesPng(
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const std::atomic<bool>* cancel,
    const std::function<void(std::size_t, std::size_t)>& progress) {
    if (!cancel) return RenderPagesPng(pagesAndOutputs, targetDpi, error, PdfCancellationProbe{}, progress);
    return RenderPagesPng(pagesAndOutputs, targetDpi, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), progress);
}

bool IsPdfDocumentPath(const std::wstring& path) noexcept {
    try {
        std::wstring ext = std::filesystem::path(path).extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) {
            return static_cast<wchar_t>(towlower(c));
        });
        return ext == L".pdf";
    } catch (...) {
        return false;
    }
}

bool LoadPdfDocumentDescriptor(const std::wstring& path, PdfDocumentDescriptor& out,
    std::wstring& error, const PdfCancellationProbe& probe) {
    out = {};
    auto session = PdfDocumentSession::Open(path, error, probe);
    if (!session) return false;
    out.path = path;
    out.pages.resize(session->PageCount());
    if (!out.pages.empty()) {
        PdfPageDescriptor first{};
        if (session->PageDescriptor(0u, first, error, probe)) out.pages[0] = first;
        else if (probe && probe()) { out = {}; return false; }
        else error.clear(); // PageCount is still valid; remaining metadata is lazy.
    }
    return true;
}

bool LoadPdfDocumentDescriptor(const std::wstring& path, PdfDocumentDescriptor& out,
    std::wstring& error, const std::atomic<bool>* cancel) {
    if (!cancel) return LoadPdfDocumentDescriptor(path, out, error, PdfCancellationProbe{});
    return LoadPdfDocumentDescriptor(path, out, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

bool RenderPdfPagePreview(const std::wstring& path, std::uint32_t pageIndex,
    std::uint32_t maximumEdge, std::shared_ptr<DecodedImage>& out,
    std::wstring& error, const PdfCancellationProbe& probe) {
    auto session = PdfDocumentSession::Open(path, error, probe);
    return session && session->RenderPreview(pageIndex, maximumEdge, out, error, probe);
}

bool RenderPdfPagePreview(const std::wstring& path, std::uint32_t pageIndex,
    std::uint32_t maximumEdge, std::shared_ptr<DecodedImage>& out,
    std::wstring& error, const std::atomic<bool>* cancel) {
    if (!cancel) return RenderPdfPagePreview(path, pageIndex, maximumEdge, out, error, PdfCancellationProbe{});
    return RenderPdfPagePreview(path, pageIndex, maximumEdge, out, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

bool RenderPdfPagePreviewBatch(const std::wstring& path,
    const std::vector<std::uint32_t>& pageIndices, std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::wstring& error, const PdfCancellationProbe& probe) {
    auto session = PdfDocumentSession::Open(path, error, probe);
    return session && session->RenderPreviewBatch(pageIndices, maximumEdge, out, nullptr, error, probe);
}

bool RenderPdfPagePreviewBatch(const std::wstring& path,
    const std::vector<std::uint32_t>& pageIndices, std::uint32_t maximumEdge,
    std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& out,
    std::wstring& error, const std::atomic<bool>* cancel) {
    if (!cancel) return RenderPdfPagePreviewBatch(path, pageIndices, maximumEdge, out, error, PdfCancellationProbe{});
    return RenderPdfPagePreviewBatch(path, pageIndices, maximumEdge, out, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

bool RenderPdfPagePng(const std::wstring& path, std::uint32_t pageIndex,
    const std::wstring& outputPath, std::uint32_t targetDpi,
    std::wstring& error, const PdfCancellationProbe& probe) {
    auto session = PdfDocumentSession::Open(path, error, probe);
    return session && session->RenderPng(pageIndex, outputPath, targetDpi, error, probe);
}

bool RenderPdfPagePng(const std::wstring& path, std::uint32_t pageIndex,
    const std::wstring& outputPath, std::uint32_t targetDpi,
    std::wstring& error, const std::atomic<bool>* cancel) {
    if (!cancel) return RenderPdfPagePng(path, pageIndex, outputPath, targetDpi, error, PdfCancellationProbe{});
    return RenderPdfPagePng(path, pageIndex, outputPath, targetDpi, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }));
}

bool RenderPdfPagesPng(const std::wstring& path,
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const PdfCancellationProbe& probe,
    const std::function<void(std::size_t, std::size_t)>& progress) {
    auto session = PdfDocumentSession::Open(path, error, probe);
    return session && session->RenderPagesPng(pagesAndOutputs, targetDpi, error, probe, progress);
}

bool RenderPdfPagesPng(const std::wstring& path,
    const std::vector<std::pair<std::uint32_t, std::wstring>>& pagesAndOutputs,
    std::uint32_t targetDpi, std::wstring& error,
    const std::atomic<bool>* cancel,
    const std::function<void(std::size_t, std::size_t)>& progress) {
    if (!cancel) return RenderPdfPagesPng(path, pagesAndOutputs, targetDpi, error, PdfCancellationProbe{}, progress);
    return RenderPdfPagesPng(path, pagesAndOutputs, targetDpi, error,
        PdfCancellationProbe([cancel]() { return cancel->load(std::memory_order_relaxed); }), progress);
}

} // namespace fasticc
