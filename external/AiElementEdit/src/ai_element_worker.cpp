#include "ai_element_worker.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <objbase.h>
#include <system_error>

namespace qiewer::aiedit::detail {
namespace {
std::wstring UniqueToken() {
    static std::atomic<std::uint64_t> seq{0};
    return std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()) +
        L"_" + std::to_wstring(seq.fetch_add(1, std::memory_order_relaxed));
}

std::filesystem::path UniquePngPath(const std::filesystem::path& directory, const std::wstring& stem) {
    std::filesystem::path candidate = directory / (stem + L".png");
    for (unsigned int suffix = 2; std::filesystem::exists(candidate); ++suffix) {
        candidate = directory / (stem + L" (" + std::to_wstring(suffix) + L").png");
    }
    return candidate;
}
}

AiElementWorker::AiElementWorker(HWND target, std::uint64_t sessionGeneration)
    : target_(target), sessionGeneration_(sessionGeneration), thread_([this]{ ThreadMain(); }) {}

AiElementWorker::~AiElementWorker() { Stop(); }

void AiElementWorker::Stop() {
    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!stop_) {
            stop_ = true;
            jobs_.clear();
            notify = true;
        }
    }
    stopIndex_.store(true, std::memory_order_release);
    if (notify) {
        ++renderGeneration_;
        cv_.notify_all();
    }
    if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id()) thread_.join();
    if (indexThread_.joinable() && indexThread_.get_id() != std::this_thread::get_id()) indexThread_.join();
}

void AiElementWorker::DetachTarget() noexcept {
    std::lock_guard<std::mutex> lock(postMutex_);
    target_.store(nullptr, std::memory_order_release);
    ++renderGeneration_;
}

void AiElementWorker::CancelQueuedPreviews() {
    std::lock_guard<std::mutex> lock(mutex_);
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), [](const Job& job) {
        return job.kind == JobKind::Preview;
    }), jobs_.end());
}

void AiElementWorker::Enqueue(std::function<void()> job, JobKind kind) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stop_) return;
        if (kind == JobKind::Preview) {
            jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), [](const Job& queued) {
                return queued.kind == JobKind::Preview;
            }), jobs_.end());
        }
        jobs_.push_back(Job{kind, std::move(job)});
    }
    cv_.notify_one();
}

void AiElementWorker::ThreadMain() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this]{ return stop_ || !jobs_.empty(); });
            if (stop_ && jobs_.empty()) break;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        try { if (job.fn) job.fn(); } catch (...) {}
    }
    document_.reset();
    if (SUCCEEDED(com)) CoUninitialize();
}

void AiElementWorker::Open(const std::wstring& path, std::uint32_t previewEdge) {
    (void)previewEdge;
    Enqueue([this, path] {
        auto result = std::make_unique<AiOpenResult>();
        result->sessionGeneration = sessionGeneration_;
        try {
            std::wstring error;
            auto doc = AiElementDocument::Open(path, error);
            if (!doc) {
                result->error = std::move(error);
                PostOpen(std::move(result));
                return;
            }
            result->snapshot = doc->Snapshot();
            // The render document contains only page metadata at this point.
            // This is intentional: PDFium can paint the authoritative vector
            // page immediately without waiting for a potentially pathological
            // Illustrator Form tree to be indexed.
            document_ = std::move(doc);
        } catch (...) {
            result->error = L"AI 元素解析发生异常，未能完成文档读取";
        }
        const bool opened = result->error.empty() && !result->snapshot.pages.empty();
        PostOpen(std::move(result));
        if (opened) StartElementIndex(path);
    });
}

