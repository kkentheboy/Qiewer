#include "ai_element_worker.h"
#include "../../../src/file_commit_transaction.h"
#include "../../../src/performance_metrics.h"
#include <algorithm>
#include <array>
#include <filesystem>
#include <objbase.h>
#include <optional>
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

bool IsPublishCollision(unsigned long errorCode) noexcept {
    return errorCode == ERROR_FILE_EXISTS || errorCode == ERROR_ALREADY_EXISTS;
}

void AppendExportArtifactDiagnostics(
    const AiExportFileResult& artifact, AiExportResult& result) {
    if (!artifact.retainedStagePath.empty())
        result.retainedPaths.push_back(artifact.retainedStagePath);
    if (!artifact.recoveryPath.empty())
        result.retainedPaths.push_back(artifact.recoveryPath);
    if (artifact.retainedStageIdentityUnknown) {
        if (!result.warning.empty()) result.warning += L" · ";
        result.warning += L"暂存路径对象身份无法确认，仅保留路径供诊断";
    }
}

void AppendExportArtifactWarning(
    const AiExportFileResult& artifact, AiExportResult& result) {
    if (artifact.warning.empty()) return;
    if (!result.warning.empty()) result.warning += L" · ";
    result.warning += artifact.warning;
}

void AppendRetainedPathsToError(AiExportResult& result) {
    if (result.retainedPaths.empty()) return;
    std::wstring& message = result.error.empty() ? result.warning : result.error;
    if (!message.empty()) message += L" · ";
    message += L"已保留暂存/恢复对象：";
    for (std::size_t i = 0; i < result.retainedPaths.size(); ++i) {
        if (i != 0u) message += L"；";
        message += result.retainedPaths[i];
    }
}

AiExportTarget NewExportTarget(const std::filesystem::path& path) {
    AiExportTarget target;
    target.destination = path.wstring();
    return target;
}

std::size_t AiSnapshotElementCount(const AiDocumentSnapshot& snapshot) noexcept {
    std::size_t count = 0;
    for (const auto& page : snapshot.pages) count += page.elements.size();
    return count;
}

std::wstring AiMetricContext(std::uint64_t sessionGeneration, const wchar_t* phase,
    std::uint64_t renderGeneration = 0, std::uint32_t pageIndex = 0,
    std::size_t pages = 0, std::uint32_t width = 0, std::uint32_t height = 0,
    std::size_t elements = 0, std::uint32_t dpi = 0,
    std::uint32_t viewX = 0, std::uint32_t viewY = 0,
    std::uint32_t viewWidth = 0, std::uint32_t viewHeight = 0) noexcept {
    if (!fasticc::PerformanceMetrics::Global().EventSinkEnabled()) return {};
    try {
        std::wstring context = L"session=";
        context += std::to_wstring(sessionGeneration);
        context += L" phase=";
        context += phase;
        context += L" render=";
        context += std::to_wstring(renderGeneration);
        context += L" page=";
        context += std::to_wstring(pageIndex);
        context += L" pages=";
        context += std::to_wstring(pages);
        context += L" width=";
        context += std::to_wstring(width);
        context += L" height=";
        context += std::to_wstring(height);
        context += L" elements=";
        context += std::to_wstring(elements);
        context += L" dpi=";
        context += std::to_wstring(dpi);
        context += L" view_x=";
        context += std::to_wstring(viewX);
        context += L" view_y=";
        context += std::to_wstring(viewY);
        context += L" view_width=";
        context += std::to_wstring(viewWidth);
        context += L" view_height=";
        context += std::to_wstring(viewHeight);
        return context;
    } catch (...) {
        return {};
    }
}
}

