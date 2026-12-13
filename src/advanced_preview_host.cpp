#include "test_hooks.h"
#include "advanced_preview_host.h"
#include "diagnostics.h"
#include "file_commit_transaction.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <exception>
#include <new>
#include <filesystem>
#include <utility>

namespace fasticc {
namespace {
constexpr wchar_t kPreviewSurfaceClass[] = L"QiewerAdvancedPreviewSurface";

bool ControlledPreviewFailure(const wchar_t* setting) {
    wchar_t mode[2]{};
    return ::qiewer::test_hooks::ReadEnvironmentVariable(L"QIEWER_CONTROLLED_GUI_TEST", mode, 2u) == 1u &&
        mode[0] == L'1' && ::qiewer::test_hooks::ReadEnvironmentVariable(setting, nullptr, 0u) != 0u;
}

std::wstring NormalizePath(const std::wstring& path) {
    std::error_code ec;
    std::filesystem::path p(path);
    auto absolute = std::filesystem::absolute(p, ec);
    std::wstring value = (ec ? p : absolute).lexically_normal().wstring();
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return value;
}

bool IsRadianceFirstFramePath(const std::wstring& path) {
    std::wstring ext = std::filesystem::path(path).extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return ext == L".hdr" || ext == L".pic";
}

bool IsExrStageHandoffPath(const std::wstring& path) {
    std::wstring ext = std::filesystem::path(path).extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return ext == L".exr";
}

constexpr std::uint32_t kRadianceBrowseFirstFrameEdge = 720u;
constexpr std::uint32_t kExrBrowseFirstFrameEdge = 96u;

struct PbrExportAuthorization {
    std::wstring targetPath;
    FileIdentityRecord targetIdentity{};
    bool targetExists = false;
};

struct PbrExportStage final {
    std::wstring path;
    FileIdentityRecord identity{};
    HANDLE handle = INVALID_HANDLE_VALUE;

    ~PbrExportStage() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    }
};

bool SameStablePbrObject(const FileIdentityRecord& left,
                         const FileIdentityRecord& right) noexcept {
    return left.valid && right.valid && left.hasStableFileId && right.hasStableFileId &&
        left.volumeSerialNumber == right.volumeSerialNumber && left.fileIndex == right.fileIndex;
}

bool IsMissingPbrPathError(DWORD error) noexcept {
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

bool CapturePbrExportAuthorization(const std::wstring& outputPath,
                                   const std::wstring& sourcePath,
                                   PbrExportAuthorization& authorization,
                                   std::wstring& error) {
    authorization = {};
    error.clear();
    if (outputPath.empty() || sourcePath.empty()) {
        error = L"PBR 导出路径或当前源文件为空。";
        return false;
    }

    std::error_code pathError;
    const auto absoluteTarget = std::filesystem::absolute(
        std::filesystem::path(outputPath), pathError).lexically_normal();
    if (pathError || absoluteTarget.filename().empty()) {
        error = L"无法确定 PBR 导出目标。";
        return false;
    }
    authorization.targetPath = absoluteTarget.wstring();

    // The UI is the export decision owner. Capture the source and destination
    // at the moment the save dialog has returned; the worker must never replace
    // this authorization with a later path query.
    const FileIdentityRecord sourceIdentity = QueryFileIdentity(
        sourcePath, FileIdentityQuerySite::Ui, false);
    if (!sourceIdentity.valid || !sourceIdentity.hasStableFileId) {
        error = L"无法确认当前 PBR 源文件身份，未导出。";
        return false;
    }

    const DWORD attributes = GetFileAttributesW(authorization.targetPath.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
            error = L"PBR 导出目标不能是目录。";
            return false;
        }
        authorization.targetIdentity = QueryFileIdentity(
            authorization.targetPath, FileIdentityQuerySite::Ui, false);
        if (!authorization.targetIdentity.valid || !authorization.targetIdentity.hasStableFileId) {
            error = L"无法确认 PBR 覆盖目标身份，未导出。";
            return false;
        }
        if (SameStablePbrObject(sourceIdentity, authorization.targetIdentity)) {
            error = L"不能将 PBR 贴图导出到当前源文件或其物理别名。";
            return false;
        }
        authorization.targetExists = true;
        return true;
    }

    const DWORD attributesError = GetLastError();
    if (!IsMissingPbrPathError(attributesError)) {
        error = L"无法确认 PBR 导出目标状态。";
        return false;
    }
    // An absent target is an explicit new-file authorization. PublishNew must
    // still refuse a target claimed by another process before it publishes.
    authorization.targetExists = false;
    return true;
}

std::wstring PbrStageToken() {
    static std::atomic<std::uint64_t> sequence{0u};
    return std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64()) + L"_" +
        std::to_wstring(sequence.fetch_add(1u, std::memory_order_relaxed));
}

std::unique_ptr<PbrExportStage> CreatePbrExportStage(const std::wstring& destination,
                                                     std::wstring& error) {
    error.clear();
    std::error_code pathError;
    const auto absoluteDestination = std::filesystem::absolute(
        std::filesystem::path(destination), pathError).lexically_normal();
    if (pathError || absoluteDestination.filename().empty()) {
        error = L"无法确定 PBR 导出暂存目录。";
        return nullptr;
    }
    const auto parent = absoluteDestination.parent_path();
    const std::wstring prefix = L"." + absoluteDestination.filename().wstring() +
        L".qiewer-pbr-stage-" + PbrStageToken();
    for (unsigned int attempt = 0u; attempt < 64u; ++attempt) {
        const auto candidate = parent / (prefix + L"-" + std::to_wstring(attempt) + L".tmp");
        // Allocate and name the owner before opening the object so an
        // allocation failure cannot strand a just-created stage handle.
        auto stage = std::make_unique<PbrExportStage>();
        stage->path = candidate.wstring();
        HANDLE file = CreateFileW(
            candidate.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE,
            FILE_SHARE_READ, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            const DWORD code = GetLastError();
            if (code == ERROR_FILE_EXISTS || code == ERROR_ALREADY_EXISTS) continue;
            error = L"无法创建独占的 PBR 暂存文件。";
            return nullptr;
        }

        const FileIdentityRecord identity = QueryFileHandleIdentity(file);
        if (!identity.valid || !identity.hasStableFileId) {
            FILE_DISPOSITION_INFO disposition{TRUE};
            SetFileInformationByHandle(file, FileDispositionInfo,
                &disposition, sizeof(disposition));
            CloseHandle(file);
            error = L"无法确认 PBR 暂存文件身份。";
            return nullptr;
        }
        stage->identity = identity;
        stage->handle = file;
        return stage;
    }
    error = L"无法创建唯一的 PBR 暂存文件。";
    return nullptr;
}

bool WriteEncodedPbrStage(PbrExportStage& stage,
                          const std::vector<std::uint8_t>& bytes,
                          std::string& error) {
    error.clear();
    if (stage.handle == INVALID_HANDLE_VALUE) {
        error = "PBR 暂存文件句柄无效。";
        return false;
    }
    std::size_t offset = 0u;
    while (offset < bytes.size()) {
        const DWORD request = static_cast<DWORD>(std::min<std::size_t>(
            bytes.size() - offset, static_cast<std::size_t>(MAXDWORD)));
        DWORD written = 0u;
        if (!WriteFile(stage.handle, bytes.data() + offset, request, &written, nullptr) ||
            written != request) {
            error = "写入 PBR 暂存文件失败。";
            CloseHandle(stage.handle);
            stage.handle = INVALID_HANDLE_VALUE;
            return false;
        }
        offset += written;
    }
    if (!FlushFileBuffers(stage.handle)) {
        error = "刷新 PBR 暂存文件失败。";
        CloseHandle(stage.handle);
        stage.handle = INVALID_HANDLE_VALUE;
        return false;
    }
    // Keep the CREATE_NEW guard open through the write boundary. Capture the
    // post-write object identity from that handle before releasing it; a path
    // query after close would reopen a potentially substituted sibling.
    const FileIdentityRecord after = QueryFileHandleIdentity(stage.handle);
    if (!SameStablePbrObject(stage.identity, after)) {
        error = "PBR 暂存文件身份在关闭前发生变化。";
        CloseHandle(stage.handle);
        stage.handle = INVALID_HANDLE_VALUE;
        return false;
    }
    stage.identity = after;
    if (!CloseHandle(stage.handle)) {
        error = "关闭 PBR 暂存文件失败。";
        stage.handle = INVALID_HANDLE_VALUE;
        return false;
    }
    stage.handle = INVALID_HANDLE_VALUE;
    return true;
}

bool CleanupOwnedPbrStage(PbrExportStage& stage) noexcept {
    if (stage.handle != INVALID_HANDLE_VALUE) {
        CloseHandle(stage.handle);
        stage.handle = INVALID_HANDLE_VALUE;
    }
    if (stage.path.empty()) return true;
    HANDLE file = CreateFileW(
        stage.path.c_str(), DELETE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD code = GetLastError();
        return IsMissingPbrPathError(code);
    }
    const FileIdentityRecord identity = QueryFileHandleIdentity(file);
    const bool owned = SameStablePbrObject(stage.identity, identity);
    FILE_DISPOSITION_INFO disposition{TRUE};
    const bool removed = owned && SetFileInformationByHandle(
        file, FileDispositionInfo, &disposition, sizeof(disposition)) != FALSE;
    CloseHandle(file);
    return removed;
}

void AppendPbrPath(std::wstring& error, const wchar_t* label, const std::wstring& path) {
    if (path.empty()) return;
    if (!error.empty()) error += L" ";
    error += label;
    error += path;
}

bool CommitPbrStage(const PbrExportAuthorization& authorization,
                    const std::wstring& stagePath,
                    const FileIdentityRecord& stageIdentity,
                    std::wstring& error) {
    const FileCommitPublishResult commit = authorization.targetExists
        ? FileCommitTransaction::ReplaceSource(
            authorization.targetPath, stagePath, &authorization.targetIdentity, true,
            &stageIdentity)
        : FileCommitTransaction::PublishNew(
            stagePath, authorization.targetPath, &stageIdentity);
    if (commit.committed) {
        error = commit.error;
        return true;
    }
    error = commit.error.empty() ? L"PBR 导出发布失败，未修改目标。" : commit.error;
    AppendPbrPath(error, L"暂存文件保留于：", commit.stagedPath);
    AppendPbrPath(error, L"恢复文件保留于：", commit.recoveryPath);
    return false;
}

std::wstring Utf8ErrorToWide(const std::string& text) {
    if (text.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (count <= 0) return std::wstring(text.begin(), text.end());
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), count);
    return out;
}

bool EncodeAndCommitPbrStage(
    const PbrExportAuthorization& authorization,
    const std::function<bool(std::vector<std::uint8_t>&, std::string&)>& encoder,
    std::wstring& error) {
    error.clear();
    auto stage = CreatePbrExportStage(authorization.targetPath, error);
    if (!stage) return false;

    std::vector<std::uint8_t> bytes;
    std::string encodeError;
    try {
        if (!encoder(bytes, encodeError)) {
            error = encodeError.empty() ? L"PBR 编码失败。" : Utf8ErrorToWide(encodeError);
            if (!CleanupOwnedPbrStage(*stage)) {
                AppendPbrPath(error, L"暂存文件保留于：", stage->path);
            }
            return false;
        }
        if (!WriteEncodedPbrStage(*stage, bytes, encodeError)) {
            error = encodeError.empty() ? L"写入 PBR 暂存文件失败。" : Utf8ErrorToWide(encodeError);
            if (!CleanupOwnedPbrStage(*stage)) {
                AppendPbrPath(error, L"暂存文件保留于：", stage->path);
            }
            return false;
        }
        // Once the stage has been closed and handed to the transaction, the
        // transaction owns all final-path/recovery decisions. A stale or
        // cancelled completion must never clean a successfully published path.
        const bool committed = CommitPbrStage(
            authorization, stage->path, stage->identity, error);
        if (committed) return true;
        // A transaction failure may occur before it can reopen the stage (for
        // example, when the authorized target disappeared). Retry cleanup only
        // against this stage's captured object identity; never delete a path
        // that has since been replaced by another object.
        if (!CleanupOwnedPbrStage(*stage)) {
            AppendPbrPath(error, L"暂存文件保留于：", stage->path);
        }
        return false;
    } catch (const std::bad_alloc&) {
        error = L"PBR 导出内存不足。";
    } catch (const std::exception& ex) {
        error = L"PBR 导出异常：" + Utf8ErrorToWide(ex.what());
    } catch (...) {
        error = L"PBR 导出发生未知异常。";
    }
    if (!CleanupOwnedPbrStage(*stage)) {
        AppendPbrPath(error, L"暂存文件保留于：", stage->path);
    }
    return false;
}

