// The existing gesture snapshot owns both image and text moves. Negative
// identities below -1 distinguish text from image indices without a second history.
int TextInteractionIdentity(int index) { return -2 - index; }
constexpr int GroupInteractionIdentity = -1000001;

psdtext::LayerOperation PsdMoveOperation(const ITextDocument& doc, size_t stackIndex) {
    return g_clippingMoveMode == PsdClippingMoveMode::Linked && HasDeclaredAttachedChildren(doc, stackIndex)
        ? psdtext::LayerOperation::MoveLinked : psdtext::LayerOperation::MoveContainer;
}

struct PsdInteractionCoverage {
    size_t stackIndex = 0;
    psdtext::LayerOperation operation = psdtext::LayerOperation::Count;
    std::vector<size_t> targets;
};

PsdInteractionCoverage g_psdInteractionCoverage;

void CapturePsdInteractionCoverage(size_t stackIndex, psdtext::LayerOperation operation) {
    g_psdInteractionCoverage = {stackIndex, operation, g_doc->operationTargets(stackIndex, operation)};
}

bool PrepareViewportDragPreviewBase(bool scaling) {
    if (g_viewportDragPreview.base && g_viewportDragPreview.revision == g_currentRevision) {
        g_viewportDragPreview.scaling = g_viewportDragPreview.scaling || scaling;
        return true;
    }
    auto base = ResolveActiveViewportScene();
    if (!base || base->sampling || !g_imagePreview || !EnsurePreviewD2DTarget(g_imagePreview) ||
        !g_previewD2dContext) {
        return false;
    }
    g_viewportDragPreview.base = base;
    g_viewportDragPreview.frame = std::move(base);
    g_viewportDragPreview.revision = g_currentRevision;
    g_viewportDragPreview.scaling = scaling;
    return true;
}

void UpdateViewportDragPreview() {
    if (!g_doc || !g_imageInteractionBaseline || !g_viewportDragPreview.base) return;
    std::vector<qiewer::psdedit::ViewportLayerUpdate> updates;
    const size_t textCount = std::min(g_doc->layerCount(), g_imageInteractionBaseline->layerCount());
    for (size_t i = 0; i < textCount; ++i) {
        const auto& base = g_imageInteractionBaseline->info(i);
        const auto& cur = g_doc->info(i);
        const int64_t dx = static_cast<int64_t>(cur.translationX) - base.translationX;
        const int64_t dy = static_cast<int64_t>(cur.translationY) - base.translationY;
        if (dx == 0 && dy == 0) continue;
        updates.push_back({cur.stackIndex, dx, dy, std::nullopt, std::nullopt, std::nullopt, false});
    }
    const size_t imgCount = std::min(g_doc->imageLayerCount(), g_imageInteractionBaseline->imageLayerCount());
    for (size_t i = 0; i < imgCount; ++i) {
        const auto& base = g_imageInteractionBaseline->imageInfo(i);
        const auto& cur = g_doc->imageInfo(i);
        const bool containerChanged =
            std::fabs(cur.currentContainer.x - base.currentContainer.x) > 1e-6 ||
            std::fabs(cur.currentContainer.y - base.currentContainer.y) > 1e-6 ||
            std::fabs(cur.currentContainer.width - base.currentContainer.width) > 1e-6 ||
            std::fabs(cur.currentContainer.height - base.currentContainer.height) > 1e-6 ||
            std::fabs(cur.currentContainer.rotation - base.currentContainer.rotation) > 1e-6 ||
            cur.containerMode != base.containerMode;
        const bool contentChanged =
            std::fabs(cur.userScale - base.userScale) > 1e-6 ||
            std::fabs(cur.offsetX - base.offsetX) > 1e-6 ||
            std::fabs(cur.offsetY - base.offsetY) > 1e-6 ||
            std::fabs(cur.imageRotation - base.imageRotation) > 1e-6 ||
            cur.fitMode != base.fitMode;
        if (!containerChanged && !contentChanged) continue;
        if (cur.curvesAdjustment) {
            const int64_t dx = static_cast<int64_t>(std::llround(cur.currentContainer.x - base.currentContainer.x));
            const int64_t dy = static_cast<int64_t>(std::llround(cur.currentContainer.y - base.currentContainer.y));
            updates.push_back({cur.stackIndex, dx, dy, std::nullopt, ComputeImageMaskBounds(cur), std::nullopt, true});
            continue;
        }
        const bool pureTranslation =
            !contentChanged && cur.containerMode != ContainerMode::Removed &&
            std::fabs(cur.currentContainer.width - base.currentContainer.width) <= 1e-6 &&
            std::fabs(cur.currentContainer.height - base.currentContainer.height) <= 1e-6 &&
            std::fabs(cur.currentContainer.rotation - base.currentContainer.rotation) <= 1e-6;
        if (pureTranslation) {
            const int64_t dx = static_cast<int64_t>(cur.left) - base.left;
            const int64_t dy = static_cast<int64_t>(cur.top) - base.top;
            updates.push_back({cur.stackIndex, dx, dy, std::nullopt, ComputeImageMaskBounds(cur), std::nullopt, false});
        } else {
            const auto placement = ViewportImagePlacement(cur);
            if (!placement) {
                g_viewportDragPreview.frame.reset();
                return;
            }
            updates.push_back({cur.stackIndex, 0, 0, placement, ComputeImageMaskBounds(cur), std::nullopt, false});
        }
    }
    if (updates.empty()) {
        g_viewportDragPreview.frame = g_viewportDragPreview.base;
    } else {
        auto frame = qiewer::psdedit::TransformViewportLayers(g_viewportDragPreview.base, updates);
        g_viewportDragPreview.frame = frame ? std::move(frame) : g_viewportDragPreview.base;
    }
    g_viewportDragPreview.revision = g_currentRevision;
}

bool CheckPsdInteractionCoverage(size_t stackIndex, psdtext::LayerOperation operation) {
    if (!g_doc || !g_imageInteractionBaseline || stackIndex >= g_doc->rawLayerCount()) return false;
    const auto& captured = g_psdInteractionCoverage;
    if (captured.stackIndex != stackIndex || captured.operation != operation) {
        SetPsdOperationStatus(L"操作目标或模式已变化，请结束当前操作后重试。");
        return false;
    }
    std::string reason;
    if (g_doc->operationCovers(stackIndex, operation, captured.targets, reason)) return true;
    SetPsdOperationStatus(Utf8ToWide(reason));
    return false;
}

bool BeginPsdGroupInteractionTransaction(const UnifiedLayerRef& group, bool scaling = false) {
    if (!PsdCanMutate() || !g_doc || !group.group || g_textEditPending) return false;
    if (g_imageInteractionBaseline && g_imageInteractionLayer == GroupInteractionIdentity) {
        KillImagePreviewSettleTimer(g_hwnd);
        return CheckPsdInteractionCoverage(group.stackIndex, psdtext::LayerOperation::MoveGroup);
    }
    std::wstring reason;
    const bool ok = scaling ? GroupScaleCapability(group, &reason) : GroupMoveCapability(group, &reason);
    if (!ok) {
        SetPsdOperationStatus(reason);
        return false;
    }
    FinishPsdImageInteraction();
    auto baseline = SnapshotPsdDocument();
    if (!baseline) {
        SetPsdOperationStatus(L"无法创建图层组操作快照，本次修改未应用。");
        return false;
    }
    g_imageInteractionBaseline = std::move(baseline);
    g_imageInteractionLayer = GroupInteractionIdentity;
    g_groupInteractionBaselineBounds = ComputeGroupBounds(*g_imageInteractionBaseline, group);
    g_groupInteractionScaling = scaling;
    CapturePsdInteractionCoverage(group.stackIndex, psdtext::LayerOperation::MoveGroup);
    CancelExactPreviewWork();
    PrepareViewportDragPreviewBase(scaling);
    return true;
}

bool BeginPsdGroupMoveTransaction(const UnifiedLayerRef& group) {
    return BeginPsdGroupInteractionTransaction(group, false);
}

bool BeginPsdTextMoveTransaction() {
    if (!PsdCanMutate() || !g_doc || g_selectedLayer < 0 || g_textEditPending) return false;
    const auto capability = g_doc->textContainerTransformCapability(static_cast<size_t>(g_selectedLayer));
    if (!capability) { SetPsdOperationStatus(capability.reason); return false; }
    const size_t index = static_cast<size_t>(g_selectedLayer);
    if (g_clippingMoveMode == PsdClippingMoveMode::Linked &&
        g_doc->info(index).clipping == 0) {
        std::wstring reason;
        if (!AttachedChildrenCanTransform(*g_doc, g_doc->info(index).stackIndex, &reason)) {
            SetPsdOperationStatus(reason);
            return false;
        }
    }
    const bool hasViewportScene = static_cast<bool>(ResolveActiveViewportScene());
    if (!hasViewportScene) {
        if (!TextMoveProxyPresentationEligible(*g_doc, index)) {
            SetPsdOperationStatus(L"当前文档已有其他视觉编辑，文字移动只能使用精确预览。");
            return false;
        }
        if (!TextMoveProxyCurrent(index)) {
            RequestTextMoveProxy(index);
            SetPsdOperationStatus(L"正在后台验证文字与背景合成；完成后可移动文字。");
            return false;
        }
        if (!g_textMoveProxy) {
            SetPsdOperationStatus(L"原始文字合成无法安全验证，请使用 Photoshop 移动。");
            return false;
        }
    }
    const int identity = TextInteractionIdentity(g_selectedLayer);
    if (g_imageInteractionBaseline && g_imageInteractionLayer == identity) {
        KillImagePreviewSettleTimer(g_hwnd);
        const auto stackIndex = g_doc->info(index).stackIndex;
        return CheckPsdInteractionCoverage(stackIndex, PsdMoveOperation(*g_doc, stackIndex));
    }
    FinishPsdImageInteraction();
    auto baseline = SnapshotPsdDocument(g_selectedLayer);
    if (!baseline) return false;
    g_imageInteractionBaseline = std::move(baseline);
    g_imageInteractionLayer = identity;
    const auto stackIndex = g_doc->info(index).stackIndex;
    CapturePsdInteractionCoverage(stackIndex, PsdMoveOperation(*g_doc, stackIndex));
    CancelExactPreviewWork();
    const bool gpuReady = hasViewportScene && PrepareViewportDragPreviewBase(false);
    g_textMoveProxyLive = !gpuReady && TextMoveProxyCurrent(index) && g_textMoveProxy &&
        TextMoveProxyPresentationEligible(*g_doc, index);
    return true;
}