AiElementWorker::AiElementWorker(HWND target, std::uint64_t sessionGeneration,
    std::shared_ptr<AiExportMailbox> exportMailbox)
    : target_(target), sessionGeneration_(sessionGeneration),
      exportMailbox_(std::move(exportMailbox)), thread_([this]{ ThreadMain(); }) {}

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
    // The queue mutex is released before either join. The worker may be in a
    // guarded PDFium render, and the index thread may be in a guarded load;
    // neither join is allowed to wait while producers need mutex_.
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
        // Document/PDFium work runs after mutex_ is released. This keeps
        // queue producers and Stop() independent of the runtime execution lane.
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
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::AiOpen,
                AiMetricContext(sessionGeneration_, L"open"));
            try {
                std::wstring error;
                auto doc = AiElementDocument::Open(path, error);
                if (!doc) {
                    result->error = std::move(error);
                } else {
                    result->snapshot = doc->Snapshot();
                    // The render document contains only page metadata at this point.
                    // This is intentional: PDFium can paint the authoritative vector
                    // page immediately without waiting for a potentially pathological
                    // Illustrator Form tree to be indexed.
                    document_ = std::move(doc);
                }
            } catch (...) {
                result->error = L"AI 元素解析发生异常，未能完成文档读取";
            }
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
    if (indexThread_.joinable()) {
        // Cancel the previous index before joining it; do this outside mutex_
        // so a PDFium operation cannot block the worker queue.
        stopIndex_.store(true, std::memory_order_release);
        indexThread_.join();
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stop_) return;
    }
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
            {
                fasticc::ScopedPerformanceStage timing(
                    fasticc::PerformanceStage::AiElementIndex,
                    AiMetricContext(generation, L"index"));
                try {
                    result->document = AiElementDocument::Open(path, result->error, true);
                    if (result->document) result->snapshot = result->document->Snapshot();
                } catch (...) {
                    result->error = L"AI 元素索引发生异常";
                }
            }
            if (!stopIndex_.load(std::memory_order_acquire)) {
                PostIndex(std::move(result));
            } else {
                const auto context = AiMetricContext(
                    generation, L"index", 0, 0, result->snapshot.pages.size(), 0, 0,
                    AiSnapshotElementCount(result->snapshot));
                fasticc::PerformanceMetrics::Global().EmitEvent(
                    fasticc::PerformanceStage::AiElementIndex, context, L"discard");
            }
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
        if (document_) {
            PdfiumExecutionGuard execution;
            document_->SetVisibility(pageIndex, id, visible);
        }
    });
}

void AiElementWorker::SetAdjustment(std::uint32_t pageIndex, std::uint64_t id,
    const AiElementAdjustment& adjustment) {
    Enqueue([this, pageIndex, id, adjustment] {
        if (document_) {
            PdfiumExecutionGuard execution;
            document_->SetAdjustment(pageIndex, id, adjustment);
        }
    });
}

void AiElementWorker::SetFillColor(std::uint32_t pageIndex, std::uint64_t id, const AiColorRgba8& color) {
    Enqueue([this, pageIndex, id, color] {
        if (document_) {
            PdfiumExecutionGuard execution;
            document_->SetFillColor(pageIndex, id, color);
        }
    });
}

void AiElementWorker::SetFillColors(std::uint32_t pageIndex,
    std::vector<std::pair<std::uint64_t, AiColorRgba8>> colors) {
    Enqueue([this, pageIndex, colors = std::move(colors)] {
        if (document_) {
            PdfiumExecutionGuard execution;
            document_->SetFillColors(pageIndex, colors);
        }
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
            PdfiumExecutionGuard execution;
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
        const auto context = AiMetricContext(sessionGeneration_, L"preview", generation, pageIndex,
            0, pagePixelWidth, pagePixelHeight, 0, 0, viewX, viewY, viewWidth, viewHeight);
        const wchar_t* outcome = L"discard";
        std::unique_ptr<AiPreviewResult> result;
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::AiRender, context);
            if (document_ && generation == renderGeneration_.load(std::memory_order_acquire)) {
                result = std::make_unique<AiPreviewResult>();
                result->sessionGeneration = sessionGeneration_;
                result->renderGeneration = generation;
                result->pageIndex = pageIndex;
                result->pagePixelWidth = pagePixelWidth;
                result->pagePixelHeight = pagePixelHeight;
                result->viewX = viewX;
                result->viewY = viewY;
                result->viewWidth = viewWidth;
                result->viewHeight = viewHeight;
                {
                    // The public retained renderer can build its neutral shadow
                    // before falling back to the legacy path, so serialize the
                    // whole document entry point as one PDFium execution.
                    PdfiumExecutionGuard execution;
                    document_->RenderViewport(pageIndex, workspaceBounds, pagePixelWidth, pagePixelHeight,
                        viewX, viewY, viewWidth, viewHeight, result->preview, result->error,
                        &renderGeneration_, generation);
                }
                outcome = result->error.empty() && !result->preview.Empty() ? L"success" : L"failure";
                if (generation != renderGeneration_.load(std::memory_order_acquire)) {
                    result.reset();
                    outcome = L"discard";
                }
            }
        }
        fasticc::PerformanceMetrics::Global().EmitEvent(
            fasticc::PerformanceStage::AiRender, context, outcome);
        if (result) PostPreview(std::move(result));
    }, JobKind::Preview);
    return generation;
}