bool RetainedBrowsePayloadCoversViewport(
    const AdvancedPreviewHost::Browse2DRetainedRecord& record,
    std::uint32_t viewportWidth,
    std::uint32_t viewportHeight) {
    if (record.payload.empty()) return false;
    if (viewportWidth == 0u || viewportHeight == 0u ||
        record.sourceWidth == 0u || record.sourceHeight == 0u) {
        return true;
    }
    const double fitScale = std::min(1.0, std::min(
        static_cast<double>(viewportWidth) / record.sourceWidth,
        static_cast<double>(viewportHeight) / record.sourceHeight));
    const auto requiredWidth = static_cast<int>(std::ceil(record.sourceWidth * fitScale));
    const auto requiredHeight = static_cast<int>(std::ceil(record.sourceHeight * fitScale));
    return record.payload.Width() + 1 >= requiredWidth &&
        record.payload.Height() + 1 >= requiredHeight;
}

bool ConstrainHdrBrowsePayloadToViewport(
    qiewer::preview::Browse2DCpuPayload& payload,
    std::uint32_t viewportWidth,
    std::uint32_t viewportHeight,
    std::size_t retainedBudgetBytes,
    const qiewer::preview::pbr::CancelFn& cancelled,
    std::uint32_t& sourceWidth,
    std::uint32_t& sourceHeight) {
    if (payload.kind != qiewer::preview::Browse2DCpuPayload::Kind::Hdr ||
        !payload.hdr || payload.hdr->empty()) return false;

    const auto& source = *payload.hdr;
    sourceWidth = static_cast<std::uint32_t>(std::max(0, source.width));
    sourceHeight = static_cast<std::uint32_t>(std::max(0, source.height));
    if (sourceWidth == 0u || sourceHeight == 0u ||
        viewportWidth == 0u || viewportHeight == 0u) return false;

    // Browse2D is a viewport rendition, not Native/Advanced quality. Keep a
    // modest 15% oversample so the renderer's linear filtering has headroom,
    // then cap the retained half-float payload below the owner's soft budget.
    double scale = std::min(1.0, std::min(
        static_cast<double>(viewportWidth) / sourceWidth,
        static_cast<double>(viewportHeight) / sourceHeight) * 1.15);
    if (retainedBudgetBytes != 0u) {
        constexpr double kBytesPerPixel = 4.0 * sizeof(std::uint16_t);
        const double usableBytes = static_cast<double>(retainedBudgetBytes) * 0.90;
        const double sourcePixels =
            static_cast<double>(sourceWidth) * static_cast<double>(sourceHeight);
        if (sourcePixels > 0.0 && usableBytes > 0.0) {
            const double budgetScale = std::sqrt(
                usableBytes / (sourcePixels * kBytesPerPixel));
            scale = std::min(scale, budgetScale);
        }
    }
    scale = std::clamp(scale, 0.0, 1.0);
    if (scale >= 0.999) return false;

    const int targetWidth = std::max(1, static_cast<int>(std::floor(source.width * scale)));
    const int targetHeight = std::max(1, static_cast<int>(std::floor(source.height * scale)));
    if (targetWidth >= source.width && targetHeight >= source.height) return false;

    auto proxy = std::make_shared<qiewer::preview::HdrImageData>();
    proxy->width = targetWidth;
    proxy->height = targetHeight;
    proxy->sourcePath = source.sourcePath;
    proxy->explicitEquirectangular = source.explicitEquirectangular;
    proxy->suggestedEquirectangular = source.suggestedEquirectangular;
    proxy->rgba16.resize(
        static_cast<std::size_t>(targetWidth) *
        static_cast<std::size_t>(targetHeight) * 4u);

    // Half-float values are copied without reinterpretation. Sampling source
    // pixel centres avoids conversion/roundtrip cost on the first-frame worker;
    // the 15% oversample is linearly filtered by D3D at final Fit size.
    for (int y = 0; y < targetHeight; ++y) {
        if ((y & 31) == 0 && cancelled && cancelled()) return false;
        const std::uint64_t sourceY = std::min<std::uint64_t>(
            static_cast<std::uint64_t>(source.height - 1),
            (static_cast<std::uint64_t>(2 * y + 1) *
                static_cast<std::uint64_t>(source.height)) /
                static_cast<std::uint64_t>(2 * targetHeight));
        for (int x = 0; x < targetWidth; ++x) {
            const std::uint64_t sourceX = std::min<std::uint64_t>(
                static_cast<std::uint64_t>(source.width - 1),
                (static_cast<std::uint64_t>(2 * x + 1) *
                    static_cast<std::uint64_t>(source.width)) /
                    static_cast<std::uint64_t>(2 * targetWidth));
            const std::size_t src =
                (static_cast<std::size_t>(sourceY) * static_cast<std::size_t>(source.width) +
                 static_cast<std::size_t>(sourceX)) * 4u;
            const std::size_t dst =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(targetWidth) +
                 static_cast<std::size_t>(x)) * 4u;
            std::memcpy(proxy->rgba16.data() + dst, source.rgba16.data() + src,
                        4u * sizeof(std::uint16_t));
        }
    }
    payload.hdr = std::move(proxy);
    return true;
}
} // namespace

AdvancedPreviewHost::~AdvancedPreviewHost() {
    Shutdown();
}

void AdvancedPreviewHost::Initialize(HWND owner, HINSTANCE instance, UINT completionMessage) {
    owner_ = owner;
    instance_ = instance;
    completionMessage_ = completionMessage;
    initialized_ = owner_ != nullptr && instance_ != nullptr && completionMessage_ != 0u;
    bridge_.SetResizeWorkCallback([this]() {
        {
            std::lock_guard<std::mutex> lock(workMutex_);
            if (stop_.load(std::memory_order_acquire)) return;
            pendingResizeWork_ = true;
        }
        workCv_.notify_one();
    });
    bridge_.SetRequestRenderCallback([this]() {
        if (!stop_.load(std::memory_order_acquire) && owner_ && completionMessage_)
            PostMessageW(owner_, completionMessage_, 1u, 0);
    });
}

void AdvancedPreviewHost::SetBackdropWindow(HWND backdrop) noexcept {
    backdrop_ = backdrop;
}

void AdvancedPreviewHost::RequestStop() noexcept {
    materialSerial_.fetch_add(1u, std::memory_order_acq_rel);
    workSerial_.fetch_add(1, std::memory_order_acq_rel);
    stop_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        pending_.reset();
        pendingMaterial_.reset();
        retainedWorkCompletion_.reset();
        pendingResizeWork_ = false;
    }
    if (worker_.joinable()) CancelSynchronousIo(worker_.native_handle());
    workCv_.notify_all();
}

void AdvancedPreviewHost::Shutdown() noexcept {
    RequestStop();
    if (worker_.joinable()) worker_.join();
    bridge_.SetResizeWorkCallback({});
    bridge_.SetRequestRenderCallback({});
    {
        std::lock_guard<std::mutex> lock(exportThreadMutex_);
        if (exportThread_.joinable()) {
            CancelSynchronousIo(exportThread_.native_handle());
            exportThread_.join();
        }
        exportBusy_.store(false, std::memory_order_release);
    }
    // ViewerApp can bind this bridge to its process-level coordinator.  Release
    // that external registration while ViewerApp still owns the coordinator;
    // the bridge destructor is only a fallback and may otherwise run after an
    // external owner has already been destroyed.
    //
    // BindResourceBudget(nullptr) is idempotent, so repeated Shutdown calls
    // (including the destructor path) cannot double-unregister the owner.
    bridge_.BindResourceBudget(nullptr);
    if (owner_ && completionMessage_ != 0u) {
        MSG message{};
        while (PeekMessageW(&message, owner_, completionMessage_, completionMessage_, PM_REMOVE)) {
            delete reinterpret_cast<Completion*>(message.lParam);
        }
    }
    if (surface_ && IsWindow(surface_)) DestroyWindow(surface_);
    surface_ = nullptr;
    backdrop_ = nullptr;
    surfaceReady_ = false;
    parentOverlayRequested_.clear();
    parentOverlayApplied_.clear();
    parentOverlaySurfaceWidth_ = 0;
    parentOverlaySurfaceHeight_ = 0;
    parentOverlayOcclusionActive_ = false;
    initialized_ = false;
    ClearRetained2D();
}

void AdvancedPreviewHost::OnCurrentFileChanged(
    const std::wstring& path,
    std::uint64_t generation,
    bool preserveVisibleSurface) {
    materialSerial_.fetch_add(1u, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        pendingMaterial_.reset();
    }
    const LogicalPathKey key = MakeKey(path);
    // An EXR neighbour may already be almost finished on this same PreviewCore
    // worker. Preserve that exact-target stage across the logical navigation
    // change instead of throwing away ~200 ms and decoding the same file again.
    // HDR/PIC deliberately do not use this handoff: their bounded real first
    // frame is cheaper than waiting for a potentially long full stage.
    const bool preserveExrStage =
        IsExrStageHandoffPath(path) && Browse2DStageInFlight(path);
    if (!preserveExrStage) {
        workSerial_.fetch_add(1, std::memory_order_acq_rel);
        std::lock_guard<std::mutex> lock(workMutex_);
        pending_.reset();
    }
    {
        std::lock_guard<std::mutex> lock(currentStateMutex_);
        currentPath_ = path;
        currentGeneration_ = generation;
        currentPathKey_ = key;
    }
    pbrForceSelectedAsBaseColor_ = false;
    modelOptimizeBusy_.store(false, std::memory_order_release);
    stagedAdvanced_.reset();
    if (!preserveExrStage) {
        bridge_.CancelActiveModelIo();
        if (worker_.joinable()) CancelSynchronousIo(worker_.native_handle());
    } else if (preserveExrStage) {
        fasticc::AppendDiagnosticLog(
            L"DEFERRED_2D_PREFETCH",
            L"event=handoff-preserved path=" + path);
    }
    const bool retainPresentedPixels = preserveVisibleSurface && SurfaceVisible();
    preserveVisibleSurfaceUntilCommit_ = retainPresentedPixels;
    bridge_.OnCurrentFileChanged(path, generation);
    // Stale-while-revalidate for navigation: when the next target is another
    // DeferredPreview2D source, keep the already-presented swap-chain pixels
    // physically visible until the new generation commits. The bridge state has
    // already been invalidated, so those pixels carry no current-source authority.
    if (!retainPresentedPixels) HideSurface();
}

bool AdvancedPreviewHost::EnsureWorker() {
    if (stop_.load(std::memory_order_acquire)) return false;
    if (worker_.joinable()) return true;
    try {
        worker_ = std::thread([this]() { WorkerMain(); });
        return true;
    } catch (...) {
        return false;
    }
}

bool AdvancedPreviewHost::Queue(WorkRequest request) {
    if (!initialized_ || stop_.load(std::memory_order_acquire) || request.path.empty()) return false;
    if (!EnsureWorker()) return false;
    request.serial = workSerial_.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (worker_.joinable()) CancelSynchronousIo(worker_.native_handle());
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        // Latest wins: one pending slot, never an unbounded navigation queue.
        pending_ = std::move(request);
        retainedWorkCompletion_.reset();
    }
    workCv_.notify_one();
    return true;
}

void AdvancedPreviewHost::RequestProbe(const std::wstring& path, std::uint64_t generation) {
    if (IsExrStageHandoffPath(path) && Browse2DStageInFlight(path)) {
        // The preserved stage already performed the same lightweight probe.
        // Queuing another Probe would increment the serial and cancel the useful
        // exact-target decode we are intentionally handing off.
        return;
    }
    Queue(WorkRequest{WorkKind::Probe, path, generation, qiewer::preview::AdvancedPreviewMode::None});
}