void SetTextMoveDraft(LayerInfo& layer, double x, double y) {
    layer.translationX = static_cast<int32_t>(std::lround(std::clamp(x, -1000000.0, 1000000.0)));
    layer.translationY = static_cast<int32_t>(std::lround(std::clamp(y, -1000000.0, 1000000.0)));
    layer.dirty = layer.nameChanged || HasVisualTextChange(layer);
}

bool BeginPsdImageInteractionTransaction(std::optional<psdtext::LayerOperation> requested = {}) {
    if (!PsdCanMutate() || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return false;
    const auto& image = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const auto operation = requested.value_or(
        g_workspaceTool == PsdWorkspaceTool::SelectMove || image.containerMode == ContainerMode::Removed
        ? PsdMoveOperation(*g_doc, image.stackIndex) : psdtext::LayerOperation::TransformContent);
    const auto cap = CommitCapability(g_doc->operationCapability(image.stackIndex, operation));
    if (!cap) {
        SetPsdOperationStatus(cap.reason);
        return false;
    }
    if (g_hwnd) KillImagePreviewSettleTimer(g_hwnd);
    if (g_imageInteractionBaseline) {
        if (g_imageInteractionLayer == g_selectedImageLayer) return CheckPsdInteractionCoverage(image.stackIndex, operation);
        FinishPsdImageInteraction();
    }
    if (g_clippingMoveMode == PsdClippingMoveMode::Linked) {
        const auto& baseImage = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
        if (baseImage.clipping == 0) {
            std::wstring reason;
            if (!AttachedChildrenCanTransform(*g_doc, baseImage.stackIndex, &reason)) {
                SetPsdOperationStatus(reason);
                return false;
            }
        }
    }
    try {
        g_imageInteractionBaseline = SnapshotPsdDocument(g_selectedImageLayer);
        if (!g_imageInteractionBaseline) {
            SetPsdOperationStatus(L"无法创建图片操作撤销快照，本次修改未应用。");
            return false;
        }
        g_imageInteractionLayer = g_selectedImageLayer;
        CapturePsdInteractionCoverage(image.stackIndex, operation);
        CancelExactPreviewWork();
        return true;
    } catch (...) {
        g_imageInteractionBaseline.reset();
        g_imageInteractionLayer = -1;
        return false;
    }
}

bool BeginFastImageInteraction(bool scaling = false) {
    std::optional<psdtext::LayerOperation> operation;
    if (scaling && g_doc && g_selectedImageLayer >= 0 &&
        static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount() &&
        g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer)).containerMode != ContainerMode::Removed)
        operation = psdtext::LayerOperation::TransformContent;
    if (!BeginPsdImageInteractionTransaction(operation)) return false;
    if (g_hwnd) KillImagePreviewSettleTimer(g_hwnd);
    if (!PrepareViewportDragPreviewBase(scaling)) return false;
    UpdateViewportDragPreview();
    if (scaling) SetPsdOperationStatus(L"正在交互预览图层变换。");
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
    return static_cast<bool>(g_viewportDragPreview.base);
}

void EndFastImageInteraction(bool rebuildExact) {
    if (!rebuildExact && !g_imageInteractionBaseline && !g_viewportDragPreview.base) return;
    auto viewportFrame = std::move(g_viewportDragPreview.frame);
    g_viewportDragPreview = {};
    KillImagePreviewSettleTimer(g_hwnd);
    bool changed = false;
    const bool groupOp = g_imageInteractionLayer == GroupInteractionIdentity;
    const bool groupScale = groupOp && g_groupInteractionScaling;
    const bool textMove = g_imageInteractionLayer < -1 && !groupOp;
    g_psdInteractionCoverage = {};
    g_groupInteractionBaselineBounds.reset();
    g_groupInteractionScaling = false;
    if (g_imageInteractionBaseline) {
        auto baseline = std::move(g_imageInteractionBaseline);
        g_imageInteractionLayer = -1;
        const wchar_t* label = groupOp ? (groupScale ? L"缩放图层组" : L"移动图层组")
                                       : (textMove ? L"移动文字" : L"调整图片");
        changed = CommitOperationFromBaseline(std::move(baseline), label);
        if (groupOp) {
            RefreshUnifiedLayerRowsPreserveSelection();
            if (const auto sel = CurrentUnifiedSelectionRef(); sel && sel->group)
                LoadGroupLayerIntoUi(*sel);
        } else if (textMove && g_selectedLayer >= 0) {
            LoadLayerIntoUi(g_selectedLayer);
        }
    }
    if (changed) {
        if (viewportFrame) {
            g_viewportDragPreview.frame = std::move(viewportFrame);
            g_viewportDragPreview.revision = g_currentRevision;
        }
        // Keep the worker-proved bounded text frame until the exact revision
        // arrives when the S3 viewport frame is not active.
        g_textMoveProxyLive = !g_viewportDragPreview.frame && textMove && PsdCanMutate() &&
            g_selectedLayer >= 0 && TextMoveProxyCurrent(static_cast<size_t>(g_selectedLayer)) &&
            g_textMoveProxy && HasTextTranslation(g_doc->info(static_cast<size_t>(g_selectedLayer)));
        if (g_doc && (g_doc->hasVisualTextEdit() || HasPendingImagePreviewEdit()))
            QueueExactPreviewAsync();
        else
            RebuildImagePreviewCache();
    } else {
        g_textMoveProxyLive = false;
    }
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
}

void KillImagePreviewSettleTimer(HWND hwnd) {
    if (!hwnd) hwnd = g_hwnd;
    if (g_imagePreviewSettleTimerId && hwnd)
        KillTimer(hwnd, g_imagePreviewSettleTimerId);
    g_imagePreviewSettleTimerId = 0;
}

void ScheduleFastImagePreviewSettle() {
    if (!g_hwnd) return;
    KillImagePreviewSettleTimer(g_hwnd);
    ++g_imagePreviewSettleTimerSerial;
    if (g_imagePreviewSettleTimerSerial == 0) ++g_imagePreviewSettleTimerSerial;
    const UINT_PTR timerId = IDT_IMAGE_PREVIEW_SETTLE_BASE |
        (static_cast<UINT_PTR>(g_imagePreviewSettleTimerSerial) & 0x3FFFFFFFu);
    if (!SetTimer(g_hwnd, timerId, IMAGE_PREVIEW_SETTLE_MS, nullptr)) {
        // A failed settle timer must not leave an open gesture with no commit path.
        FinishPsdImageInteraction();
        return;
    }
    g_imagePreviewSettleTimerId = timerId;
}

void StopImageScaleFrameTimer() {
    if (g_previewScaleFrameTimerArmed && g_hwnd) {
        KillTimer(g_hwnd, IDT_IMAGE_SCALE_FRAME);
        g_previewScaleFrameTimerArmed = false;
    }
}

bool ScheduleImageScaleFrame() {
    if (!g_hwnd) return false;
    if (g_previewScaleFrameTimerArmed) return true;
    g_previewScaleFrameTimerArmed =
        SetTimer(g_hwnd, IDT_IMAGE_SCALE_FRAME, IMAGE_SCALE_FRAME_MS, nullptr) != 0;
    return g_previewScaleFrameTimerArmed;
}

void ApplyPendingImageScaleFrame(bool deferExactPreview = false) {
    if (!g_previewScaleFramePending || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount() ||
        !g_imageInteractionBaseline || g_imageInteractionLayer != g_selectedImageLayer) {
        g_previewScaleFramePending = false;
        return;
    }
    g_previewScaleFramePending = false;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const auto operation = ii.containerMode == ContainerMode::Removed
        ? PsdMoveOperation(*g_doc, ii.stackIndex) : psdtext::LayerOperation::TransformContent;
    if (!CheckPsdInteractionCoverage(ii.stackIndex, operation)) return;
    const LayerContainerState prevContainer = ii.currentContainer;
    const double nextScale = std::clamp(g_previewScaleLatestPos / 100.0, 0.25, 4.0);
    if (ii.containerMode == ContainerMode::Removed) {
        const double prior = std::max(0.01, ii.removedScale);
        ScaleRemovedImageContainer(ii, nextScale / prior);
        ii.removedScale = nextScale;
        if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
    } else {
        ii.userScale = nextScale;
    }
    ii.pendingRaster.reset();
    ii.dirty = true;
    if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
        PropagateSharedSmartObjectTransformFast(static_cast<size_t>(g_selectedImageLayer));
    }
    UpdateViewportDragPreview();
    UpdateImageTransformTextOnly();
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
    (void)deferExactPreview;
}

void RebuildImagePreviewCache() {
    // Gesture drafts are not committed revisions. Keep the last settled frame
    // until Commit/Cancel schedules the exact snapshot, even without D2D.
    if (g_imageInteractionBaseline) {
        if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
        return;
    }
    CancelExactPreviewWork();
    if (g_imageBasePreview.width == 0 || g_imageBasePreview.height == 0) {
        g_imageCompositedPreview = {};
        g_imagePreviewBgra.clear();
    } else if (g_doc && (g_doc->hasVisualTextEdit() || HasPendingImagePreviewEdit())) {
        // Keep the last accepted S3 scene/raster until the worker admits this revision.
        QueueExactPreviewAsync();
    } else {
        g_imageCompositedPreview = g_imageBasePreview;
        ConvertPreviewToBgra();
        const auto gen = g_previewGeneration.load(std::memory_order_relaxed);
        g_exactPreviewGeneration = gen;
        if (g_originalViewportScene) {
            g_viewportScene = g_originalViewportScene;
            g_viewportSceneGeneration = gen;
        }
    }
    g_previewExactBitmapDirty = true;
    g_previewD2dExactBitmap.Reset();
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
}

