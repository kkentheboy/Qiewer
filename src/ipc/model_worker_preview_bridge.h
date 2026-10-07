#pragma once

#include "model_worker_client_win.h"
#include "../resource_budget.h"

#include "qiewer_preview_bridge.h"

#include <Windows.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace fasticc::ipc::model3d {

// Compatibility adapter used by AdvancedPreviewHost.  The existing host stays
// the sole path/generation/queue/presentation authority.  Only Model3D work is
// redirected to QiewerModelWorker; all other preview modes delegate unchanged.
class ModelWorkerPreviewBridge final {
public:
    ModelWorkerPreviewBridge() = default;
    ~ModelWorkerPreviewBridge() {
        client_.Shutdown();
        BindResourceBudget(nullptr);
    }

    ModelWorkerPreviewBridge(const ModelWorkerPreviewBridge&) = delete;
    ModelWorkerPreviewBridge& operator=(const ModelWorkerPreviewBridge&) = delete;

    bool AttachSurface(qiewer::preview::NativeSurfaceHandle surface, std::wstring& error) {
        if (!legacy_.AttachSurface(surface, error)) return false;
        HWND hwnd = reinterpret_cast<HWND>(surface);
        RECT rect{};
        if (hwnd && GetClientRect(hwnd, &rect)) {
            width_.store(static_cast<unsigned>(std::max<LONG>(1, rect.right - rect.left)), std::memory_order_release);
            height_.store(static_cast<unsigned>(std::max<LONG>(1, rect.bottom - rect.top)), std::memory_order_release);
        }
        return true;
    }

    void Resize(unsigned width, unsigned height) {
        width_.store(std::max(1u, width), std::memory_order_release);
        height_.store(std::max(1u, height), std::memory_order_release);
        legacy_.Resize(width, height);
    }

    void BindResourceBudget(fasticc::ResourceBudgetCoordinator* coordinator) {
        std::lock_guard<std::mutex> lock(budgetMutex_);
        if (budgetCoordinator_ == coordinator) return;
        if (budgetCoordinator_ && budgetOwnerId_ != 0u) {
            budgetCoordinator_->UnregisterOwner(budgetOwnerId_);
        }
        budgetCoordinator_ = coordinator;
        budgetOwnerId_ = 0u;
        if (budgetCoordinator_) {
            budgetOwnerId_ = budgetCoordinator_->RegisterOwner({
                "advanced-preview.3d-worker-shared-surface",
                0u,
                [this]() { return externalSurfaceBytes_.load(std::memory_order_acquire); },
                {}});
        }
    }

    void OnCurrentFileChanged(const std::wstring& path, std::uint64_t generation) {
        // AdvancedPreviewHost invalidates/cancels its worker before calling here.
        // Killing this job is the hard isolation boundary: an old worker can
        // finish internally but cannot mutate the next file's shared surface.
        client_.ResetForNavigation();
        ResetExternalState();
        currentGeneration_.store(generation, std::memory_order_release);
        legacy_.OnCurrentFileChanged(path, generation);
    }

    qiewer::preview::PreviewProbeResult ProbeCurrentLightweight() const { return legacy_.ProbeCurrentLightweight(); }
    qiewer::preview::PreviewProbeResult ProbeLightweight(const std::wstring& path) const {
        return legacy_.ProbeLightweight(path);
    }

    bool DecodeBrowse2DFor(
        const std::wstring& path,
        qiewer::preview::Browse2DCpuPayload& outPayload,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        return legacy_.DecodeBrowse2DFor(path, outPayload, error, cancelled);
    }

    bool DecodeBrowse2DBoundedFor(
        const std::wstring& path,
        std::uint32_t maximumEdge,
        qiewer::preview::Browse2DCpuPayload& outPayload,
        std::uint32_t& sourceWidth,
        std::uint32_t& sourceHeight,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        // Only Model3D work leaves the process. HDR/EXR Browse2D remains on the
        // legacy PreviewCore path and must preserve the host's single worker /
        // generation / commit authority.
        return legacy_.DecodeBrowse2DBoundedFor(
            path, maximumEdge, outPayload, sourceWidth, sourceHeight, error, cancelled);
    }