bool AdvancedPreviewHost::EnsureSurface(const RECT& viewport, std::wstring& error) {
    if (surfaceReady_) {
        Resize(viewport, true);
        return true;
    }
    if (!initialized_) {
        error = L"高级预览 Host 尚未初始化。";
        return false;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &AdvancedPreviewHost::SurfaceWndProc;
    wc.hInstance = instance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = kPreviewSurfaceClass;
    if (!GetClassInfoExW(instance_, kPreviewSurfaceClass, &wc)) {
        WNDCLASSEXW registration = wc;
        if (!RegisterClassExW(&registration) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            error = L"无法注册高级预览渲染表面。";
            return false;
        }
    }

    const int width = std::max<LONG>(1, viewport.right - viewport.left);
    const int height = std::max<LONG>(1, viewport.bottom - viewport.top);
    // This is a real D3D swap-chain child, not a translucent overlay.  WS_EX_TRANSPARENT
    // makes child paint ordering dependent on the parent/sibling paint pass and can leave
    // the preview logically active while the parent background remains on screen.  Input
    // already falls through via HTTRANSPARENT in SurfaceWndProc, so do not use the style.
    surface_ = CreateWindowExW(
        WS_EX_NOPARENTNOTIFY,
        kPreviewSurfaceClass, L"", WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
        viewport.left, viewport.top, width, height,
        owner_, nullptr, instance_, nullptr);
    if (!surface_) {
        error = L"无法创建高级预览子窗口。";
        return false;
    }
    if (!bridge_.AttachSurface(reinterpret_cast<qiewer::preview::NativeSurfaceHandle>(surface_), error)) {
        DestroyWindow(surface_);
        surface_ = nullptr;
        return false;
    }
    surfaceReady_ = true;
    ApplyParentOverlayOcclusion();
    ShowWindow(surface_, SW_HIDE);
    return true;
}

bool AdvancedPreviewHost::RequestBrowse2D(
    const std::wstring& path,
    std::uint64_t generation,
    const FileIdentityRecord& identity,
    std::uint32_t viewportWidth,
    std::uint32_t viewportHeight) {
    if (!surfaceReady_ || ControlledPreviewFailure(L"QIEWER_TEST_FAIL_BROWSE2D_ADMISSION")) return false;
    try {
        FileIdentityRecord resolved = identity;
        if (!resolved.valid && identityResolver_) {
            resolved = identityResolver_(path);
        }
        WorkRequest request{WorkKind::Browse2D, path, generation, qiewer::preview::AdvancedPreviewMode::None};
        request.identity = std::move(resolved);
        request.viewportWidth = viewportWidth;
        request.viewportHeight = viewportHeight;
        return Queue(std::move(request));
    } catch (const std::bad_alloc&) {
        return false;
    }
}

bool AdvancedPreviewHost::RequestBrowse2DStage(
    const std::wstring& path,
    std::uint64_t generation,
    const FileIdentityRecord& identity,
    std::uint32_t viewportWidth,
    std::uint32_t viewportHeight) {
    if (!initialized_ || stop_.load(std::memory_order_acquire) || path.empty()) return false;

    FileIdentityRecord resolved = identity;
    if (!resolved.valid && identityResolver_) {
        resolved = identityResolver_(path);
    }
    const LogicalPathKey key = MakeKey(path);
    if (resolved.valid) {
        std::lock_guard<std::mutex> lock(retainedMutex_);
        const auto it = retained2D_.find(key);
        if (it != retained2D_.end() &&
            SameFileIdentity(it->second.identity, resolved) &&
            RetainedBrowsePayloadCoversViewport(
                it->second, viewportWidth, viewportHeight)) {
            return false;
        }
    }

    const std::wstring normalized = NormalizePath(path);
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        if (activeBrowse2DStagePath_ == normalized) return false;
        if (pending_ && pending_->kind == WorkKind::Browse2D && pending_->stageOnly &&
            NormalizePath(pending_->path) == normalized) {
            return false;
        }
    }

    WorkRequest request{WorkKind::Browse2D, path, generation, qiewer::preview::AdvancedPreviewMode::None};
    request.identity = resolved;
    request.viewportWidth = viewportWidth;
    request.viewportHeight = viewportHeight;
    request.stageOnly = true;
    if (!Queue(std::move(request))) return false;
    fasticc::AppendDiagnosticLogVerbose(
        L"DEFERRED_2D_PREFETCH",
        L"event=queued generation=" + std::to_wstring(generation) +
        L" viewport=" + std::to_wstring(viewportWidth) + L"x" +
            std::to_wstring(viewportHeight) +
        L" path=" + path);
    return true;
}

void AdvancedPreviewHost::RetainWorkCompletion(Completion completion) {
    const bool failPost = completion.kind == CompletionKind::Browse2D
        ? ControlledPreviewFailure(L"QIEWER_TEST_FAIL_BROWSE2D_POST")
        : ControlledPreviewFailure(L"QIEWER_TEST_FAIL_ADVANCED_POST");
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        if (stop_.load(std::memory_order_acquire) ||
            !CompletionSerialStillCurrent(completion)) return;
        retainedWorkCompletion_.emplace(std::move(completion));
    }
    if (owner_ && !failPost) {
        PostMessageW(owner_, completionMessage_, 2u, 0);
    }
}

std::optional<AdvancedPreviewHost::Completion> AdvancedPreviewHost::TakeRetainedWorkCompletion() {
    std::lock_guard<std::mutex> lock(workMutex_);
    return std::exchange(retainedWorkCompletion_, std::nullopt);
}

bool AdvancedPreviewHost::Browse2DStageInFlight(const std::wstring& path) const {
    if (path.empty()) return false;
    const std::wstring normalized = NormalizePath(path);
    std::lock_guard<std::mutex> lock(workMutex_);
    if (activeBrowse2DStagePath_ == normalized) return true;
    return pending_ && pending_->kind == WorkKind::Browse2D && pending_->stageOnly &&
        NormalizePath(pending_->path) == normalized;
}

void AdvancedPreviewHost::CancelBrowse2DStage() {
    bool cancelActive = false;
    bool cancelledPending = false;
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        cancelActive = !activeBrowse2DStagePath_.empty();
        if (pending_ && pending_->kind == WorkKind::Browse2D && pending_->stageOnly) {
            pending_.reset();
            cancelledPending = true;
        }
    }
    if (!cancelActive && !cancelledPending) return;

    // Invalidate the stage cancellation token without disturbing ordinary
    // foreground decode ownership elsewhere in Qiewer. This seam is used when
    // navigation leaves DeferredPreview2D for a normal raster target.
    workSerial_.fetch_add(1, std::memory_order_acq_rel);
    if (cancelActive && worker_.joinable()) {
        CancelSynchronousIo(worker_.native_handle());
    }
    fasticc::AppendDiagnosticLogVerbose(
        L"DEFERRED_2D_PREFETCH",
        L"event=cancel-for-raster active=" + std::to_wstring(cancelActive ? 1 : 0) +
        L" pending=" + std::to_wstring(cancelledPending ? 1 : 0));
}

LogicalPathKey AdvancedPreviewHost::MakeKey(const std::wstring& path) const {
    if (keyResolver_) return keyResolver_(path);
    return MakeLogicalPathKey(path, L"");
}

std::size_t AdvancedPreviewHost::Retained2DCpuBytes() const {
    std::lock_guard<std::mutex> lock(retainedMutex_);
    return currentRetainedCpuBytes_;
}

std::size_t AdvancedPreviewHost::Retained2DRecordCount() const {
    std::lock_guard<std::mutex> lock(retainedMutex_);
    return retained2D_.size();
}

void AdvancedPreviewHost::SetMaxRetained2DRecords(std::size_t count) {
    std::lock_guard<std::mutex> lock(retainedMutex_);
    maxRetainedNonCurrent_ = count;
    TrimRetained2DLocked();
}

void AdvancedPreviewHost::SetMaxRetained2DCpuBytes(std::size_t bytes) {
    std::lock_guard<std::mutex> lock(retainedMutex_);
    maxRetainedCpuBytes_ = bytes;
    TrimRetained2DLocked();
}

void AdvancedPreviewHost::InvalidateRetained2D(const std::wstring& path) {
    const LogicalPathKey key = MakeKey(path);
    std::lock_guard<std::mutex> lock(retainedMutex_);
    auto it = retained2D_.find(key);
    if (it != retained2D_.end()) {
        currentRetainedCpuBytes_ -= it->second.cpuBytes;
        retained2D_.erase(it);
    }
}

void AdvancedPreviewHost::ClearRetained2D() {
    std::lock_guard<std::mutex> lock(retainedMutex_);
    retained2D_.clear();
    currentRetainedCpuBytes_ = 0;
}

LogicalPathKey AdvancedPreviewHost::CurrentPathKeySnapshot() const {
    std::lock_guard<std::mutex> lock(currentStateMutex_);
    return currentPathKey_;
}

void AdvancedPreviewHost::EraseRetained2DLocked(const LogicalPathKey& key) {
    if (key.empty()) return;
    const auto it = retained2D_.find(key);
    if (it == retained2D_.end()) return;
    currentRetainedCpuBytes_ -= it->second.cpuBytes;
    retained2D_.erase(it);
}

void AdvancedPreviewHost::TrimRetained2DLocked() {
    // The protected key is the host's actual current navigation target.  Never
    // derive it from a worker request: a stale decode must not protect itself
    // from eviction after navigation moved elsewhere.
    const LogicalPathKey currentKey = CurrentPathKeySnapshot();
    while (true) {
        std::size_t nonCurrentCount = 0;
        Browse2DRetainedRecord* oldest = nullptr;
        for (auto& [k, rec] : retained2D_) {
            if (k != currentKey) {
                ++nonCurrentCount;
                if (!oldest || rec.lastUse < oldest->lastUse) {
                    oldest = &rec;
                }
            }
        }
        if (nonCurrentCount > maxRetainedNonCurrent_ && oldest) {
            fasticc::AppendDiagnosticLog(
                L"DEFERRED_2D_EVICT",
                L"path=" + oldest->path +
                L" freed_bytes=" + std::to_wstring(oldest->cpuBytes) +
                L" total_bytes=" + std::to_wstring(currentRetainedCpuBytes_ - oldest->cpuBytes) +
                L" reason=count");
            EraseRetained2DLocked(oldest->key);
            continue;
        }
        if (currentRetainedCpuBytes_ <= maxRetainedCpuBytes_) break;
        if (oldest) {
            fasticc::AppendDiagnosticLog(
                L"DEFERRED_2D_EVICT",
                L"path=" + oldest->path +
                L" freed_bytes=" + std::to_wstring(oldest->cpuBytes) +
                L" total_bytes=" + std::to_wstring(currentRetainedCpuBytes_ - oldest->cpuBytes) +
                L" reason=budget");
            EraseRetained2DLocked(oldest->key);
            continue;
        }

        // A current record may itself exceed a newly reduced owner quota. It
        // can still be displayed by the renderer, but must not be retained as
        // CPU working set under that quota.
        if (!currentKey.empty()) {
            const auto current = retained2D_.find(currentKey);
            if (current != retained2D_.end()) {
                fasticc::AppendDiagnosticLog(
                    L"DEFERRED_2D_OVERSIZE",
                    L"path=" + current->second.path +
                    L" bytes=" + std::to_wstring(current->second.cpuBytes) +
                    L" budget=" + std::to_wstring(maxRetainedCpuBytes_) +
                    L" reason=current_budget");
                EraseRetained2DLocked(currentKey);
            }
        }
        break;
    }
}