void AiElementWorker::StartElementIndex(const std::wstring& path) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stop_) return;
    }
    if (indexThread_.joinable()) indexThread_.join();
    stopIndex_.store(false, std::memory_order_release);
    const std::uint64_t generation = sessionGeneration_;
    indexThread_ = std::thread([this, generation, path] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        // Keep the vector first-frame lane ahead of expensive object enumeration without
        // creating an unowned detached thread. Stop() can interrupt this grace period.
        for (int i = 0; i < 12 && !stopIndex_.load(std::memory_order_acquire); ++i) Sleep(10);
        if (!stopIndex_.load(std::memory_order_acquire)) {
            auto result = std::make_unique<AiIndexResult>();
            result->sessionGeneration = generation;
            try {
                result->document = AiElementDocument::Open(path, result->error, true);
                if (result->document) result->snapshot = result->document->Snapshot();
            } catch (...) {
                result->error = L"AI 元素索引发生异常";
            }
            if (!stopIndex_.load(std::memory_order_acquire)) PostIndex(std::move(result));
        }
        if (SUCCEEDED(com)) CoUninitialize();
    });
}

void AiElementWorker::AdoptIndexedDocument(std::unique_ptr<AiElementDocument> document) {
    if (!document) return;
    auto shared = std::shared_ptr<AiElementDocument>(document.release());
    Enqueue([this, shared = std::move(shared)]() mutable {
        document_ = std::move(shared);
    });
}

void AiElementWorker::SetVisibility(std::uint32_t pageIndex, std::uint64_t id, bool visible) {
    Enqueue([this, pageIndex, id, visible] {
        if (document_) document_->SetVisibility(pageIndex, id, visible);
    });
}

void AiElementWorker::SetAdjustment(std::uint32_t pageIndex, std::uint64_t id,
    const AiElementAdjustment& adjustment) {
    Enqueue([this, pageIndex, id, adjustment] {
        if (document_) document_->SetAdjustment(pageIndex, id, adjustment);
    });
}

void AiElementWorker::SetFillColor(std::uint32_t pageIndex, std::uint64_t id, const AiColorRgba8& color) {
    Enqueue([this, pageIndex, id, color] {
        if (document_) document_->SetFillColor(pageIndex, id, color);
    });
}

void AiElementWorker::SetFillColors(std::uint32_t pageIndex,
    std::vector<std::pair<std::uint64_t, AiColorRgba8>> colors) {
    Enqueue([this, pageIndex, colors = std::move(colors)] {
        if (document_) document_->SetFillColors(pageIndex, colors);
    });
}

void AiElementWorker::TransformElements(std::uint64_t transactionGeneration, std::uint32_t pageIndex,
    std::vector<std::uint64_t> ids, double a, double b, double c, double d, double e, double f) {
    ++renderGeneration_;
    CancelQueuedPreviews();
    Enqueue([this, transactionGeneration, pageIndex, ids = std::move(ids), a, b, c, d, e, f] {
        auto result = std::make_unique<AiTransformResult>();
        result->sessionGeneration = sessionGeneration_;
        result->transactionGeneration = transactionGeneration;
        result->pageIndex = pageIndex;
        result->roots = ids;
        result->a = a; result->b = b; result->c = c; result->d = d; result->e = e; result->f = f;
        result->success = false;

        if (document_) {
            result->success = document_->TransformElements(pageIndex, ids, a, b, c, d, e, f);
            if (!result->success) {
                result->error = L"变换操作失败";
            }
        } else {
            result->error = L"文档不可用";
        }
        PostTransform(std::move(result));
    });
}


void AiElementWorker::CancelPreview() {
    ++renderGeneration_;
    CancelQueuedPreviews();
}

std::uint64_t AiElementWorker::RequestPreview(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
    std::uint32_t pagePixelWidth,
    std::uint32_t pagePixelHeight, std::uint32_t viewX, std::uint32_t viewY,
    std::uint32_t viewWidth, std::uint32_t viewHeight) {
    const std::uint64_t generation = renderGeneration_.fetch_add(1, std::memory_order_acq_rel) + 1;
    Enqueue([this, pageIndex, workspaceBounds, pagePixelWidth, pagePixelHeight, viewX, viewY, viewWidth, viewHeight, generation] {
        if (!document_ || generation != renderGeneration_.load(std::memory_order_acquire)) return;
        auto result = std::make_unique<AiPreviewResult>();
        result->sessionGeneration = sessionGeneration_;
        result->renderGeneration = generation;
        result->pageIndex = pageIndex;
        result->pagePixelWidth = pagePixelWidth;
        result->pagePixelHeight = pagePixelHeight;
        result->viewX = viewX;
        result->viewY = viewY;
        result->viewWidth = viewWidth;
        result->viewHeight = viewHeight;
        document_->RenderViewport(pageIndex, workspaceBounds, pagePixelWidth, pagePixelHeight, viewX, viewY,
            viewWidth, viewHeight, result->preview, result->error, &renderGeneration_, generation);
        if (generation != renderGeneration_.load(std::memory_order_acquire)) return;
        PostPreview(std::move(result));
    }, JobKind::Preview);
    return generation;
}

