#include "ai_element_worker.h"
#include "../../../src/file_commit_transaction.h"
#include "../../../src/performance_metrics.h"
#include <algorithm>
#include <array>
#include <chrono>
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

struct PngStage {
    std::wstring path;
    fasticc::FileIdentityRecord identity{};
    HANDLE guard = INVALID_HANDLE_VALUE;
    PngStage(std::wstring value, fasticc::FileIdentityRecord id, HANDLE file)
        : path(std::move(value)), identity(std::move(id)), guard(file) {}
    PngStage(const PngStage&) = delete;
    PngStage& operator=(const PngStage&) = delete;
    PngStage(PngStage&& other) noexcept
        : path(std::move(other.path)), identity(std::move(other.identity)), guard(other.guard) {
        other.guard = INVALID_HANDLE_VALUE;
    }
    ~PngStage() { ReleaseGuard(); }
    void ReleaseGuard() noexcept {
        if (guard != INVALID_HANDLE_VALUE) CloseHandle(guard);
        guard = INVALID_HANDLE_VALUE;
    }
};

bool SameStableObject(const fasticc::FileIdentityRecord& left,
    const fasticc::FileIdentityRecord& right) noexcept {
    return left.valid && right.valid && left.hasStableFileId && right.hasStableFileId &&
        left.volumeSerialNumber == right.volumeSerialNumber && left.fileIndex == right.fileIndex;
}

bool MarkHandleForDelete(HANDLE file) noexcept {
    FILE_DISPOSITION_INFO disposition{TRUE};
    return file != INVALID_HANDLE_VALUE && SetFileInformationByHandle(
        file, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
}

std::optional<PngStage> CreatePngStage(const std::wstring& destination, std::wstring& error) {
    error.clear();
    if (destination.empty()) {
        error = L"PNG 导出目标为空";
        return std::nullopt;
    }
    std::error_code absoluteError;
    const auto absoluteDestination = std::filesystem::absolute(
        std::filesystem::path(destination), absoluteError);
    if (absoluteError || absoluteDestination.filename().empty()) {
        error = L"无法确定 PNG 导出暂存目录";
        return std::nullopt;
    }
    const auto parent = absoluteDestination.parent_path();
    const std::wstring prefix = L"." + absoluteDestination.filename().wstring() +
        L".qiewer-ai-stage-" + UniqueToken();
    for (unsigned int attempt = 0; attempt != 64u; ++attempt) {
        const auto candidate = parent / (prefix + L"-" + std::to_wstring(attempt) + L".tmp");
        HANDLE file = CreateFileW(candidate.c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            const DWORD code = GetLastError();
            if (code == ERROR_FILE_EXISTS || code == ERROR_ALREADY_EXISTS) continue;
            error = L"无法创建 PNG 独占暂存文件";
            return std::nullopt;
        }
        const auto identity = fasticc::QueryFileHandleIdentity(file);
        if (!identity.valid || !identity.hasStableFileId) {
            CloseHandle(file);
            error = L"无法确认 PNG 暂存文件身份；保留于：" + candidate.wstring();
            return std::nullopt;
        }
        // Keep this no-delete-sharing metadata handle while WIC reopens the
        // same file for writing; no actor may substitute the pathname.
        return PngStage{candidate.wstring(), identity, file};
    }
    error = L"无法创建唯一的 PNG 暂存文件";
    return std::nullopt;
}

bool CleanupOwnedPngStage(PngStage& stage) noexcept {
    stage.ReleaseGuard();
    if (stage.path.empty()) return true;
    HANDLE file = CreateFileW(stage.path.c_str(), DELETE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD code = GetLastError();
        return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND;
    }
    const auto identity = fasticc::QueryFileHandleIdentity(file);
    const bool owned = SameStableObject(stage.identity, identity);
    const bool removed = owned && MarkHandleForDelete(file);
    CloseHandle(file);
    return removed;
}

bool ConfirmPathAbsent(const std::wstring& path, std::wstring& error) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        error = L"PNG 导出目标已存在，授权身份不匹配";
        return false;
    }
    const DWORD code = GetLastError();
    if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) return true;
    error = L"无法确认 PNG 导出目标状态";
    return false;
}