void AiElementWorker::ExportMerged(std::uint32_t pageIndex, std::vector<std::uint64_t> ids,
    std::uint32_t dpi, AiExportTarget target) {
    const std::uint64_t generation = ++renderGeneration_;
    CancelQueuedPreviews();
    Enqueue([this, pageIndex, ids = std::move(ids), dpi, generation,
        target = std::move(target)]() mutable {
        auto result = std::make_unique<AiExportResult>();
        result->sessionGeneration = sessionGeneration_;
        if (!document_) result->error = L"AI 元素文档尚未准备好";
        else if (generation != renderGeneration_.load(std::memory_order_acquire))
            result->error = L"AI PNG 导出已取消";
        else {
            AiExportFileResult artifact;
            if (document_->SaveSelectionPng(pageIndex, ids, dpi, target, &artifact, result->error,
                &renderGeneration_, generation)) {
                result->paths.push_back(artifact.committedPath.empty()
                    ? target.destination : artifact.committedPath);
                AppendExportArtifactWarning(artifact, *result);
            } else {
                AppendExportArtifactDiagnostics(artifact, *result);
            }
        }
        AppendRetainedPathsToError(*result);
        PostExport(std::move(result));
    });
}

void AiElementWorker::ExportSeparate(std::uint32_t pageIndex, std::vector<std::uint64_t> ids,
    std::uint32_t dpi, std::wstring outputDirectory) {
    const std::uint64_t generation = ++renderGeneration_;
    CancelQueuedPreviews();
    Enqueue([this, pageIndex, ids = std::move(ids), dpi, generation,
        outputDirectory = std::move(outputDirectory)]() mutable {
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
            if (generation != renderGeneration_.load(std::memory_order_acquire)) {
                result->error = L"AI 元素导出已取消";
                break;
            }
            bool committed = false;
            std::wstring lastError;
            for (unsigned int attempt = 0u; attempt != 3u && !committed; ++attempt) {
                const std::filesystem::path out = UniquePngPath(
                    std::filesystem::path(outputDirectory), ElementFileStem(pageIndex, id));
                std::wstring error;
                AiExportFileResult artifact;
                if (document_->SaveSelectionPng(
                    pageIndex, {id}, dpi, NewExportTarget(out), &artifact, error,
                    &renderGeneration_, generation)) {
                    result->paths.push_back(artifact.committedPath.empty()
                        ? out.wstring() : artifact.committedPath);
                    AppendExportArtifactWarning(artifact, *result);
                    committed = true;
                    break;
                }
                AppendExportArtifactDiagnostics(artifact, *result);
                lastError = error;
                if (!IsPublishCollision(artifact.errorCode)) break;
            }
            if (!committed) {
                result->error = lastError.empty() ? L"AI 元素批量导出失败" : lastError;
                break;
            }
        }
        AppendRetainedPathsToError(*result);
        PostExport(std::move(result));
    });
}

