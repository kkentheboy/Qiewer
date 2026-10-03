#include "advanced_preview_host.h"
#include "diagnostics.h"

#include <algorithm>
#include <cwctype>
#include <exception>
#include <new>
#include <filesystem>
#include <fstream>
#include <utility>

namespace fasticc {
namespace {
constexpr wchar_t kPreviewSurfaceClass[] = L"QiewerAdvancedPreviewSurface";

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

bool WriteBytes(const std::wstring& path, const std::vector<std::uint8_t>& bytes, std::string& error) {
    std::ofstream out(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!out) { error = "无法创建输出文件。"; return false; }
    if (!bytes.empty()) out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) { error = "写入输出文件失败。"; return false; }
    return true;
}

std::wstring Utf8ErrorToWide(const std::string& text) {
    if (text.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (count <= 0) return std::wstring(text.begin(), text.end());
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), count);
    return out;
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
}

void AdvancedPreviewHost::RequestStop() noexcept {
    workSerial_.fetch_add(1, std::memory_order_acq_rel);
    stop_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        pending_.reset();
    }
    if (worker_.joinable()) CancelSynchronousIo(worker_.native_handle());
    workCv_.notify_all();
}

void AdvancedPreviewHost::Shutdown() noexcept {
    RequestStop();
    if (worker_.joinable()) worker_.join();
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
    surfaceReady_ = false;
    parentOverlayRequested_.clear();
    parentOverlayApplied_.clear();
    parentOverlaySurfaceWidth_ = 0;
    parentOverlaySurfaceHeight_ = 0;
    parentOverlayOcclusionActive_ = false;
    initialized_ = false;
    ClearRetained2D();
}

void AdvancedPreviewHost::OnCurrentFileChanged(const std::wstring& path, std::uint64_t generation) {
    workSerial_.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        pending_.reset();
    }
    currentPath_ = path;
    currentGeneration_ = generation;
    pbrForceSelectedAsBaseColor_ = false;
    stagedAdvanced_.reset();
    if (worker_.joinable()) CancelSynchronousIo(worker_.native_handle());
    bridge_.OnCurrentFileChanged(path, generation);
    HideSurface();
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

void AdvancedPreviewHost::Queue(WorkRequest request) {
    if (!initialized_ || stop_.load(std::memory_order_acquire) || request.path.empty()) return;
    if (!EnsureWorker()) return;
    request.serial = workSerial_.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (worker_.joinable()) CancelSynchronousIo(worker_.native_handle());
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        // Latest wins: one pending slot, never an unbounded navigation queue.
        pending_ = std::move(request);
    }
    workCv_.notify_one();
}