void AiElementWorker::ExportMerged(std::uint32_t pageIndex, std::vector<std::uint64_t> ids,
    std::uint32_t dpi, std::wstring outputPath) {
    ++renderGeneration_;
    CancelQueuedPreviews();
    Enqueue([this, pageIndex, ids = std::move(ids), dpi, outputPath = std::move(outputPath)]() mutable {
        auto result = std::make_unique<AiExportResult>();
        result->sessionGeneration = sessionGeneration_;
        if (!document_) result->error = L"AI 元素文档尚未准备好";
        else if (document_->SaveSelectionPng(pageIndex, ids, dpi, outputPath, result->error))
            result->paths.push_back(outputPath);
        PostExport(std::move(result));
    });
}

void AiElementWorker::ExportSeparate(std::uint32_t pageIndex, std::vector<std::uint64_t> ids,
    std::uint32_t dpi, std::wstring outputDirectory) {
    ++renderGeneration_;
    CancelQueuedPreviews();
    Enqueue([this, pageIndex, ids = std::move(ids), dpi, outputDirectory = std::move(outputDirectory)]() mutable {
        auto result = std::make_unique<AiExportResult>();
        result->sessionGeneration = sessionGeneration_;
        if (!document_) {
            result->error = L"AI 元素文档尚未准备好";
            PostExport(std::move(result)); return;
        }
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(outputDirectory), ec);
        if (ec) {
            result->error = L"无法创建导出目录";
            PostExport(std::move(result)); return;
        }
        for (const auto id : ids) {
            const std::filesystem::path out = UniquePngPath(
                std::filesystem::path(outputDirectory), ElementFileStem(pageIndex, id));
            std::wstring error;
            if (!document_->SaveSelectionPng(pageIndex, {id}, dpi, out.wstring(), error)) {
                result->error = error.empty() ? L"AI 元素批量导出失败" : error;
                break;
            }
            result->paths.push_back(out.wstring());
        }
        PostExport(std::move(result));
    });
}

void AiElementWorker::PreparePhotoshop(std::uint32_t pageIndex, std::vector<std::uint64_t> ids,
    std::uint32_t dpi) {
    ++renderGeneration_;
    CancelQueuedPreviews();
    Enqueue([this, pageIndex, ids = std::move(ids), dpi]() mutable {
        auto result = std::make_unique<AiExportResult>();
        result->sessionGeneration = sessionGeneration_;
        result->photoshop = true;
        if (!document_) {
            result->error = L"AI 元素文档尚未准备好";
            PostExport(std::move(result)); return;
        }
        const auto directory = MakePhotoshopTempDirectory();
        result->tempDirectory = directory.wstring();
        std::error_code ec;
        std::filesystem::create_directories(directory, ec);
        if (ec) {
            result->error = L"无法创建 Photoshop 临时目录";
            PostExport(std::move(result)); return;
        }
        for (const auto id : ids) {
            const auto out = UniquePngPath(directory, ElementFileStem(pageIndex, id));
            std::wstring error;
            if (!document_->SaveSelectionPng(pageIndex, {id}, dpi, out.wstring(), error)) {
                result->error = error.empty() ? L"AI 元素发送 Photoshop 前渲染失败" : error;
                break;
            }
            result->paths.push_back(out.wstring());
        }
        if (!result->error.empty() || result->paths.empty()) {
            std::error_code removeError;
            std::filesystem::remove_all(directory, removeError);
            result->paths.clear();
            result->tempDirectory.clear();
        }
        PostExport(std::move(result));
    });
}