    bool PrepareFromCpuFor(
        const qiewer::preview::Browse2DCpuPayload& payload,
        std::uint64_t generation,
        const std::wstring& sourcePath,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error) const {
        return legacy_.PrepareFromCpuFor(payload, generation, sourcePath, out, error);
    }

    bool PrepareBrowse2DFor(
        const std::wstring& path,
        std::uint64_t generation,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        return legacy_.PrepareBrowse2DFor(path, generation, out, error, cancelled);
    }

    bool PrepareAdvancedFor(
        const std::wstring& path,
        std::uint64_t generation,
        qiewer::preview::AdvancedPreviewMode mode,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {},
        bool forceSelectedAsBaseColor = false,
        qiewer::preview::PreviewShape pbrShape = qiewer::preview::PreviewShape::Sphere,
        bool deferModelGpuUpload = false) const {
        if (mode != qiewer::preview::AdvancedPreviewMode::Model3D) {
            return legacy_.PrepareAdvancedFor(
                path, generation, mode, out, error, cancelled,
                forceSelectedAsBaseColor, pbrShape, deferModelGpuUpload);
        }
        if (cancelled && cancelled()) {
            error = L"模型加载已取消。";
            return false;
        }
        const unsigned width = width_.load(std::memory_order_acquire);
        const unsigned height = height_.load(std::memory_order_acquire);
        if (deferModelGpuUpload) {
            if (!client_.LoadModel(path, generation, width, height, true, nullptr, error)) return false;
            if (cancelled && cancelled()) {
                client_.ResetForNavigation();
                error = L"模型加载已取消。";
                return false;
            }
            out = {};
            out.kind = qiewer::preview::PreparedPreviewKind::AdvancedModel;
            out.generation = generation;
            out.sourcePath = path;
            out.resolvedPath = path;
            out.formatLabel = kStagedMarker;
            out.targetMode = qiewer::preview::AdvancedPreviewMode::Model3D;
            // AdvancedPreviewHost already uses deferredModel only as its staged
            // handoff discriminator.  This empty sentinel carries no model data;
            // the real CPU/GPU scene remains wholly inside the worker.
            out.deferredModel = std::make_shared<qiewer::preview::ModelData>();
            return true;
        }

        SurfaceReply reply;
        if (!client_.LoadModel(path, generation, width, height, false, &reply, error)) return false;
        if (cancelled && cancelled()) {
            client_.ResetForNavigation();
            error = L"模型加载已取消。";
            return false;
        }
        return ImportSurface(reply, path, generation, out, error);
    }

    bool RealizePreparedForCommit(
        qiewer::preview::PreparedPreview& prepared,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        if (prepared.kind != qiewer::preview::PreparedPreviewKind::AdvancedModel ||
            prepared.formatLabel != kStagedMarker) {
            return legacy_.RealizePreparedForCommit(prepared, error, cancelled);
        }
        if (cancelled && cancelled()) {
            error = L"模型加载已取消。";
            return false;
        }
        SurfaceReply reply;
        if (!client_.ActivateStagedModel(prepared.generation, reply, error)) return false;
        const std::wstring sourcePath = prepared.sourcePath;
        const std::uint64_t generation = prepared.generation;
        qiewer::preview::PreparedPreview imported;
        if (!ImportSurface(reply, sourcePath, generation, imported, error)) return false;
        prepared = std::move(imported);
        return true;
    }

    bool PrepareEnvironmentFor(
        const std::wstring& path,
        std::uint64_t generation,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        if (!externalActive_.load(std::memory_order_acquire)) {
            return legacy_.PrepareEnvironmentFor(path, generation, out, error, cancelled);
        }
        if (cancelled && cancelled()) return false;
        if (!client_.SetEnvironment(path, generation, false, error)) return false;
        out = {};
        out.kind = qiewer::preview::PreparedPreviewKind::Environment;
        out.generation = generation;
        out.sourcePath = path;
        out.resolvedPath = path;
        out.formatLabel = kEnvironmentMarker;
        hasWorkerEnvironment_.store(true, std::memory_order_release);
        return true;
    }