void UpdateImagePreviewHint() {
    const bool embeddedThumbnail =
        g_imagePreviewSourceNote.find(L"using PSD embedded JPEG thumbnail fallback") != std::wstring::npos;
    std::wstring hint =
        L"预览：黄框=原图层容器 · 左键拖动位置 · 滚轮缩放画布 · 图层缩放用属性/滑轨 · 方向键微调";
    if (!g_imagePreviewSourceNote.empty()) {
        hint += L" · " + g_imagePreviewSourceNote;
    }
    if (!g_imageStackApproxNote.empty()) {
        hint += L" · " + g_imageStackApproxNote;
    }
    if (embeddedThumbnail) hint = L"当前为内嵌缩略图预览，清晰度受限。";
    if (g_imagePreviewHint) {
        SetWindowTextW(g_imagePreviewHint, hint.c_str());
        const bool visible = IsWindowVisible(g_imagePreviewHint) != FALSE;
        if (g_hwnd && ((embeddedThumbnail && !visible && g_propertyScroll == 0 &&
                       g_workspaceTool != PsdWorkspaceTool::Batch) || (!embeddedThumbnail && visible)))
            Layout(g_hwnd);
    }
}

void RefreshImageBasePreview(bool includeCurrentTextEdits) {
    // The original composite is installed by the initial preview worker and
    // remains the truth for this document. History restoration only changes
    // the editable projection, not the source cache.
    if (g_doc && includeCurrentTextEdits && g_doc->hasVisualTextEdit()) {
        ScheduleExactPreviewAsync();
    } else {
        RebuildImagePreviewCache();
    }
}

void UpdateImageTransformUi() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) {
        SetWindowTextW(g_imageTransformStatus, L"缩放/位置：—");
        if (g_imageScaleTrack) SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, 100);
        return;
    }
    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const bool imageOwnsContainer = ii.containerMode == ContainerMode::Removed;
    const double scaleValue = imageOwnsContainer ? ii.removedScale : ii.userScale;
    const double xValue = imageOwnsContainer ? ii.currentContainer.x : ii.offsetX;
    const double yValue = imageOwnsContainer ? ii.currentContainer.y : ii.offsetY;
    const double rotationValue = imageOwnsContainer ? ii.currentContainer.rotation : ii.imageRotation;
    const int percent = static_cast<int>(std::lround(scaleValue * 100.0));
    SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, std::clamp(percent, 25, 400));
    g_loadingUi = true;
    SetDoubleControl(g_imageOffsetXEdit, xValue);
    SetDoubleControl(g_imageOffsetYEdit, yValue);
    SetDoubleControl(g_imageRotationEdit, rotationValue);
    g_loadingUi = false;
    std::wstring text = L"缩放 " + std::to_wstring(percent) + L"%  ·  X " +
                        std::to_wstring(static_cast<int>(std::lround(xValue))) + L" px  ·  Y " +
                        std::to_wstring(static_cast<int>(std::lround(yValue))) + L" px  ·  旋转 " +
                        std::to_wstring(static_cast<int>(std::lround(rotationValue))) + L"°";
    SetPsdDynamicLabelText(g_imageTransformStatus, text);
}

void UpdateImageTransformTextOnly(bool force) {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const ULONGLONG now = GetTickCount64();
    // Text/trackbar HWND traffic was surprisingly visible during high-rate
    // mouse input. Limit text refresh to ~30 Hz; the canvas itself still paints
    // as fast as WM_PAINT/D2D can consume invalidations.
    if (!force && now - g_previewTransformUiTick < 33) return;
    g_previewTransformUiTick = now;
    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const bool imageOwnsContainer = ii.containerMode == ContainerMode::Removed;
    const double scaleValue = imageOwnsContainer ? ii.removedScale : ii.userScale;
    const double xValue = imageOwnsContainer ? ii.currentContainer.x : ii.offsetX;
    const double yValue = imageOwnsContainer ? ii.currentContainer.y : ii.offsetY;
    const double rotationValue = imageOwnsContainer ? ii.currentContainer.rotation : ii.imageRotation;
    const int percent = static_cast<int>(std::lround(scaleValue * 100.0));
    std::wstring text = L"缩放 " + std::to_wstring(percent) + L"%  ·  X " +
                        std::to_wstring(static_cast<int>(std::lround(xValue))) + L" px  ·  Y " +
                        std::to_wstring(static_cast<int>(std::lround(yValue))) + L" px  ·  旋转 " +
                        std::to_wstring(static_cast<int>(std::lround(rotationValue))) + L"°";
    SetWindowTextW(g_imageTransformStatus, text.c_str());
}

void CommitImageInteractionUiFeedback() {
    UpdateImageTransformUi();
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    SetPsdDynamicLabelText(g_imageStatus, BuildImageStatus(ii));
    UpdateDirtyStatus();
}

void ResetCurrentImageTransform() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const bool fast = BeginFastImageInteraction();
    if (!g_imageInteractionBaseline) return;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const LayerContainerState prevContainer = ii.currentContainer;
    if (ii.containerMode == ContainerMode::Removed && ii.removedBaseValid) {
        ii.currentContainer = ii.removedBaseContainer;
        ii.removedScale = 1.0;
        SyncImageBoundsFromContainer(ii);
    } else {
        ii.userScale = 1.0;
        ii.offsetX = 0.0;
        ii.offsetY = 0.0;
        ii.imageRotation = 0.0;
    }
    if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
    ii.pendingRaster.reset();
    ii.dirty = ii.nameChanged || ii.sourceImage != nullptr || ImageContainerChanged(ii) || ImageContentTransformChanged(ii);
    if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
        PropagateSharedSmartObjectEditState(
            static_cast<size_t>(g_selectedImageLayer), false);
    }
    UpdateImageTransformUi();
    SetPsdDynamicLabelText(g_imageStatus, BuildImageStatus(ii));
    (void)fast;
    UpdateViewportDragPreview();
    EndFastImageInteraction(true);
    UpdateDirtyStatus();
}

bool PsdPanelRectVisible(const RECT& rect) noexcept {
    return rect.right > rect.left && rect.bottom > rect.top;
}

std::wstring PsdHistoryLabel(int i) {
    if (i==0) return L"原始状态";
    const auto index=static_cast<std::size_t>(i-1);
    if (index<g_undoHistory.size()) return g_undoHistory[index].label;
    return g_redoHistory[g_redoHistory.size()-1-(index-g_undoHistory.size())].label;
}

void DrawPsdHistoryD2D(HWND hwnd) {
    if (!g_previewD2dTarget) return;
    const float scale=static_cast<float>(PsdWorkspaceDpi(hwnd))/96.0f;
    const float fontSize=qiewer::editorshell::kBodyFontLogicalPx*scale;
    if (!g_previewHistoryTextFormat || g_previewHistoryTextFormat->GetFontSize()!=fontSize) {
        ComPtr<IDWriteFactory> factory;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(factory.GetAddressOf())))) return;
        g_previewHistoryTextFormat.Reset();
        if (FAILED(factory->CreateTextFormat(L"Segoe UI",nullptr,DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,fontSize,L"zh-cn",&g_previewHistoryTextFormat))) return;
        g_previewHistoryTextFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    ComPtr<ID2D1SolidColorBrush> text = g_previewHistoryTextBrush;
    ComPtr<ID2D1SolidColorBrush> edge = g_previewHistoryEdgeBrush;
    ComPtr<ID2D1SolidColorBrush> selected = g_previewHistorySelectedBrush;
    if ((!text && FAILED(g_previewD2dTarget->CreateSolidColorBrush(D2D1::ColorF(42.0f/255,42.0f/255,42.0f/255),&text))) ||
        (!edge && FAILED(g_previewD2dTarget->CreateSolidColorBrush(D2D1::ColorF(205.0f/255,205.0f/255,205.0f/255),&edge))) ||
        (!selected && FAILED(g_previewD2dTarget->CreateSolidColorBrush(D2D1::ColorF(232.0f/255,226.0f/255,218.0f/255),&selected)))) return;
    text->SetColor(D2D1::ColorF(42.0f/255,42.0f/255,42.0f/255));
    const auto rect=[](const RECT& r) {return D2D1::RectF(static_cast<float>(r.left),static_cast<float>(r.top),
        static_cast<float>(r.right),static_cast<float>(r.bottom));};
    auto divider=rect(g_inspectorSplit.divider);
    g_previewD2dTarget->FillRectangle(D2D1::RectF(divider.left+12*scale,divider.top+2*scale,
        divider.right-12*scale,divider.top+4*scale),edge.Get());
    auto header=rect(g_inspectorSplit.header);header.left+=12*scale;header.right-=12*scale;
    const wchar_t* caption=g_historyCollapsed?L"历史记录  ▸":L"历史记录  ▾";
    g_previewD2dTarget->DrawTextW(caption,static_cast<UINT32>(wcslen(caption)),g_previewHistoryTextFormat.Get(),header,text.Get());
    if (g_historyCollapsed) return;
    const auto body=rect(g_inspectorSplit.history);
    g_previewD2dTarget->PushAxisAlignedClip(body,D2D1_ANTIALIAS_MODE_ALIASED);
    const int count=static_cast<int>(g_undoHistory.size()+g_redoHistory.size()+1);
    for (int i=0;i<count;++i) {
        auto row=D2D1::RectF(body.left+8*scale,body.top+(4+i*30)*scale-g_historyScroll,
            body.right-8*scale,body.top+(30+i*30)*scale-g_historyScroll);
        if (row.bottom<body.top || row.top>body.bottom) continue;
        const bool current=static_cast<std::size_t>(i)==g_undoHistory.size();
        if (current) g_previewD2dTarget->FillRectangle(row,selected.Get());
        text->SetColor(current?D2D1::ColorF(42.0f/255,42.0f/255,42.0f/255):D2D1::ColorF(108.0f/255,108.0f/255,108.0f/255));
        row.left+=8*scale;const auto label=PsdHistoryLabel(i);
        g_previewD2dTarget->DrawTextW(label.c_str(),static_cast<UINT32>(label.size()),g_previewHistoryTextFormat.Get(),row,text.Get(),D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    g_previewD2dTarget->PopAxisAlignedClip();
}

void DrawPsdWorkspaceChromeD2D(HWND hwnd) {
    if (!g_previewD2dTarget) return;
    ComPtr<ID2D1SolidColorBrush> fill = g_previewChromeFillBrush;
    ComPtr<ID2D1SolidColorBrush> border = g_previewChromeBorderBrush;
    if ((!fill && FAILED(g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(246.0f / 255.0f, 246.0f / 255.0f, 246.0f / 255.0f, 1.0f), &fill))) ||
        (!border && FAILED(g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(205.0f / 255.0f, 205.0f / 255.0f, 205.0f / 255.0f, 0.92f), &border)))) return;
    RECT client{};
    GetClientRect(hwnd, &client);
    RECT canvas = g_canvasRect;
    if (canvas.right <= canvas.left || canvas.bottom <= canvas.top) {
        // Until the first layout pass completes, keep the backing image fully
        // covered by the opaque shell instead of treating the entire client as
        // the hollow opening and allowing image pixels through the dock sides.
        canvas = RECT{client.left, client.top, client.left, client.top};
    }
    const auto fillRect = [&](const RECT& rect) {
        if (rect.right <= rect.left || rect.bottom <= rect.top) return;
        g_previewD2dTarget->FillRectangle(
            D2D1::RectF(static_cast<float>(rect.left), static_cast<float>(rect.top),
                        static_cast<float>(rect.right), static_cast<float>(rect.bottom)), fill.Get());
    };
    // The fixed shell is one contiguous square frame. The center remains
    // untouched so the image viewport and its aspect-ratio fit stay in the
    // hollow middle between the three docked sides.
    fillRect(RECT{client.left, client.top, canvas.left, client.bottom});
    fillRect(RECT{canvas.right, client.top, client.right, client.bottom});
    fillRect(RECT{canvas.left, client.top, canvas.right, canvas.top});
    fillRect(RECT{canvas.left, canvas.bottom, canvas.right, client.bottom});
    const D2D1_RECT_F canvasOutline = D2D1::RectF(
        static_cast<float>(canvas.left), static_cast<float>(canvas.top),
        static_cast<float>(canvas.right), static_cast<float>(canvas.bottom));
    g_previewD2dTarget->DrawRectangle(canvasOutline, border.Get(),
        static_cast<float>(std::max(1, PsdUiPx(hwnd, 1))));

    const float radius = static_cast<float>(std::max(4, PsdUiPx(hwnd, 12)));
    for (const RECT& rect : {g_topPanelRect, g_batchPanelRect}) {
        if (!PsdPanelRectVisible(rect)) continue;
        const D2D1_RECT_F r = D2D1::RectF(
            static_cast<float>(rect.left), static_cast<float>(rect.top),
            static_cast<float>(rect.right), static_cast<float>(rect.bottom));
        const D2D1_ROUNDED_RECT rounded = D2D1::RoundedRect(r, radius, radius);
        g_previewD2dTarget->FillRoundedRectangle(rounded, fill.Get());
        g_previewD2dTarget->DrawRoundedRectangle(rounded, border.Get(),
            static_cast<float>(std::max(1, PsdUiPx(hwnd, 1))));
    }
    DrawPsdHistoryD2D(hwnd);
}