bool ValidateExportAuthorization(const AiExportAuthorization& authorization,
    std::wstring& error) {
    error.clear();
    if (authorization.sourcePath.empty() || !authorization.sourceIdentity.valid ||
        !authorization.sourceIdentity.hasStableFileId) {
        error = L"无法确认 AI 源文件身份，未导出";
        return false;
    }
    const auto source = fasticc::QueryFileIdentity(
        authorization.sourcePath, fasticc::FileIdentityQuerySite::WriteBoundary, false);
    if (!fasticc::SameFileIdentity(authorization.sourceIdentity, source)) {
        error = L"AI 源文件身份已变化，未导出";
        return false;
    }
    if (authorization.targetPath.empty()) {
        error = L"PNG 导出目标为空";
        return false;
    }
    if (authorization.targetExists) {
        if (!authorization.targetIdentity.valid || !authorization.targetIdentity.hasStableFileId) {
            error = L"无法确认 PNG 覆盖目标身份，未导出";
            return false;
        }
        const auto target = fasticc::QueryFileIdentity(
            authorization.targetPath, fasticc::FileIdentityQuerySite::WriteBoundary, false);
        if (!fasticc::SameFileIdentity(authorization.targetIdentity, target)) {
            error = L"PNG 覆盖目标身份已变化，未导出";
            return false;
        }
        if (fasticc::SameFileIdentity(source, target)) {
            error = L"不能将 AI 元素导出到源文件或其物理别名";
            return false;
        }
        return true;
    }
    return ConfirmPathAbsent(authorization.targetPath, error);
}

void AppendStagePath(std::wstring& error, const std::wstring& path) {
    if (path.empty()) return;
    error += L" 暂存文件保留于：" + path;
}

void AppendWarning(std::wstring& warning, const std::wstring& message) {
    if (message.empty()) return;
    if (!warning.empty()) warning += L" ";
    warning += message;
}

bool ValidateOpenedSource(const AiElementDocument& document,
    const AiExportAuthorization& authorization, std::wstring& error) {
    const auto& snapshot = document.Snapshot();
    if (snapshot.path.empty()) {
        error = L"AI 源文件路径不可用，未导出";
        return false;
    }
    const auto openedSource = fasticc::QueryFileIdentity(
        snapshot.path, fasticc::FileIdentityQuerySite::WriteBoundary, false);
    if (!fasticc::SameFileIdentity(authorization.sourceIdentity, openedSource)) {
        error = L"AI 源文件身份与打开时不一致，未导出";
        return false;
    }
    return true;
}