void AiElementWorker::PreparePhotoshop(std::uint32_t pageIndex, std::vector<std::uint64_t> ids,
    std::uint32_t dpi) {
    const std::uint64_t generation = ++renderGeneration_;
    CancelQueuedPreviews();
    Enqueue([this, pageIndex, ids = std::move(ids), dpi, generation]() mutable {
        auto result = std::make_unique<AiExportResult>();
        result->sessionGeneration = sessionGeneration_;
        result->photoshop = true;
        if (!document_) {
            result->error = L"AI 元素文档尚未准备好";
            PostExport(std::move(result)); return;
        }
        if (generation != renderGeneration_.load(std::memory_order_acquire)) {
            result->error = L"AI 元素发送 Photoshop 前已取消";
            PostExport(std::move(result)); return;
        }
        const auto directory = MakePhotoshopTempDirectory();
        result->tempDirectory = directory.wstring();
        std::error_code ec;
        std::filesystem::create_directories(directory, ec);
        if (ec) {
            result->error = L"无法创建 Photoshop 临时目录 · Photoshop 暂存目录已保留：" +
                result->tempDirectory;
            PostExport(std::move(result)); return;
        }
        for (const auto id : ids) {
            if (generation != renderGeneration_.load(std::memory_order_acquire)) {
                result->error = L"AI 元素发送 Photoshop 前已取消";
                break;
            }
            bool committed = false;
            std::wstring lastError;
            for (unsigned int attempt = 0u; attempt != 3u && !committed; ++attempt) {
                const auto out = UniquePngPath(directory, ElementFileStem(pageIndex, id));
                std::wstring error;
                AiExportFileResult artifact;
                if (document_->SaveSelectionPng(
                    pageIndex, {id}, dpi, NewExportTarget(out), &artifact, error,
                    &renderGeneration_, generation)) {
                    result->paths.push_back(artifact.committedPath.empty()
                        ? out.wstring() : artifact.committedPath);
                    AppendExportArtifactWarning(artifact, *result);
                    committed = true;
                    break;
                }
                AppendExportArtifactDiagnostics(artifact, *result);
                lastError = error;
                if (!IsPublishCollision(artifact.errorCode)) break;
            }
            if (!committed) {
                result->error = lastError.empty()
                    ? L"AI 元素发送 Photoshop 前渲染失败" : lastError;
                break;
            }
        }
        if (result->paths.empty() && result->error.empty())
            result->error = L"AI 元素发送 Photoshop 前没有可发布的 PNG";
        AppendRetainedPathsToError(*result);
        if (!result->error.empty() && !result->tempDirectory.empty())
            result->error += L" · Photoshop 暂存目录已保留：" + result->tempDirectory;
        PostExport(std::move(result));
    });
}

void AiElementWorker::PostOpen(std::unique_ptr<AiOpenResult> result) {
    const auto context = result
        ? AiMetricContext(result->sessionGeneration, L"post_open", 0, 0,
            result->snapshot.pages.size(), result->preview.width, result->preview.height,
            AiSnapshotElementCount(result->snapshot))
        : AiMetricContext(sessionGeneration_, L"post_open");
    const wchar_t* outcome = L"failed_null";
    {
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::AiResultPost, context);
        if (result) {
            bool posted = false;
            {
                std::lock_guard<std::mutex> lock(postMutex_);
                const HWND target = target_.load(std::memory_order_acquire);
                posted = target && IsWindow(target) && PostMessageW(target, kMessageAiOpenReady, 0,
                    reinterpret_cast<LPARAM>(result.get())) != FALSE;
                if (posted) result.release();
            }
            outcome = posted ? L"success" : L"failed";
        }
    }
    fasticc::PerformanceMetrics::Global().EmitEvent(
        fasticc::PerformanceStage::AiResultPost, context, outcome);
}

void AiElementWorker::PostPreview(std::unique_ptr<AiPreviewResult> result) {
    const auto context = result
        ? AiMetricContext(result->sessionGeneration, L"post_preview", result->renderGeneration,
            result->pageIndex, 0, result->pagePixelWidth, result->pagePixelHeight, 0, 0,
            result->viewX, result->viewY, result->viewWidth, result->viewHeight)
        : AiMetricContext(sessionGeneration_, L"post_preview");
    const wchar_t* outcome = L"failed_null";
    {
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::AiResultPost, context);
        if (result) {
            bool posted = false;
            {
                std::lock_guard<std::mutex> lock(postMutex_);
                const HWND target = target_.load(std::memory_order_acquire);
                posted = target && IsWindow(target) && PostMessageW(target, kMessageAiPreviewReady, 0,
                    reinterpret_cast<LPARAM>(result.get())) != FALSE;
                if (posted) result.release();
            }
            outcome = posted ? L"success" : L"failed";
        }
    }
    fasticc::PerformanceMetrics::Global().EmitEvent(
        fasticc::PerformanceStage::AiResultPost, context, outcome);
}