void AiElementWorker::PostOpen(std::unique_ptr<AiOpenResult> result) {
    std::lock_guard<std::mutex> lock(postMutex_);
    const HWND target = target_.load(std::memory_order_acquire);
    if (!result || !target || !IsWindow(target) || !PostMessageW(target, kMessageAiOpenReady, 0,
        reinterpret_cast<LPARAM>(result.get()))) return;
    result.release();
}

void AiElementWorker::PostPreview(std::unique_ptr<AiPreviewResult> result) {
    std::lock_guard<std::mutex> lock(postMutex_);
    const HWND target = target_.load(std::memory_order_acquire);
    if (!result || !target || !IsWindow(target) || !PostMessageW(target, kMessageAiPreviewReady, 0,
        reinterpret_cast<LPARAM>(result.get()))) return;
    result.release();
}

void AiElementWorker::PostExport(std::unique_ptr<AiExportResult> result) {
    std::lock_guard<std::mutex> lock(postMutex_);
    const HWND target = target_.load(std::memory_order_acquire);
    if (!result || !target || !IsWindow(target) || !PostMessageW(target, kMessageAiExportReady, 0,
        reinterpret_cast<LPARAM>(result.get()))) return;
    result.release();
}

void AiElementWorker::PostIndex(std::unique_ptr<AiIndexResult> result) {
    if (!result) return;
    std::lock_guard<std::mutex> lock(postMutex_);
    const HWND target = target_.load(std::memory_order_acquire);
    if (!target || !IsWindow(target) || !PostMessageW(target, kMessageAiIndexReady, 0,
        reinterpret_cast<LPARAM>(result.get()))) return;
    result.release();
}

void AiElementWorker::PostTransform(std::unique_ptr<AiTransformResult> result) {
    if (!result) return;
    std::lock_guard<std::mutex> lock(postMutex_);
    const HWND target = target_.load(std::memory_order_acquire);
    if (!target || !IsWindow(target) || !PostMessageW(target, kMessageAiTransformReady, 0,
        reinterpret_cast<LPARAM>(result.get()))) return;
    result.release();
}

std::wstring AiElementWorker::SanitizeFileStem(std::wstring value) {
    for (auto& c : value) {
        if (c == L'<' || c == L'>' || c == L':' || c == L'"' || c == L'/' || c == L'\\' ||
            c == L'|' || c == L'?' || c == L'*') c = L'_';
    }
    while (!value.empty() && (value.back() == L'.' || value.back() == L' ')) value.pop_back();
    if (value.empty()) value = L"元素";
    if (value.size() > 80) value.resize(80);
    return value;
}

std::wstring AiElementWorker::ElementFileStem(std::uint32_t pageIndex, std::uint64_t id) const {
    std::wstring base = L"AI_画板" + std::to_wstring(pageIndex + 1) + L"_元素" + std::to_wstring(id);
    if (document_ && pageIndex < document_->Snapshot().pages.size()) {
        for (const auto& element : document_->Snapshot().pages[pageIndex].elements) {
            if (element.id == id) {
                base = L"AI_画板" + std::to_wstring(pageIndex + 1) + L"_" + element.name;
                break;
            }
        }
    }
    return SanitizeFileStem(base);
}

void AiElementWorker::CleanupOldTempDirectories(const std::filesystem::path& root) {
    std::error_code ec;
    if (!std::filesystem::exists(root, ec)) return;
    const auto now = std::filesystem::file_time_type::clock::now();
    for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        const auto stamp = it->last_write_time(ec);
        if (ec) { ec.clear(); continue; }
        if (now - stamp > std::chrono::hours(24)) {
            std::error_code removeError;
            std::filesystem::remove_all(it->path(), removeError);
        }
    }
}

std::filesystem::path AiElementWorker::MakePhotoshopTempDirectory() {
    std::array<wchar_t, MAX_PATH + 1> temp{};
    const DWORD n = GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
    std::filesystem::path root = n > 0 && n < temp.size()
        ? std::filesystem::path(temp.data()) : std::filesystem::temp_directory_path();
    root /= L"Qiewer";
    root /= L"AiPhotoshop";
    CleanupOldTempDirectories(root);
    return root / UniqueToken();
}

} // namespace qiewer::aiedit::detail
