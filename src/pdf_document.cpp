#include "pdf_document.h"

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
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cwctype>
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
constexpr std::uint32_t kPdfPreviewMaxEdge = 4096u;
constexpr std::uint64_t kPdfExportPixelBudget = 64ull * 1024ull * 1024ull;
constexpr std::uint32_t kPdfExportMaxEdge = 12288u;

struct RoScope {
    HRESULT result = RoInitialize(RO_INIT_MULTITHREADED);
    ~RoScope() {
        if (result == S_OK || result == S_FALSE) RoUninitialize();
    }
    bool usable() const noexcept { return SUCCEEDED(result) || result == RPC_E_CHANGED_MODE; }
};

struct WaitEventState {
    HANDLE handle = nullptr;
    WaitEventState() : handle(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~WaitEventState() { if (handle) CloseHandle(handle); }
};

template <typename TAsync>
HRESULT WaitForOperation(const TAsync& operation, DWORD timeoutMilliseconds,
    const std::atomic<bool>* cancel) {
    // The completion delegate may run after a timeout/cancel return. Keep the
    // event alive through the delegate capture instead of closing a raw HANDLE
    // while WinRT can still call SetEvent on it.
    auto event = std::make_shared<WaitEventState>();
    if (!event->handle) return HRESULT_FROM_WIN32(GetLastError());
    try {
        operation.Completed([event](auto const&, auto const&) noexcept {
            if (event && event->handle) SetEvent(event->handle);
        });
    } catch (const winrt::hresult_error& e) {
        return e.code();
    }

    const ULONGLONG deadline = GetTickCount64() + timeoutMilliseconds;
    for (;;) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            try { operation.Cancel(); } catch (...) {}
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            try { operation.Cancel(); } catch (...) {}
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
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

bool OpenPdf(const std::wstring& path,
    winrt::Windows::Storage::Streams::IRandomAccessStream& input,
    winrt::Windows::Data::Pdf::PdfDocument& document,
    std::wstring& error, const std::atomic<bool>* cancel) {
    HRESULT hr = CreateRandomAccessStreamOnFile(path.c_str(), 0u,
        winrt::guid_of<winrt::Windows::Storage::Streams::IRandomAccessStream>(),
        winrt::put_abi(input));
    if (FAILED(hr) || !input) {
        error = L"无法打开 PDF 文件";
        return false;
    }
    try {
        auto load = winrt::Windows::Data::Pdf::PdfDocument::LoadFromStreamAsync(input);
        hr = WaitForOperation(load, kPdfLoadTimeoutMs, cancel);
        if (FAILED(hr)) {
            error = hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? L"已取消" : L"PDF 文档加载失败";
            return false;
        }
        document = load.GetResults();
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
    std::wstring& error, const std::atomic<bool>* cancel) {
    if (!document || pageIndex >= document.PageCount() || width == 0u || height == 0u) return false;
    try {
        auto page = document.GetPage(pageIndex);
        winrt::Windows::Data::Pdf::PdfPageRenderOptions options;
        options.DestinationWidth(width);
        options.DestinationHeight(height);
        auto operation = page.RenderToStreamAsync(rendered, options);
        const HRESULT hr = WaitForOperation(operation, kPdfRenderTimeoutMs, cancel);
        if (FAILED(hr)) {
            error = hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? L"已取消" : L"PDF 页面渲染失败";
            page.Close();
            return false;
        }
        operation.GetResults();
        page.Close();
        rendered.Seek(0u);
        return true;
    } catch (const winrt::hresult_error&) {
        error = L"PDF 页面渲染失败";
        return false;
    }
}

bool DecodeRenderedPng(const winrt::Windows::Storage::Streams::InMemoryRandomAccessStream& rendered,
    std::shared_ptr<DecodedImage>& out, std::wstring& error) {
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
    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    if (stream) stream->Release();
    if (!ok && error.empty()) error = L"PDF 预览解码失败";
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

bool CopyRandomAccessStreamToFile(winrt::Windows::Storage::Streams::InMemoryRandomAccessStream& rendered,
    const std::wstring& outputPath, std::wstring& error) {
    rendered.Seek(0u);
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOverRandomAccessStream(winrt::get_unknown(rendered), IID_PPV_ARGS(&stream))) || !stream) {
        error = L"无法读取 PDF 渲染结果";
        return false;
    }
    std::ofstream out(std::filesystem::path(outputPath), std::ios::binary | std::ios::trunc);
    if (!out) {
        stream->Release();
        error = L"无法创建临时 PNG";
        return false;
    }
    std::array<char, 64 * 1024> buffer{};
    bool ok = true;
    for (;;) {
        ULONG read = 0;
        const HRESULT hr = stream->Read(buffer.data(), static_cast<ULONG>(buffer.size()), &read);
        if (FAILED(hr)) { ok = false; break; }
        if (read) out.write(buffer.data(), read);
        if (!out.good()) { ok = false; break; }
        if (read == 0 || hr == S_FALSE) break;
    }
    stream->Release();
    if (!ok) {
        error = L"写入临时 PNG 失败";
        return false;
    }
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
            if (stopping) return false;
            if (highPriority) tasks.push_front(std::move(task));
            else tasks.push_back(std::move(task));
        }
        condition.notify_one();
        return true;
    }