bool ExportPngWithAuthorization(AiElementDocument& document, std::uint32_t pageIndex,
    const std::vector<std::uint64_t>& ids, std::uint32_t dpi,
    const AiExportAuthorization& authorization, std::vector<std::wstring>& paths,
    std::wstring& warning, std::wstring& error) {
    if (!ValidateOpenedSource(document, authorization, error) ||
        !ValidateExportAuthorization(authorization, error)) return false;
    auto stage = CreatePngStage(authorization.targetPath, error);
    if (!stage) return false;
    if (!document.SaveSelectionPng(pageIndex, ids, dpi, stage->path, error)) {
        if (!CleanupOwnedPngStage(*stage)) AppendStagePath(error, stage->path);
        return false;
    }
    // Recheck both source and the user-authorized destination immediately
    // before entering the object-bound publication helper. The helper then
    // holds the destination object and owns the stage cleanup on failure.
    if (!ValidateOpenedSource(document, authorization, error) ||
        !ValidateExportAuthorization(authorization, error)) {
        if (!CleanupOwnedPngStage(*stage)) AppendStagePath(error, stage->path);
        return false;
    }
    HANDLE completedOutput = CreateFileW(stage->path.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (completedOutput == INVALID_HANDLE_VALUE) {
        error = L"无法刷新 PNG 暂存输出";
        if (!CleanupOwnedPngStage(*stage)) AppendStagePath(error, stage->path);
        return false;
    }
    const bool flushed = FlushFileBuffers(completedOutput) != FALSE;
    const bool closed = CloseHandle(completedOutput) != FALSE;
    if (!flushed || !closed) {
        error = L"PNG 暂存输出刷新或关闭失败";
        if (!CleanupOwnedPngStage(*stage)) AppendStagePath(error, stage->path);
        return false;
    }
    const auto encodedIdentity = fasticc::QueryFileHandleIdentity(stage->guard);
    if (!encodedIdentity.valid || !encodedIdentity.hasStableFileId) {
        error = L"PNG 编码后无法确认暂存对象身份";
        if (!CleanupOwnedPngStage(*stage)) AppendStagePath(error, stage->path);
        return false;
    }
    stage->identity = encodedIdentity;
    stage->ReleaseGuard();
    const fasticc::FileCommitPublishResult commit = authorization.targetExists
        ? fasticc::FileCommitTransaction::ReplaceSource(
            authorization.targetPath, stage->path, &authorization.targetIdentity, true, &stage->identity)
        : fasticc::FileCommitTransaction::PublishNew(stage->path, authorization.targetPath, &stage->identity);
    if (!commit.committed) {
        error = commit.error.empty()
            ? std::wstring(L"PNG 发布失败，未修改目标") : commit.error;
        if (!CleanupOwnedPngStage(*stage)) AppendStagePath(error, stage->path);
        return false;
    }
    paths.push_back(authorization.targetPath);
    AppendWarning(warning, commit.error);
    return true;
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
                document_->RenderViewport(pageIndex, workspaceBounds, pagePixelWidth, pagePixelHeight, viewX, viewY,
                    viewWidth, viewHeight, result->preview, result->error, &renderGeneration_, generation);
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
    std::uint32_t dpi, AiExportAuthorization authorization) {
    ++renderGeneration_;
    CancelQueuedPreviews();
    Enqueue([this, pageIndex, ids = std::move(ids), dpi,
        authorization = std::move(authorization)]() mutable {
        auto result = std::make_unique<AiExportResult>();
        result->sessionGeneration = sessionGeneration_;
        if (!document_) result->error = L"AI 元素文档尚未准备好";
        else ExportPngWithAuthorization(*document_, pageIndex, ids, dpi, authorization,
            result->paths, result->warning, result->error);
        PostExport(std::move(result));
    });
}

void AiElementWorker::ExportSeparate(std::uint32_t pageIndex, std::vector<std::uint64_t> ids,
    std::uint32_t dpi, std::wstring outputDirectory,
    AiExportAuthorization sourceAuthorization) {
    ++renderGeneration_;
    CancelQueuedPreviews();
    Enqueue([this, pageIndex, ids = std::move(ids), dpi,
        outputDirectory = std::move(outputDirectory),
        sourceAuthorization = std::move(sourceAuthorization)]() mutable {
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
            AiExportAuthorization authorization = sourceAuthorization;
            authorization.targetPath = out.wstring();
            authorization.targetIdentity = {};
            authorization.targetExists = false;
            std::wstring error;
            if (!ExportPngWithAuthorization(*document_, pageIndex, {id}, dpi, authorization,
                    result->paths, result->warning, error)) {
                result->error = error.empty() ? std::wstring(L"AI 元素批量导出失败") : std::move(error);
                break;
            }
        }
        PostExport(std::move(result));
    });
}

void AiElementWorker::PreparePhotoshop(std::uint32_t pageIndex, std::vector<std::uint64_t> ids,
    std::uint32_t dpi, AiExportAuthorization sourceAuthorization) {
    ++renderGeneration_;
    CancelQueuedPreviews();
    Enqueue([this, pageIndex, ids = std::move(ids), dpi,
        sourceAuthorization = std::move(sourceAuthorization)]() mutable {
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
            AiExportAuthorization authorization = sourceAuthorization;
            authorization.targetPath = out.wstring();
            authorization.targetIdentity = {};
            authorization.targetExists = false;
            std::wstring error;
            if (!ExportPngWithAuthorization(*document_, pageIndex, {id}, dpi, authorization,
                    result->paths, result->warning, error)) {
                result->error = error.empty()
                    ? std::wstring(L"AI 元素发送 Photoshop 前渲染失败") : std::move(error);
                break;
            }
        }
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
        if (result) {
            bool posted = false;
            {
                std::lock_guard<std::mutex> lock(postMutex_);
                const HWND target = target_.load(std::memory_order_acquire);
                posted = target && IsWindow(target) && PostMessageW(target, kMessageAiExportReady, 0,
                    reinterpret_cast<LPARAM>(result.get())) != FALSE;
                if (posted) result.release();
            }
            outcome = posted ? L"success" : L"failed";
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