void DrawPsdWorkspaceChromeGdi(HWND hwnd, HDC dc) {
    if (!dc) return;
    RECT client{};
    GetClientRect(hwnd, &client);
    qiewer::editorshell::DrawDockedFrame(dc, client, g_canvasRect);
    qiewer::editorshell::DrawHistoryPane(dc,g_inspectorSplit,g_uiFont,g_historyCollapsed,
        static_cast<int>(g_undoHistory.size()+g_redoHistory.size()+1),static_cast<int>(g_undoHistory.size()),
        g_historyScroll,static_cast<float>(PsdWorkspaceDpi(hwnd))/96.0f,
        PsdHistoryLabel);
    HBRUSH fill = CreateSolidBrush(qiewer::editorshell::kPanelColor);
    HPEN border = CreatePen(PS_SOLID, std::max(1, PsdUiPx(hwnd, 1)), qiewer::editorshell::kPanelBorderColor);
    const HGDIOBJ oldBrush = SelectObject(dc, fill);
    const HGDIOBJ oldPen = SelectObject(dc, border);
    const int radius = std::max(4, PsdUiPx(hwnd, 12));
    for (const RECT& rect : {g_topPanelRect, g_batchPanelRect}) {
        if (!PsdPanelRectVisible(rect)) continue;
        RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    }
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(border);
    DeleteObject(fill);
}

void DrawPreviewBitmapD2D(ID2D1Bitmap* bitmap, const D2D1_RECT_F& destRect,
    float opacity = 1.0f, bool interactive = false) noexcept {
    if (!bitmap || !g_previewD2dTarget) return;
    D2D1_RECT_F aligned = destRect;
    const float dstW = aligned.right - aligned.left;
    const float dstH = aligned.bottom - aligned.top;
    if (!(dstW > 0.0f && dstH > 0.0f)) return;
    const D2D1_SIZE_U srcSize = bitmap->GetPixelSize();
    const float scaleX = dstW / std::max(1.0f, static_cast<float>(srcSize.width));
    const float scaleY = dstH / std::max(1.0f, static_cast<float>(srcSize.height));
    const float scale = std::max(scaleX, scaleY);
    if (std::fabs(scaleX - 1.0f) < 0.01f && std::fabs(scaleY - 1.0f) < 0.01f) {
        aligned.left = std::floor(aligned.left + 0.5f);
        aligned.top = std::floor(aligned.top + 0.5f);
        aligned.right = aligned.left + static_cast<float>(srcSize.width);
        aligned.bottom = aligned.top + static_cast<float>(srcSize.height);
    }
    if (g_previewD2dContext) {
        const D2D1_INTERPOLATION_MODE interp = interactive
            ? D2D1_INTERPOLATION_MODE_LINEAR
            : (scale >= 3.0f ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                             : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        g_previewD2dContext->DrawBitmap(bitmap, &aligned, opacity, interp);
    } else {
        const D2D1_BITMAP_INTERPOLATION_MODE interp = (!interactive && scale >= 3.0f)
            ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
            : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
        g_previewD2dTarget->DrawBitmap(bitmap, &aligned, opacity, interp);
    }
}

bool PaintImagePreviewCanvasD2D(HWND hwnd) {
    if (!EnsurePreviewD2DTarget(hwnd) || !g_previewD2dTarget) return false;
    const bool hasExact = !g_imagePreviewBgra.empty();
    const bool hasViewportDrag = g_viewportDragPreview.frame &&
        g_viewportDragPreview.revision == g_currentRevision;
    const bool hasViewportScene = g_viewportScene &&
        g_viewportSceneGeneration == g_previewGeneration.load(std::memory_order_relaxed);
    const bool useTextMove = !hasViewportDrag && g_textMoveProxyLive && PsdCanMutate() && g_doc &&
        g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
        TextMoveProxyPresentationEligible(*g_doc, static_cast<size_t>(g_selectedLayer)) &&
        TextMoveProxyCurrent(static_cast<size_t>(g_selectedLayer)) && g_doc->documentWidth() &&
        g_doc->documentHeight() && EnsureTextMoveProxyBitmaps();
    if (!hasExact && !hasViewportDrag && !hasViewportScene && !useTextMove) return false;

    const RECT dr = ImagePreviewDrawRect(hwnd);
    g_previewD2dTarget->BeginDraw();
    g_previewD2dTarget->SetTransform(D2D1::Matrix3x2F::Identity());
    g_previewD2dTarget->Clear(D2D1::ColorF(0.84f, 0.84f, 0.84f));
    bool presented = true;
    bool drewViewportEdit = false;
    bool drewExactBitmap = false;
    HRESULT viewportDrawResult = S_OK;
    const auto drawViewport = [&](const std::shared_ptr<const qiewer::psdedit::ViewportScene>& scene,
                                  bool interactive) {
        if (!scene || !g_previewD2dContext || !g_doc ||
            g_psdReadiness != PsdWorkspaceReadiness::PreviewReady ||
            !g_psdDocumentViewportReady || g_exitAnimationActive) return false;
        RECT client{}, viewport{};
        GetClientRect(hwnd, &client);
        if (!IntersectRect(&viewport, &client, &g_canvasRect)) return false;
        viewportDrawResult = g_viewportCompositor.Draw(g_previewD2dContext.Get(), scene,
            PreviewRectF(dr), PreviewRectF(viewport), interactive);
        return viewportDrawResult == S_OK;
    };
    const bool drewViewportDrag = g_viewportDragPreview.revision == g_currentRevision &&
        drawViewport(g_viewportDragPreview.frame, g_previewDragging || static_cast<bool>(g_viewportDragPreview.base));

    if (!drewViewportDrag && useTextMove) {
        const auto& proxy = *g_textMoveProxy;
        const auto& layer = g_doc->info(static_cast<size_t>(g_selectedLayer));
        const float sx = static_cast<float>(dr.right-dr.left) / g_doc->documentWidth();
        const float sy = static_cast<float>(dr.bottom-dr.top) / g_doc->documentHeight();
        DrawPreviewBitmapD2D(g_textMoveBackgroundBitmap.Get(), PreviewRectF(dr), 1.0f, true);
        g_previewD2dTarget->PushAxisAlignedClip(PreviewRectF(dr), D2D1_ANTIALIAS_MODE_ALIASED);
        DrawPreviewBitmapD2D(g_textMoveGlyphBitmap.Get(), D2D1::RectF(
            dr.left + (proxy.left + layer.translationX)*sx,
            dr.top + (proxy.top + layer.translationY)*sy,
            dr.left + (proxy.right + layer.translationX)*sx,
            dr.top + (proxy.bottom + layer.translationY)*sy), 1.0f, true);
        g_previewD2dTarget->PopAxisAlignedClip();
    } else if (!drewViewportDrag && (hasViewportScene || hasExact)) {
        drewViewportEdit = hasViewportScene && drawViewport(g_viewportScene, false);
        if (!drewViewportEdit && hasExact && EnsurePreviewExactBitmap()) {
            DrawPreviewBitmapD2D(g_previewD2dExactBitmap.Get(), PreviewRectF(dr), 1.0f, false);
            drewExactBitmap = true;
        } else {
            presented = drewViewportEdit;
        }
    }

    if (g_doc && g_selectedImageLayer >= 0 && g_previewD2dOutlineBrush &&
        static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
        const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
        const auto outline = ImageLayerOutlineRect(ii, dr);
        g_previewD2dOutlineBrush->SetColor(D2D1::ColorF(1.0f, 186.0f / 255.0f, 0.0f));
        g_previewD2dTarget->DrawRectangle(outline, g_previewD2dOutlineBrush.Get(), 2.0f);
    }
    if (g_doc && g_editorMode == 2 && g_previewD2dOutlineBrush) {
        if (const auto sel = CurrentUnifiedSelectionRef(); sel && sel->group) {
            if (const auto gb = ComputeGroupBounds(*g_doc, *sel)) {
                g_previewD2dOutlineBrush->SetColor(D2D1::ColorF(1.0f, 186.0f / 255.0f, 0.0f));
                g_previewD2dTarget->DrawRectangle(GroupOutlineRect(*gb, dr), g_previewD2dOutlineBrush.Get(), 2.0f);
            }
        }
    }
    if (g_doc && g_selectedLayer >= 0 && g_previewD2dOutlineBrush &&
        static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        const auto& layer = g_doc->info(static_cast<size_t>(g_selectedLayer));
        if (layer.originalBounds && g_doc->documentWidth() && g_doc->documentHeight()) {
            const auto& b = *layer.originalBounds;
            const float sx = static_cast<float>(dr.right-dr.left)/g_doc->documentWidth();
            const float sy = static_cast<float>(dr.bottom-dr.top)/g_doc->documentHeight();
            g_previewD2dOutlineBrush->SetColor(D2D1::ColorF(1.0f, 186.0f/255.0f, 0.0f));
            g_previewD2dTarget->DrawRectangle(D2D1::RectF(
                dr.left+(b[1]+layer.translationX)*sx, dr.top+(b[0]+layer.translationY)*sy,
                dr.left+(b[3]+layer.translationX)*sx, dr.top+(b[2]+layer.translationY)*sy),
                g_previewD2dOutlineBrush.Get(), 2.0f);
        }
    }
    if (g_doc && g_selectedLayer >= 0 && g_previewD2dOutlineBrush &&
        static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
        CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer))) {
        const auto original = CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer));
        if (original && g_doc->documentWidth() && g_doc->documentHeight()) {
            const float sx = static_cast<float>(dr.right - dr.left) / g_doc->documentWidth();
            const float sy = static_cast<float>(dr.bottom - dr.top) / g_doc->documentHeight();
            const D2D1_RECT_F warning = D2D1::RectF(
                dr.left + original->left * sx, dr.top + original->top * sy,
                dr.left + original->right * sx, dr.top + original->bottom * sy);
            g_previewD2dOutlineBrush->SetColor(D2D1::ColorF(0.92f, 0.18f, 0.16f));
            g_previewD2dTarget->DrawRectangle(warning, g_previewD2dOutlineBrush.Get(), 2.0f);
        }
    }

    if (!g_exitAnimationActive) DrawPsdWorkspaceChromeD2D(hwnd);