void AdvancedPreviewHost::StoreRetained2D(
    const std::wstring& path,
    const FileIdentityRecord& identity,
    const qiewer::preview::Browse2DCpuPayload& payload,
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight) {
    if (payload.empty() || !identity.valid) return;
    const std::size_t bytes = payload.ByteSize();
    const LogicalPathKey key = MakeKey(path);
    if (key.empty()) {
        fasticc::AppendDiagnosticLog(
            L"DEFERRED_2D_MISS",
            L"reason=empty_logical_key path=" + path);
        return;
    }
    std::lock_guard<std::mutex> lock(retainedMutex_);
    if (bytes > maxRetainedCpuBytes_) {
        const LogicalPathKey currentKey = CurrentPathKeySnapshot();
        if (!currentKey.empty() && key == currentKey) {
            // The decoded payload is the active presentation's real CPU
            // working set even though it is intentionally not retained. Free
            // every inactive record now so the owner does not carry two small
            // records alongside a current oversize decode. Keep the current
            // record protected; after navigation changes currentKey, normal
            // trimming may evict it.
            for (auto it = retained2D_.begin(); it != retained2D_.end();) {
                if (it->first == currentKey) {
                    ++it;
                    continue;
                }
                fasticc::AppendDiagnosticLog(
                    L"DEFERRED_2D_EVICT",
                    L"path=" + it->second.path +
                    L" freed_bytes=" + std::to_wstring(it->second.cpuBytes) +
                    L" total_bytes=" + std::to_wstring(currentRetainedCpuBytes_ - it->second.cpuBytes) +
                    L" reason=current_oversize");
                currentRetainedCpuBytes_ -= it->second.cpuBytes;
                it = retained2D_.erase(it);
            }
        } else {
            TrimRetained2DLocked();
        }
        fasticc::AppendDiagnosticLog(
            L"DEFERRED_2D_OVERSIZE",
            L"path=" + path + L" bytes=" + std::to_wstring(bytes) +
            L" budget=" + std::to_wstring(maxRetainedCpuBytes_) +
            L" reason=" + (key == currentKey ? L"current_budget" : L"record_budget") +
            L" current_cpu_residual=" + std::to_wstring(key == currentKey ? bytes : 0u) +
            L" retained_cpu_bytes=" + std::to_wstring(currentRetainedCpuBytes_));
        return;
    }
    auto it = retained2D_.find(key);
    if (it != retained2D_.end()) {
        currentRetainedCpuBytes_ -= it->second.cpuBytes;
        it->second.identity = identity;
        it->second.payload = payload;
        it->second.cpuBytes = bytes;
        it->second.sourceWidth = sourceWidth != 0u
            ? sourceWidth : static_cast<std::uint32_t>(std::max(0, payload.Width()));
        it->second.sourceHeight = sourceHeight != 0u
            ? sourceHeight : static_cast<std::uint32_t>(std::max(0, payload.Height()));
        it->second.lastUse = ++retainedLastUseCounter_;
        currentRetainedCpuBytes_ += bytes;
    } else {
        Browse2DRetainedRecord rec;
        rec.key = key;
        rec.path = path;
        rec.identity = identity;
        rec.payload = payload;
        rec.cpuBytes = bytes;
        rec.sourceWidth = sourceWidth != 0u
            ? sourceWidth : static_cast<std::uint32_t>(std::max(0, payload.Width()));
        rec.sourceHeight = sourceHeight != 0u
            ? sourceHeight : static_cast<std::uint32_t>(std::max(0, payload.Height()));
        rec.lastUse = ++retainedLastUseCounter_;
        retained2D_.emplace(key, std::move(rec));
        currentRetainedCpuBytes_ += bytes;
    }
    TrimRetained2DLocked();
}

#ifndef NDEBUG
void AdvancedPreviewHost::StoreRetained2DForTest(
    const std::wstring& path, const FileIdentityRecord& identity,
    const qiewer::preview::Browse2DCpuPayload& payload) {
    StoreRetained2D(path, identity, payload);
}
#endif

FileIdentityRecord AdvancedPreviewHost::QueryWorkerIdentity(const std::wstring& path) {
    // This is deliberately called only from WorkerMain.  UI callers receive a
    // folder-scan snapshot and must remain no-I/O; the background owner may use
    // the existing FileIdentity authority to fill an unknown snapshot.
    return QueryFileIdentity(path);
}

FileIdentityRecord AdvancedPreviewHost::ResolveWorkerIdentity(const WorkRequest& request) const {
    // A UI snapshot is useful for the no-I/O commit check, but it is not the
    // worker's source of truth for a cache lookup: it may have gone stale
    // between enqueue and execution.  Always take the current filesystem
    // identity on the worker before consulting retained CPU data.  An invalid
    // result deliberately remains a MISS; a later retry can use a newly
    // available identity without trusting the old snapshot.
    (void)request.identity;
    return QueryWorkerIdentity(request.path);
}

bool AdvancedPreviewHost::RequestAdvanced(const std::wstring& path, std::uint64_t generation,
                                           qiewer::preview::AdvancedPreviewMode mode,
                                           bool forceSelectedAsBaseColor,
                                           qiewer::preview::PreviewShape pbrShape,
                                           bool stageOnly) try {
    if (mode == qiewer::preview::AdvancedPreviewMode::None) return false;
    if (stageOnly && mode != qiewer::preview::AdvancedPreviewMode::Model3D) return false;
    if (!stageOnly && (!surfaceReady_ ||
            ControlledPreviewFailure(L"QIEWER_TEST_FAIL_ADVANCED_ADMISSION"))) return false;
    if (path.empty() || !initialized_ || stop_.load(std::memory_order_acquire) || !EnsureWorker())
        return false;
    if (mode == qiewer::preview::AdvancedPreviewMode::PbrMaterial) {
        pbrForceSelectedAsBaseColor_ = forceSelectedAsBaseColor;
    }
    WorkRequest request{WorkKind::Advanced, path, generation, mode};
    request.forceSelectedAsBaseColor = forceSelectedAsBaseColor;
    request.pbrShape = pbrShape;
    request.stageOnly = stageOnly;
    if (!stageOnly && mode == qiewer::preview::AdvancedPreviewMode::Model3D &&
        stagedAdvanced_ && stagedAdvanced_->success &&
        stagedAdvanced_->generation == generation &&
        NormalizePath(stagedAdvanced_->path) == NormalizePath(path) &&
        stagedAdvanced_->prepared.deferredModel) {
        request.stagedPrepared.emplace(std::move(stagedAdvanced_->prepared));
        stagedAdvanced_.reset();
    }
    return Queue(std::move(request));
} catch (const std::bad_alloc&) {
    return false;
}

void AdvancedPreviewHost::RequestEnvironment(const std::wstring& path, std::uint64_t generation) {
    if (!surfaceReady_ || !bridge_.AdvancedActive()) return;
    Queue(WorkRequest{WorkKind::Environment, path, generation, bridge_.ActiveMode()});
}

void AdvancedPreviewHost::RequestEnvironmentFile(const std::wstring& sourcePath,
                                                  const std::wstring& environmentPath,
                                                  std::uint64_t generation) {
    if (!surfaceReady_ || !bridge_.AdvancedActive() || environmentPath.empty()) return;
    WorkRequest request{WorkKind::Environment, sourcePath, generation, bridge_.ActiveMode()};
    request.auxiliaryPath = environmentPath;
    Queue(std::move(request));
}

bool AdvancedPreviewHost::SetModelMaterialPreview(qiewer::preview::ModelMaterialPreset preset) {
    if (!initialized_ || stop_.load(std::memory_order_acquire) || ModelOptimizeBusy() ||
        ActiveMode() != qiewer::preview::AdvancedPreviewMode::Model3D ||
        !qiewer::preview::IsValidModelMaterialPreset(preset) ||
        (preset == qiewer::preview::ModelMaterialPreset::Original && !HasOriginalModelMaterial())) return false;
    if (!EnsureWorker()) return false;
    WorkRequest request;
    {
        std::lock_guard<std::mutex> lock(currentStateMutex_);
        request.path = currentPath_;
        request.generation = currentGeneration_;
    }
    request.materialPreset = preset;
    request.materialSerial = materialSerial_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        pendingMaterial_ = std::move(request);
    }
    workCv_.notify_one();
    return true;
}

