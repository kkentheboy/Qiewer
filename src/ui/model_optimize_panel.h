#pragma once

#include <Windows.h>

#include <qiewer_preview/optimize/model_optimize_types.h>
#include "ipc/model_worker_preview_bridge.h"

#include <cstdint>
#include <functional>
#include <string>

namespace fasticc {

// Presentation-only owned floating window anchored vertically centered along
// the right edge of the Model3D viewport. Holds only UI draft options, scroll/
// collapse presentation state, and action callbacks; all model/session/export
// authority stays with AdvancedPreviewHost.
class ModelOptimizePanel final {
public:
    struct Callbacks final {
        std::function<void(const qiewer::preview::optimize::ModelOptimizeOptions&)> onRunOptimize;
        std::function<void()> onCancelOptimize;
        std::function<void(bool showOptimized)> onSwitchVariant;
        std::function<void()> onToggleWireframe;
        std::function<void()> onExportModel;
        std::function<void(bool visible)> onVisibilityChanged;
    };

    ModelOptimizePanel() = default;
    ~ModelOptimizePanel();

    ModelOptimizePanel(const ModelOptimizePanel&) = delete;
    ModelOptimizePanel& operator=(const ModelOptimizePanel&) = delete;

    void Initialize(HWND owner, HINSTANCE instance, Callbacks callbacks);
    void Destroy() noexcept;

    void Show();
    void Hide();
    void Toggle();
    bool IsVisible() const noexcept;
    HWND Window() const noexcept { return hwnd_; }

    // Reposition vertically centered along the right edge of owner's client area.
    void UpdatePosition() noexcept;

    // Project read-only model state from AdvancedPreviewHost. When `resetDraft`
    // is true (e.g. new 3D file loaded), refreshes default options to match the
    // model's triangle count and detected texture channels.
    void SyncModelState(
        const ipc::model3d::ModelWorkerPreviewBridge::ModelInfo& info,
        const std::wstring& sourcePath,
        bool resetDraft);

    void SetBusy(bool busy, const std::wstring& statusText = {});
    void SetStatusNotice(const std::wstring& notice, bool isError = false);

private:
    struct Impl;
    Impl* impl_ = nullptr;
    HWND hwnd_ = nullptr;
};

} // namespace fasticc