#if defined(QIEWER_ENABLE_TEST_HOOKS)
    LARGE_INTEGER endDrawStart{};
    QueryPerformanceCounter(&endDrawStart);
#endif
    HRESULT hr = g_previewD2dTarget->EndDraw();
    if (IsPreviewDeviceLoss(viewportDrawResult)) hr = viewportDrawResult;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    if (SUCCEEDED(hr) && FAILED(g_controlledDeviceLossResult)) {
        hr = g_controlledDeviceLossResult;
        g_controlledDeviceLossResult = S_OK;
        ++g_controlledDeviceLossHits;
    }
#endif
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    if (SUCCEEDED(hr) && presented) {
        g_controlledEndDrawStart = endDrawStart;
        QueryPerformanceCounter(&g_controlledEndDrawComplete);
    }
    if (SUCCEEDED(hr) && presented && drewViewportDrag && g_previewDragging) ++g_controlledGpuDragPaints;
    if (SUCCEEDED(hr) && presented && drewViewportDrag && g_viewportDragPreview.scaling) ++g_controlledGpuScalePaints;
    if (SUCCEEDED(hr) && presented && drewViewportEdit) g_controlledGpuViewportGeneration = g_viewportSceneGeneration;
#endif
    if (IsPreviewDeviceLoss(hr)) {
        HandlePreviewDeviceLoss(hwnd);
        return false;
    }
    const bool currentRecoveryFrame = !g_previewAsyncPending && !g_previewDragging &&
        (drewViewportEdit || (drewExactBitmap &&
            g_exactPreviewGeneration == g_previewGeneration.load(std::memory_order_relaxed)));
    if (SUCCEEDED(hr) && presented && g_previewDeviceRecovering && currentRecoveryFrame &&
        g_psdDocumentViewportReady && g_psdReadiness == PsdWorkspaceReadiness::PreviewReady) {
        KillTimer(hwnd, kPreviewDeviceRecoveryTimer);
        g_previewDeviceRecovering = false;
        g_previewDeviceRecoveryAttempts = 0;
        UpdatePsdWorkspaceReadinessUiState();
        if (!g_textEditPending) {
            if (g_selectedLayer >= 0) LoadLayerIntoUi(g_selectedLayer);
            else if (g_selectedImageLayer >= 0) LoadImageLayerIntoUi(g_selectedImageLayer);
        }
        SetPsdOperationStatus(L"图形资源已恢复。");
    }
    if (FAILED(hr) && (g_viewportScene || g_viewportDragPreview.frame)) {
        g_viewportScene.reset();
        g_viewportDragPreview = {};
        g_viewportCompositor.Reset();
    }
    return SUCCEEDED(hr) && presented;
}