    bool Invoke(const PdfCancellationProbe& probe,
        std::function<bool(const std::atomic<bool>*)> work,
        bool highPriority = false) {
        auto localCancel = std::make_shared<std::atomic<bool>>(false);
        auto promise = std::make_shared<std::promise<bool>>();
        auto future = promise->get_future();
        if (!Enqueue([localCancel, promise, work = std::move(work)]() mutable {
                bool value = false;
                try { value = work(localCancel.get()); } catch (...) { value = false; }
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
            else worker.join();
        }
    }
};

PdfDocumentSession::PdfDocumentSession(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
PdfDocumentSession::~PdfDocumentSession() { if (impl_) impl_->Stop(); }

std::shared_ptr<PdfDocumentSession> PdfDocumentSession::Open(
    const std::wstring& path, std::wstring& error, const PdfCancellationProbe& probe) {
    error.clear();
    if (!IsPdfDocumentPath(path)) {
        error = L"不是 PDF 文件";
        return {};
    }
    auto impl = std::make_unique<Impl>(path);
    Impl* raw = impl.get();
    try {
        raw->worker = std::thread([raw]() {
            RoScope ro;
            std::wstring localError;
            bool ok = false;
            if (!ro.usable()) {
                localError = L"Windows PDF 运行时不可用";
            } else {
                ok = OpenPdf(raw->path, raw->input, raw->document, localError, &raw->openCancel);
            }
            {
                std::lock_guard<std::mutex> lock(raw->mutex);
                raw->openOk = ok;
                raw->openError = localError;
                raw->pageCount = ok && raw->document ? raw->document.PageCount() : 0u;
                raw->ready = true;
            }
            raw->condition.notify_all();
            if (!ok) return;

            for (;;) {
                std::function<void()> task;
                {
                    std::unique_lock<std::mutex> lock(raw->mutex);
                    raw->condition.wait(lock, [raw] { return raw->stopping || !raw->tasks.empty(); });
                    if (raw->stopping && raw->tasks.empty()) break;
                    task = std::move(raw->tasks.front());
                    raw->tasks.pop_front();
                }
                if (task) task();
            }
            raw->document = nullptr;
            raw->input = nullptr;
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
        if (!RenderPageToMemory(impl_->document, pageIndex, w, h, rendered, error, localCancel)) return false;
        return DecodeRenderedPng(rendered, out, error);
    }, highPriority);
}

bool PdfDocumentSession::RenderPreview(std::uint32_t pageIndex, std::uint32_t maximumEdge,
    std::shared_ptr<DecodedImage>& out, std::wstring& error, const std::atomic<bool>* cancel,
    bool highPriority) {
    if (!cancel) return RenderPreview(pageIndex, maximumEdge, out, error, PdfCancellationProbe{}, highPriority);
    return RenderPreview(pageIndex, maximumEdge, out, error,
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
            if (!RenderPageToMemory(impl_->document, pageIndex, w, h, rendered, error, localCancel)) return false;
            std::shared_ptr<DecodedImage> image;
            if (!DecodeRenderedPng(rendered, image, error)) return false;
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
    std::uint32_t targetDpi, std::wstring& error, const PdfCancellationProbe& probe) {
    error.clear();
    if (!impl_ || pageIndex >= PageCount()) { error = L"PDF 页码无效"; return false; }
    return impl_->Invoke(probe, [this, pageIndex, &outputPath, targetDpi, &error](const std::atomic<bool>* localCancel) {
        PdfPageDescriptor descriptor{};
        if (!ReadPageDescriptor(impl_->document, pageIndex, descriptor, error)) return false;
        std::uint32_t w = 0u, h = 0u;
        FitDpi(descriptor.widthDip, descriptor.heightDip, targetDpi, w, h);
        winrt::Windows::Storage::Streams::InMemoryRandomAccessStream rendered;
        if (!RenderPageToMemory(impl_->document, pageIndex, w, h, rendered, error, localCancel)) return false;
        return CopyRandomAccessStreamToFile(rendered, outputPath, error);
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
            if (!RenderPageToMemory(impl_->document, pageIndex, w, h, rendered, error, localCancel)) return false;
            if (!CopyRandomAccessStreamToFile(rendered, pagesAndOutputs[i].second, error)) return false;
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