void AdvancedPreviewHost::RequestProbe(const std::wstring& path, std::uint64_t generation) {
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

void AdvancedPreviewHost::RequestBrowse2D(const std::wstring& path, std::uint64_t generation,
                                         const FileIdentityRecord& identity) {
    if (!surfaceReady_) return;
    FileIdentityRecord resolved = identity;
    if (!resolved.valid && identityResolver_) {
        resolved = identityResolver_(path);
    }
    WorkRequest request{WorkKind::Browse2D, path, generation, qiewer::preview::AdvancedPreviewMode::None};
    request.identity = resolved;
    Queue(std::move(request));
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
    TrimRetained2DLocked(currentPath_);
}

void AdvancedPreviewHost::SetMaxRetained2DCpuBytes(std::size_t bytes) {
    std::lock_guard<std::mutex> lock(retainedMutex_);
    maxRetainedCpuBytes_ = bytes;
    TrimRetained2DLocked(currentPath_);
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

void AdvancedPreviewHost::TrimRetained2DLocked(const std::wstring& currentPath) {
    const LogicalPathKey currentKey = MakeKey(currentPath);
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
        if (!oldest) break;
        if (nonCurrentCount <= maxRetainedNonCurrent_ && currentRetainedCpuBytes_ <= maxRetainedCpuBytes_) {
            break;
        }
        fasticc::AppendDiagnosticLog(
            L"DEFERRED_2D_EVICT",
            L"path=" + oldest->path +
            L" freed_bytes=" + std::to_wstring(oldest->cpuBytes) +
            L" total_bytes=" + std::to_wstring(currentRetainedCpuBytes_ - oldest->cpuBytes) +
            L" reason=budget");
        currentRetainedCpuBytes_ -= oldest->cpuBytes;
        retained2D_.erase(oldest->key);
    }
}

void AdvancedPreviewHost::StoreRetained2D(const std::wstring& path, const FileIdentityRecord& identity,
                                          const qiewer::preview::Browse2DCpuPayload& payload) {
    if (payload.empty()) return;
    const std::size_t bytes = payload.ByteSize();
    const LogicalPathKey key = MakeKey(path);
    std::lock_guard<std::mutex> lock(retainedMutex_);
    if (bytes > maxRetainedCpuBytes_) {
        TrimRetained2DLocked(path);
        fasticc::AppendDiagnosticLog(
            L"DEFERRED_2D_OVERSIZE",
            L"path=" + path + L" bytes=" + std::to_wstring(bytes) +
            L" budget=" + std::to_wstring(maxRetainedCpuBytes_));
        return;
    }
    auto it = retained2D_.find(key);
    if (it != retained2D_.end()) {
        currentRetainedCpuBytes_ -= it->second.cpuBytes;
        it->second.identity = identity;
        it->second.payload = payload;
        it->second.cpuBytes = bytes;
        it->second.lastUse = ++retainedLastUseCounter_;
        currentRetainedCpuBytes_ += bytes;
    } else {
        Browse2DRetainedRecord rec;
        rec.key = key;
        rec.path = path;
        rec.identity = identity;
        rec.payload = payload;
        rec.cpuBytes = bytes;
        rec.lastUse = ++retainedLastUseCounter_;
        retained2D_.emplace(key, std::move(rec));
        currentRetainedCpuBytes_ += bytes;
    }
    TrimRetained2DLocked(path);
}

void AdvancedPreviewHost::RequestAdvanced(const std::wstring& path, std::uint64_t generation,
                                           qiewer::preview::AdvancedPreviewMode mode,
                                           bool forceSelectedAsBaseColor,
                                           qiewer::preview::PreviewShape pbrShape,
                                           bool stageOnly) {
    if (mode == qiewer::preview::AdvancedPreviewMode::None) return;
    if (stageOnly && mode != qiewer::preview::AdvancedPreviewMode::Model3D) return;
    if (!stageOnly && !surfaceReady_) return;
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
    Queue(std::move(request));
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

void AdvancedPreviewHost::WorkerMain() {
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        WorkRequest request;
        {
            std::unique_lock<std::mutex> lock(workMutex_);
            workCv_.wait(lock, [this]() {
                return stop_.load(std::memory_order_acquire) || pending_.has_value();
            });
            if (stop_.load(std::memory_order_acquire)) break;
            request = std::move(*pending_);
            pending_.reset();
        }

        std::unique_ptr<Completion> completion;
        try {
            completion = std::make_unique<Completion>();
        } catch (...) {
            // Do not allow allocation failure to escape the worker thread and terminate Qiewer.
            continue;
        }
        completion->path = request.path;
        completion->generation = request.generation;
        completion->serial = request.serial;
        completion->requestedMode = request.mode;
        completion->stageOnly = request.stageOnly;
        try {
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
                    const LogicalPathKey key = MakeKey(request.path);
                    Browse2DRetainedRecord cached;
                    bool cacheHit = false;
                    {
                        std::lock_guard<std::mutex> lock(retainedMutex_);
                        auto it = retained2D_.find(key);
                        if (it != retained2D_.end()) {
                            if (!request.identity.valid) {
                                fasticc::AppendDiagnosticLog(
                                    L"DEFERRED_2D_MISS",
                                    L"reason=unknown_identity path=" + request.path);
                            } else if (!SameFileIdentity(it->second.identity, request.identity)) {
                                fasticc::AppendDiagnosticLog(
                                    L"DEFERRED_2D_MISS",
                                    L"reason=identity_mismatch path=" + request.path);
                                currentRetainedCpuBytes_ -= it->second.cpuBytes;
                                retained2D_.erase(it);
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
                        fasticc::AppendDiagnosticLog(
                            L"DEFERRED_2D_CPU_HIT",
                            L"path=" + request.path + L" bytes=" + std::to_wstring(cached.cpuBytes));
                        completion->success = bridge_.PrepareFromCpuFor(
                            cached.payload, request.generation, request.path,
                            completion->prepared, completion->error);
                    } else {
                        qiewer::preview::Browse2DCpuPayload payload;
                        const bool decoded = bridge_.DecodeBrowse2DFor(
                            request.path, payload, completion->error, cancelled);
                        if (decoded && !payload.empty()) {
                            FileIdentityRecord resolvedIdentity = request.identity;
                            if (!resolvedIdentity.valid) {
                                resolvedIdentity = QueryFileIdentity(request.path);
                            }
                            StoreRetained2D(request.path, resolvedIdentity, payload);
                            completion->success = bridge_.PrepareFromCpuFor(
                                payload, request.generation, request.path,
                                completion->prepared, completion->error);
                        } else {
                            completion->success = false;
                        }
                    }
                    break;
                }
                case WorkKind::Advanced:
                    completion->kind = CompletionKind::Advanced;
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
                    completion->success = request.auxiliaryPath.empty()
                        ? bridge_.PrepareEnvironmentFor(
                            request.path, request.generation, completion->prepared, completion->error, cancelled)
                        : bridge_.PrepareEnvironmentFileFor(
                            request.path, request.auxiliaryPath, request.generation,
                            completion->prepared, completion->error, cancelled);
                    break;
            }
        } catch (const std::bad_alloc&) {
            completion->success = false;
            completion->error = L"高级预览内存不足，已取消本次加载。";
        } catch (const std::exception& ex) {
            completion->success = false;
            completion->error = L"高级预览异常：" + Utf8ErrorToWide(ex.what());
        } catch (...) {
            completion->success = false;
            completion->error = L"高级预览发生未知异常，已取消本次加载。";
        }

        if (stop_.load(std::memory_order_acquire)) break;
        Completion* raw = completion.release();
        if (!owner_ || !PostMessageW(owner_, completionMessage_, 0, reinterpret_cast<LPARAM>(raw))) {
            delete raw;
        }
    }
    if (SUCCEEDED(comResult)) CoUninitialize();
}

bool AdvancedPreviewHost::SameCurrent(const std::wstring& path, std::uint64_t generation) const {
    return generation == currentGeneration_ && NormalizePath(path) == NormalizePath(currentPath_);
}

bool AdvancedPreviewHost::CompletionStillCurrent(
    const Completion& completion,
    std::uint64_t currentGeneration,
    const std::wstring& currentPath) const {
    if (!SameCurrent(currentPath, currentGeneration) ||
        completion.generation != currentGeneration ||
        NormalizePath(completion.path) != NormalizePath(currentPath)) {
        return false;
    }
    if (completion.kind == CompletionKind::Export) return true;
    return completion.serial != 0u &&
        completion.serial == workSerial_.load(std::memory_order_acquire);
}

bool AdvancedPreviewHost::ApplyCompletion(Completion& completion, std::uint64_t currentGeneration,
                                           const std::wstring& currentPath) {
    if (!CompletionStillCurrent(completion, currentGeneration, currentPath)) return false;
    if (completion.kind == CompletionKind::Export) return completion.success;
    if (completion.hasProbe) {
        bridge_.ApplyProbe(std::move(completion.probe), currentGeneration, currentPath);
    }
    if (completion.kind == CompletionKind::Probe) return true;
    if (!completion.success) return false;
    if (completion.kind == CompletionKind::Advanced && completion.stageOnly) {
        stagedAdvanced_.emplace(std::move(completion));
        return true;
    }
    if (completion.kind == CompletionKind::Advanced) stagedAdvanced_.reset();
    if (!bridge_.Commit(std::move(completion.prepared), currentGeneration, currentPath)) return false;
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
    SetWindowPos(surface_, HWND_BOTTOM, viewport.left, viewport.top, width, height,
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER);

    // A window region is expressed in the child window's local coordinates and
    // is not automatically rebuilt when SetWindowPos changes the surface size.
    // Reapply the requested parent-overlay hole after every move/resize before
    // presenting another D3D frame. This closes the stale-hole/old-size bug seen
    // after live resize, DPI changes, restore, and first advanced-preview layout.
    ApplyParentOverlayOcclusion();

    if (allowGpuResize) bridge_.Resize(static_cast<unsigned>(width), static_cast<unsigned>(height));
    RefreshSurfaceVisibility();
    // ResizeBuffers discards the presented back buffer.  Re-present immediately instead of
    // waiting for the next mouse/key event, otherwise a successfully loaded model can appear
    // as the Qiewer parent background after a resize/first layout.
    if (allowGpuResize && bridge_.SurfaceShouldBeVisible()) bridge_.Render();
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
    if (SurfaceVisible() && bridge_.SurfaceShouldBeVisible()) bridge_.Render();
}

void AdvancedPreviewHost::SetParentOverlayOcclusion(const RECT* parentRect, int cornerRadiusPx) {
    if (!parentRect || parentRect->right <= parentRect->left || parentRect->bottom <= parentRect->top) {
        SetParentOverlayOcclusions({});
        return;
    }
    SetParentOverlayOcclusions({ParentOverlayOcclusion{*parentRect, std::max(0, cornerRadiusPx)}});
}

void AdvancedPreviewHost::RefreshSurfaceVisibility() {
    if (!surfaceReady_ || !surface_ || !IsWindow(surface_)) return;
    if (!bridge_.SurfaceShouldBeVisible()) {
        ShowWindow(surface_, SW_HIDE);
        return;
    }

    // Keep surface at the bottom of child z-order (SetWindowPos(surface_, HWND_TOP superseded by HWND_BOTTOM) so floating toolbar buttons stay above it.
    // SWP_SHOWWINDOW closes that state without changing focus or stealing activation.
    SetWindowPos(surface_, HWND_BOTTOM, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    // Ensure the child has completed its show/paint transition before DXGI presents.
    // WM_PAINT only validates the region; it never paints over the swap-chain.
    UpdateWindow(surface_);
}

void AdvancedPreviewHost::HideSurface() {
    if (surface_ && IsWindow(surface_)) ShowWindow(surface_, SW_HIDE);
}

void AdvancedPreviewHost::LeaveAdvanced() {
    // Exit is a hard presentation boundary. Invalidate any environment/preview
    // preparation still running for the same file so a late completion cannot
    // resurrect the D3D child after the user has already left realtime mode.
    workSerial_.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(workMutex_);
        pending_.reset();
    }
    if (worker_.joinable()) CancelSynchronousIo(worker_.native_handle());
    stagedAdvanced_.reset();
    bridge_.LeaveAdvanced();
    SetParentOverlayOcclusion(nullptr);
    HideSurface();
}

bool AdvancedPreviewHost::SurfaceVisible() const noexcept {
    return surface_ && IsWindow(surface_) && IsWindowVisible(surface_);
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
    exportBusy_.store(true, std::memory_order_release);
    try {
        exportThread_ = std::thread([this, mapSet, outputPath, options = std::move(options), owner, message, sourcePath, generation]() mutable {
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
                std::vector<qiewer::preview::pbr::EncodedFile> files;
                std::vector<std::uint8_t> zip;
                std::string error;
                completion->success = qiewer::preview::pbr::EncodeMapSet(*mapSet, options, files, &error) &&
                                      qiewer::preview::pbr::BuildZipBundle(files, options.projectName, zip, &error) &&
                                      WriteBytes(outputPath, zip, error);
                if (!completion->success) completion->error = Utf8ErrorToWide(error);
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
    exportBusy_.store(true, std::memory_order_release);
    try {
        exportThread_ = std::thread([this, mapSet, outputPath, map, format, jpegQuality, owner, message, sourcePath, generation]() {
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
                qiewer::preview::pbr::EncodedFile encoded;
                std::string error;
                completion->success = qiewer::preview::pbr::EncodeSingle(map, *mapSet, format, jpegQuality, encoded, &error) &&
                                      WriteBytes(outputPath, encoded.bytes, error);
                if (!completion->success) completion->error = Utf8ErrorToWide(error);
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

qiewer::preview::PreviewCommandEffect AdvancedPreviewHost::Execute(qiewer::preview::PreviewCommand command) {
    const auto effect = bridge_.Execute(command);
    if (effect.redraw) Render();
    if (effect.exitRequested) HideSurface();
    return effect;
}

void AdvancedPreviewHost::Orbit(float dx, float dy) { bridge_.Orbit(dx, dy); Render(); }
void AdvancedPreviewHost::OrbitLight(float dx, float dy) { bridge_.OrbitLight(dx, dy); Render(); }
void AdvancedPreviewHost::Pan(float dx, float dy) { bridge_.Pan(dx, dy); Render(); }
void AdvancedPreviewHost::Zoom(float delta) { bridge_.Zoom(delta); Render(); }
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