    bool PrepareEnvironmentFileFor(
        const std::wstring& sourcePath,
        const std::wstring& environmentPath,
        std::uint64_t generation,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error,
        const qiewer::preview::pbr::CancelFn& cancelled = {}) const {
        if (!externalActive_.load(std::memory_order_acquire)) {
            return legacy_.PrepareEnvironmentFileFor(
                sourcePath, environmentPath, generation, out, error, cancelled);
        }
        if (cancelled && cancelled()) return false;
        if (!client_.SetEnvironment(environmentPath, generation, true, error)) return false;
        out = {};
        out.kind = qiewer::preview::PreparedPreviewKind::Environment;
        out.generation = generation;
        out.sourcePath = sourcePath;
        out.resolvedPath = environmentPath;
        out.formatLabel = kEnvironmentMarker;
        hasWorkerEnvironment_.store(true, std::memory_order_release);
        return true;
    }

    bool ApplyProbe(
        qiewer::preview::PreviewProbeResult probe,
        std::uint64_t currentGeneration,
        const std::wstring& currentPath) {
        return legacy_.ApplyProbe(std::move(probe), currentGeneration, currentPath);
    }

    bool PrepareBrowse2D(qiewer::preview::PreparedPreview& out, std::wstring& error) const {
        return legacy_.PrepareBrowse2D(out, error);
    }
    bool PrepareAdvanced(
        qiewer::preview::AdvancedPreviewMode mode,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error) const {
        return legacy_.PrepareAdvanced(mode, out, error);
    }
    bool PrepareEnvironment(qiewer::preview::PreparedPreview& out, std::wstring& error) const {
        return legacy_.PrepareEnvironment(out, error);
    }

    bool Commit(
        qiewer::preview::PreparedPreview&& prepared,
        std::uint64_t currentGeneration,
        const std::wstring& currentPath) {
        if (prepared.externalModelFrame) {
            const bool committed = legacy_.CommitExternalModelFrame(
                std::move(prepared), currentGeneration, currentPath);
            if (!committed) return false;
            std::lock_guard<std::mutex> lock(externalMutex_);
            currentKeyedMutex_ = std::move(pendingKeyedMutex_);
            currentResourceId_ = pendingResourceId_;
            pendingResourceId_ = 0u;
            externalSurfaceBytes_.store(pendingSurfaceBytes_, std::memory_order_release);
            pendingSurfaceBytes_ = 0u;
            externalActive_.store(true, std::memory_order_release);
            return true;
        }
        if (prepared.kind == qiewer::preview::PreparedPreviewKind::Environment &&
            prepared.formatLabel == kEnvironmentMarker &&
            externalActive_.load(std::memory_order_acquire)) {
            return prepared.generation == currentGeneration && SamePath(prepared.sourcePath, currentPath);
        }
        return legacy_.Commit(std::move(prepared), currentGeneration, currentPath);
    }

    qiewer::preview::PreviewButtonState ButtonState() const { return legacy_.ButtonState(); }
    qiewer::preview::PreviewToolbarProfile ToolbarProfile() const { return legacy_.ToolbarProfile(); }
    const std::vector<qiewer::preview::PreviewToolbarAction>& ToolbarActions() const { return legacy_.ToolbarActions(); }

    qiewer::preview::PreviewCommandEffect Execute(qiewer::preview::PreviewCommand command) {
        if (!externalActive_.load(std::memory_order_acquire)) return legacy_.Execute(command);
        qiewer::preview::PreviewCommandEffect effect{};
        switch (command) {
        case qiewer::preview::PreviewCommand::Exit:
        case qiewer::preview::PreviewCommand::Open:
            return legacy_.Execute(command);
        case qiewer::preview::PreviewCommand::Fit:
            client_.TryControl(ControlCommand::Fit, CurrentGeneration());
            effect.redraw = true;
            return effect;
        case qiewer::preview::PreviewCommand::Reset:
            client_.TryControl(ControlCommand::Reset, CurrentGeneration());
            effect.redraw = true;
            return effect;
        case qiewer::preview::PreviewCommand::ToggleEnvironment:
            client_.TryControl(ControlCommand::ToggleEnvironment, CurrentGeneration());
            effect.redraw = true;
            return effect;
        case qiewer::preview::PreviewCommand::ToggleWireframe:
            client_.TryControl(ControlCommand::ToggleWireframe, CurrentGeneration());
            effect.redraw = true;
            return effect;
        default:
            return legacy_.Execute(command);
        }
    }