void AdvancedPreviewHost::WorkerMain() {
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        WorkRequest request;
        bool resizeOnly = false;
        bool materialOnly = false;
        {
            std::unique_lock<std::mutex> lock(workMutex_);
            workCv_.wait(lock, [this]() {
                return stop_.load(std::memory_order_acquire) || pending_.has_value() ||
                    pendingMaterial_.has_value() || pendingResizeWork_;
            });
            if (stop_.load(std::memory_order_acquire)) break;
            if (pending_) {
                request = std::move(*pending_);
                pending_.reset();
            } else if (pendingMaterial_) {
                request = std::move(*pendingMaterial_);
                pendingMaterial_.reset();
                materialOnly = true;
            } else {
                pendingResizeWork_ = false;
                resizeOnly = true;
            }
            if (request.kind == WorkKind::Browse2D && request.stageOnly) {
                activeBrowse2DStagePath_ = NormalizePath(request.path);
            }
        }

        if (materialOnly) {
            // A newer material intent coalesces independently of scene/environment
            // work. Never cancel a complete in-flight response to supersede a preset.
            const auto obsolete = [this, &request]() {
                return stop_.load(std::memory_order_acquire) ||
                    materialSerial_.load(std::memory_order_acquire) != request.materialSerial ||
                    !SameCurrent(request.path, request.generation);
            };
            if (obsolete()) continue;
            std::wstring error;
            // Only navigation/shutdown cancel pipe I/O. A newer preset must drain
            // its predecessor's response so the warm channel remains synchronized.
            const auto cancelled = [this, &request]() {
                return stop_.load(std::memory_order_acquire) || !SameCurrent(request.path, request.generation);
            };
            bool applied = false;
            try {
                applied = bridge_.SetModelMaterialPreview(
                    request.materialPreset, request.generation, error, cancelled);
            } catch (...) {
                fasticc::AppendDiagnosticLog(L"MODEL_MATERIAL", L"event=failed exception");
            }
            if (!obsolete()) {
                fasticc::AppendDiagnosticLog(L"MODEL_MATERIAL", applied
                    ? L"event=applied preset=" + std::to_wstring(static_cast<unsigned>(request.materialPreset))
                    : L"event=failed error=" + error);
            } else if (applied && !cancelled()) {
                fasticc::AppendDiagnosticLog(L"MODEL_MATERIAL", L"event=ack-superseded");
            }
            // Consume every acknowledged same-scene frame, including a choice
            // superseded while its response was in flight. Its keyed texture
            // must reach key=0 before the next material can publish a frame.
            if (applied && !cancelled() && owner_ && completionMessage_)
                PostMessageW(owner_, completionMessage_, 1u, 0);
            continue;
        }

        if (resizeOnly) {
            bridge_.RunPendingResizeOnWorker();
            continue;
        }

        const bool advanced = request.kind == WorkKind::Advanced;
        const bool browse2D = request.kind == WorkKind::Browse2D;
        std::unique_ptr<Completion> completion;
        try {
            if ((browse2D && ControlledPreviewFailure(L"QIEWER_TEST_FAIL_BROWSE2D_ALLOCATION")) ||
                (advanced && !request.stageOnly &&
                    ControlledPreviewFailure(L"QIEWER_TEST_FAIL_ADVANCED_ALLOCATION"))) throw std::bad_alloc{};
            completion = std::make_unique<Completion>();
        } catch (...) {
            if (browse2D || advanced) {
                if (browse2D && request.stageOnly) {
                    std::lock_guard<std::mutex> lock(workMutex_);
                    activeBrowse2DStagePath_.clear();
                }
                Completion terminal;
                terminal.kind = advanced ? CompletionKind::Advanced : CompletionKind::Browse2D;
                terminal.requestedMode = request.mode;
                terminal.path = std::move(request.path);
                terminal.generation = request.generation;
                terminal.serial = request.serial;
                terminal.stageOnly = request.stageOnly;
                RetainWorkCompletion(std::move(terminal));
            }
            continue;
        }
        completion->generation = request.generation;
        completion->serial = request.serial;
        completion->requestedMode = request.mode;
        completion->stageOnly = request.stageOnly;
        if (browse2D) completion->kind = CompletionKind::Browse2D;
        if (advanced) completion->kind = CompletionKind::Advanced;
        try {
            completion->path = request.path;
            completion->probe = bridge_.ProbeLightweight(request.path);
            completion->hasProbe = true;

            const qiewer::preview::pbr::CancelFn cancelled = [this, serial = request.serial]() {
                return stop_.load(std::memory_order_acquire) ||
                       workSerial_.load(std::memory_order_acquire) != serial;
            };
            switch (request.kind) {
                case WorkKind::Probe:
                    completion->kind = CompletionKind::Probe;
                    completion->success = completion->probe.valid;
                    break;
                case WorkKind::Browse2D: {
                    completion->kind = CompletionKind::Browse2D;
                    FileIdentityRecord identityBefore = ResolveWorkerIdentity(request);
                    completion->identity = identityBefore;
                    // Publish the worker's known directory policy before indexing.
                    // A fast first decode can finish before the folder scan does.
                    if (identityBefore.valid && pathPolicyPublisher_)
                        pathPolicyPublisher_(identityBefore.logicalPathKey);
                    const LogicalPathKey key = MakeKey(request.path);
                    {
                        std::lock_guard<std::mutex> lock(currentStateMutex_);
                        if (currentGeneration_ == request.generation && currentPath_ == request.path)
                            currentPathKey_ = key;
                    }
                    Browse2DRetainedRecord cached;
                    bool cacheHit = false;
                    {
                        std::lock_guard<std::mutex> lock(retainedMutex_);
                        auto it = retained2D_.find(key);
                        if (it != retained2D_.end()) {
                            if (!identityBefore.valid) {
                                fasticc::AppendDiagnosticLog(
                                    L"DEFERRED_2D_MISS",
                                    L"reason=unknown_identity path=" + request.path);
                            } else if (!SameFileIdentity(it->second.identity, identityBefore)) {
                                fasticc::AppendDiagnosticLog(
                                    L"DEFERRED_2D_MISS",
                                    L"reason=identity_mismatch path=" + request.path);
                                EraseRetained2DLocked(key);
                            } else if (!RetainedBrowsePayloadCoversViewport(
                                           it->second, request.viewportWidth, request.viewportHeight)) {
                                fasticc::AppendDiagnosticLog(
                                    L"DEFERRED_2D_MISS",
                                    L"reason=viewport_too_small cached=" +
                                        std::to_wstring(it->second.payload.Width()) + L"x" +
                                        std::to_wstring(it->second.payload.Height()) +
                                        L" viewport=" + std::to_wstring(request.viewportWidth) + L"x" +
                                        std::to_wstring(request.viewportHeight) +
                                        L" path=" + request.path);
                            } else {
                                it->second.lastUse = ++retainedLastUseCounter_;
                                cached = it->second;
                                cacheHit = true;
                            }
                        } else {
                            fasticc::AppendDiagnosticLog(
                                L"DEFERRED_2D_MISS",
                                L"reason=not_cached path=" + request.path);
                        }
                    }

                    if (cacheHit) {
                        if (request.stageOnly) {
                            completion->success = true;
                            fasticc::AppendDiagnosticLogVerbose(
                                L"DEFERRED_2D_PREFETCH",
                                L"event=retained-hit bytes=" + std::to_wstring(cached.cpuBytes) +
                                L" path=" + request.path);
                            break;
                        }
                        // The GPU preparation is part of the untrusted window:
                        // a replacement can happen while the CPU payload is
                        // being uploaded.  Do not qualify this as a hit until
                        // the post-prepare identity check has completed.
                        completion->success = bridge_.PrepareFromCpuFor(
                            cached.payload, request.generation, request.path,
                            completion->prepared, completion->error);
                        if (!completion->success) break;
                        if (cancelled()) {
                            completion->success = false;
                            completion->error = L"二维预览已取消。";
                            break;
                        }
                        if (completion->prepared.image.texture) {
                            D3D11_TEXTURE2D_DESC desc{};
                            completion->prepared.image.texture->GetDesc(&desc);
                            fasticc::AppendDiagnosticLog(
                                L"DEFERRED_2D_GPU_PREPARE",
                                L"path=" + request.path + L" stage=cache_hit width=" +
                                std::to_wstring(desc.Width) + L" height=" + std::to_wstring(desc.Height) +
                                L" format=" + std::to_wstring(static_cast<unsigned>(desc.Format)) +
                                L" mips=" + std::to_wstring(desc.MipLevels) +
                                L" array=" + std::to_wstring(desc.ArraySize) +
                                L" samples=" + std::to_wstring(desc.SampleDesc.Count));
                        }
                        const FileIdentityRecord identityAfter = QueryWorkerIdentity(request.path);
                        if (!identityAfter.valid) {
                            fasticc::AppendDiagnosticLog(
                                L"DEFERRED_2D_MISS",
                                L"reason=unknown_identity_after_prepare path=" + request.path);
                            // Unknown is a fail-closed MISS, not proof that a
                            // previously verified record changed. Preserve it
                            // for a later retry once the background identity
                            // source becomes available again.
                            completion->identity = {};
                            completion->success = false;
                            completion->error = L"文件身份尚未可用，稍后重试二维预览。";
                            break;
                        }
                        if (!SameFileIdentity(identityBefore, identityAfter)) {
                            fasticc::AppendDiagnosticLog(
                                L"DEFERRED_2D_MISS",
                                L"reason=identity_changed_after_prepare path=" + request.path);
                            std::lock_guard<std::mutex> lock(retainedMutex_);
                            EraseRetained2DLocked(key);
                            completion->identity = {};
                            completion->success = false;
                            completion->error = L"文件在二维预览准备期间发生变化。";
                            break;
                        }
                        completion->identity = identityAfter;
                        completion->sourceWidth = cached.sourceWidth;
                        completion->sourceHeight = cached.sourceHeight;
                        fasticc::AppendDiagnosticLog(
                            L"DEFERRED_2D_CPU_HIT",
                            L"path=" + request.path + L" bytes=" + std::to_wstring(cached.cpuBytes));
                    } else {
                        // Publish a bounded target frame before the authoritative
                        // viewport decode on this same worker/serial. EXR samples
                        // fewer scanlines for cold navigation; OpenEXR still owns
                        // compression-block decoding. Navigation cancels refinement.
                        if (!request.stageOnly && (IsRadianceFirstFramePath(request.path) || IsExrStageHandoffPath(request.path))) {
                            qiewer::preview::Browse2DCpuPayload firstPayload;
                            std::uint32_t firstSourceWidth = 0u;
                            std::uint32_t firstSourceHeight = 0u;
                            std::wstring firstError;
                            if (bridge_.DecodeBrowse2DBoundedFor(
                                    request.path, IsExrStageHandoffPath(request.path) ? kExrBrowseFirstFrameEdge : kRadianceBrowseFirstFrameEdge,
                                    firstPayload, firstSourceWidth, firstSourceHeight,
                                    firstError, cancelled) &&
                                !firstPayload.empty() && !cancelled()) {
                                qiewer::preview::PreparedPreview firstPrepared;
                                std::wstring firstPrepareError;
                                if (bridge_.PrepareFromCpuFor(
                                        firstPayload, request.generation, request.path,
                                        firstPrepared, firstPrepareError) &&
                                    !cancelled()) {
                                    const FileIdentityRecord firstIdentityAfter =
                                        QueryWorkerIdentity(request.path);
                                    const bool identitySafe = firstIdentityAfter.valid &&
                                        (!identityBefore.valid ||
                                         SameFileIdentity(identityBefore, firstIdentityAfter));
                                    if (identitySafe) {
                                        auto first = std::make_unique<Completion>();
                                        first->kind = CompletionKind::Browse2D;
                                        first->path = request.path;
                                        first->generation = request.generation;
                                        first->serial = request.serial;
                                        first->success = true;
                                        first->browseViewportReady = false;
                                        first->sourceWidth = firstSourceWidth;
                                        first->sourceHeight = firstSourceHeight;
                                        // Same fail-closed identity rule as the
                                        // authoritative cold decode: a request
                                        // that began with unknown identity may be
                                        // shown, but it cannot claim authority.
                                        if (identityBefore.valid) {
                                            first->identity = firstIdentityAfter;
                                        }
                                        first->prepared = std::move(firstPrepared);
                                        fasticc::AppendDiagnosticLog(
                                            L"DEFERRED_2D_FIRST_FRAME",
                                            L"size=" + std::to_wstring(firstPayload.Width()) + L"x" +
                                                std::to_wstring(firstPayload.Height()) +
                                            L" source=" + std::to_wstring(firstSourceWidth) + L"x" +
                                                std::to_wstring(firstSourceHeight) +
                                            L" bytes=" + std::to_wstring(firstPayload.ByteSize()) +
                                            L" path=" + request.path);
                                        Completion* firstRaw = first.release();
                                        if (!owner_ || !PostMessageW(
                                                owner_, completionMessage_, 0,
                                                reinterpret_cast<LPARAM>(firstRaw))) {
                                            delete firstRaw;
                                        }
                                    }
                                }
                            }
                            if (cancelled()) {
                                completion->success = false;
                                completion->error = L"二维预览已取消。";
                                break;
                            }
                        }

                        fasticc::AppendDiagnosticLog(
                            L"DEFERRED_2D_DECODE",
                            L"path=" + request.path + L" reason=cache_miss");
                        qiewer::preview::Browse2DCpuPayload payload;
                        const bool decoded = bridge_.DecodeBrowse2DFor(
                            request.path, payload, completion->error, cancelled);
                        if (decoded && !payload.empty()) {
                            if (cancelled()) {
                                completion->success = false;
                                completion->error = L"二维预览已取消。";
                                break;
                            }
                            std::uint32_t sourceWidth =
                                static_cast<std::uint32_t>(std::max(0, payload.Width()));
                            std::uint32_t sourceHeight =
                                static_cast<std::uint32_t>(std::max(0, payload.Height()));
                            std::size_t retainedBudget = 0u;
                            {
                                std::lock_guard<std::mutex> lock(retainedMutex_);
                                retainedBudget = maxRetainedCpuBytes_;
                            }
                            const std::size_t decodedBytes = payload.ByteSize();
                            const bool constrained = ConstrainHdrBrowsePayloadToViewport(
                                payload, request.viewportWidth, request.viewportHeight,
                                retainedBudget, cancelled, sourceWidth, sourceHeight);
                            completion->sourceWidth = sourceWidth;
                            completion->sourceHeight = sourceHeight;
                            if (cancelled()) {
                                completion->success = false;
                                completion->error = L"二维预览已取消。";
                                break;
                            }
                            if (constrained) {
                                fasticc::AppendDiagnosticLog(
                                    L"DEFERRED_2D_VIEWPORT_PROXY",
                                    L"source=" + std::to_wstring(sourceWidth) + L"x" +
                                        std::to_wstring(sourceHeight) +
                                        L" proxy=" + std::to_wstring(payload.Width()) + L"x" +
                                        std::to_wstring(payload.Height()) +
                                        L" beforeBytes=" + std::to_wstring(decodedBytes) +
                                        L" afterBytes=" + std::to_wstring(payload.ByteSize()) +
                                        L" viewport=" + std::to_wstring(request.viewportWidth) + L"x" +
                                        std::to_wstring(request.viewportHeight) +
                                        L" path=" + request.path);
                            }
                            if (request.stageOnly) {
                                const FileIdentityRecord identityAfter =
                                    QueryWorkerIdentity(request.path);
                                if (!identityBefore.valid || !identityAfter.valid ||
                                    !SameFileIdentity(identityBefore, identityAfter)) {
                                    completion->identity = {};
                                    completion->success = false;
                                    completion->error = L"二维预览预热期间文件身份发生变化或不可用。";
                                    fasticc::AppendDiagnosticLogVerbose(
                                        L"DEFERRED_2D_PREFETCH",
                                        L"event=identity-rejected path=" + request.path);
                                    break;
                                }
                                StoreRetained2D(
                                    request.path, identityAfter, payload,
                                    sourceWidth, sourceHeight);
                                completion->identity = identityAfter;
                                completion->success = true;
                                fasticc::AppendDiagnosticLog(
                                    L"DEFERRED_2D_PREFETCH",
                                    L"event=stored source=" +
                                        std::to_wstring(sourceWidth) + L"x" +
                                        std::to_wstring(sourceHeight) +
                                    L" retained=" + std::to_wstring(payload.Width()) + L"x" +
                                        std::to_wstring(payload.Height()) +
                                    L" bytes=" + std::to_wstring(payload.ByteSize()) +
                                    L" path=" + request.path);
                                break;
                            }

                            const bool prepared = bridge_.PrepareFromCpuFor(
                                payload, request.generation, request.path,
                                completion->prepared, completion->error);
                            if (!prepared) {
                                completion->success = false;
                                break;
                            }
                            if (cancelled()) {
                                completion->success = false;
                                completion->error = L"二维预览已取消。";
                                break;
                            }
                            if (completion->prepared.image.texture) {
                                D3D11_TEXTURE2D_DESC desc{};
                                completion->prepared.image.texture->GetDesc(&desc);
                                fasticc::AppendDiagnosticLog(
                                    L"DEFERRED_2D_GPU_PREPARE",
                                    L"path=" + request.path + L" stage=decode width=" +
                                    std::to_wstring(desc.Width) + L" height=" + std::to_wstring(desc.Height) +
                                    L" format=" + std::to_wstring(static_cast<unsigned>(desc.Format)) +
                                    L" mips=" + std::to_wstring(desc.MipLevels) +
                                    L" array=" + std::to_wstring(desc.ArraySize) +
                                    L" samples=" + std::to_wstring(desc.SampleDesc.Count));
                            }
                            const FileIdentityRecord identityAfter = QueryWorkerIdentity(request.path);
                            if (!identityAfter.valid) {
                                fasticc::AppendDiagnosticLog(
                                    L"DEFERRED_2D_MISS",
                                    L"reason=unknown_identity_after_prepare path=" + request.path);
                                completion->identity = {};
                                completion->success = false;
                                completion->error = L"文件身份尚未可用，稍后重试二维预览。";
                                break;
                            }
                            if (identityBefore.valid && !SameFileIdentity(identityBefore, identityAfter)) {
                                fasticc::AppendDiagnosticLog(
                                    L"DEFERRED_2D_MISS",
                                    L"reason=identity_changed_after_prepare path=" + request.path);
                                std::lock_guard<std::mutex> lock(retainedMutex_);
                                EraseRetained2DLocked(key);
                                completion->identity = {};
                                completion->success = false;
                                completion->error = L"文件在二维预览准备期间发生变化。";
                                break;
                            }
                            // An unknown pre-decode identity is sufficient for
                            // a cold display once the post-decode snapshot is
                            // valid, but it is not sufficient to publish a
                            // retained record: the payload could have been
                            // decoded before the file became identifiable.
                            if (identityBefore.valid) {
                                StoreRetained2D(
                                    request.path, identityAfter, payload,
                                    sourceWidth, sourceHeight);
                                completion->identity = identityAfter;
                            } else {
                                fasticc::AppendDiagnosticLog(
                                    L"DEFERRED_2D_MISS",
                                    L"reason=unknown_identity_before_decode_not_retained path=" + request.path);
                                // The after snapshot cannot prove which file
                                // version produced a decode that started while
                                // the worker identity was unknown.  It may be
                                // shown as a cold surface, but must not stamp
                                // that surface with a new source identity.
                                completion->identity = {};
                            }
                            completion->success = true;
                        } else {
                            completion->success = false;
                        }
                    }
                    break;
                }
                case WorkKind::Advanced:
                    if (request.stagedPrepared) {
                        completion->prepared = std::move(*request.stagedPrepared);
                        completion->success = bridge_.RealizePreparedForCommit(
                            completion->prepared, completion->error, cancelled);
                    } else {
                        completion->success = bridge_.PrepareAdvancedFor(
                            request.path, request.generation, request.mode, completion->prepared, completion->error,
                            cancelled, request.forceSelectedAsBaseColor, request.pbrShape, request.stageOnly);
                    }
                    break;
                case WorkKind::Environment:
                    completion->kind = CompletionKind::Environment;
                    completion->nearbyEnvironment = request.auxiliaryPath.empty();
                    completion->success = completion->nearbyEnvironment
                        ? bridge_.PrepareEnvironmentFor(
                            request.path, request.generation, completion->prepared, completion->error, cancelled)
                        : bridge_.PrepareEnvironmentFileFor(
                            request.path, request.auxiliaryPath, request.generation,
                            completion->prepared, completion->error, cancelled);
                    break;
                case WorkKind::ModelOptimize:
                    completion->kind = CompletionKind::ModelOptimize;
                    completion->showingOptimized = true;
                    completion->success = bridge_.PrepareModelOptimizeFor(
                        request.path, request.generation, request.optimizeOptions,
                        completion->prepared, completion->error, cancelled);
                    modelOptimizeBusy_.store(false, std::memory_order_release);
                    break;
                case WorkKind::ModelSwitchVariant:
                    completion->kind = CompletionKind::ModelSwitchVariant;
                    completion->showingOptimized = request.showOptimizedVariant;
                    completion->success = bridge_.PrepareSwitchModelVariantFor(
                        request.path, request.generation, request.showOptimizedVariant,
                        completion->prepared, completion->error, cancelled);
                    modelOptimizeBusy_.store(false, std::memory_order_release);
                    break;
            }
        } catch (const std::bad_alloc&) {
            if (request.kind == WorkKind::ModelOptimize || request.kind == WorkKind::ModelSwitchVariant) {
                modelOptimizeBusy_.store(false, std::memory_order_release);
            }
            completion->success = false;
            completion->error.clear();
        } catch (const std::exception& ex) {
            if (request.kind == WorkKind::ModelOptimize || request.kind == WorkKind::ModelSwitchVariant) {
                modelOptimizeBusy_.store(false, std::memory_order_release);
            }
            completion->success = false;
            try { completion->error = L"高级预览异常：" + Utf8ErrorToWide(ex.what()); } catch (...) {}
        } catch (...) {
            if (request.kind == WorkKind::ModelOptimize || request.kind == WorkKind::ModelSwitchVariant) {
                modelOptimizeBusy_.store(false, std::memory_order_release);
            }
            completion->success = false;
            try { completion->error = L"高级预览发生未知异常，已取消本次加载。"; } catch (...) {}
        }

        if (browse2D && request.stageOnly) {
            std::lock_guard<std::mutex> lock(workMutex_);
            activeBrowse2DStagePath_.clear();
        }
        if (stop_.load(std::memory_order_acquire)) break;
        if (completion->path.empty()) completion->path = std::move(request.path);
        if (advanced) {
            RetainWorkCompletion(std::move(*completion));
            continue;
        }
        const bool failPost = browse2D && ControlledPreviewFailure(L"QIEWER_TEST_FAIL_BROWSE2D_POST");
        if (!failPost && owner_ &&
            PostMessageW(owner_, completionMessage_, 0, reinterpret_cast<LPARAM>(completion.get()))) {
            completion.release();
        } else if (browse2D) {
            RetainWorkCompletion(std::move(*completion));
        }
    }
    if (SUCCEEDED(comResult)) CoUninitialize();
}