void AiElementWorker::PostExport(std::unique_ptr<AiExportResult> result) {
    const auto context = result
        ? AiMetricContext(result->sessionGeneration, L"post_export")
        : AiMetricContext(sessionGeneration_, L"post_export");
    const wchar_t* outcome = L"failed_null";
    {
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::AiResultPost, context);
        if (result && exportMailbox_) {
            const auto publication = exportMailbox_->PublishRetained(std::move(result), [this](
                std::uintptr_t id) {
                std::lock_guard<std::mutex> lock(postMutex_);
                const HWND target = target_.load(std::memory_order_acquire);
                return target && IsWindow(target) && PostMessageW(
                    target, kMessageAiExportReady, 0, static_cast<LPARAM>(id)) != FALSE;
            });
            if (publication.id == 0u) {
                // A closed or exhausted mailbox cannot retain a payload.  Try
                // one scalar terminal notification so the live UI can release
                // its busy state; a closing UI has already closed the mailbox
                // and will simply discard this scalar.
                std::lock_guard<std::mutex> lock(postMutex_);
                const HWND target = target_.load(std::memory_order_acquire);
                const bool posted = target && IsWindow(target) && PostMessageW(
                    target, kMessageAiExportReady, 0, 0) != FALSE;
                if (!posted) exportTerminalFallback_.store(true, std::memory_order_release);
                outcome = posted ? L"failed_terminal" : L"failed";
            } else {
                outcome = publication.posted ? L"success" : L"retained";
            }
        } else if (result) {
            outcome = L"failed";
        }
    }
    fasticc::PerformanceMetrics::Global().EmitEvent(
        fasticc::PerformanceStage::AiResultPost, context, outcome);
}

void AiElementWorker::PostIndex(std::unique_ptr<AiIndexResult> result) {
    const auto context = result
        ? AiMetricContext(result->sessionGeneration, L"post_index", 0, 0,
            result->snapshot.pages.size(), 0, 0, AiSnapshotElementCount(result->snapshot))
        : AiMetricContext(sessionGeneration_, L"post_index");
    const wchar_t* outcome = L"failed_null";
    {
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::AiResultPost, context);
        if (result) {
            bool posted = false;
            {
                std::lock_guard<std::mutex> lock(postMutex_);
                const HWND target = target_.load(std::memory_order_acquire);
                posted = target && IsWindow(target) && PostMessageW(target, kMessageAiIndexReady, 0,
                    reinterpret_cast<LPARAM>(result.get())) != FALSE;
                if (posted) result.release();
            }
            outcome = posted ? L"success" : L"failed";
        }
    }
    fasticc::PerformanceMetrics::Global().EmitEvent(
        fasticc::PerformanceStage::AiResultPost, context, outcome);
}

void AiElementWorker::PostTransform(std::unique_ptr<AiTransformResult> result) {
    const auto context = result
        ? AiMetricContext(result->sessionGeneration, L"post_transform", 0, result->pageIndex,
            0, 0, 0, result->roots.size())
        : AiMetricContext(sessionGeneration_, L"post_transform");
    const wchar_t* outcome = L"failed_null";
    {
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::AiResultPost, context);
        if (result) {
            bool posted = false;
            {
                std::lock_guard<std::mutex> lock(postMutex_);
                const HWND target = target_.load(std::memory_order_acquire);
                posted = target && IsWindow(target) && PostMessageW(target, kMessageAiTransformReady, 0,
                    reinterpret_cast<LPARAM>(result.get())) != FALSE;
                if (posted) result.release();
            }
            outcome = posted ? L"success" : L"failed";
        }
    }
    fasticc::PerformanceMetrics::Global().EmitEvent(
        fasticc::PerformanceStage::AiResultPost, context, outcome);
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
    // These directories predate the current operation and have no captured
    // ownership identity. Preserve them for diagnosis instead of deleting by
    // pathname, including recursively deleting an unknown subtree.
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