    void ApplyPbrPreviewState(const qiewer::preview::pbr::PreviewState& state) { legacy_.ApplyPbrPreviewState(state); }
    const qiewer::preview::pbr::PreviewState& PbrPreviewState() const noexcept { return legacy_.PbrPreviewState(); }
    void SetPbrGeneratorParams(const qiewer::preview::pbr::Params& params) { legacy_.SetPbrGeneratorParams(params); }
    qiewer::preview::pbr::Params PbrGeneratorParams() const { return legacy_.PbrGeneratorParams(); }
    const std::shared_ptr<qiewer::preview::pbr::Result>& ResolvedPbrMapSet() const noexcept {
        return legacy_.ResolvedPbrMapSet();
    }
    const std::wstring& PbrProjectName() const noexcept { return legacy_.PbrProjectName(); }
    qiewer::preview::PreviewShape Shape() const noexcept { return legacy_.Shape(); }

    void LeaveAdvanced() {
        if (externalActive_.load(std::memory_order_acquire)) {
            client_.ResetForNavigation();
            ResetExternalState();
        }
        legacy_.LeaveAdvanced();
    }

    void ClearForNavigation() {
        client_.ResetForNavigation();
        ResetExternalState();
        legacy_.ClearForNavigation();
    }

    bool SurfaceShouldBeVisible() const { return legacy_.SurfaceShouldBeVisible(); }
    bool HasEnvironment() const {
        return externalActive_.load(std::memory_order_acquire)
            ? hasWorkerEnvironment_.load(std::memory_order_acquire)
            : legacy_.HasEnvironment();
    }
    bool Browse2DActive() const { return legacy_.Browse2DActive(); }
    bool InteractiveContentActive() const { return legacy_.InteractiveContentActive(); }
    bool AdvancedActive() const { return legacy_.AdvancedActive(); }
    qiewer::preview::AdvancedPreviewMode ActiveMode() const { return legacy_.ActiveMode(); }

    void Orbit(float dx, float dy) {
        if (externalActive_.load(std::memory_order_acquire))
            client_.TryControl(ControlCommand::Orbit, CurrentGeneration(), dx, dy);
        else legacy_.Orbit(dx, dy);
    }
    void OrbitLight(float dx, float dy) {
        if (externalActive_.load(std::memory_order_acquire))
            client_.TryControl(ControlCommand::OrbitLight, CurrentGeneration(), dx, dy);
        else legacy_.OrbitLight(dx, dy);
    }
    void Pan(float dx, float dy) {
        if (externalActive_.load(std::memory_order_acquire))
            client_.TryControl(ControlCommand::Pan, CurrentGeneration(), dx, dy);
        else legacy_.Pan(dx, dy);
    }
    void Zoom(float delta) {
        if (externalActive_.load(std::memory_order_acquire))
            client_.TryControl(ControlCommand::Zoom, CurrentGeneration(), delta, 0.0f);
        else legacy_.Zoom(delta);
    }
    void FitBrowse2D() { legacy_.FitBrowse2D(); }
    void ActualBrowse2D() { legacy_.ActualBrowse2D(); }
    bool ToggleBrowse2DFitAndActual(int x, int y) { return legacy_.ToggleBrowse2DFitAndActual(x, y); }
    bool PromoteBrowse2DToHdr360() { return legacy_.PromoteBrowse2DToHdr360(); }
    bool FocusAtScreen(int x, int y) {
        return externalActive_.load(std::memory_order_acquire)
            ? client_.TryControl(ControlCommand::Focus, CurrentGeneration(), static_cast<float>(x), static_cast<float>(y))
            : legacy_.FocusAtScreen(x, y);
    }