bool AdvancedPreviewHost::SameCurrent(const std::wstring& path, std::uint64_t generation) const {
    std::lock_guard<std::mutex> lock(currentStateMutex_);
    return generation == currentGeneration_ && NormalizePath(path) == NormalizePath(currentPath_);
}

bool AdvancedPreviewHost::CompletionStillCurrent(
    const Completion& completion,
    std::uint64_t currentGeneration,
    const std::wstring& currentPath,
    const FileIdentityRecord& currentIdentity) const {
    if (!SameCurrent(currentPath, currentGeneration) ||
        completion.generation != currentGeneration ||
        NormalizePath(completion.path) != NormalizePath(currentPath)) {
        return false;
    }
    if (completion.kind == CompletionKind::Export || completion.kind == CompletionKind::ModelExport) return true;
    // A failed Browse2D completion must still reach the UI so it can clear its
    // pending/busy state. For a successful result, a valid UI snapshot that
    // disagrees with a valid worker result rejects the commit. Either side may
    // be unknown for a cold surface; that surface carries no source authority
    // and must not turn a completed load into an unbounded pending state.
    if (completion.kind == CompletionKind::Browse2D && completion.success &&
        completion.identity.valid && currentIdentity.valid &&
        !SameFileIdentity(completion.identity, currentIdentity)) {
        return false;
    }
    return completion.serial != 0u &&
        completion.serial == workSerial_.load(std::memory_order_acquire);
}

bool AdvancedPreviewHost::ApplyCompletion(Completion& completion, std::uint64_t currentGeneration,
                                           const std::wstring& currentPath,
                                           const FileIdentityRecord& currentIdentity) {
    if (!CompletionStillCurrent(completion, currentGeneration, currentPath, currentIdentity)) return false;
    if (completion.kind == CompletionKind::Export || completion.kind == CompletionKind::ModelExport) return completion.success;
    if (completion.hasProbe) {
        bridge_.ApplyProbe(std::move(completion.probe), currentGeneration, currentPath);
    }
    if (completion.kind == CompletionKind::Probe) return true;
    if (!completion.success) return false;
    // A cold decode may begin while the background identity source is
    // unavailable.  It can still commit its prepared surface, but its empty
    // identity deliberately leaves the UI without source authority; the
    // receiver must not stamp this presentation as a newly verified file.
    if (completion.kind == CompletionKind::Browse2D && currentIdentity.valid &&
        completion.identity.valid && !SameFileIdentity(completion.identity, currentIdentity)) return false;
    if (completion.kind == CompletionKind::Advanced && completion.stageOnly) {
        stagedAdvanced_.emplace(std::move(completion));
        return true;
    }
    if (completion.kind == CompletionKind::Advanced) stagedAdvanced_.reset();
    if (!bridge_.Commit(std::move(completion.prepared), currentGeneration, currentPath)) return false;
    // The target now owns source authority and has a complete prepared surface.
    // Only here may stale-while-revalidate release the previous swap-chain frame.
    preserveVisibleSurfaceUntilCommit_ = false;
    RefreshSurfaceVisibility();
    bridge_.Render();
    return true;
}

bool AdvancedPreviewHost::HasStagedAdvanced(std::uint64_t currentGeneration,
                                             const std::wstring& currentPath) const {
    return stagedAdvanced_.has_value() && SameCurrent(currentPath, currentGeneration) &&
        stagedAdvanced_->generation == currentGeneration &&
        NormalizePath(stagedAdvanced_->path) == NormalizePath(currentPath) &&
        stagedAdvanced_->success;
}

void AdvancedPreviewHost::Resize(const RECT& viewport, bool allowGpuResize) {
    if (!surfaceReady_ || !surface_ || !IsWindow(surface_)) return;
    const int width = std::max<LONG>(1, viewport.right - viewport.left);
    const int height = std::max<LONG>(1, viewport.bottom - viewport.top);
    const bool gpuResize = allowGpuResize &&
        !bridge_.ViewportSizeMatches(static_cast<unsigned>(width), static_cast<unsigned>(height));
    const auto insertAfter = ResolveSurfaceInsertAfter();
    UINT moveFlags = SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    if (!insertAfter.has_value()) moveFlags |= SWP_NOZORDER;
    SetWindowPos(surface_, insertAfter.value_or(nullptr), viewport.left, viewport.top, width, height,
                 moveFlags);

    // A window region is expressed in the child window's local coordinates and
    // is not automatically rebuilt when SetWindowPos changes the surface size.
    // Reapply the requested parent-overlay hole after every move/resize before
    // presenting another D3D frame. This closes the stale-hole/old-size bug seen
    // after live resize, DPI changes, restore, and first advanced-preview layout.
    ApplyParentOverlayOcclusion();

    // ResizeBuffers discards the current swap-chain image. EnsureSurface() is
    // called on every deferred navigation, so resizing an unchanged viewport
    // used to erase the retained HDR/EXR frame before the next decode committed.
    if (gpuResize) {
        std::uint64_t generation = 0u;
        {
            std::lock_guard<std::mutex> lock(currentStateMutex_);
            generation = currentGeneration_;
        }
        bridge_.Resize(static_cast<unsigned>(width), static_cast<unsigned>(height), generation);
    }
    RefreshSurfaceVisibility();
    // A real resize discards the presented back buffer. Re-present immediately
    // when the bridge owns current pixels; unchanged navigation must not touch it.
    if (gpuResize && bridge_.SurfaceShouldBeVisible()) bridge_.Render();
}

void AdvancedPreviewHost::ResetAppliedParentOverlayOcclusion() {
    if (parentOverlayOcclusionActive_ && surface_ && IsWindow(surface_)) {
        SetWindowRgn(surface_, nullptr, TRUE);
    }
    parentOverlayOcclusionActive_ = false;
    parentOverlayApplied_.clear();
    parentOverlaySurfaceWidth_ = 0;
    parentOverlaySurfaceHeight_ = 0;
}