void PaintImagePreviewCanvasGdi(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    HBRUSH bg = CreateSolidBrush(qiewer::editorshell::kCanvasColor);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    if (!g_imagePreviewBgra.empty() && g_imageCompositedPreview.width && g_imageCompositedPreview.height) {
        const RECT dr = ImagePreviewDrawRect(hwnd);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = static_cast<LONG>(g_imageCompositedPreview.width);
        bmi.bmiHeader.biHeight = -static_cast<LONG>(g_imageCompositedPreview.height);
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(hdc, HALFTONE);
        StretchDIBits(hdc, dr.left, dr.top, dr.right - dr.left, dr.bottom - dr.top,
                      0, 0, g_imageCompositedPreview.width, g_imageCompositedPreview.height,
                      g_imagePreviewBgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);

        if (g_doc && g_selectedImageLayer >= 0 &&
            static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
            const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
            const double sx = static_cast<double>(dr.right - dr.left) / g_doc->documentWidth();
            const double sy = static_cast<double>(dr.bottom - dr.top) / g_doc->documentHeight();
            RECT lr{
                dr.left + static_cast<LONG>(std::lround(ii.left * sx)),
                dr.top + static_cast<LONG>(std::lround(ii.top * sy)),
                dr.left + static_cast<LONG>(std::lround(ii.right * sx)),
                dr.top + static_cast<LONG>(std::lround(ii.bottom * sy))
            };
            HPEN pen = CreatePen(PS_SOLID, 2, RGB(255, 186, 0));
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(HOLLOW_BRUSH));
            Rectangle(hdc, lr.left, lr.top, lr.right, lr.bottom);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);
        }
        if (g_doc && g_editorMode == 2) {
            if (const auto sel = CurrentUnifiedSelectionRef(); sel && sel->group) {
                if (const auto gb = ComputeGroupBounds(*g_doc, *sel)) {
                    const double sx = static_cast<double>(dr.right - dr.left) / g_doc->documentWidth();
                    const double sy = static_cast<double>(dr.bottom - dr.top) / g_doc->documentHeight();
                    HPEN pen = CreatePen(PS_SOLID, 2, RGB(255, 186, 0));
                    HGDIOBJ oldPen = SelectObject(hdc, pen);
                    HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(HOLLOW_BRUSH));
                    Rectangle(hdc,
                        dr.left + static_cast<LONG>(std::lround(gb->x * sx)),
                        dr.top + static_cast<LONG>(std::lround(gb->y * sy)),
                        dr.left + static_cast<LONG>(std::lround((gb->x + gb->width) * sx)),
                        dr.top + static_cast<LONG>(std::lround((gb->y + gb->height) * sy)));
                    SelectObject(hdc, oldBrush);
                    SelectObject(hdc, oldPen);
                    DeleteObject(pen);
                }
            }
        }
        if (g_doc && g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
            const auto& layer = g_doc->info(static_cast<size_t>(g_selectedLayer));
            if (layer.originalBounds && g_doc->documentWidth() && g_doc->documentHeight()) {
                const auto& b = *layer.originalBounds;
                const double sx = static_cast<double>(dr.right-dr.left)/g_doc->documentWidth();
                const double sy = static_cast<double>(dr.bottom-dr.top)/g_doc->documentHeight();
                HPEN pen = CreatePen(PS_SOLID, 2, RGB(255,186,0));
                HGDIOBJ oldPen = SelectObject(hdc, pen);
                HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(HOLLOW_BRUSH));
                Rectangle(hdc, dr.left+static_cast<LONG>(std::lround((b[1]+layer.translationX)*sx)),
                    dr.top+static_cast<LONG>(std::lround((b[0]+layer.translationY)*sy)),
                    dr.left+static_cast<LONG>(std::lround((b[3]+layer.translationX)*sx)),
                    dr.top+static_cast<LONG>(std::lround((b[2]+layer.translationY)*sy)));
                SelectObject(hdc, oldBrush); SelectObject(hdc, oldPen); DeleteObject(pen);
            }
        }
        if (g_doc && g_selectedLayer >= 0 &&
            static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
            CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer))) {
            const auto original = CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer));
            if (original && g_doc->documentWidth() && g_doc->documentHeight()) {
                const double sx = static_cast<double>(dr.right - dr.left) / g_doc->documentWidth();
                const double sy = static_cast<double>(dr.bottom - dr.top) / g_doc->documentHeight();
                RECT tr{
                    dr.left + static_cast<LONG>(std::lround(original->left * sx)),
                    dr.top + static_cast<LONG>(std::lround(original->top * sy)),
                    dr.left + static_cast<LONG>(std::lround(original->right * sx)),
                    dr.top + static_cast<LONG>(std::lround(original->bottom * sy))
                };
                HPEN pen = CreatePen(PS_SOLID, 2, RGB(235, 46, 41));
                HGDIOBJ oldPen = SelectObject(hdc, pen);
                HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(HOLLOW_BRUSH));
                Rectangle(hdc, tr.left, tr.top, tr.right, tr.bottom);
                SelectObject(hdc, oldBrush);
                SelectObject(hdc, oldPen);
                DeleteObject(pen);
            }
        }
    } else if (!g_hostEntryPreviewBgra.empty() && g_hostEntryPreviewWidth && g_hostEntryPreviewHeight) {
        const RECT dr = ImagePreviewDrawRect(hwnd);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = static_cast<LONG>(g_hostEntryPreviewWidth);
        bmi.bmiHeader.biHeight = -static_cast<LONG>(g_hostEntryPreviewHeight);
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(hdc, HALFTONE);
        StretchDIBits(hdc, dr.left, dr.top, dr.right - dr.left, dr.bottom - dr.top,
                      0, 0, g_hostEntryPreviewWidth, g_hostEntryPreviewHeight,
                      g_hostEntryPreviewBgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
    } else {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(220, 220, 220));
        std::wstring msg;
        if (g_psdOpenBusy) {
            msg = L"正在解析 PSD / PSB…";
        } else if (PsdPreviewPending()) {
            msg = L"正在生成 PSD 编辑预览…";
        } else {
            msg = L"当前 PSD 无法生成预览";
            if (!g_imagePreviewSourceNote.empty()) msg += L"： " + g_imagePreviewSourceNote;
        }
        RECT messageRect = g_canvasRect;
        if (messageRect.right <= messageRect.left || messageRect.bottom <= messageRect.top)
            messageRect = rc;
        DrawTextW(hdc, msg.c_str(), -1, &messageRect,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    if (!g_exitAnimationActive) DrawPsdWorkspaceChromeGdi(hwnd, hdc);
    EndPaint(hwnd, &ps);
}

void PaintImagePreviewCanvas(HWND hwnd) {
    if (PaintImagePreviewCanvasD2D(hwnd)) {
        ValidateRect(hwnd, nullptr);
        return;
    }
    PaintImagePreviewCanvasGdi(hwnd);
}

void ApplyPendingImageDragFrame(HWND hwnd) {
    if (g_previewDragFramePending && g_previewDragging && g_doc &&
        g_imageInteractionBaseline && g_imageInteractionLayer == GroupInteractionIdentity) {
        g_previewDragFramePending = false;
        const auto groupSelection = CurrentUnifiedSelectionRef();
        if (!groupSelection || !groupSelection->group) return;
        const RECT dr = ImagePreviewDrawRect(hwnd);
        const double sx = static_cast<double>(dr.right - dr.left) / g_doc->documentWidth();
        const double sy = static_cast<double>(dr.bottom - dr.top) / g_doc->documentHeight();
        if (sx > 0 && sy > 0) {
            if (!CheckPsdInteractionCoverage(groupSelection->stackIndex, psdtext::LayerOperation::MoveGroup)) return;
            const double totalDx = static_cast<double>(g_previewDragLatest.x - g_previewDragLast.x) / sx;
            const double totalDy = static_cast<double>(g_previewDragLatest.y - g_previewDragLast.y) / sy;
            ShiftGroupDescendantsFromBaseline(*groupSelection, *g_imageInteractionBaseline, totalDx, totalDy);
            UpdateViewportDragPreview();
            UpdateGroupTransformUi();
        }
        return;
    }
    if (g_previewDragFramePending && g_previewDragging && g_doc && g_selectedLayer >= 0 &&
        g_imageInteractionBaseline && g_imageInteractionLayer == TextInteractionIdentity(g_selectedLayer)) {
        g_previewDragFramePending = false;
        const RECT dr = ImagePreviewDrawRect(hwnd);
        const double sx = static_cast<double>(dr.right-dr.left) / g_doc->documentWidth();
        const double sy = static_cast<double>(dr.bottom-dr.top) / g_doc->documentHeight();
        if (sx > 0 && sy > 0) {
            const size_t i = static_cast<size_t>(g_selectedLayer);
            const auto stackIndex = g_doc->info(i).stackIndex;
            if (!CheckPsdInteractionCoverage(stackIndex, PsdMoveOperation(*g_doc, stackIndex))) return;
            const auto& before = g_imageInteractionBaseline->info(i);
            auto& cur = g_doc->info(i);
            const double totalDx = static_cast<double>(g_previewDragLatest.x - g_previewDragLast.x) / sx;
            const double totalDy = static_cast<double>(g_previewDragLatest.y - g_previewDragLast.y) / sy;
            SetTextMoveDraft(cur, before.translationX + totalDx, before.translationY + totalDy);
            if (cur.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked) {
                TranslateAttachedChildrenFromBaseline(
                    *g_doc, *g_imageInteractionBaseline, cur.stackIndex, totalDx, totalDy);
            }
            UpdateViewportDragPreview();
        }
        return;
    }
    if (!g_previewDragFramePending || !g_previewDragging || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) {
        g_previewDragFramePending = false;
        return;
    }
    const POINT now = g_previewDragLatest;
    g_previewDragFramePending = false;
    const RECT dr = ImagePreviewDrawRect(hwnd);
    const double displayScaleX = static_cast<double>(dr.right - dr.left) / g_doc->documentWidth();
    const double displayScaleY = static_cast<double>(dr.bottom - dr.top) / g_doc->documentHeight();
    if (displayScaleX <= 0.0 || displayScaleY <= 0.0) return;

    const int dx = now.x - g_previewDragLast.x;
    const int dy = now.y - g_previewDragLast.y;
    if (dx == 0 && dy == 0) return;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const auto operation = g_workspaceTool == PsdWorkspaceTool::SelectMove || ii.containerMode == ContainerMode::Removed
        ? PsdMoveOperation(*g_doc, ii.stackIndex) : psdtext::LayerOperation::TransformContent;
    if (!CheckPsdInteractionCoverage(ii.stackIndex, operation)) return;
    const LayerContainerState prevContainer = ii.currentContainer;
    const double docDx = dx / displayScaleX;
    const double docDy = dy / displayScaleY;
    if (g_workspaceTool == PsdWorkspaceTool::SelectMove) {
        ii.currentContainer.x += docDx;
        ii.currentContainer.y += docDy;
        SyncImageBoundsFromContainer(ii);
        if (ii.containerMode != ContainerMode::Removed) {
            ii.containerMode = ContainerMode::Adjusted;
        }
        ii.pendingRaster.reset();
        ii.dirty = true;
        if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked &&
            g_imageInteractionBaseline) {
            const auto& baselineBase = g_imageInteractionBaseline->imageInfo(
                static_cast<size_t>(g_selectedImageLayer));
            TranslateAttachedChildrenFromBaseline(*g_doc, *g_imageInteractionBaseline,
                ii.stackIndex,
                ii.currentContainer.x - baselineBase.currentContainer.x,
                ii.currentContainer.y - baselineBase.currentContainer.y);
        }
    } else {
        if (ii.containerMode == ContainerMode::Removed) {
            MoveRemovedImageContainer(ii, docDx, docDy);
            if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
                RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
        } else {
            ii.offsetX += docDx;
            ii.offsetY += docDy;
        }
        ii.pendingRaster.reset();
        ii.dirty = true;
        if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
            PropagateSharedSmartObjectTransformFast(static_cast<size_t>(g_selectedImageLayer));
        }
    }
    UpdateViewportDragPreview();
    g_previewDragLast = now;
    UpdateImageTransformTextOnly();
}

void FinishPsdImageInteraction() {
    if (g_finishingImageInteraction) return;
    struct FinishGuard {
        FinishGuard() { g_finishingImageInteraction = true; }
        ~FinishGuard() { g_finishingImageInteraction = false; }
    } guard;
    const bool wasDragging = g_previewDragging;
    if (wasDragging && g_imagePreview) {
        ApplyPendingImageDragFrame(g_imagePreview);
        g_previewDragging = false;
    }
    if (g_previewScaleFramePending) {
        StopImageScaleFrameTimer();
        ApplyPendingImageScaleFrame(true);
    }
    if (g_imageInteractionBaseline || g_viewportDragPreview.base)
        EndFastImageInteraction(true);
    if (wasDragging && g_imagePreview && GetCapture() == g_imagePreview)
        ReleaseCapture();
    g_previewDragFramePending = false;
    g_previewScaleFramePending = false;
    CommitImageInteractionUiFeedback();
}

void CancelPsdImageInteraction() {
    if (g_finishingImageInteraction) return;
    const bool hadTransaction = static_cast<bool>(g_imageInteractionBaseline);
    const bool groupMove = g_imageInteractionLayer == GroupInteractionIdentity;
    const bool wasDragging = g_previewDragging;
    g_previewDragging = false;
    StopImageScaleFrameTimer();
    g_previewDragFramePending = false;
    g_previewScaleFramePending = false;
    KillImagePreviewSettleTimer(g_hwnd);
    g_psdInteractionCoverage = {};
    g_groupInteractionBaselineBounds.reset();
    g_groupInteractionScaling = false;
    ClearPsdImageNumericScrubState();
    if (hadTransaction || wasDragging) g_viewportDragPreview = {};
    if (hadTransaction) {
        g_doc = std::move(g_imageInteractionBaseline);
        g_imageInteractionLayer = -1;
        if (groupMove) {
            RefreshUnifiedLayerRowsPreserveSelection();
            if (const auto sel = CurrentUnifiedSelectionRef(); sel && sel->group)
                LoadGroupLayerIntoUi(*sel);
        }
        if (!g_closing && g_psdReadiness != PsdWorkspaceReadiness::Closing)
            RebuildImagePreviewCache();
    }
    if (wasDragging && g_imagePreview && GetCapture() == g_imagePreview)
        ReleaseCapture();
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
    if (!g_closing && g_psdReadiness != PsdWorkspaceReadiness::Closing)
        CommitImageInteractionUiFeedback();
}