    void Render() {
        if (!externalActive_.load(std::memory_order_acquire)) {
            legacy_.Render();
            return;
        }
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyed;
        {
            std::lock_guard<std::mutex> lock(externalMutex_);
            keyed = currentKeyedMutex_;
        }
        if (!keyed) return;
        // A control message is rendered by the worker before it hands key 1 back
        // to the host.  A zero-time probe races that hand-off on every drag tick,
        // leaving the completed worker frame without a later host repaint.  Bound
        // the wait to one interactive frame; this remains host presentation work
        // and does not transfer mode/generation authority to the worker.
        const HRESULT acquired = keyed->AcquireSync(1u, 16u);
        if (acquired != S_OK) return;
        legacy_.Render();
        keyed->ReleaseSync(0u);
    }

    const std::wstring& CurrentPath() const { return legacy_.CurrentPath(); }
    std::uint64_t CurrentGeneration() const { return legacy_.CurrentGeneration(); }
    const qiewer::preview::PreviewProbeResult& CurrentProbe() const { return legacy_.CurrentProbe(); }

private:
    bool ImportSurface(
        const SurfaceReply& reply,
        const std::wstring& path,
        std::uint64_t generation,
        qiewer::preview::PreparedPreview& out,
        std::wstring& error) const {
        if (ValidateSurfaceDescriptor(reply.surface) != ErrorCode::None ||
            ValidateLease(reply.lease) != ErrorCode::None || !reply.transferredHandle) {
            error = L"3D worker returned an invalid shared-surface lease.";
            return false;
        }
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> keyed;
        if (!legacy_.PrepareExternalModelFrame(
                reply.transferredHandle.Get(), reply.surface.width, reply.surface.height,
                path, generation, out, keyed, error)) {
            return false;
        }
        std::lock_guard<std::mutex> lock(externalMutex_);
        pendingKeyedMutex_ = std::move(keyed);
        pendingResourceId_ = reply.lease.resourceId;
        pendingSurfaceBytes_ = static_cast<std::size_t>(reply.surface.byteSize);
        return true;
    }

    void ResetExternalState() const {
        externalActive_.store(false, std::memory_order_release);
        hasWorkerEnvironment_.store(false, std::memory_order_release);
        externalSurfaceBytes_.store(0u, std::memory_order_release);
        std::lock_guard<std::mutex> lock(externalMutex_);
        currentKeyedMutex_.Reset();
        pendingKeyedMutex_.Reset();
        currentResourceId_ = 0u;
        pendingResourceId_ = 0u;
        pendingSurfaceBytes_ = 0u;
    }

    static bool SamePath(const std::wstring& left, const std::wstring& right) noexcept {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
    }

    static constexpr wchar_t kStagedMarker[] = L"3D Worker Staged";
    static constexpr wchar_t kEnvironmentMarker[] = L"3D Worker Environment";

    mutable qiewer::integration::QiewerPreviewBridge legacy_{};
    mutable ModelWorkerClient client_{};
    mutable std::mutex externalMutex_;
    mutable Microsoft::WRL::ComPtr<IDXGIKeyedMutex> pendingKeyedMutex_;
    mutable Microsoft::WRL::ComPtr<IDXGIKeyedMutex> currentKeyedMutex_;
    mutable ResourceId pendingResourceId_ = 0u;
    mutable ResourceId currentResourceId_ = 0u;
    mutable std::size_t pendingSurfaceBytes_ = 0u;
    mutable std::atomic<bool> externalActive_{false};
    mutable std::atomic<bool> hasWorkerEnvironment_{false};
    mutable std::atomic<std::size_t> externalSurfaceBytes_{0u};
    std::atomic<unsigned> width_{1u};
    std::atomic<unsigned> height_{1u};
    std::atomic<std::uint64_t> currentGeneration_{0u};

    std::mutex budgetMutex_;
    fasticc::ResourceBudgetCoordinator* budgetCoordinator_ = nullptr;
    fasticc::ResourceBudgetOwnerId budgetOwnerId_ = 0u;
};

} // namespace fasticc::ipc::model3d