void AdvancedPreviewHost::ApplyParentOverlayOcclusion() {
    if (!surfaceReady_ || !surface_ || !IsWindow(surface_)) return;
    if (parentOverlayRequested_.empty()) {
        ResetAppliedParentOverlayOcclusion();
        return;
    }

    RECT surfaceScreen{};
    if (!GetWindowRect(surface_, &surfaceScreen)) {
        ResetAppliedParentOverlayOcclusion();
        return;
    }
    POINT surfaceOrigin{surfaceScreen.left, surfaceScreen.top};
    if (!ScreenToClient(owner_, &surfaceOrigin)) {
        ResetAppliedParentOverlayOcclusion();
        return;
    }

    RECT client{};
    if (!GetClientRect(surface_, &client)) {
        ResetAppliedParentOverlayOcclusion();
        return;
    }

    std::vector<ParentOverlayOcclusion> effective;
    effective.reserve(parentOverlayRequested_.size());
    for (const ParentOverlayOcclusion& requested : parentOverlayRequested_) {
        RECT cut{
            requested.rect.left - surfaceOrigin.x,
            requested.rect.top - surfaceOrigin.y,
            requested.rect.right - surfaceOrigin.x,
            requested.rect.bottom - surfaceOrigin.y};
        RECT clipped{};
        if (!IntersectRect(&clipped, &client, &cut) ||
            clipped.right <= clipped.left || clipped.bottom <= clipped.top) continue;
        effective.push_back(ParentOverlayOcclusion{cut, std::max(0, requested.cornerRadiusPx)});
    }
    if (effective.empty()) {
        ResetAppliedParentOverlayOcclusion();
        return;
    }

    const LONG surfaceWidth = client.right - client.left;
    const LONG surfaceHeight = client.bottom - client.top;
    bool sameApplied = parentOverlayOcclusionActive_ &&
        parentOverlaySurfaceWidth_ == surfaceWidth && parentOverlaySurfaceHeight_ == surfaceHeight &&
        parentOverlayApplied_.size() == effective.size();
    if (sameApplied) {
        for (std::size_t i = 0; i < effective.size(); ++i) {
            if (!EqualRect(&parentOverlayApplied_[i].rect, &effective[i].rect) ||
                parentOverlayApplied_[i].cornerRadiusPx != effective[i].cornerRadiusPx) {
                sameApplied = false;
                break;
            }
        }
    }
    if (sameApplied) return;

    HRGN visible = CreateRectRgn(client.left, client.top, client.right, client.bottom);
    if (!visible) return;
    for (const ParentOverlayOcclusion& overlay : effective) {
        const int radius = overlay.cornerRadiusPx;
        HRGN hole = radius > 0
            ? CreateRoundRectRgn(overlay.rect.left, overlay.rect.top, overlay.rect.right, overlay.rect.bottom,
                                 radius * 2, radius * 2)
            : CreateRectRgn(overlay.rect.left, overlay.rect.top, overlay.rect.right, overlay.rect.bottom);
        if (!hole) {
            DeleteObject(visible);
            return;
        }
        const int combined = CombineRgn(visible, visible, hole, RGN_DIFF);
        DeleteObject(hole);
        if (combined == ERROR) {
            DeleteObject(visible);
            return;
        }
    }
    if (SetWindowRgn(surface_, visible, TRUE) == 0) {
        DeleteObject(visible);
        return;
    }
    parentOverlayApplied_ = std::move(effective);
    parentOverlaySurfaceWidth_ = surfaceWidth;
    parentOverlaySurfaceHeight_ = surfaceHeight;
    parentOverlayOcclusionActive_ = true;
}

void AdvancedPreviewHost::SetParentOverlayOcclusions(
    const std::vector<ParentOverlayOcclusion>& parentOverlays) {
    std::vector<ParentOverlayOcclusion> requested;
    requested.reserve(parentOverlays.size());
    for (const ParentOverlayOcclusion& overlay : parentOverlays) {
        if (overlay.rect.right <= overlay.rect.left || overlay.rect.bottom <= overlay.rect.top) continue;
        requested.push_back(ParentOverlayOcclusion{overlay.rect, std::max(0, overlay.cornerRadiusPx)});
    }
    bool changed = requested.size() != parentOverlayRequested_.size();
    if (!changed) {
        for (std::size_t i = 0; i < requested.size(); ++i) {
            if (!EqualRect(&requested[i].rect, &parentOverlayRequested_[i].rect) ||
                requested[i].cornerRadiusPx != parentOverlayRequested_[i].cornerRadiusPx) {
                changed = true;
                break;
            }
        }
    }
    if (!changed) return;
    parentOverlayRequested_ = std::move(requested);
    ApplyParentOverlayOcclusion();
    if (SurfaceVisible() && bridge_.SurfaceShouldBeVisible()) bridge_.Render(false);
}

void AdvancedPreviewHost::SetParentOverlayOcclusion(const RECT* parentRect, int cornerRadiusPx) {
    if (!parentRect || parentRect->right <= parentRect->left || parentRect->bottom <= parentRect->top) {
        SetParentOverlayOcclusions({});
        return;
    }
    SetParentOverlayOcclusions({ParentOverlayOcclusion{*parentRect, std::max(0, cornerRadiusPx)}});
}

std::optional<HWND> AdvancedPreviewHost::ResolveSurfaceInsertAfter() const noexcept {
    if (!surface_ || !IsWindow(surface_)) return std::nullopt;
    const bool backdropShown = backdrop_ && IsWindow(backdrop_) &&
        GetParent(backdrop_) == owner_ &&
        (GetWindowLongPtrW(backdrop_, GWL_STYLE) & WS_VISIBLE) != 0;
    if (backdropShown) {
        // Keep the parent's Flip-Model D2D backdrop at the very bottom of
        // child Z-order so surface_ stays immediately above it and below all
        // toolbar/native controls. Never move surface_ to HWND_BOTTOM while
        // backdrop_ is shown, because doing so places backdrop_ on top of
        // the 3D swap chain and triggers a visible 1-frame flash during zoom.
        if (GetWindow(backdrop_, GW_HWNDNEXT) != nullptr) {
            SetWindowPos(backdrop_, HWND_BOTTOM, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                         SWP_NOOWNERZORDER | SWP_NOREDRAW);
        }
        HWND aboveBackdrop = GetWindow(backdrop_, GW_HWNDPREV);
        if (aboveBackdrop == surface_) return std::nullopt;
        return aboveBackdrop ? aboveBackdrop : HWND_TOP;
    }
    if (GetWindow(surface_, GW_HWNDNEXT) == nullptr) return std::nullopt;
    return HWND_BOTTOM;
}

void AdvancedPreviewHost::RefreshSurfaceVisibility() {
    if (!surfaceReady_ || !surface_ || !IsWindow(surface_)) return;
    if (!bridge_.SurfaceShouldBeVisible()) {
        // Source authority is intentionally invalid while a new DeferredPreview2D
        // target decodes, but presentation authority remains with the last complete
        // swap-chain frame. Do not expose the stale parent D2D raster underneath.
        if (preserveVisibleSurfaceUntilCommit_ && IsWindowVisible(surface_)) return;
        ShowWindow(surface_, SW_HIDE);
        return;
    }

    // Keep surface below toolbar/native child controls and directly above the
    // Flip-Model D2D backdrop child (when present). Avoid redundant SetWindowPos
    // calls when the surface is already shown in the exact desired Z-order slot.
    const bool wasShown = (GetWindowLongPtrW(surface_, GWL_STYLE) & WS_VISIBLE) != 0;
    const auto insertAfter = ResolveSurfaceInsertAfter();
    if (!wasShown || insertAfter.has_value()) {
        UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
        if (!wasShown) flags |= SWP_SHOWWINDOW;
        if (!insertAfter.has_value()) flags |= SWP_NOZORDER;
        SetWindowPos(surface_, insertAfter.value_or(nullptr), 0, 0, 0, 0, flags);
        // Ensure the child has completed its show/paint transition before DXGI presents.
        // WM_PAINT only validates the region; it never paints over the swap-chain.
        if (!wasShown) UpdateWindow(surface_);
    }
}

void AdvancedPreviewHost::HideSurface() {
    preserveVisibleSurfaceUntilCommit_ = false;
    if (surface_ && IsWindow(surface_)) ShowWindow(surface_, SW_HIDE);
}

void AdvancedPreviewHost::LeaveAdvanced(bool restoreHdrBrowse2D) {
    materialSerial_.fetch_add(1u, std::memory_order_acq_rel);
    // Exit is a hard presentation boundary. Invalidate any environment/preview
    // preparation still running for the same file so a late completion cannot
    // resurrect the D3D child after the user has already left realtime mode.
    workSerial_.fetch_add(1, std::memory_order_acq_rel);
    modelOptimizeBusy_.store(false, std::memory_order_release);
    bridge_.CancelActiveModelIo();
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        pending_.reset();
        pendingMaterial_.reset();
    }
    if (worker_.joinable()) CancelSynchronousIo(worker_.native_handle());
    stagedAdvanced_.reset();
    if (restoreHdrBrowse2D && bridge_.RestoreHdrBrowse2D()) {
        preserveVisibleSurfaceUntilCommit_ = false;
        Render();
        return;
    }
    preserveVisibleSurfaceUntilCommit_ = restoreHdrBrowse2D && SurfaceVisible();
    bridge_.LeaveAdvanced();
    if (preserveVisibleSurfaceUntilCommit_) return;
    SetParentOverlayOcclusion(nullptr);
    HideSurface();
}

bool AdvancedPreviewHost::SurfaceVisible() const noexcept {
    return surface_ && IsWindow(surface_) && IsWindowVisible(surface_);
}

std::shared_ptr<const qiewer::preview::HdrImageData> AdvancedPreviewHost::RetainedHdrPixels(
    const std::wstring& path, const FileIdentityRecord& identity) const {
    if (!identity.valid) return {};
    const auto key = MakeKey(path);
    std::lock_guard<std::mutex> lock(retainedMutex_);
    const auto found = retained2D_.find(key);
    return found != retained2D_.end() && SameFileIdentity(found->second.identity, identity)
        ? found->second.payload.hdr : nullptr;
}

bool AdvancedPreviewHost::Browse2DImageBounds(RECT& bounds) const {
    if (!SurfaceVisible() || !bridge_.Browse2DImageBounds(bounds)) return false;
    POINT corners[]{{bounds.left, bounds.top}, {bounds.right, bounds.bottom}};
    MapWindowPoints(surface_, owner_, corners, 2);
    bounds = {corners[0].x, corners[0].y, corners[1].x, corners[1].y};
    return true;
}

void AdvancedPreviewHost::PresentBrowse2DInRect(RECT rect) {
    if (!SurfaceVisible() || !Browse2DActive()) return;
    if (!IsRectEmpty(&rect)) {
        MapWindowPoints(owner_, surface_, reinterpret_cast<POINT*>(&rect), 2);
    }
    if (bridge_.SetBrowse2DPresentationRect(rect)) Render();
}

void AdvancedPreviewHost::ApplyPbrPreviewState(const qiewer::preview::pbr::PreviewState& state) {
    bridge_.ApplyPbrPreviewState(state);
    Render();
}

void AdvancedPreviewHost::SetPbrGeneratorParams(const qiewer::preview::pbr::Params& params) {
    workSerial_.fetch_add(1, std::memory_order_acq_rel);
    if (worker_.joinable()) CancelSynchronousIo(worker_.native_handle());
    bridge_.SetPbrGeneratorParams(params);
    RequestPbrRegenerate();
}

void AdvancedPreviewHost::RequestPbrRegenerate() {
    if (!surfaceReady_ || bridge_.ActiveMode() != qiewer::preview::AdvancedPreviewMode::PbrMaterial ||
        currentPath_.empty()) return;
    RequestAdvanced(currentPath_, currentGeneration_, qiewer::preview::AdvancedPreviewMode::PbrMaterial,
                    pbrForceSelectedAsBaseColor_, bridge_.Shape());
}