LRESULT CALLBACK ImagePreviewSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (g_closing && msg != WM_PAINT && msg != WM_TIMER && msg != WM_ERASEBKGND &&
        msg != WM_NCDESTROY) {
        return 0;
    }
    switch (msg) {
        case WM_PAINT:
            if (g_previewDragFramePending) ApplyPendingImageDragFrame(hwnd);
            if (g_previewScaleFramePending && g_viewportDragPreview.base)
                ApplyPendingImageScaleFrame(true);
            PaintImagePreviewCanvas(hwnd);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONDOWN: {
            const POINT chromePoint{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_inspectorSplit.header,chromePoint)) {
                g_historyCollapsed=!g_historyCollapsed; Layout(GetParent(hwnd)); InvalidateRect(hwnd,&g_rightPanelRect,FALSE); return 0;
            }
            if (PtInRect(&g_inspectorSplit.divider,chromePoint)) {
                g_historyCollapsed=false; g_historyDividerDragging=true; SetCapture(hwnd); SetCursor(LoadCursorW(nullptr,IDC_SIZENS)); return 0;
            }
            if (!PsdCanBrowse() || !g_doc) return 0;
            const POINT pt = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (g_canvasRect.right > g_canvasRect.left && g_canvasRect.bottom > g_canvasRect.top &&
                !PtInRect(&g_canvasRect, pt)) return 0;
            const RECT dr = ImagePreviewDrawRect(hwnd);
            const double displayScaleX = (dr.right > dr.left && g_doc->documentWidth() > 0)
                ? static_cast<double>(dr.right - dr.left) / g_doc->documentWidth() : 0.0;
            const double displayScaleY = (dr.bottom > dr.top && g_doc->documentHeight() > 0)
                ? static_cast<double>(dr.bottom - dr.top) / g_doc->documentHeight() : 0.0;
            const double canvasX = displayScaleX > 0.0 ? (pt.x - dr.left) / displayScaleX : 0.0;
            const double canvasY = displayScaleY > 0.0 ? (pt.y - dr.top) / displayScaleY : 0.0;

            if (g_workspaceTool == PsdWorkspaceTool::SelectMove ||
                g_workspaceTool == PsdWorkspaceTool::Transform) {
                if (const auto selectedGroup = CurrentUnifiedSelectionRef();
                    selectedGroup && selectedGroup->group && PsdCanMutate()) {
                    if (const auto gb = ComputeGroupBounds(*g_doc, *selectedGroup)) {
                        if (canvasX >= gb->x && canvasX <= gb->x + gb->width &&
                            canvasY >= gb->y && canvasY <= gb->y + gb->height) {
                            SetFocus(hwnd);
                            if (BeginPsdGroupInteractionTransaction(*selectedGroup, false)) {
                                g_previewDragging = true;
                                g_previewDragLast = g_previewDragLatest = pt;
                                g_previewDragFramePending = false;
                                SetCapture(hwnd);
                                if (GetCapture() != hwnd) CancelPsdImageInteraction();
                            }
                            return 0;
                        }
                    }
                }
            }
            if (g_workspaceTool == PsdWorkspaceTool::SelectMove) {
                if (!PtInRect(&dr, pt)) return 0;
                const auto hit = HitTestWorkspaceLayer(canvasX, canvasY);
                if (!hit || g_textEditPending) return 0;
                SelectUnifiedLayerByRef(*hit);
                if (hit->kind == UnifiedLayerKind::Text) {
                    SetFocus(hwnd);
                    if (BeginPsdTextMoveTransaction()) {
                        g_previewDragging = true;
                        g_previewDragLast = g_previewDragLatest = pt;
                        g_previewDragFramePending = false;
                        SetCapture(hwnd);
                        if (GetCapture() != hwnd) CancelPsdImageInteraction();
                    }
                    return 0;
                }
                if (hit->kind == UnifiedLayerKind::Image && PsdCanMutate() && g_selectedImageLayer >= 0 &&
                    static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount() &&
                    g_doc->imageContainerTransformCapability(static_cast<size_t>(g_selectedImageLayer))) {
                    BeginFastImageInteraction();
                    if (!g_imageInteractionBaseline) return 0;
                    g_previewDragging = true;
                    g_previewDragLast = pt;
                    g_previewDragLatest = pt;
                    g_previewDragFramePending = false;
                    SetCapture(hwnd);
                    if (GetCapture() != hwnd) { CancelPsdImageInteraction(); return 0; }
                    SetFocus(hwnd);
                }
            } else if (g_workspaceTool == PsdWorkspaceTool::Transform || g_workspaceTool == PsdWorkspaceTool::ImageReplace) {
                if (PsdCanMutate() && g_selectedImageLayer >= 0 &&
                    static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
                    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                    const bool canDrag = (ii.containerMode == ContainerMode::Removed)
                        ? g_doc->imageContainerTransformCapability(static_cast<size_t>(g_selectedImageLayer)).supported
                        : g_doc->imageContentTransformCapability(static_cast<size_t>(g_selectedImageLayer)).supported;
                    if (canDrag) {
                        BeginFastImageInteraction();
                        if (!g_imageInteractionBaseline) return 0;
                        g_previewDragging = true;
                        g_previewDragLast = pt;
                        g_previewDragLatest = pt;
                        g_previewDragFramePending = false;
                        SetCapture(hwnd);
                        if (GetCapture() != hwnd) { CancelPsdImageInteraction(); return 0; }
                        SetFocus(hwnd);
                    }
                }
            }
            return 0;
        }
        case WM_LBUTTONUP:
            if (g_historyDividerDragging) {
                g_historyDividerDragging = false;
                if (GetCapture() == hwnd) ReleaseCapture();
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                return 0;
            }
            if (g_previewDragging) {
                // The release can arrive before a final WM_MOUSEMOVE/frame tick.
                // Both image and text transactions must include its position.
                g_previewDragLatest = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                g_previewDragFramePending = true;
            }
            FinishPsdImageInteraction();
            return 0;
        case WM_CAPTURECHANGED:
            if (g_historyDividerDragging) {
                g_historyDividerDragging = false;
                return 0;
            }
            // Capture loss is an interrupted draft, not a release. Restore the
            // baseline without adding a history node.
            CancelPsdImageInteraction();
            return 0;
        case WM_CANCELMODE:
            if (g_historyDividerDragging && GetCapture() == hwnd) ReleaseCapture();
            g_historyDividerDragging = false;
            CancelPsdImageInteraction();
            return 0;
        case WM_MOUSEMOVE:
            if (g_historyDividerDragging) {
                g_historyHeight=std::max(0,MulDiv(g_rightPanelRect.bottom-GET_Y_LPARAM(lParam),96,static_cast<int>(PsdWorkspaceDpi(hwnd)))-qiewer::editorshell::kHistoryHeaderHeight-qiewer::editorshell::kHistoryDividerHeight);
                Layout(GetParent(hwnd));InvalidateRect(hwnd,&g_rightPanelRect,FALSE);return 0;
            }
            if (g_previewDragging && g_doc && (g_selectedImageLayer >= 0 ||
                g_imageInteractionLayer == GroupInteractionIdentity ||
                (g_selectedLayer >= 0 && g_imageInteractionLayer == TextInteractionIdentity(g_selectedLayer)))) {
                // Coalesce pointer input into the next paint. Mouse-up also
                // consumes the last point when it arrives before that paint.
                g_previewDragLatest = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                if (!g_previewDragFramePending) InvalidateRect(hwnd, &g_canvasRect, FALSE);
                g_previewDragFramePending = true;
            }
            return 0;
        case WM_TIMER:
            if (wParam == kPreviewDeviceRecoveryTimer) {
                KillTimer(hwnd, kPreviewDeviceRecoveryTimer);
                if (!g_closing && g_previewDeviceRecovering) InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (g_closing && wParam != IDT_EDITOR_EXIT_ANIMATION) return 0;
            if (wParam == IDT_EDITOR_EXIT_ANIMATION) {
                if (!g_exitAnimationActive) {
                    KillTimer(hwnd, IDT_EDITOR_EXIT_ANIMATION);
                    return 0;
                }
                if (qiewer::editorshell::MonotonicMillisecondsNow() - g_exitAnimationStartedAt >=
                    qiewer::editorshell::kEntryAnimationDurationMs) {
                    KillTimer(hwnd, IDT_EDITOR_EXIT_ANIMATION);
                    g_exitAnimationActive = false;
                    if (g_hwnd && IsWindow(g_hwnd)) DestroyWindow(g_hwnd);
                    return 0;
                }
                InvalidateRect(hwnd, &g_canvasRect, FALSE);
                return 0;
            }
            if (wParam==IDT_EDITOR_ENTRY_ANIMATION) {
                if (qiewer::editorshell::MonotonicMillisecondsNow()-g_entryAnimationStartedAt>=qiewer::editorshell::kEntryAnimationDurationMs) KillTimer(hwnd,IDT_EDITOR_ENTRY_ANIMATION);
                InvalidateRect(hwnd,&g_canvasRect,FALSE);return 0;
            }
            break;
        case WM_MOUSEWHEEL: {
            if (ScrollPropertyWheel(wParam, lParam)) return 0;
            POINT wheelPoint{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &wheelPoint);
            if (PtInRect(&g_inspectorSplit.history,wheelPoint)) {
                const int maximum=std::max(0,PsdUiPx(hwnd,static_cast<int>(g_undoHistory.size()+g_redoHistory.size()+1)*30+8)-static_cast<int>(g_inspectorSplit.history.bottom-g_inspectorSplit.history.top));
                g_historyScroll=std::clamp(g_historyScroll-(GET_WHEEL_DELTA_WPARAM(wParam)>0?PsdUiPx(hwnd,60):-PsdUiPx(hwnd,60)),0,maximum);
                InvalidateRect(hwnd,&g_rightPanelRect,FALSE);return 0;
            }
            // v2.1 canvas contract: every wheel over the canvas is viewport zoom
            // only. It never edits layer geometry, history, dirty or revision.
            ZoomPsdCanvasByWheel(hwnd, wParam, lParam);
            return 0;
        }
        case WM_LBUTTONDBLCLK:
            if (!PsdCanMutate() || !g_doc) return 0;
            if (g_canvasRect.right > g_canvasRect.left && g_canvasRect.bottom > g_canvasRect.top &&
                !PtInRect(&g_canvasRect, POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)})) return 0;
            ResetCurrentImageTransform();
            return 0;
        case WM_KEYDOWN: {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (wParam == VK_ESCAPE ||
                (ctrl && (wParam == 'Z' || wParam == 'Y' || wParam == 'S'))) {
                // Preview owns focus while manipulating a replacement image. Route
                // workspace-level commands back to the editor instead of silently
                // swallowing Esc/Undo/Redo/Save in this child HWND.
                if (g_hwnd) SendMessageW(g_hwnd, WM_KEYDOWN, wParam,
                    static_cast<LPARAM>((shift ? 1u : 0u) << 29));
                return 0;
            }
            if (!ctrl && g_workspaceTool == PsdWorkspaceTool::SelectMove &&
                (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_UP || wParam == VK_DOWN)) {
                const auto groupSelection = CurrentUnifiedSelectionRef();
                if (groupSelection && groupSelection->group) {
                    if (g_previewDragging) return 0;
                    if (!BeginPsdGroupInteractionTransaction(*groupSelection, false)) return 0;
                    const int step = shift ? 10 : 1;
                    const double dx = wParam == VK_RIGHT ? step : (wParam == VK_LEFT ? -step : 0);
                    const double dy = wParam == VK_DOWN ? step : (wParam == VK_UP ? -step : 0);
                    const auto curBounds = ComputeGroupBounds(*g_doc, *groupSelection);
                    if (curBounds && g_groupInteractionBaselineBounds && g_imageInteractionBaseline) {
                        ShiftGroupDescendantsFromBaseline(*groupSelection, *g_imageInteractionBaseline,
                            (curBounds->x - g_groupInteractionBaselineBounds->x) + dx,
                            (curBounds->y - g_groupInteractionBaselineBounds->y) + dy);
                    } else {
                        ShiftGroupDescendants(*groupSelection, dx, dy);
                    }
                    UpdateViewportDragPreview();
                    UpdateGroupTransformUi();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    ScheduleFastImagePreviewSettle();
                    return 0;
                }
            }
            if (!ctrl && g_workspaceTool == PsdWorkspaceTool::SelectMove && g_selectedLayer >= 0 &&
                (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_UP || wParam == VK_DOWN)) {
                if (g_previewDragging) return 0;
                if (!BeginPsdTextMoveTransaction()) return 0;
                auto& layer = g_doc->info(static_cast<size_t>(g_selectedLayer));
                const int step = shift ? 10 : 1;
                const int32_t dtx = (wParam == VK_RIGHT ? step : wParam == VK_LEFT ? -step : 0);
                const int32_t dty = (wParam == VK_DOWN ? step : wParam == VK_UP ? -step : 0);
                SetTextMoveDraft(layer, layer.translationX + dtx, layer.translationY + dty);
                if (layer.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
                    TranslateAttachedChildren(*g_doc, layer.stackIndex, dtx, dty);
                UpdateViewportDragPreview();
                InvalidateRect(hwnd, nullptr, FALSE);
                ScheduleFastImagePreviewSettle();
                return 0;
            }
            if (PsdCanMutate() && g_doc && g_selectedImageLayer >= 0 &&
                static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
                const size_t imageIndex = static_cast<size_t>(g_selectedImageLayer);
                const double step = shift ? 10.0 : 1.0;
                const bool isArrow = wParam == VK_LEFT || wParam == VK_RIGHT ||
                    wParam == VK_UP || wParam == VK_DOWN;
                if (!isArrow) break;

                double dx = 0.0;
                double dy = 0.0;
                switch (wParam) {
                    case VK_LEFT: dx = -step; break;
                    case VK_RIGHT: dx = step; break;
                    case VK_UP: dy = -step; break;
                    case VK_DOWN: dy = step; break;
                    default: break;
                }

                if (g_workspaceTool == PsdWorkspaceTool::SelectMove) {
                    if (!g_doc->imageContainerTransformCapability(imageIndex)) return 0;
                    const bool fast = BeginFastImageInteraction();
                    if (!g_imageInteractionBaseline || g_imageInteractionLayer != g_selectedImageLayer)
                        return 0;
                    auto& ii = g_doc->imageInfo(imageIndex);
                    const LayerContainerState prevContainer = ii.currentContainer;
                    ii.currentContainer.x += dx;
                    ii.currentContainer.y += dy;
                    SyncImageBoundsFromContainer(ii);
                    if (ii.containerMode != ContainerMode::Removed)
                        ii.containerMode = ContainerMode::Adjusted;
                    ii.pendingRaster.reset();
                    ii.dirty = true;
                    if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
                        RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
                    UpdateViewportDragPreview();
                    UpdateImageTransformUi();
                    LoadContainerControls();
                    (void)fast;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    ScheduleFastImagePreviewSettle();
                    return 0;
                }

                const bool imageOwnsContainer =
                    g_doc->imageInfo(imageIndex).containerMode == ContainerMode::Removed;
                const bool canTransform = imageOwnsContainer
                    ? g_doc->imageContainerTransformCapability(imageIndex).supported
                    : g_doc->imageContentTransformCapability(imageIndex).supported;
                if (!canTransform) return 0;

                const bool fast = BeginFastImageInteraction();
                if (!g_imageInteractionBaseline || g_imageInteractionLayer != g_selectedImageLayer)
                    return 0;
                auto& ii = g_doc->imageInfo(imageIndex);
                const LayerContainerState prevContainer = ii.currentContainer;
                if (imageOwnsContainer) {
                    MoveRemovedImageContainer(ii, dx, dy);
                    if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
                } else {
                    ii.offsetX += dx;
                    ii.offsetY += dy;
                }
                ii.pendingRaster.reset();
                ii.dirty = true;
                if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
                    PropagateSharedSmartObjectTransformFast(imageIndex);
                }
                UpdateViewportDragPreview();
                UpdateImageTransformUi();
                (void)fast;
                InvalidateRect(hwnd, nullptr, FALSE);
                ScheduleFastImagePreviewSettle();
                return 0;
            }
            break;
        }
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, ImagePreviewSubclassProc, 1);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK ImageScaleTrackSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR) {
    constexpr wchar_t kPsdSliderDragProp[] = L"QiewerPsdSliderDragging";
    auto trackbarPosFromX = [](HWND track, int x) noexcept -> int {
        RECT channel{};
        SendMessageW(track, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
        const int rangeMin = static_cast<int>(SendMessageW(track, TBM_GETRANGEMIN, 0, 0));
        const int rangeMax = static_cast<int>(SendMessageW(track, TBM_GETRANGEMAX, 0, 0));
        if (rangeMax <= rangeMin || channel.right <= channel.left) {
            return static_cast<int>(SendMessageW(track, TBM_GETPOS, 0, 0));
        }
        const double ratio = std::clamp(
            static_cast<double>(x - channel.left) / static_cast<double>(channel.right - channel.left),
            0.0, 1.0);
        return std::clamp(
            rangeMin + static_cast<int>(std::llround(ratio * static_cast<double>(rangeMax - rangeMin))),
            rangeMin, rangeMax);
    };
    switch (msg) {
        case WM_LBUTTONDOWN: {
            if (!IsWindowEnabled(hwnd) || !g_hwnd) return 0;
            SetFocus(hwnd);
            if (!IsWindow(hwnd) || !IsWindowEnabled(hwnd)) return 0;
            SetPropW(hwnd, kPsdSliderDragProp, reinterpret_cast<HANDLE>(1));
            SetCapture(hwnd);
            if (GetCapture() != hwnd) {
                RemovePropW(hwnd, kPsdSliderDragProp);
                return 0;
            }
            const int pos = trackbarPosFromX(hwnd, GET_X_LPARAM(lParam));
            SendMessageW(hwnd, TBM_SETPOS, TRUE, pos);
            SendMessageW(g_hwnd, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, 0), reinterpret_cast<LPARAM>(hwnd));
            return 0;
        }
        case WM_MOUSEMOVE:
            if (GetPropW(hwnd, kPsdSliderDragProp) && GetCapture() == hwnd) {
                if (!IsWindowEnabled(hwnd) || !g_hwnd) {
                    RemovePropW(hwnd, kPsdSliderDragProp);
                    if (g_imageInteractionBaseline &&
                        (g_imageInteractionLayer == g_selectedImageLayer ||
                         g_imageInteractionLayer == GroupInteractionIdentity))
                        CancelPsdImageInteraction();
                    ReleaseCapture();
                    return 0;
                }
                const int pos = trackbarPosFromX(hwnd, GET_X_LPARAM(lParam));
                if (pos != static_cast<int>(SendMessageW(hwnd, TBM_GETPOS, 0, 0))) {
                    SendMessageW(hwnd, TBM_SETPOS, TRUE, pos);
                    SendMessageW(g_hwnd, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, 0), reinterpret_cast<LPARAM>(hwnd));
                }
                return 0;
            }
            break;
        case WM_LBUTTONUP:
            if (GetPropW(hwnd, kPsdSliderDragProp)) {
                const bool activeCapture = GetCapture() == hwnd;
                RemovePropW(hwnd, kPsdSliderDragProp);
                if (activeCapture && IsWindowEnabled(hwnd) && g_hwnd) {
                    const int pos = trackbarPosFromX(hwnd, GET_X_LPARAM(lParam));
                    if (pos != static_cast<int>(SendMessageW(hwnd, TBM_GETPOS, 0, 0))) {
                        SendMessageW(hwnd, TBM_SETPOS, TRUE, pos);
                        SendMessageW(g_hwnd, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, 0), reinterpret_cast<LPARAM>(hwnd));
                    }
                }
                if (g_hwnd) {
                    SendMessageW(g_hwnd, WM_HSCROLL, MAKEWPARAM(TB_ENDTRACK, 0), reinterpret_cast<LPARAM>(hwnd));
                }
                if (GetCapture() == hwnd) ReleaseCapture();
                return 0;
            }
            break;
        case WM_CAPTURECHANGED:
            RemovePropW(hwnd, kPsdSliderDragProp);
            if (g_imageInteractionBaseline &&
                (g_imageInteractionLayer == g_selectedImageLayer ||
                 g_imageInteractionLayer == GroupInteractionIdentity))
                CancelPsdImageInteraction();
            break;
        case WM_CANCELMODE:
            RemovePropW(hwnd, kPsdSliderDragProp);
            if (g_imageInteractionBaseline &&
                (g_imageInteractionLayer == g_selectedImageLayer ||
                 g_imageInteractionLayer == GroupInteractionIdentity))
                CancelPsdImageInteraction();
            if (GetCapture() == hwnd) ReleaseCapture();
            break;
        case WM_ENABLE:
        case WM_SHOWWINDOW:
            if (!wParam && GetPropW(hwnd, kPsdSliderDragProp)) {
                RemovePropW(hwnd, kPsdSliderDragProp);
                if (g_imageInteractionBaseline &&
                    (g_imageInteractionLayer == g_selectedImageLayer ||
                     g_imageInteractionLayer == GroupInteractionIdentity))
                    CancelPsdImageInteraction();
                if (GetCapture() == hwnd) ReleaseCapture();
            }
            break;
        case WM_KEYDOWN: {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (wParam == VK_ESCAPE || (ctrl &&
                (wParam == 'Z' || wParam == 'Y' || wParam == 'S'))) {
                if (g_hwnd) SendMessageW(g_hwnd, WM_KEYDOWN, wParam, lParam);
                return 0;
            }
            break;
        }
        case WM_NCDESTROY:
            RemovePropW(hwnd, kPsdSliderDragProp);
            RemoveWindowSubclass(hwnd, ImageScaleTrackSubclassProc, subclassId);
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}