bool AdvancedPreviewHost::RequestPbrExportZip(const std::wstring& outputPath,
                                               qiewer::preview::pbr::ExportOptions options) {
    auto mapSet = bridge_.ResolvedPbrMapSet();
    if (!mapSet || outputPath.empty() || !owner_ || completionMessage_ == 0u) return false;
    std::lock_guard<std::mutex> lock(exportThreadMutex_);
    if (exportBusy_.load(std::memory_order_acquire)) return false;
    if (exportThread_.joinable()) exportThread_.join();
    const HWND owner = owner_;
    const UINT message = completionMessage_;
    const std::wstring sourcePath = currentPath_;
    const std::uint64_t generation = currentGeneration_;
    PbrExportAuthorization authorization;
    std::wstring authorizationError;
    if (!CapturePbrExportAuthorization(outputPath, sourcePath, authorization, authorizationError)) {
        if (!authorizationError.empty()) {
            AppendDiagnosticLog(L"PBR_EXPORT_REJECTED", authorizationError);
        }
        return false;
    }
    exportBusy_.store(true, std::memory_order_release);
    try {
        exportThread_ = std::thread([this, mapSet, authorization = std::move(authorization),
                                     options = std::move(options), owner, message,
                                     sourcePath, generation]() mutable {
            const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            std::unique_ptr<Completion> completion;
            try { completion = std::make_unique<Completion>(); }
            catch (...) {
                if (SUCCEEDED(comResult)) CoUninitialize();
                exportBusy_.store(false, std::memory_order_release);
                return;
            }
            completion->kind = CompletionKind::Export;
            completion->path = sourcePath;
            completion->generation = generation;
            try {
                std::wstring error;
                completion->success = EncodeAndCommitPbrStage(
                    authorization,
                    [mapSet, options = std::move(options)](
                        std::vector<std::uint8_t>& bytes, std::string& encodeError) mutable {
                        std::vector<qiewer::preview::pbr::EncodedFile> files;
                        return qiewer::preview::pbr::EncodeMapSet(*mapSet, options, files, &encodeError) &&
                            qiewer::preview::pbr::BuildZipBundle(
                                files, options.projectName, bytes, &encodeError);
                    },
                    error);
                completion->error = std::move(error);
            } catch (const std::bad_alloc&) {
                completion->success = false;
                completion->error = L"PBR 导出内存不足。";
            } catch (const std::exception& ex) {
                completion->success = false;
                completion->error = L"PBR 导出异常：" + Utf8ErrorToWide(ex.what());
            } catch (...) {
                completion->success = false;
                completion->error = L"PBR 导出发生未知异常。";
            }
            Completion* raw = completion.release();
            if (!PostMessageW(owner, message, 0, reinterpret_cast<LPARAM>(raw))) delete raw;
            if (SUCCEEDED(comResult)) CoUninitialize();
            exportBusy_.store(false, std::memory_order_release);
        });
    } catch (...) {
        exportBusy_.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

bool AdvancedPreviewHost::RequestPbrExportSingle(const std::wstring& outputPath,
                                                  qiewer::preview::pbr::Map map,
                                                  qiewer::preview::pbr::ExportFormat format,
                                                  int jpegQuality) {
    auto mapSet = bridge_.ResolvedPbrMapSet();
    if (!mapSet || outputPath.empty() || !owner_ || completionMessage_ == 0u) return false;
    std::lock_guard<std::mutex> lock(exportThreadMutex_);
    if (exportBusy_.load(std::memory_order_acquire)) return false;
    if (exportThread_.joinable()) exportThread_.join();
    const HWND owner = owner_;
    const UINT message = completionMessage_;
    const std::wstring sourcePath = currentPath_;
    const std::uint64_t generation = currentGeneration_;
    PbrExportAuthorization authorization;
    std::wstring authorizationError;
    if (!CapturePbrExportAuthorization(outputPath, sourcePath, authorization, authorizationError)) {
        if (!authorizationError.empty()) {
            AppendDiagnosticLog(L"PBR_EXPORT_REJECTED", authorizationError);
        }
        return false;
    }
    exportBusy_.store(true, std::memory_order_release);
    try {
        exportThread_ = std::thread([this, mapSet, authorization = std::move(authorization), map,
                                     format, jpegQuality, owner, message, sourcePath, generation]() {
            const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            std::unique_ptr<Completion> completion;
            try { completion = std::make_unique<Completion>(); }
            catch (...) {
                if (SUCCEEDED(comResult)) CoUninitialize();
                exportBusy_.store(false, std::memory_order_release);
                return;
            }
            completion->kind = CompletionKind::Export;
            completion->path = sourcePath;
            completion->generation = generation;
            try {
                std::wstring error;
                completion->success = EncodeAndCommitPbrStage(
                    authorization,
                    [mapSet, map, format, jpegQuality](
                        std::vector<std::uint8_t>& bytes, std::string& encodeError) {
                        qiewer::preview::pbr::EncodedFile encoded;
                        if (!qiewer::preview::pbr::EncodeSingle(
                                map, *mapSet, format, jpegQuality, encoded, &encodeError)) {
                            return false;
                        }
                        bytes = std::move(encoded.bytes);
                        return true;
                    },
                    error);
                completion->error = std::move(error);
            } catch (const std::bad_alloc&) {
                completion->success = false;
                completion->error = L"PBR 导出内存不足。";
            } catch (const std::exception& ex) {
                completion->success = false;
                completion->error = L"PBR 导出异常：" + Utf8ErrorToWide(ex.what());
            } catch (...) {
                completion->success = false;
                completion->error = L"PBR 导出发生未知异常。";
            }
            Completion* raw = completion.release();
            if (!PostMessageW(owner, message, 0, reinterpret_cast<LPARAM>(raw))) delete raw;
            if (SUCCEEDED(comResult)) CoUninitialize();
            exportBusy_.store(false, std::memory_order_release);
        });
    } catch (...) {
        exportBusy_.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

bool AdvancedPreviewHost::RequestModelOptimize(
    const std::wstring& path,
    std::uint64_t generation,
    const qiewer::preview::optimize::ModelOptimizeOptions& options) {
    if (!surfaceReady_ || path.empty() || !initialized_ || stop_.load(std::memory_order_acquire) ||
        bridge_.ActiveMode() != qiewer::preview::AdvancedPreviewMode::Model3D || !EnsureWorker()) {
        return false;
    }
    if (modelOptimizeBusy_.exchange(true, std::memory_order_acq_rel)) return false;
    WorkRequest request{};
    request.kind = WorkKind::ModelOptimize;
    request.path = path;
    request.generation = generation;
    request.mode = qiewer::preview::AdvancedPreviewMode::Model3D;
    request.optimizeOptions = options;
    if (!Queue(std::move(request))) {
        modelOptimizeBusy_.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

bool AdvancedPreviewHost::RequestSwitchModelVariant(
    const std::wstring& path,
    std::uint64_t generation,
    bool showOptimized) {
    if (!surfaceReady_ || path.empty() || !initialized_ || stop_.load(std::memory_order_acquire) ||
        bridge_.ActiveMode() != qiewer::preview::AdvancedPreviewMode::Model3D || !EnsureWorker()) {
        return false;
    }
    if (modelOptimizeBusy_.exchange(true, std::memory_order_acq_rel)) return false;
    WorkRequest request{};
    request.kind = WorkKind::ModelSwitchVariant;
    request.path = path;
    request.generation = generation;
    request.mode = qiewer::preview::AdvancedPreviewMode::Model3D;
    request.showOptimizedVariant = showOptimized;
    if (!Queue(std::move(request))) {
        modelOptimizeBusy_.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

void AdvancedPreviewHost::CancelModelOptimize() noexcept {
    workSerial_.fetch_add(1u, std::memory_order_acq_rel);
    bridge_.CancelActiveModelIo();
    modelOptimizeBusy_.store(false, std::memory_order_release);
}

bool AdvancedPreviewHost::RequestModelExport(
    const std::wstring& outputPath,
    qiewer::preview::optimize::ModelExportFormat format) {
    if (outputPath.empty() || !owner_ || completionMessage_ == 0u ||
        bridge_.ActiveMode() != qiewer::preview::AdvancedPreviewMode::Model3D) {
        return false;
    }
    const auto info = bridge_.CurrentModelInfo();
    if (!info.hasOptimizedVariant) return false;

    std::lock_guard<std::mutex> lock(exportThreadMutex_);
    if (exportBusy_.load(std::memory_order_acquire)) return false;
    if (exportThread_.joinable()) exportThread_.join();

    const HWND owner = owner_;
    const UINT message = completionMessage_;
    const std::wstring sourcePath = currentPath_;
    const std::uint64_t generation = currentGeneration_;

    PbrExportAuthorization authorization;
    std::wstring authorizationError;
    if (!CapturePbrExportAuthorization(outputPath, sourcePath, authorization, authorizationError)) {
        if (!authorizationError.empty()) {
            AppendDiagnosticLog(L"MODEL_EXPORT_REJECTED", authorizationError);
        }
        return false;
    }

    exportBusy_.store(true, std::memory_order_release);
    try {
        exportThread_ = std::thread([this, authorization = std::move(authorization),
                                     format, owner, message, sourcePath, generation]() mutable {
            const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            std::unique_ptr<Completion> completion;
            try { completion = std::make_unique<Completion>(); }
            catch (...) {
                if (SUCCEEDED(comResult)) CoUninitialize();
                exportBusy_.store(false, std::memory_order_release);
                return;
            }
            completion->kind = CompletionKind::ModelExport;
            completion->path = sourcePath;
            completion->generation = generation;
            completion->exportOutputPath = authorization.targetPath;
            try {
                std::wstring error;
                auto stage = CreatePbrExportStage(authorization.targetPath, error);
                if (!stage) {
                    completion->success = false;
                    completion->error = std::move(error);
                } else {
                    // Close the creator handle so the isolated model worker can write into the owned stage path.
                    if (stage->handle != INVALID_HANDLE_VALUE) {
                        CloseHandle(stage->handle);
                        stage->handle = INVALID_HANDLE_VALUE;
                    }
                    const auto cancelExport = [this]() {
                        return stop_.load(std::memory_order_acquire);
                    };
                    if (!bridge_.ExportOptimizedModelFor(generation, stage->path, format, error, cancelExport)) {
                        CleanupOwnedPbrStage(*stage);
                        completion->success = false;
                        completion->error = error.empty() ? L"优化模型导出失败。" : std::move(error);
                    } else {
                        const FileIdentityRecord writtenId = QueryFileIdentity(stage->path);
                        if (!writtenId.valid || !SameStablePbrObject(stage->identity, writtenId)) {
                            CleanupOwnedPbrStage(*stage);
                            completion->success = false;
                            completion->error = L"导出暂存文件身份校验失败，已中止提交。";
                        } else {
                            completion->success = CommitPbrStage(authorization, stage->path, writtenId, error);
                            completion->error = std::move(error);
                        }
                    }
                }
            } catch (const std::bad_alloc&) {
                completion->success = false;
                completion->error = L"模型导出内存不足。";
            } catch (const std::exception& ex) {
                completion->success = false;
                completion->error = L"模型导出异常：" + Utf8ErrorToWide(ex.what());
            } catch (...) {
                completion->success = false;
                completion->error = L"模型导出发生未知异常。";
            }
            Completion* raw = completion.release();
            if (!PostMessageW(owner, message, 0, reinterpret_cast<LPARAM>(raw))) delete raw;
            if (SUCCEEDED(comResult)) CoUninitialize();
            exportBusy_.store(false, std::memory_order_release);
        });
    } catch (...) {
        exportBusy_.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

qiewer::preview::PreviewCommandEffect AdvancedPreviewHost::Execute(qiewer::preview::PreviewCommand command) {
    const auto effect = bridge_.Execute(command);
    if (effect.redraw) Render();
    if (effect.exitRequested) HideSurface();
    return effect;
}

void AdvancedPreviewHost::Orbit(float dx, float dy) { bridge_.Orbit(dx, dy); Render(); }
void AdvancedPreviewHost::Roll(float dx) { bridge_.Roll(dx); Render(); }
void AdvancedPreviewHost::ResetRoll() { bridge_.ResetRoll(); Render(); }
void AdvancedPreviewHost::OrbitLight(float dx, float dy) { bridge_.OrbitLight(dx, dy); Render(); }
void AdvancedPreviewHost::Pan(float dx, float dy) { bridge_.Pan(dx, dy); Render(); }
void AdvancedPreviewHost::Zoom(float delta) { bridge_.Zoom(delta); Render(); }
void AdvancedPreviewHost::AdjustFocalLength(float delta) { bridge_.AdjustFocalLength(delta); Render(); }
void AdvancedPreviewHost::FitBrowse2D() { bridge_.FitBrowse2D(); Render(); }
void AdvancedPreviewHost::ActualBrowse2D() { bridge_.ActualBrowse2D(); Render(); }
bool AdvancedPreviewHost::ToggleBrowse2DFitAndActual(int x, int y) { const bool ok = bridge_.ToggleBrowse2DFitAndActual(x, y); if (ok) Render(); return ok; }
bool AdvancedPreviewHost::PromoteBrowse2DToHdr360() {
    if (!bridge_.PromoteBrowse2DToHdr360()) return false;
    RefreshSurfaceVisibility();
    bridge_.Render();
    return true;
}
bool AdvancedPreviewHost::FocusAtScreen(int x, int y) { const bool ok = bridge_.FocusAtScreen(x, y); if (ok) Render(); return ok; }
void AdvancedPreviewHost::Render() {
    RefreshSurfaceVisibility();
    bridge_.Render();
}

LRESULT CALLBACK AdvancedPreviewHost::SurfaceWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_NCHITTEST:
            // Keep all viewer gestures in Qiewer's existing top-level input path.
            return HTTRANSPARENT;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            // DXGI owns the pixels. Validate the paint region but never let GDI/ClassBrush
            // repaint over a successfully presented swap-chain frame.
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

} // namespace fasticc
