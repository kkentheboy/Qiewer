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

bool PrepareViewportDragPreviewBaseFrom(
    bool scaling, std::shared_ptr<const qiewer::psdedit::ViewportScene> base) {
    if (g_viewportDragPreview.base && g_viewportDragPreview.revision == g_currentRevision) {
        g_viewportDragPreview.scaling = g_viewportDragPreview.scaling || scaling;
        return true;
    }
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

bool PrepareViewportDragPreviewBase(bool scaling) {
    return PrepareViewportDragPreviewBaseFrom(scaling, ResolveActiveViewportScene());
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
        const bool geomChanged =
            std::fabs(cur.scaleX - base.scaleX) > 1e-6 ||
            std::fabs(cur.scaleY - base.scaleY) > 1e-6 ||
            std::fabs(cur.rotationDegrees - base.rotationDegrees) > 1e-6;
        if (geomChanged && cur.originalBounds) {
            const auto& ob = *cur.originalBounds;
            const double origW = std::max(1.0, static_cast<double>(ob[3] - ob[1]));
            const double origH = std::max(1.0, static_cast<double>(ob[2] - ob[0]));
            const double cx = (static_cast<double>(ob[1] + ob[3]) * 0.5) + cur.translationX;
            const double cy = (static_cast<double>(ob[0] + ob[2]) * 0.5) + cur.translationY;
            const double hw = origW * cur.scaleX * 0.5;
            const double hh = origH * cur.scaleY * 0.5;
            qiewer::psdedit::ViewportPlacement placement{
                {static_cast<float>(cx - hw), static_cast<float>(cy - hh),
                 static_cast<float>(cx + hw), static_cast<float>(cy + hh)},
                std::nullopt,
                static_cast<float>(cur.rotationDegrees)};
            updates.push_back({cur.stackIndex, 0, 0, placement, std::nullopt, std::nullopt, false});
        } else if (dx != 0 || dy != 0) {
            updates.push_back({cur.stackIndex, dx, dy, std::nullopt, std::nullopt, std::nullopt, false});
        }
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
    auto activeViewportScene = ResolveActiveViewportScene();
    CancelExactPreviewWork();
    PrepareViewportDragPreviewBaseFrom(scaling, std::move(activeViewportScene));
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
    auto activeViewportScene = ResolveActiveViewportScene();
    CancelExactPreviewWork();
    const bool gpuReady = activeViewportScene && PrepareViewportDragPreviewBaseFrom(false, std::move(activeViewportScene));
    g_textMoveProxyLive = !gpuReady && TextMoveProxyCurrent(index) && g_textMoveProxy &&
        TextMoveProxyPresentationEligible(*g_doc, index);
    return true;
}

void SetTextMoveDraft(LayerInfo& layer, double x, double y) {
    layer.translationX = static_cast<int32_t>(std::lround(std::clamp(x, -1000000.0, 1000000.0)));
    layer.translationY = static_cast<int32_t>(std::lround(std::clamp(y, -1000000.0, 1000000.0)));
    layer.dirty = layer.nameChanged || HasVisualTextChange(layer);
}

bool BeginPsdImageInteractionTransaction(
    std::optional<psdtext::LayerOperation> requested = {},
    std::shared_ptr<const qiewer::psdedit::ViewportScene>* outActiveScene = nullptr) {
    if (!PsdCanMutate() || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return false;
    const auto& image = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const auto operation = requested.value_or(
        !PsdImageContentAdjustActive() || image.containerMode == ContainerMode::Removed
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
        if (outActiveScene) *outActiveScene = ResolveActiveViewportScene();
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
    std::shared_ptr<const qiewer::psdedit::ViewportScene> activeViewportScene;
    if (!BeginPsdImageInteractionTransaction(operation, &activeViewportScene)) return false;
    if (g_hwnd) KillImagePreviewSettleTimer(g_hwnd);
    if (!PrepareViewportDragPreviewBaseFrom(scaling, std::move(activeViewportScene))) return false;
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
    const bool textBoxResize = textMove && g_previewResizeHandle != PsdResizeHandle::None;
    const bool containerResize = g_previewResizeHandle != PsdResizeHandle::None && !groupOp && !textMove;
    g_psdInteractionCoverage = {};
    g_groupInteractionBaselineBounds.reset();
    g_groupInteractionScaling = false;
    g_previewResizeHandle = PsdResizeHandle::None;
    if (g_imageInteractionBaseline) {
        auto baseline = std::move(g_imageInteractionBaseline);
        g_imageInteractionLayer = -1;
        const wchar_t* label = groupOp ? (groupScale ? L"缩放图层组" : L"移动图层组")
                                       : (textBoxResize ? L"调整文本框" : (textMove ? L"移动文字" : (containerResize ? L"调整容器" : L"调整图片")));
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
        L"预览：琥珀框=选中图层容器 · 拖动控制点缩放 · 左键拖动位置 · 滚轮缩放画布 · 方向键微调";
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

bool PsdPanelRectVisible(const RECT& rect) noexcept;

void UpdateImageTransformUi() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) {
        SetWindowTextW(g_imageTransformStatus, L"缩放/位置：—");
        if (g_imageScaleTrack) SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, 100);
        if (g_imageScaleEdit) SetWindowTextW(g_imageScaleEdit, L"");
        if (g_imageRotationTrack) SendMessageW(g_imageRotationTrack, TBM_SETPOS, TRUE, 0);
        if (g_containerRotationTrack) SendMessageW(g_containerRotationTrack, TBM_SETPOS, TRUE, 0);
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
    if (g_imageRotationTrack) SendMessageW(g_imageRotationTrack, TBM_SETPOS, TRUE, std::clamp(static_cast<int>(std::lround(rotationValue)), -180, 180));
    if (g_containerRotationTrack) SendMessageW(g_containerRotationTrack, TBM_SETPOS, TRUE, std::clamp(static_cast<int>(std::lround(ii.currentContainer.rotation)), -180, 180));
    g_loadingUi = true;
    if (g_imageScaleEdit && GetFocus() != g_imageScaleEdit) {
        const std::wstring pctText = std::to_wstring(percent);
        SetWindowTextW(g_imageScaleEdit, pctText.c_str());
    }
    SetDoubleControl(g_imageOffsetXEdit, xValue);
    SetDoubleControl(g_imageOffsetYEdit, yValue);
    SetDoubleControl(g_imageRotationEdit, rotationValue);
    g_loadingUi = false;
    std::wstring text = L"缩放 " + std::to_wstring(percent) + L"%  ·  X " +
                        std::to_wstring(static_cast<int>(std::lround(xValue))) + L" px  ·  Y " +
                        std::to_wstring(static_cast<int>(std::lround(yValue))) + L" px  ·  旋转 " +
                        std::to_wstring(static_cast<int>(std::lround(rotationValue))) + L"°";
    if (g_imageTransformStatus && GetWindowTextString(g_imageTransformStatus) != text) SetWindowTextW(g_imageTransformStatus, text.c_str());
    const std::wstring pctLabel = std::to_wstring(percent) + L"%";
    for (auto& item : g_inspectorCardItems) {
        if (item.kind == PsdInspectorItemKind::FieldCaption && item.text == L"内容缩放") {
            if (item.rightText != pctLabel) {
                item.rightText = pctLabel;
                if (g_imagePreview && PsdPanelRectVisible(g_propertyCardRect))
                    InvalidateRect(g_imagePreview, &item.rect, FALSE);
            }
            break;
        }
    }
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
    const std::wstring pctLabel = std::to_wstring(percent) + L"%";
    for (auto& item : g_inspectorCardItems) {
        if (item.kind == PsdInspectorItemKind::FieldCaption && item.text == L"内容缩放") {
            if (item.rightText != pctLabel) {
                item.rightText = pctLabel;
                if (g_imagePreview && PsdPanelRectVisible(g_propertyCardRect))
                    InvalidateRect(g_imagePreview, &item.rect, FALSE);
            }
            break;
        }
    }
}

void CommitImageInteractionUiFeedback() {
    UpdateImageTransformUi();
    LoadContainerControls();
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
    if (!PsdPanelRectVisible(g_inspectorSplit.header) &&
        !PsdPanelRectVisible(g_inspectorSplit.divider)) return;
    const float scale=static_cast<float>(PsdWorkspaceDpi(hwnd))/96.0f;
    const float fontSize=qiewer::editorshell::kBodyFontLogicalPx*scale;
    if (!g_previewHistoryTextFormat || g_previewHistoryTextFormat->GetFontSize()!=fontSize) {
        ComPtr<IDWriteFactory> factory;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(factory.GetAddressOf())))) return;
        g_previewHistoryTextFormat.Reset();
        if (FAILED(factory->CreateTextFormat(fasticc::UiTypography::family,nullptr,DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,fontSize,L"zh-cn",&g_previewHistoryTextFormat))) return;
        g_previewHistoryTextFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    const auto toD2DColor = [](const fasticc::UiRgb& rgb) {
        return D2D1::ColorF(rgb.Rf(), rgb.Gf(), rgb.Bf());
    };
    if (!g_previewHistoryTextBrush && FAILED(g_previewD2dTarget->CreateSolidColorBrush(
            toD2DColor(fasticc::UiPalette::kNeutralText), &g_previewHistoryTextBrush))) return;
    if (!g_previewHistoryEdgeBrush && FAILED(g_previewD2dTarget->CreateSolidColorBrush(
            toD2DColor(fasticc::UiPalette::kDivider), &g_previewHistoryEdgeBrush))) return;
    if (!g_previewHistorySelectedBrush && FAILED(g_previewD2dTarget->CreateSolidColorBrush(
            toD2DColor(fasticc::UiPalette::kBrandLightFill), &g_previewHistorySelectedBrush))) return;
    ComPtr<ID2D1SolidColorBrush> text = g_previewHistoryTextBrush;
    ComPtr<ID2D1SolidColorBrush> edge = g_previewHistoryEdgeBrush;
    ComPtr<ID2D1SolidColorBrush> selected = g_previewHistorySelectedBrush;
    const auto rect=[](const RECT& r) {return D2D1::RectF(static_cast<float>(r.left),static_cast<float>(r.top),
        static_cast<float>(r.right),static_cast<float>(r.bottom));};
    auto divider=rect(g_inspectorSplit.divider);
    edge->SetColor(toD2DColor(fasticc::UiPalette::kDivider));
    const float divY = divider.top + 3.0f * scale;
    g_previewD2dTarget->DrawLine(
        D2D1::Point2F(divider.left + 12.0f * scale, divY),
        D2D1::Point2F(divider.right - 12.0f * scale, divY),
        edge.Get(), std::max(1.0f, scale));
    auto header=rect(g_inspectorSplit.header);header.left+=12*scale;header.right-=12*scale;
    const wchar_t* caption=L"历史记录";
    text->SetColor(toD2DColor(fasticc::UiPalette::kNeutralText));
    g_previewD2dTarget->DrawTextW(caption,static_cast<UINT32>(wcslen(caption)),g_previewHistoryTextFormat.Get(),header,text.Get());
    {
        // Shared vector chevron matching Lucide ChevronRight/ChevronDown geometry.
        const float cx = header.left + 68.0f * scale;
        const float cy = (header.top + header.bottom) * 0.5f;
        const float d = 3.5f * scale;
        const float stroke = std::max(1.2f, 1.5f * scale);
        edge->SetColor(toD2DColor(fasticc::UiPalette::kNeutralIcon));
        if (g_historyCollapsed) {
            g_previewD2dTarget->DrawLine(D2D1::Point2F(cx - d * 0.5f, cy - d), D2D1::Point2F(cx + d * 0.5f, cy), edge.Get(), stroke);
            g_previewD2dTarget->DrawLine(D2D1::Point2F(cx + d * 0.5f, cy), D2D1::Point2F(cx - d * 0.5f, cy + d), edge.Get(), stroke);
        } else {
            g_previewD2dTarget->DrawLine(D2D1::Point2F(cx - d, cy - d * 0.5f), D2D1::Point2F(cx, cy + d * 0.5f), edge.Get(), stroke);
            g_previewD2dTarget->DrawLine(D2D1::Point2F(cx, cy + d * 0.5f), D2D1::Point2F(cx + d, cy - d * 0.5f), edge.Get(), stroke);
        }
        edge->SetColor(toD2DColor(fasticc::UiPalette::kDivider));
    }
    if (g_historyCollapsed) return;
    const auto body=rect(g_inspectorSplit.history);
    g_previewD2dTarget->PushAxisAlignedClip(body,D2D1_ANTIALIAS_MODE_ALIASED);
    const int count=static_cast<int>(g_undoHistory.size()+g_redoHistory.size()+1);
    for (int i=0;i<count;++i) {
        auto row=D2D1::RectF(body.left+8*scale,body.top+(4+i*30)*scale-g_historyScroll,
            body.right-8*scale,body.top+(30+i*30)*scale-g_historyScroll);
        if (row.bottom<body.top || row.top>body.bottom) continue;
        const bool current=static_cast<std::size_t>(i)==g_undoHistory.size();
        if (current) {
            const auto rounded = D2D1::RoundedRect(row, 6.0f * scale, 6.0f * scale);
            selected->SetColor(toD2DColor(fasticc::UiPalette::kBrandLightFill));
            g_previewD2dTarget->FillRoundedRectangle(rounded, selected.Get());
            edge->SetColor(toD2DColor(fasticc::UiPalette::kBrandLightBorder));
            g_previewD2dTarget->DrawRoundedRectangle(rounded, edge.Get(), std::max(1.0f, scale));
        }
        text->SetColor(toD2DColor(current ? fasticc::UiPalette::kBrandLightText : fasticc::UiPalette::kNeutralSecondary));
        row.left+=8*scale;const auto label=PsdHistoryLabel(i);
        g_previewD2dTarget->DrawTextW(label.c_str(),static_cast<UINT32>(label.size()),g_previewHistoryTextFormat.Get(),row,text.Get(),D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    g_previewD2dTarget->PopAxisAlignedClip();
}


void ResolveInspectorSyncStatus(std::wstring& outText, PsdSemanticTone& outTone, bool& outClickable) {
    outClickable = false;
    if (!g_doc) {
        outTone = PsdSemanticTone::Neutral;
        outText = L"等待打开文档";
        return;
    }
    if (g_psdReadiness == PsdWorkspaceReadiness::Failed ||
        g_psdReadiness == PsdWorkspaceReadiness::PreviewDegraded) {
        outTone = PsdSemanticTone::Error;
        outText = L"预览降级/失败（点击查看原因）";
        outClickable = true;
        return;
    }
    if (g_previewDragging || g_imageInteractionBaseline) {
        outTone = PsdSemanticTone::Warning;
        outText = L"交互预览中…";
        return;
    }
    if (g_psdReadiness == PsdWorkspaceReadiness::Parsing ||
        g_psdReadiness == PsdWorkspaceReadiness::ModelReady ||
        g_psdReadiness == PsdWorkspaceReadiness::PreviewPending ||
        g_previewAsyncPending) {
        outTone = PsdSemanticTone::Warning;
        outText = L"正在合成预览…";
        return;
    }
    outTone = PsdSemanticTone::Success;
    outText = L"屏幕级预览 · 已同步";
}

D2D1_COLOR_F InspectorD2DColor(const fasticc::UiRgb& rgb, float alpha = 1.0f) noexcept {
    return D2D1::ColorF(rgb.Rf(), rgb.Gf(), rgb.Bf(), alpha);
}

D2D1_COLOR_F InspectorToneD2DColor(PsdSemanticTone tone) noexcept {
    switch (tone) {
        case PsdSemanticTone::Success: return InspectorD2DColor(fasticc::UiPalette::kFeedbackSuccess);
        case PsdSemanticTone::Warning: return InspectorD2DColor(fasticc::UiPalette::kBrandAccent);
        case PsdSemanticTone::Error: return InspectorD2DColor(fasticc::UiPalette::kFeedbackError);
        case PsdSemanticTone::Neutral:
        default: return InspectorD2DColor(fasticc::UiPalette::kNeutralSecondary);
    }
}

COLORREF InspectorToneColorRef(PsdSemanticTone tone) noexcept {
    switch (tone) {
        case PsdSemanticTone::Success: return qiewer::editorshell::kFeedbackSuccess;
        case PsdSemanticTone::Warning: return qiewer::editorshell::kBrandAccent;
        case PsdSemanticTone::Error: return qiewer::editorshell::kFeedbackError;
        case PsdSemanticTone::Neutral:
        default: return qiewer::editorshell::kTextSecondary;
    }
}

void DrawLucideIconD2D(ID2D1RenderTarget* target, ID2D1Brush* brush,
                       const D2D1_RECT_F& rect, qiewer::lucide::Icon icon, float strokeWidth) noexcept {
    if (!target || !brush || !g_previewD2dFactory) return;
    const auto path = qiewer::lucide::GetPath(icon);
    const float w = rect.right - rect.left;
    const float h = rect.bottom - rect.top;
    const float size = std::min(w, h);
    if (size <= 0.0f || !path.commands) return;
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(g_previewD2dFactory->CreatePathGeometry(&geo)) || !geo) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(&sink)) || !sink) return;
    const float s = size / 24.0f;
    const float ox = (rect.left + rect.right - size) * 0.5f;
    const float oy = (rect.top + rect.bottom - size) * 0.5f;
    const auto pt = [&](float x, float y) { return D2D1::Point2F(ox + x * s, oy + y * s); };
    bool figureOpen = false;
    D2D1_POINT_2F prev{};
    for (unsigned i = 0; i < path.count; ++i) {
        const auto& c = path.commands[i];
        switch (c.op) {
            case qiewer::lucide::Op::Move:
                if (figureOpen) sink->EndFigure(D2D1_FIGURE_END_OPEN);
                prev = pt(c.p[0], c.p[1]);
                sink->BeginFigure(prev, D2D1_FIGURE_BEGIN_HOLLOW);
                figureOpen = true;
                break;
            case qiewer::lucide::Op::Line: {
                D2D1_POINT_2F end = pt(c.p[0], c.p[1]);
                if (std::fabs(end.x - prev.x) < 0.01f && std::fabs(end.y - prev.y) < 0.01f) end.x += 0.5f;
                if (figureOpen) sink->AddLine(end);
                prev = end;
                break;
            }
            case qiewer::lucide::Op::Cubic:
                if (figureOpen) {
                    const D2D1_POINT_2F p2 = pt(c.p[4], c.p[5]);
                    sink->AddBezier(D2D1::BezierSegment(pt(c.p[0], c.p[1]), pt(c.p[2], c.p[3]), p2));
                    prev = p2;
                }
                break;
            case qiewer::lucide::Op::Close:
                if (figureOpen) {
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    figureOpen = false;
                }
                break;
        }
    }
    if (figureOpen) sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) return;
    target->DrawGeometry(geo.Get(), brush, std::max(1.0f, strokeWidth * s));
}

void DrawPsdInspectorChromeD2D(HWND hwnd) {
    g_propertyCardStatusClickRect = RECT{};
    if (!g_previewD2dTarget || !PsdPanelRectVisible(g_rightPropertiesRect)) return;
    const float scale = static_cast<float>(PsdWorkspaceDpi(hwnd)) / 96.0f;
    const auto toF = [](const RECT& r) {
        return D2D1::RectF(static_cast<float>(r.left), static_cast<float>(r.top),
                           static_cast<float>(r.right), static_cast<float>(r.bottom));
    };
    ComPtr<IDWriteFactory> dwFactory;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dwFactory.GetAddressOf())))) return;
    const auto makeFmt = [&](float dipSize, DWRITE_FONT_WEIGHT weight,
                             DWRITE_TEXT_ALIGNMENT hAlign, DWRITE_PARAGRAPH_ALIGNMENT vAlign,
                             bool wrap = false) {
        ComPtr<IDWriteTextFormat> fmt;
        if (SUCCEEDED(dwFactory->CreateTextFormat(fasticc::UiTypography::family, nullptr, weight,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                dipSize * scale, L"zh-cn", &fmt)) && fmt) {
            fmt->SetTextAlignment(hAlign);
            fmt->SetParagraphAlignment(vAlign);
            fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        return fmt;
    };
    const auto fmtMeta = makeFmt(11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const auto fmtMetaRight = makeFmt(11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const auto fmtHeader = makeFmt(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const auto fmtSmall = makeFmt(11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const auto fmtSmallWrap = makeFmt(11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    const auto fmtSmallRight = makeFmt(11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const auto fmtBadge = makeFmt(11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const auto fmtTiny = makeFmt(10.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const auto fmtTinyCenter = makeFmt(10.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const auto fmtTinyRight = makeFmt(10.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(g_previewD2dTarget->CreateSolidColorBrush(
            InspectorD2DColor(fasticc::UiPalette::kDivider), &brush)) || !brush) return;

    // 1. Crisp divider separating the scrollable Layer List above from the Options pane below.
    if (PsdPanelRectVisible(g_rightLayersRect) && PsdPanelRectVisible(g_rightPropertiesRect)) {
        const auto p = toF(g_rightPropertiesRect);
        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kDivider));
        g_previewD2dTarget->DrawLine(D2D1::Point2F(p.left, p.top + 0.5f),
                                     D2D1::Point2F(p.right, p.top + 0.5f),
                                     brush.Get(), std::max(1.0f, scale));
    }
    // 1b. Optional meta bar below layer list divider.
    if (PsdPanelRectVisible(g_inspectorMetaRect)) {
        const auto m = toF(g_inspectorMetaRect);
        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kDivider));
        g_previewD2dTarget->DrawLine(D2D1::Point2F(m.left + 10.0f * scale, m.top + 0.5f),
                                     D2D1::Point2F(m.right - 10.0f * scale, m.top + 0.5f),
                                     brush.Get(), 1.0f);
        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kNeutralSecondary));
        const float padX = 12.0f * scale;
        if (fmtMeta && !g_inspectorMetaLeft.empty()) {
            const float rightReserve = g_inspectorMetaRight.empty() ? 0.0f : 62.0f * scale;
            g_previewD2dTarget->DrawTextW(g_inspectorMetaLeft.c_str(),
                static_cast<UINT32>(g_inspectorMetaLeft.size()), fmtMeta.Get(),
                D2D1::RectF(m.left + padX, m.top, m.right - padX - rightReserve, m.bottom),
                brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        if (fmtMetaRight && !g_inspectorMetaRight.empty()) {
            g_previewD2dTarget->DrawTextW(g_inspectorMetaRight.c_str(),
                static_cast<UINT32>(g_inspectorMetaRight.size()), fmtMetaRight.Get(),
                D2D1::RectF(m.right - padX - 66.0f * scale, m.top, m.right - padX, m.bottom),
                brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    // 2. Scrollable dynamic property card(s).
    if (PsdPanelRectVisible(g_propertyCardRect)) {
        if (!g_inspectorUsesSectionCards) {
            const auto card = toF(g_propertyCardRect);
            const auto roundedCard = D2D1::RoundedRect(card, 8.0f * scale, 8.0f * scale);
            brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kSurfaceCard));
            g_previewD2dTarget->FillRoundedRectangle(roundedCard, brush.Get());
            brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kDivider));
            g_previewD2dTarget->DrawRoundedRectangle(roundedCard, brush.Get(), std::max(1.0f, scale));
        }

        const auto inner = toF(g_propertyCardInnerRect);
        g_previewD2dTarget->PushAxisAlignedClip(inner, D2D1_ANTIALIAS_MODE_ALIASED);
        for (const auto& item : g_inspectorCardItems) {
            const auto r = toF(item.rect);
            if (r.bottom < inner.top - 2.0f || r.top > inner.bottom + 2.0f) continue;
            switch (item.kind) {
                case PsdInspectorItemKind::SectionCard: {
                    const auto rr = D2D1::RoundedRect(r, 8.0f * scale, 8.0f * scale);
                    brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kSurfaceCard));
                    g_previewD2dTarget->FillRoundedRectangle(rr, brush.Get());
                    brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kDivider));
                    g_previewD2dTarget->DrawRoundedRectangle(rr, brush.Get(), std::max(1.0f, scale));
                    const float hdrPadX = 11.0f * scale;
                    const float hdrTop = r.top + 6.0f * scale;
                    const float hdrBottom = r.top + 26.0f * scale;
                    float tx = r.left + hdrPadX;
                    if (item.hasIcon) {
                        const float iconSz = 13.0f * scale;
                        const float cy = (hdrTop + hdrBottom) * 0.5f;
                        brush->SetColor(item.tone == PsdSemanticTone::Error
                            ? InspectorD2DColor(fasticc::UiPalette::kFeedbackError)
                            : InspectorD2DColor(fasticc::UiPalette::kNeutralIcon));
                        DrawLucideIconD2D(g_previewD2dTarget.Get(), brush.Get(),
                            D2D1::RectF(tx, cy - iconSz * 0.5f, tx + iconSz, cy + iconSz * 0.5f),
                            item.icon, 2.0f);
                        tx += iconSz + 5.0f * scale;
                    }
                    float rightReserve = 0.0f;
                    if (!item.rightText.empty() && fmtSmallRight) {
                        rightReserve = 64.0f * scale;
                        brush->SetColor(item.tone == PsdSemanticTone::Error
                            ? InspectorD2DColor(fasticc::UiPalette::kFeedbackError)
                            : InspectorD2DColor(fasticc::UiPalette::kNeutralSecondary));
                        g_previewD2dTarget->DrawTextW(item.rightText.c_str(),
                            static_cast<UINT32>(item.rightText.size()), fmtSmallRight.Get(),
                            D2D1::RectF(r.right - hdrPadX - rightReserve, hdrTop, r.right - hdrPadX, hdrBottom),
                            brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    if (fmtHeader && !item.text.empty()) {
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kNeutralText));
                        g_previewD2dTarget->DrawTextW(item.text.c_str(),
                            static_cast<UINT32>(item.text.size()), fmtHeader.Get(),
                            D2D1::RectF(tx, hdrTop, r.right - hdrPadX - rightReserve - 4.0f * scale, hdrBottom),
                            brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    break;
                }
                case PsdInspectorItemKind::CardHeader: {
                    float tx = r.left;
                    if (item.hasIcon) {
                        const float iconSz = 14.0f * scale;
                        const float cy = (r.top + r.bottom) * 0.5f;
                        brush->SetColor(item.tone == PsdSemanticTone::Error
                            ? InspectorD2DColor(fasticc::UiPalette::kFeedbackError)
                            : InspectorD2DColor(fasticc::UiPalette::kNeutralIcon));
                        DrawLucideIconD2D(g_previewD2dTarget.Get(), brush.Get(),
                            D2D1::RectF(tx, cy - iconSz * 0.5f, tx + iconSz, cy + iconSz * 0.5f),
                            item.icon, 2.0f);
                        tx += iconSz + 6.0f * scale;
                    }
                    float badgeW = 0.0f;
                    if (!item.rightText.empty() && fmtBadge) {
                        badgeW = std::min(80.0f * scale, std::max(40.0f * scale,
                            static_cast<float>(item.rightText.size()) * 11.5f * scale + 12.0f * scale));
                        const D2D1_RECT_F badgeRc = D2D1::RectF(
                            r.right - badgeW, r.top + 3.0f * scale, r.right, r.bottom - 3.0f * scale);
                        const auto rr = D2D1::RoundedRect(badgeRc, 4.0f * scale, 4.0f * scale);
                        brush->SetColor(item.tone == PsdSemanticTone::Error
                            ? D2D1::ColorF(0.72f, 0.21f, 0.17f, 0.10f)
                            : InspectorD2DColor(fasticc::UiPalette::kSurfacePanel));
                        g_previewD2dTarget->FillRoundedRectangle(rr, brush.Get());
                        brush->SetColor(item.tone == PsdSemanticTone::Error
                            ? InspectorD2DColor(fasticc::UiPalette::kFeedbackError)
                            : InspectorD2DColor(fasticc::UiPalette::kNeutralSecondary));
                        g_previewD2dTarget->DrawTextW(item.rightText.c_str(),
                            static_cast<UINT32>(item.rightText.size()), fmtBadge.Get(),
                            badgeRc, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    if (fmtHeader) {
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kNeutralText));
                        g_previewD2dTarget->DrawTextW(item.text.c_str(),
                            static_cast<UINT32>(item.text.size()), fmtHeader.Get(),
                            D2D1::RectF(tx, r.top, r.right - badgeW - 6.0f * scale, r.bottom),
                            brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    break;
                }
                case PsdInspectorItemKind::SubBanner: {
                    const auto rr = D2D1::RoundedRect(r, 6.0f * scale, 6.0f * scale);
                    brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kBrandLightFill));
                    g_previewD2dTarget->FillRoundedRectangle(rr, brush.Get());
                    brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kBrandLightBorder));
                    g_previewD2dTarget->DrawRoundedRectangle(rr, brush.Get(), std::max(1.0f, scale));
                    float tx = r.left + 8.0f * scale;
                    if (item.hasIcon) {
                        const float iconSz = 13.0f * scale;
                        const float cy = (r.top + r.bottom) * 0.5f;
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kBrandLightText));
                        DrawLucideIconD2D(g_previewD2dTarget.Get(), brush.Get(),
                            D2D1::RectF(tx, cy - iconSz * 0.5f, tx + iconSz, cy + iconSz * 0.5f),
                            item.icon, 2.0f);
                        tx += iconSz + 6.0f * scale;
                    }
                    if (fmtBadge) {
                        fmtBadge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kBrandLightText));
                        g_previewD2dTarget->DrawTextW(item.text.c_str(),
                            static_cast<UINT32>(item.text.size()), fmtBadge.Get(),
                            D2D1::RectF(tx, r.top, r.right - 8.0f * scale, r.bottom),
                            brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                        fmtBadge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    }
                    break;
                }
                case PsdInspectorItemKind::SummaryStrip: {
                    const auto rr = D2D1::RoundedRect(r, 6.0f * scale, 6.0f * scale);
                    brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kSurfacePanel));
                    g_previewD2dTarget->FillRoundedRectangle(rr, brush.Get());
                    if (fmtSmallWrap) {
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kNeutralSecondary));
                        g_previewD2dTarget->DrawTextW(item.text.c_str(),
                            static_cast<UINT32>(item.text.size()), fmtSmallWrap.Get(),
                            D2D1::RectF(r.left + 8.0f * scale, r.top + 3.0f * scale,
                                        r.right - 8.0f * scale, r.bottom - 3.0f * scale),
                            brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    break;
                }
                case PsdInspectorItemKind::FieldCaption: {
                    const float rightReserve = item.rightText.empty() ? 0.0f : 72.0f * scale;
                    if (fmtSmall && !item.text.empty()) {
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kNeutralSecondary));
                        g_previewD2dTarget->DrawTextW(item.text.c_str(),
                            static_cast<UINT32>(item.text.size()), fmtSmall.Get(),
                            D2D1::RectF(r.left, r.top, r.right - rightReserve, r.bottom),
                            brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    if (fmtSmallRight && !item.rightText.empty()) {
                        const bool isErr = item.rightText.find(L"超出") != std::wstring::npos;
                        brush->SetColor(isErr
                            ? InspectorD2DColor(fasticc::UiPalette::kFeedbackError)
                            : InspectorD2DColor(fasticc::UiPalette::kNeutralSecondary));
                        g_previewD2dTarget->DrawTextW(item.rightText.c_str(),
                            static_cast<UINT32>(item.rightText.size()), fmtSmallRight.Get(),
                            D2D1::RectF(r.right - rightReserve, r.top, r.right, r.bottom),
                            brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    break;
                }
                case PsdInspectorItemKind::SegmentTray: {
                    const auto rr = D2D1::RoundedRect(r, 6.0f * scale, 6.0f * scale);
                    brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kGroupBg));
                    g_previewD2dTarget->FillRoundedRectangle(rr, brush.Get());
                    break;
                }
                case PsdInspectorItemKind::SemanticPill: {
                    const auto rr = D2D1::RoundedRect(r, 6.0f * scale, 6.0f * scale);
                    const D2D1_COLOR_F toneColor = InspectorToneD2DColor(item.tone);
                    if (item.tone == PsdSemanticTone::Warning) {
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kBrandLightFill));
                        g_previewD2dTarget->FillRoundedRectangle(rr, brush.Get());
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kBrandLightBorder));
                        g_previewD2dTarget->DrawRoundedRectangle(rr, brush.Get(), std::max(1.0f, scale));
                    } else if (item.tone == PsdSemanticTone::Error) {
                        brush->SetColor(D2D1::ColorF(0.72f, 0.21f, 0.17f, 0.08f));
                        g_previewD2dTarget->FillRoundedRectangle(rr, brush.Get());
                        brush->SetColor(D2D1::ColorF(0.72f, 0.21f, 0.17f, 0.35f));
                        g_previewD2dTarget->DrawRoundedRectangle(rr, brush.Get(), std::max(1.0f, scale));
                    } else {
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kSurfacePanel));
                        g_previewD2dTarget->FillRoundedRectangle(rr, brush.Get());
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kDivider));
                        g_previewD2dTarget->DrawRoundedRectangle(rr, brush.Get(), std::max(1.0f, scale));
                    }
                    const float dotR = 3.0f * scale;
                    brush->SetColor(toneColor);
                    g_previewD2dTarget->FillEllipse(
                        D2D1::Ellipse(D2D1::Point2F(r.left + 10.0f * scale, (r.top + r.bottom) * 0.5f), dotR, dotR),
                        brush.Get());
                    const float actionReserve = item.hasInlineAction ? 66.0f * scale : 0.0f;
                    if (fmtSmallWrap) {
                        brush->SetColor(item.tone == PsdSemanticTone::Neutral
                            ? InspectorD2DColor(fasticc::UiPalette::kNeutralSecondary)
                            : toneColor);
                        g_previewD2dTarget->DrawTextW(item.text.c_str(),
                            static_cast<UINT32>(item.text.size()), fmtSmallWrap.Get(),
                            D2D1::RectF(r.left + 18.0f * scale, r.top + 3.0f * scale,
                                        r.right - 8.0f * scale - actionReserve, r.bottom - 3.0f * scale),
                            brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    if (item.hasInlineAction && !item.inlineActionText.empty() && fmtBadge) {
                        const D2D1_RECT_F actRc = D2D1::RectF(
                            r.right - 64.0f * scale, r.top + 4.0f * scale,
                            r.right - 6.0f * scale, std::min(r.bottom - 4.0f * scale, r.top + 24.0f * scale));
                        const auto arr = D2D1::RoundedRect(actRc, 4.0f * scale, 4.0f * scale);
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kSurfaceCard));
                        g_previewD2dTarget->FillRoundedRectangle(arr, brush.Get());
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kBrandLightBorder));
                        g_previewD2dTarget->DrawRoundedRectangle(arr, brush.Get(), std::max(1.0f, scale));
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kPrimarySubmit));
                        g_previewD2dTarget->DrawTextW(item.inlineActionText.c_str(),
                            static_cast<UINT32>(item.inlineActionText.size()), fmtBadge.Get(),
                            actRc, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    break;
                }
                case PsdInspectorItemKind::HintText: {
                    if (fmtTiny) {
                        fmtTiny->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kNeutralSecondary));
                        g_previewD2dTarget->DrawTextW(item.text.c_str(),
                            static_cast<UINT32>(item.text.size()), fmtTiny.Get(),
                            r, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    break;
                }
                case PsdInspectorItemKind::ScaleTicks: {
                    brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kNeutralDisabled));
                    if (fmtTiny) g_previewD2dTarget->DrawTextW(item.text.c_str(), static_cast<UINT32>(item.text.size()), fmtTiny.Get(), r, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    if (fmtTinyCenter) g_previewD2dTarget->DrawTextW(L"100%", 4, fmtTinyCenter.Get(), r, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    if (fmtTinyRight) g_previewD2dTarget->DrawTextW(item.rightText.c_str(), static_cast<UINT32>(item.rightText.size()), fmtTinyRight.Get(), r, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    break;
                }
                case PsdInspectorItemKind::ParamLabel: {
                    if (fmtSmall && !item.text.empty()) {
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kNeutralText));
                        g_previewD2dTarget->DrawTextW(item.text.c_str(),
                            static_cast<UINT32>(item.text.size()), fmtSmall.Get(),
                            r, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    break;
                }
                case PsdInspectorItemKind::OverviewRow: {
                    const float splitX = r.left + (r.right - r.left) * 0.48f;
                    if (fmtSmall) {
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kNeutralSecondary));
                        g_previewD2dTarget->DrawTextW(item.text.c_str(), static_cast<UINT32>(item.text.size()),
                            fmtSmall.Get(), D2D1::RectF(r.left, r.top, splitX, r.bottom), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    if (fmtSmallRight) {
                        brush->SetColor(InspectorD2DColor(fasticc::UiPalette::kNeutralText));
                        g_previewD2dTarget->DrawTextW(item.rightText.c_str(), static_cast<UINT32>(item.rightText.size()),
                            fmtSmallRight.Get(), D2D1::RectF(splitX, r.top, r.right, r.bottom), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                    break;
                }
            }
        }
        g_previewD2dTarget->PopAxisAlignedClip();
    }

    // 3. Fixed preview synchronization status row above History divider.
    if (PsdPanelRectVisible(g_inspectorStatusRect)) {
        std::wstring statusText;
        PsdSemanticTone statusTone = PsdSemanticTone::Neutral;
        bool clickable = false;
        ResolveInspectorSyncStatus(statusText, statusTone, clickable);
        if (clickable) g_propertyCardStatusClickRect = g_inspectorStatusRect;
        const auto s = toF(g_inspectorStatusRect);
        const float dotR = 3.5f * scale;
        const float dotX = s.left + 12.0f * scale + dotR;
        const float dotY = (s.top + s.bottom) * 0.5f;
        brush->SetColor(InspectorToneD2DColor(statusTone));
        g_previewD2dTarget->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotX, dotY), dotR, dotR), brush.Get());
        if (fmtSmall) {
            brush->SetColor(statusTone == PsdSemanticTone::Error
                ? InspectorD2DColor(fasticc::UiPalette::kFeedbackError)
                : InspectorD2DColor(fasticc::UiPalette::kNeutralSecondary));
            g_previewD2dTarget->DrawTextW(statusText.c_str(), static_cast<UINT32>(statusText.size()),
                fmtSmall.Get(), D2D1::RectF(dotX + dotR + 7.0f * scale, s.top, s.right - 12.0f * scale, s.bottom),
                brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }
}

void DrawPsdInspectorChromeGdi(HWND hwnd, HDC dc) {
    g_propertyCardStatusClickRect = RECT{};
    if (!dc || !PsdPanelRectVisible(g_rightPropertiesRect)) return;
    const float scale = static_cast<float>(PsdWorkspaceDpi(hwnd)) / 96.0f;
    const auto px = [scale](int v) { return static_cast<int>(std::lround(v * scale)); };
    SetBkMode(dc, TRANSPARENT);
    HFONT smallFont = g_uiSmallFont ? g_uiSmallFont : g_uiFont;
    HFONT boldFont = g_uiSmallBoldFont ? g_uiSmallBoldFont : (g_uiBoldFont ? g_uiBoldFont : g_uiFont);

    // 1. Crisp divider separating the scrollable Layer List above from the Options pane below.
    if (PsdPanelRectVisible(g_rightLayersRect) && PsdPanelRectVisible(g_rightPropertiesRect)) {
        HPEN divPen = CreatePen(PS_SOLID, std::max(1, px(1)), qiewer::editorshell::kDividerColor);
        if (divPen) {
            const HGDIOBJ oldPen = SelectObject(dc, divPen);
            MoveToEx(dc, g_rightPropertiesRect.left, g_rightPropertiesRect.top, nullptr);
            LineTo(dc, g_rightPropertiesRect.right, g_rightPropertiesRect.top);
            SelectObject(dc, oldPen);
            DeleteObject(divPen);
        }
    }
    // 1b. Meta bar.
    if (PsdPanelRectVisible(g_inspectorMetaRect)) {
        HPEN divPen = CreatePen(PS_SOLID, 1, qiewer::editorshell::kDividerColor);
        if (divPen) {
            const HGDIOBJ oldPen = SelectObject(dc, divPen);
            MoveToEx(dc, g_inspectorMetaRect.left + px(10), g_inspectorMetaRect.top, nullptr);
            LineTo(dc, g_inspectorMetaRect.right - px(10), g_inspectorMetaRect.top);
            SelectObject(dc, oldPen);
            DeleteObject(divPen);
        }
        const HGDIOBJ oldFont = smallFont ? SelectObject(dc, smallFont) : nullptr;
        SetTextColor(dc, qiewer::editorshell::kTextSecondary);
        RECT leftRc{g_inspectorMetaRect.left + px(12), g_inspectorMetaRect.top,
                    g_inspectorMetaRect.right - px(g_inspectorMetaRight.empty() ? 12 : 76), g_inspectorMetaRect.bottom};
        DrawTextW(dc, g_inspectorMetaLeft.c_str(), -1, &leftRc,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (!g_inspectorMetaRight.empty()) {
            RECT rightRc{g_inspectorMetaRect.right - px(78), g_inspectorMetaRect.top,
                         g_inspectorMetaRect.right - px(12), g_inspectorMetaRect.bottom};
            DrawTextW(dc, g_inspectorMetaRight.c_str(), -1, &rightRc,
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        if (oldFont) SelectObject(dc, oldFont);
    }

    // 2. White card(s) + clipped decorations.
    if (PsdPanelRectVisible(g_propertyCardRect)) {
        if (!g_inspectorUsesSectionCards) {
            qiewer::editorshell::PaintSmoothRoundRect(
                dc, g_propertyCardRect, 8.0f * scale, qiewer::editorshell::kPanelColor,
                true, qiewer::editorshell::kSurfaceCard, true,
                qiewer::editorshell::kDividerColor, std::max(1.0f, scale));
        }
        const int savedClip = SaveDC(dc);
        IntersectClipRect(dc, g_propertyCardInnerRect.left, g_propertyCardInnerRect.top,
                          g_propertyCardInnerRect.right, g_propertyCardInnerRect.bottom);
        for (const auto& item : g_inspectorCardItems) {
            if (item.rect.bottom < g_propertyCardInnerRect.top - 2 ||
                item.rect.top > g_propertyCardInnerRect.bottom + 2) continue;
            switch (item.kind) {
                case PsdInspectorItemKind::SectionCard: {
                    qiewer::editorshell::PaintSmoothRoundRect(
                        dc, item.rect, 8.0f * scale, qiewer::editorshell::kPanelColor,
                        true, qiewer::editorshell::kSurfaceCard, true,
                        qiewer::editorshell::kDividerColor, std::max(1.0f, scale));
                    const int padX = px(11);
                    const int hdrTop = item.rect.top + px(6);
                    const int hdrBottom = item.rect.top + px(26);
                    int tx = item.rect.left + padX;
                    if (item.hasIcon) {
                        const int sz = std::max(10, px(13));
                        const int cy = (hdrTop + hdrBottom) / 2;
                        qiewer::lucide::Draw(dc, RECT{tx, cy - sz / 2, tx + sz, cy - sz / 2 + sz},
                            item.icon, item.tone == PsdSemanticTone::Error
                                ? qiewer::editorshell::kFeedbackError
                                : qiewer::editorshell::kNeutralIcon);
                        tx += sz + px(5);
                    }
                    int rightReserve = 0;
                    if (!item.rightText.empty()) {
                        rightReserve = px(64);
                        const HGDIOBJ oldF = smallFont ? SelectObject(dc, smallFont) : nullptr;
                        SetTextColor(dc, item.tone == PsdSemanticTone::Error
                            ? qiewer::editorshell::kFeedbackError : qiewer::editorshell::kTextSecondary);
                        RECT rrc{item.rect.right - padX - rightReserve, hdrTop, item.rect.right - padX, hdrBottom};
                        DrawTextW(dc, item.rightText.c_str(), -1, &rrc,
                                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                        if (oldF) SelectObject(dc, oldF);
                    }
                    if (!item.text.empty()) {
                        const HGDIOBJ oldF = boldFont ? SelectObject(dc, boldFont) : nullptr;
                        SetTextColor(dc, qiewer::editorshell::kTextPrimary);
                        RECT lrc{tx, hdrTop, item.rect.right - padX - rightReserve - px(4), hdrBottom};
                        DrawTextW(dc, item.text.c_str(), -1, &lrc,
                                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                        if (oldF) SelectObject(dc, oldF);
                    }
                    break;
                }
                case PsdInspectorItemKind::CardHeader: {
                    int tx = static_cast<int>(item.rect.left);
                    if (item.hasIcon) {
                        const int sz = std::max(10, px(14));
                        const int cy = (item.rect.top + item.rect.bottom) / 2;
                        qiewer::lucide::Draw(dc, RECT{tx, cy - sz / 2, tx + sz, cy - sz / 2 + sz},
                            item.icon, item.tone == PsdSemanticTone::Error
                                ? qiewer::editorshell::kFeedbackError
                                : qiewer::editorshell::kNeutralIcon);
                        tx += sz + px(6);
                    }
                    int badgeReserve = 0;
                    if (!item.rightText.empty()) {
                        badgeReserve = std::clamp(px(static_cast<int>(item.rightText.size()) * 12 + 12), px(40), px(80));
                        RECT badgeRc{item.rect.right - badgeReserve, item.rect.top + px(3),
                                     item.rect.right, item.rect.bottom - px(3)};
                        qiewer::editorshell::PaintSmoothRoundRect(dc, badgeRc, 4.0f * scale,
                            qiewer::editorshell::kSurfaceCard, true, qiewer::editorshell::kPanelColor,
                            false, qiewer::editorshell::kDividerColor, 1.0f);
                        const HGDIOBJ oldF = smallFont ? SelectObject(dc, smallFont) : nullptr;
                        SetTextColor(dc, item.tone == PsdSemanticTone::Error
                            ? qiewer::editorshell::kFeedbackError : qiewer::editorshell::kTextSecondary);
                        DrawTextW(dc, item.rightText.c_str(), -1, &badgeRc,
                                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                        if (oldF) SelectObject(dc, oldF);
                    }
                    const HGDIOBJ oldF = boldFont ? SelectObject(dc, boldFont) : nullptr;
                    SetTextColor(dc, qiewer::editorshell::kTextPrimary);
                    RECT titleRc{tx, item.rect.top, item.rect.right - badgeReserve - px(6), item.rect.bottom};
                    DrawTextW(dc, item.text.c_str(), -1, &titleRc,
                              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                    if (oldF) SelectObject(dc, oldF);
                    break;
                }
                case PsdInspectorItemKind::SubBanner: {
                    qiewer::editorshell::PaintSmoothRoundRect(dc, item.rect, 6.0f * scale,
                        qiewer::editorshell::kSurfaceCard, true, qiewer::editorshell::kBrandLightFill,
                        true, qiewer::editorshell::kBrandLightBorder, std::max(1.0f, scale));
                    int tx = item.rect.left + px(8);
                    if (item.hasIcon) {
                        const int sz = std::max(10, px(13));
                        const int cy = (item.rect.top + item.rect.bottom) / 2;
                        qiewer::lucide::Draw(dc, RECT{tx, cy - sz / 2, tx + sz, cy - sz / 2 + sz},
                            item.icon, qiewer::editorshell::kBrandLightText);
                        tx += sz + px(6);
                    }
                    const HGDIOBJ oldF = boldFont ? SelectObject(dc, boldFont) : nullptr;
                    SetTextColor(dc, qiewer::editorshell::kBrandLightText);
                    RECT rc{tx, item.rect.top, item.rect.right - px(8), item.rect.bottom};
                    DrawTextW(dc, item.text.c_str(), -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                    if (oldF) SelectObject(dc, oldF);
                    break;
                }
                case PsdInspectorItemKind::SummaryStrip: {
                    qiewer::editorshell::PaintSmoothRoundRect(dc, item.rect, 6.0f * scale,
                        qiewer::editorshell::kSurfaceCard, true, qiewer::editorshell::kPanelColor,
                        false, qiewer::editorshell::kDividerColor, 1.0f);
                    const HGDIOBJ oldF = smallFont ? SelectObject(dc, smallFont) : nullptr;
                    SetTextColor(dc, qiewer::editorshell::kTextSecondary);
                    RECT rc{item.rect.left + px(8), item.rect.top + px(3),
                            item.rect.right - px(8), item.rect.bottom - px(3)};
                    DrawTextW(dc, item.text.c_str(), -1, &rc, DT_LEFT | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
                    if (oldF) SelectObject(dc, oldF);
                    break;
                }
                case PsdInspectorItemKind::FieldCaption: {
                    const HGDIOBJ oldF = smallFont ? SelectObject(dc, smallFont) : nullptr;
                    const int rsv = item.rightText.empty() ? 0 : px(72);
                    SetTextColor(dc, qiewer::editorshell::kTextSecondary);
                    RECT lrc{item.rect.left, item.rect.top, item.rect.right - rsv, item.rect.bottom};
                    DrawTextW(dc, item.text.c_str(), -1, &lrc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    if (!item.rightText.empty()) {
                        SetTextColor(dc, item.rightText.find(L"超出") != std::wstring::npos
                            ? qiewer::editorshell::kFeedbackError : qiewer::editorshell::kTextSecondary);
                        RECT rrc{item.rect.right - rsv, item.rect.top, item.rect.right, item.rect.bottom};
                        DrawTextW(dc, item.rightText.c_str(), -1, &rrc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    }
                    if (oldF) SelectObject(dc, oldF);
                    break;
                }
                case PsdInspectorItemKind::SegmentTray:
                    qiewer::editorshell::PaintSmoothRoundRect(dc, item.rect, 6.0f * scale,
                        qiewer::editorshell::kSurfaceCard, true, qiewer::editorshell::kGroupBg,
                        false, qiewer::editorshell::kDividerColor, 1.0f);
                    break;
                case PsdInspectorItemKind::SemanticPill: {
                    const COLORREF toneCol = InspectorToneColorRef(item.tone);
                    const COLORREF bg = item.tone == PsdSemanticTone::Warning
                        ? qiewer::editorshell::kBrandLightFill : qiewer::editorshell::kPanelColor;
                    const COLORREF bd = item.tone == PsdSemanticTone::Warning
                        ? qiewer::editorshell::kBrandLightBorder
                        : (item.tone == PsdSemanticTone::Error ? qiewer::editorshell::kFeedbackError : qiewer::editorshell::kDividerColor);
                    qiewer::editorshell::PaintSmoothRoundRect(dc, item.rect, 6.0f * scale,
                        qiewer::editorshell::kSurfaceCard, true, bg, true, bd, std::max(1.0f, scale));
                    HBRUSH dotB = CreateSolidBrush(toneCol);
                    HPEN nullP = CreatePen(PS_NULL, 0, 0);
                    if (dotB && nullP) {
                        const int dotR = std::max(2, px(3));
                        const int cx = item.rect.left + px(10);
                        const int cy = (item.rect.top + item.rect.bottom) / 2;
                        const HGDIOBJ ob = SelectObject(dc, dotB);
                        const HGDIOBJ op = SelectObject(dc, nullP);
                        Ellipse(dc, cx - dotR, cy - dotR, cx + dotR + 1, cy + dotR + 1);
                        SelectObject(dc, op);
                        SelectObject(dc, ob);
                    }
                    if (nullP) DeleteObject(nullP);
                    if (dotB) DeleteObject(dotB);
                    const HGDIOBJ oldF = smallFont ? SelectObject(dc, smallFont) : nullptr;
                    SetTextColor(dc, item.tone == PsdSemanticTone::Neutral ? qiewer::editorshell::kTextSecondary : toneCol);
                    RECT rc{item.rect.left + px(18), item.rect.top + px(3),
                            item.rect.right - px(item.hasInlineAction ? 72 : 8), item.rect.bottom - px(3)};
                    DrawTextW(dc, item.text.c_str(), -1, &rc, DT_LEFT | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
                    if (item.hasInlineAction && !item.inlineActionText.empty()) {
                        RECT actRc{item.rect.right - px(64), item.rect.top + px(4),
                                   item.rect.right - px(6), std::min<LONG>(item.rect.bottom - px(4), item.rect.top + px(24))};
                        qiewer::editorshell::PaintSmoothRoundRect(dc, actRc, 4.0f * scale, bg,
                            true, qiewer::editorshell::kSurfaceCard, true, qiewer::editorshell::kBrandLightBorder, std::max(1.0f, scale));
                        SetTextColor(dc, qiewer::editorshell::kPrimarySubmit);
                        DrawTextW(dc, item.inlineActionText.c_str(), -1, &actRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    }
                    if (oldF) SelectObject(dc, oldF);
                    break;
                }
                case PsdInspectorItemKind::HintText: {
                    const HGDIOBJ oldF = smallFont ? SelectObject(dc, smallFont) : nullptr;
                    SetTextColor(dc, qiewer::editorshell::kTextSecondary);
                    RECT rc = item.rect;
                    DrawTextW(dc, item.text.c_str(), -1, &rc, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
                    if (oldF) SelectObject(dc, oldF);
                    break;
                }
                case PsdInspectorItemKind::ScaleTicks: {
                    const HGDIOBJ oldF = smallFont ? SelectObject(dc, smallFont) : nullptr;
                    SetTextColor(dc, qiewer::editorshell::kTextDisabled);
                    RECT rc = item.rect;
                    DrawTextW(dc, item.text.c_str(), -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    DrawTextW(dc, L"100%", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    DrawTextW(dc, item.rightText.c_str(), -1, &rc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    if (oldF) SelectObject(dc, oldF);
                    break;
                }
                case PsdInspectorItemKind::ParamLabel: {
                    const HGDIOBJ oldF = g_uiFont ? SelectObject(dc, g_uiFont) : nullptr;
                    SetTextColor(dc, qiewer::editorshell::kTextPrimary);
                    RECT rc = item.rect;
                    DrawTextW(dc, item.text.c_str(), -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                    if (oldF) SelectObject(dc, oldF);
                    break;
                }
                case PsdInspectorItemKind::OverviewRow: {
                    const int splitX = item.rect.left + static_cast<int>((item.rect.right - item.rect.left) * 0.48);
                    const HGDIOBJ oldF = smallFont ? SelectObject(dc, smallFont) : nullptr;
                    SetTextColor(dc, qiewer::editorshell::kTextSecondary);
                    RECT lrc{item.rect.left, item.rect.top, splitX, item.rect.bottom};
                    DrawTextW(dc, item.text.c_str(), -1, &lrc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                    SetTextColor(dc, qiewer::editorshell::kTextPrimary);
                    RECT rrc{splitX, item.rect.top, item.rect.right, item.rect.bottom};
                    DrawTextW(dc, item.rightText.c_str(), -1, &rrc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                    if (oldF) SelectObject(dc, oldF);
                    break;
                }
            }
        }
        if (savedClip > 0) RestoreDC(dc, savedClip);
    }

    // 3. Fixed preview sync status row.
    if (PsdPanelRectVisible(g_inspectorStatusRect)) {
        std::wstring statusText;
        PsdSemanticTone statusTone = PsdSemanticTone::Neutral;
        bool clickable = false;
        ResolveInspectorSyncStatus(statusText, statusTone, clickable);
        if (clickable) g_propertyCardStatusClickRect = g_inspectorStatusRect;
        const COLORREF dotCol = InspectorToneColorRef(statusTone);
        const int dotR = std::max(3, static_cast<int>(std::lround(3.5f * scale)));
        const int dotCx = g_inspectorStatusRect.left + px(12) + dotR;
        const int dotCy = (g_inspectorStatusRect.top + g_inspectorStatusRect.bottom) / 2;
        HBRUSH dotB = CreateSolidBrush(dotCol);
        HPEN nullP = CreatePen(PS_NULL, 0, 0);
        if (dotB && nullP) {
            const HGDIOBJ ob = SelectObject(dc, dotB);
            const HGDIOBJ op = SelectObject(dc, nullP);
            Ellipse(dc, dotCx - dotR, dotCy - dotR, dotCx + dotR + 1, dotCy + dotR + 1);
            SelectObject(dc, op);
            SelectObject(dc, ob);
        }
        if (nullP) DeleteObject(nullP);
        if (dotB) DeleteObject(dotB);
        const HGDIOBJ oldF = smallFont ? SelectObject(dc, smallFont) : nullptr;
        SetTextColor(dc, statusTone == PsdSemanticTone::Error
            ? qiewer::editorshell::kFeedbackError : qiewer::editorshell::kTextSecondary);
        RECT tr{dotCx + dotR + px(7), g_inspectorStatusRect.top,
                g_inspectorStatusRect.right - px(12), g_inspectorStatusRect.bottom};
        DrawTextW(dc, statusText.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (oldF) SelectObject(dc, oldF);
    }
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
    if (g_leftRailDividerY > 0 && PsdPanelRectVisible(g_leftPanelRect)) {
        ComPtr<ID2D1SolidColorBrush> railDivider;
        if (SUCCEEDED(g_previewD2dTarget->CreateSolidColorBrush(
                D2D1::ColorF(224.0f / 255.0f, 224.0f / 255.0f, 226.0f / 255.0f, 1.0f),
                &railDivider))) {
            const float railCenterX = (static_cast<float>(g_leftPanelRect.left) +
                static_cast<float>(g_leftPanelRect.right)) * 0.5f;
            const float halfW = static_cast<float>(std::max(1, PsdUiPx(hwnd, 24))) * 0.5f;
            const float y = static_cast<float>(g_leftRailDividerY) + 0.5f;
            g_previewD2dTarget->DrawLine(
                D2D1::Point2F(railCenterX - halfW, y),
                D2D1::Point2F(railCenterX + halfW, y),
                railDivider.Get(), 1.0f);
        }
    }
    DrawPsdInspectorChromeD2D(hwnd);
    if (PsdPanelRectVisible(g_inspectorHeaderRect)) {
        const float scale = static_cast<float>(PsdWorkspaceDpi(hwnd)) / 96.0f;
        const auto toF = [](const RECT& r) {
            return D2D1::RectF(static_cast<float>(r.left), static_cast<float>(r.top),
                               static_cast<float>(r.right), static_cast<float>(r.bottom));
        };
        const D2D1_RECT_F hdr = toF(g_inspectorHeaderRect);
        ComPtr<ID2D1SolidColorBrush> hdrBrush;
        if (SUCCEEDED(g_previewD2dTarget->CreateSolidColorBrush(
                InspectorD2DColor(fasticc::UiPalette::kSurfaceCard), &hdrBrush)) && hdrBrush) {
            g_previewD2dTarget->FillRectangle(hdr, hdrBrush.Get());
            hdrBrush->SetColor(InspectorD2DColor(fasticc::UiPalette::kDivider));
            g_previewD2dTarget->DrawLine(
                D2D1::Point2F(hdr.left, hdr.bottom - 0.5f),
                D2D1::Point2F(hdr.right, hdr.bottom - 0.5f),
                hdrBrush.Get(), std::max(1.0f, scale));
            hdrBrush->SetColor(InspectorD2DColor(fasticc::UiPalette::kBrandAccent));
            g_previewD2dTarget->FillRoundedRectangle(
                D2D1::RoundedRect(
                    D2D1::RectF(hdr.left + 14.0f * scale, hdr.top + 13.0f * scale,
                                hdr.left + 18.0f * scale, hdr.top + 27.0f * scale),
                    2.0f * scale, 2.0f * scale),
                hdrBrush.Get());
            ComPtr<IDWriteFactory> hdrDw;
            ComPtr<IDWriteTextFormat> hdrFmt;
            if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                    reinterpret_cast<IUnknown**>(hdrDw.GetAddressOf()))) &&
                SUCCEEDED(hdrDw->CreateTextFormat(fasticc::UiTypography::family, nullptr,
                    DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                    static_cast<float>(fasticc::UiTypography::section) * scale, L"zh-cn", &hdrFmt)) && hdrFmt) {
                hdrFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                hdrFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                hdrBrush->SetColor(InspectorD2DColor(fasticc::UiPalette::kTextPrimary));
                const wchar_t* hdrTitle = g_workspaceTool == PsdWorkspaceTool::Batch ? L"批量修改" : L"选择 / 移动";
                g_previewD2dTarget->DrawTextW(hdrTitle, static_cast<UINT32>(wcslen(hdrTitle)), hdrFmt.Get(),
                    D2D1::RectF(hdr.left + 25.0f * scale, hdr.top, hdr.right - 74.0f * scale, hdr.bottom),
                    hdrBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }
    }
    if (g_workspaceTool == PsdWorkspaceTool::Batch && PsdPanelRectVisible(g_batchSession.layout.panel)) {
        const float scale = static_cast<float>(PsdWorkspaceDpi(hwnd)) / 96.0f;
        const auto toF = [](const RECT& r) {
            return D2D1::RectF(static_cast<float>(r.left), static_cast<float>(r.top),
                               static_cast<float>(r.right), static_cast<float>(r.bottom));
        };
        ComPtr<ID2D1SolidColorBrush> textBrush;
        ComPtr<IDWriteFactory> dwFactory;
        if (SUCCEEDED(g_previewD2dTarget->CreateSolidColorBrush(
                InspectorD2DColor(fasticc::UiPalette::kTextPrimary), &textBrush)) &&
            SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(dwFactory.GetAddressOf())))) {
            ComPtr<IDWriteTextFormat> fmtBold, fmtSmall, fmtSmallRight;
            dwFactory->CreateTextFormat(fasticc::UiTypography::family, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.0f * scale, L"zh-cn", &fmtBold);
            dwFactory->CreateTextFormat(fasticc::UiTypography::family, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.0f * scale, L"zh-cn", &fmtSmall);
            dwFactory->CreateTextFormat(fasticc::UiTypography::family, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.0f * scale, L"zh-cn", &fmtSmallRight);
            if (fmtBold) fmtBold->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            if (fmtSmall) { fmtSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER); fmtSmall->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP); }
            if (fmtSmallRight) { fmtSmallRight->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER); fmtSmallRight->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING); fmtSmallRight->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP); }

            const auto& L = g_batchSession.layout;
            if (PsdPanelRectVisible(L.header) && fmtSmall) {
                const size_t pendingCnt = BatchEnabledCount();
                const std::wstring badge = pendingCnt > 0 ? (L"待应用 " + std::to_wstring(pendingCnt) + L" 项") : L"队列操作";
                const RECT badgeRc{L.header.left, L.header.top,
                                   L.header.right - static_cast<LONG>(std::lround(104 * scale)), L.header.bottom};
                textBrush->SetColor(InspectorD2DColor(
                    pendingCnt > 0 ? fasticc::UiPalette::kBrandLightText : fasticc::UiPalette::kNeutralSecondary));
                g_previewD2dTarget->DrawTextW(badge.c_str(), static_cast<UINT32>(badge.size()), fmtSmall.Get(), toF(badgeRc), textBrush.Get());
            }
            if (PsdPanelRectVisible(L.typeRow)) {
                const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(toF(L.typeRow), 6.0f * scale, 6.0f * scale);
                textBrush->SetColor(InspectorD2DColor(fasticc::UiPalette::kGroupBg));
                g_previewD2dTarget->FillRoundedRectangle(rr, textBrush.Get());
            }
            if (L.showCompare && PsdPanelRectVisible(L.compareRow)) {
                const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(toF(L.compareRow), 6.0f * scale, 6.0f * scale);
                textBrush->SetColor(InspectorD2DColor(fasticc::UiPalette::kGroupBg));
                g_previewD2dTarget->FillRoundedRectangle(rr, textBrush.Get());
            }
            if (L.showHint && PsdPanelRectVisible(L.hint) && fmtSmall && !g_batchSession.statusHint.empty()) {
                textBrush->SetColor(InspectorD2DColor(
                    g_batchSession.trialBusy || g_batchSession.importBusy
                        ? fasticc::UiPalette::kBrandLightText
                        : fasticc::UiPalette::kNeutralSecondary));
                g_previewD2dTarget->DrawTextW(g_batchSession.statusHint.c_str(),
                    static_cast<UINT32>(g_batchSession.statusHint.size()), fmtSmall.Get(),
                    toF(L.hint), textBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            if (PsdPanelRectVisible(L.propCard)) {
                const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(toF(L.propCard), 8.0f * scale, 8.0f * scale);
                textBrush->SetColor(InspectorD2DColor(fasticc::UiPalette::kSurfaceCard));
                g_previewD2dTarget->FillRoundedRectangle(rr, textBrush.Get());
                textBrush->SetColor(InspectorD2DColor(fasticc::UiPalette::kDivider));
                g_previewD2dTarget->DrawRoundedRectangle(rr, textBrush.Get(), std::max(1.0f, scale));
            }
            if (PsdPanelRectVisible(L.footerSummary) && fmtSmall) {
                std::wstring summary;
                size_t errCnt = 0, warnCnt = 0;
                BatchIssueCounts(errCnt, warnCnt);
                const size_t enabledCnt = BatchEnabledCount();
                if (BatchHasDraft()) {
                    summary = std::to_wstring(enabledCnt) + L" 项待应用";
                    if (errCnt > 0) summary += L" · " + std::to_wstring(errCnt) + L" 项错误";
                    if (warnCnt > 0) summary += L" · " + std::to_wstring(warnCnt) + L" 项需留意";
                    textBrush->SetColor(InspectorD2DColor(
                        errCnt > 0 ? fasticc::UiPalette::kFeedbackError
                        : (warnCnt > 0 ? fasticc::UiPalette::kBrandLightText : fasticc::UiPalette::kNeutralSecondary)));
                }
                if (!summary.empty()) {
                    g_previewD2dTarget->DrawTextW(summary.c_str(), static_cast<UINT32>(summary.size()),
                        fmtSmall.Get(), toF(L.footerSummary), textBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
            if (g_batchModeToastActive &&
                g_canvasRect.right - g_canvasRect.left > static_cast<LONG>(std::lround(220 * scale)) &&
                g_canvasRect.bottom - g_canvasRect.top > static_cast<LONG>(std::lround(80 * scale))) {
                const ULONGLONG now = GetTickCount64();
                const ULONGLONG elapsed = now >= g_batchModeToastStartedAt ? (now - g_batchModeToastStartedAt) : 0ull;
                const ULONGLONG totalMs = static_cast<ULONGLONG>(BATCH_MODE_TOAST_HOLD_MS) + BATCH_MODE_TOAST_FADE_MS;
                float toastOpacity = 1.0f;
                if (elapsed >= totalMs) {
                    toastOpacity = 0.0f;
                } else if (elapsed > BATCH_MODE_TOAST_HOLD_MS) {
                    const float fadeT = static_cast<float>(elapsed - BATCH_MODE_TOAST_HOLD_MS) /
                        static_cast<float>(BATCH_MODE_TOAST_FADE_MS);
                    toastOpacity = std::clamp(1.0f - fadeT, 0.0f, 1.0f);
                }
                if (toastOpacity > 0.004f) {
                    using Style = fasticc::UiToastStyle;
                    const std::wstring pillText = BatchHasDraft()
                        ? L"批量替换模式 · 草稿试排中"
                        : L"批量替换模式 · 选中行按 Ctrl+V 直接粘贴替换";
                    ComPtr<IDWriteTextFormat> fmtPill;
                    dwFactory->CreateTextFormat(Style::fontFamily, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, Style::fontSize * scale, L"zh-cn", &fmtPill);
                    const float maxPillW = std::max(80.0f * scale,
                        static_cast<float>(g_canvasRect.right - g_canvasRect.left) - 32.0f * scale);
                    float pillW = std::min(maxPillW, (BatchHasDraft() ? 204.0f : 300.0f) * scale);
                    ComPtr<IDWriteTextLayout> pillLayout;
                    if (fmtPill && SUCCEEDED(dwFactory->CreateTextLayout(
                            pillText.c_str(), static_cast<UINT32>(pillText.size()),
                            fmtPill.Get(), maxPillW - 28.0f * scale, 48.0f * scale, &pillLayout)) && pillLayout) {
                        pillLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                        DWRITE_TEXT_METRICS tm{};
                        if (SUCCEEDED(pillLayout->GetMetrics(&tm))) {
                            pillW = std::clamp(std::ceil(tm.widthIncludingTrailingWhitespace + 28.0f * scale),
                                std::min(maxPillW, Style::minimumWidth * scale), maxPillW);
                        }
                    }
                    const float pillH = std::max(30.0f, Style::minimumHeight) * scale;
                    const float pillX = (static_cast<float>(g_canvasRect.left) + static_cast<float>(g_canvasRect.right) - pillW) * 0.5f;
                    const float pillY = static_cast<float>(g_canvasRect.top) + 14.0f * scale;
                    const D2D1_ROUNDED_RECT pillRr = D2D1::RoundedRect(
                        D2D1::RectF(pillX, pillY, pillX + pillW, pillY + pillH),
                        Style::radius * scale, Style::radius * scale);
                    textBrush->SetColor(D2D1::ColorF(
                        Style::backgroundGray, Style::backgroundGray, Style::backgroundGray,
                        0.86f * toastOpacity));
                    g_previewD2dTarget->FillRoundedRectangle(pillRr, textBrush.Get());
                    const auto bCol = Style::borderColor;
                    textBrush->SetColor(D2D1::ColorF(
                        bCol.Rf(), bCol.Gf(), bCol.Bf(), 0.85f * toastOpacity));
                    g_previewD2dTarget->DrawRoundedRectangle(pillRr, textBrush.Get(),
                        std::max(1.0f, Style::borderWidth * scale));
                    if (fmtPill) {
                        fmtPill->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                        fmtPill->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        fmtPill->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                        const auto tCol = Style::textColor;
                        textBrush->SetColor(D2D1::ColorF(
                            tCol.Rf(), tCol.Gf(), tCol.Bf(), Style::textAlpha * toastOpacity));
                        g_previewD2dTarget->DrawTextW(pillText.c_str(), static_cast<UINT32>(pillText.size()),
                            fmtPill.Get(), pillRr.rect, textBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }
                }
            }
        }
    }
    DrawPsdHistoryD2D(hwnd);
}

void DrawPsdWorkspaceChromeGdi(HWND hwnd, HDC dc) {
    if (!dc) return;
    RECT client{};
    GetClientRect(hwnd, &client);
    qiewer::editorshell::DrawDockedFrame(dc, client, g_canvasRect);
    DrawPsdInspectorChromeGdi(hwnd, dc);
    if (PsdPanelRectVisible(g_inspectorHeaderRect)) {
        const float hdrScale = static_cast<float>(PsdWorkspaceDpi(hwnd)) / 96.0f;
        const wchar_t* hdrTitle = g_workspaceTool == PsdWorkspaceTool::Batch ? L"批量修改" : L"选择 / 移动";
        qiewer::editorshell::DrawInspectorHeader(dc, g_inspectorHeaderRect, g_uiBoldFont ? g_uiBoldFont : g_uiFont, hdrTitle, hdrScale);
    }
    if (g_workspaceTool == PsdWorkspaceTool::Batch && PsdPanelRectVisible(g_batchSession.layout.panel)) {
        const float scale = static_cast<float>(PsdWorkspaceDpi(hwnd)) / 96.0f;
        const auto& L = g_batchSession.layout;
        SetBkMode(dc, TRANSPARENT);
        HFONT smallFont = g_uiSmallFont ? g_uiSmallFont : g_uiFont;
        if (PsdPanelRectVisible(L.header)) {
            const size_t pendingCnt = BatchEnabledCount();
            const std::wstring badge = pendingCnt > 0 ? (L"待应用 " + std::to_wstring(pendingCnt) + L" 项") : L"队列操作";
            HGDIOBJ oldF = smallFont ? SelectObject(dc, smallFont) : nullptr;
            SetTextColor(dc, pendingCnt > 0 ? qiewer::editorshell::kBrandLightText : qiewer::editorshell::kTextSecondary);
            RECT br{L.header.left, L.header.top, L.header.right - static_cast<LONG>(std::lround(104 * scale)), L.header.bottom};
            DrawTextW(dc, badge.c_str(), -1, &br, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            if (oldF) SelectObject(dc, oldF);
        }
        if (PsdPanelRectVisible(L.typeRow)) {
            qiewer::editorshell::PaintSmoothRoundRect(dc, L.typeRow, 6.0f * scale,
                qiewer::editorshell::kPanelColor, true, qiewer::editorshell::kGroupBg,
                false, qiewer::editorshell::kDividerColor, 1.0f);
        }
        if (L.showCompare && PsdPanelRectVisible(L.compareRow)) {
            qiewer::editorshell::PaintSmoothRoundRect(dc, L.compareRow, 6.0f * scale,
                qiewer::editorshell::kPanelColor, true, qiewer::editorshell::kGroupBg,
                false, qiewer::editorshell::kDividerColor, 1.0f);
        }
        if (L.showHint && PsdPanelRectVisible(L.hint) && !g_batchSession.statusHint.empty()) {
            HGDIOBJ oldF = smallFont ? SelectObject(dc, smallFont) : nullptr;
            SetTextColor(dc, qiewer::editorshell::kTextSecondary);
            RECT hr = L.hint;
            DrawTextW(dc, g_batchSession.statusHint.c_str(), -1, &hr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            if (oldF) SelectObject(dc, oldF);
        }
        if (PsdPanelRectVisible(L.propCard)) {
            qiewer::editorshell::PaintSmoothRoundRect(dc, L.propCard, 8.0f * scale,
                qiewer::editorshell::kPanelColor, true, qiewer::editorshell::kSurfaceCard,
                true, qiewer::editorshell::kDividerColor, std::max(1.0f, scale));
        }
        if (PsdPanelRectVisible(L.footerSummary)) {
            std::wstring summary;
            size_t errCnt = 0, warnCnt = 0;
            BatchIssueCounts(errCnt, warnCnt);
            if (BatchHasDraft()) {
                summary = std::to_wstring(BatchEnabledCount()) + L" 项待应用";
                if (errCnt > 0) summary += L" · " + std::to_wstring(errCnt) + L" 项错误";
                if (warnCnt > 0) summary += L" · " + std::to_wstring(warnCnt) + L" 项需留意";
            }
            if (!summary.empty()) {
                HGDIOBJ oldF = smallFont ? SelectObject(dc, smallFont) : nullptr;
                SetTextColor(dc, errCnt > 0 ? qiewer::editorshell::kFeedbackError : qiewer::editorshell::kTextSecondary);
                RECT sr = L.footerSummary;
                DrawTextW(dc, summary.c_str(), -1, &sr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                if (oldF) SelectObject(dc, oldF);
            }
        }
    }
    if (PsdPanelRectVisible(g_inspectorSplit.header) || PsdPanelRectVisible(g_inspectorSplit.divider)) {
        qiewer::editorshell::DrawHistoryPane(dc,g_inspectorSplit,g_uiFont,g_historyCollapsed,
            static_cast<int>(g_undoHistory.size()+g_redoHistory.size()+1),static_cast<int>(g_undoHistory.size()),
            g_historyScroll,static_cast<float>(PsdWorkspaceDpi(hwnd))/96.0f,
            PsdHistoryLabel);
    }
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
    if (g_leftRailDividerY > 0 && PsdPanelRectVisible(g_leftPanelRect)) {
        const int railCenterX = (g_leftPanelRect.left + g_leftPanelRect.right) / 2;
        const int halfW = std::max(1, PsdUiPx(hwnd, 24)) / 2;
        HPEN divPen = CreatePen(PS_SOLID, 1, RGB(224, 224, 226));
        if (divPen) {
            const HGDIOBJ prevPen = SelectObject(dc, divPen);
            MoveToEx(dc, railCenterX - halfW, g_leftRailDividerY, nullptr);
            LineTo(dc, railCenterX + halfW, g_leftRailDividerY);
            SelectObject(dc, prevPen);
            DeleteObject(divPen);
        }
    }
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

struct PsdSelectionOverlay {
    bool valid = false;
    bool isImage = false;
    bool isGroup = false;
    bool isText = false;
    bool contentAdjustSubmode = false;
    bool showHandles = false;
    bool hasSecondaryOutline = false;
    D2D1_RECT_F outline{};
    D2D1_RECT_F secondaryOutline{};
    std::wstring label;
    std::wstring overflowBadge;
};

constexpr fasticc::UiRgb kSelectionFrameRgb{0xE0, 0x91, 0x32};

PsdSelectionOverlay BuildPsdSelectionOverlay(HWND hwnd, const RECT& dr) {
    (void)hwnd;
    PsdSelectionOverlay out{};
    if (!g_doc || g_doc->documentWidth() == 0 || g_doc->documentHeight() == 0 ||
        dr.right <= dr.left || dr.bottom <= dr.top) {
        return out;
    }
    if (g_workspaceTool == PsdWorkspaceTool::Batch) {
        if (!g_batchSession.activeKey) return out;
        UnifiedLayerKind kind{};
        size_t idx = 0;
        if (!DecodeBatchKey(*g_batchSession.activeKey, kind, idx)) return out;
        const ITextDocument& evalDoc = (g_batchSession.trialDoc && !g_batchSession.compareBefore) ? *g_batchSession.trialDoc : *g_doc;
        const auto geom = ComputeLayerCanvasGeometry(evalDoc, kind, idx);
        const auto box = (kind == UnifiedLayerKind::Text && geom.layoutBox)
            ? geom.layoutBox : (geom.inkBounds ? geom.inkBounds : geom.layoutBox);
        if (!box) return out;
        const double sx = static_cast<double>(dr.right - dr.left) / std::max<uint32_t>(1u, evalDoc.documentWidth());
        const double sy = static_cast<double>(dr.bottom - dr.top) / std::max<uint32_t>(1u, evalDoc.documentHeight());
        out.valid = true;
        out.isText = (kind == UnifiedLayerKind::Text);
        out.isImage = (kind == UnifiedLayerKind::Image);
        out.outline = D2D1::RectF(
            static_cast<float>(dr.left + box->left * sx),
            static_cast<float>(dr.top + box->top * sy),
            static_cast<float>(dr.left + box->right * sx),
            static_cast<float>(dr.top + box->bottom * sy));
        if (kind == UnifiedLayerKind::Text && geom.layoutBox && geom.inkBounds &&
            (std::abs(geom.layoutBox->left - geom.inkBounds->left) > 1 ||
             std::abs(geom.layoutBox->top - geom.inkBounds->top) > 1 ||
             std::abs(geom.layoutBox->right - geom.inkBounds->right) > 1 ||
             std::abs(geom.layoutBox->bottom - geom.inkBounds->bottom) > 1)) {
            out.hasSecondaryOutline = true;
            out.secondaryOutline = D2D1::RectF(
                static_cast<float>(dr.left + geom.inkBounds->left * sx),
                static_cast<float>(dr.top + geom.inkBounds->top * sy),
                static_cast<float>(dr.left + geom.inkBounds->right * sx),
                static_cast<float>(dr.top + geom.inkBounds->bottom * sy));
        }
        if (!geom.isFullBleedBackground && geom.outsideCanvas()) {
            if (geom.outRight > 0) out.overflowBadge += L"右+" + std::to_wstring(geom.outRight) + L"px ";
            if (geom.outLeft > 0) out.overflowBadge += L"左+" + std::to_wstring(geom.outLeft) + L"px ";
            if (geom.outBottom > 0) out.overflowBadge += L"下+" + std::to_wstring(geom.outBottom) + L"px ";
            if (geom.outTop > 0) out.overflowBadge += L"上+" + std::to_wstring(geom.outTop) + L"px";
            while (!out.overflowBadge.empty() && out.overflowBadge.back() == L' ') out.overflowBadge.pop_back();
        }
        out.label = BatchRowPrimaryText(kind, idx);
        out.showHandles = false;
        out.contentAdjustSubmode = (kind == UnifiedLayerKind::Image && BatchHasDraft() && !g_batchSession.compareBefore);
        return out;
    }
    if (g_selectedImageLayer >= 0 &&
        static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
        const size_t idx = static_cast<size_t>(g_selectedImageLayer);
        const auto& ii = g_doc->imageInfo(idx);
        const auto outline = ImageLayerOutlineRect(ii, dr);
        if (outline.right <= outline.left || outline.bottom <= outline.top) return out;
        out.valid = true;
        out.isImage = true;
        out.outline = outline;
        out.contentAdjustSubmode = PsdImageContentAdjustActive();
        out.label = out.contentAdjustSubmode
            ? L"容器内调整"
            : (ii.editedName.empty() ? L"(未命名图层)" : ii.editedName);
        out.showHandles = !out.contentAdjustSubmode && PsdCanMutate() &&
            g_workspaceTool == PsdWorkspaceTool::SelectMove && !g_textEditPending &&
            !ii.curvesAdjustment && !ii.emptyLayer &&
            ii.currentContainer.width > 0.0 && ii.currentContainer.height > 0.0 &&
            g_doc->imageContainerTransformCapability(idx).supported;
        return out;
    }
    if (g_editorMode == 2) {
        if (const auto sel = CurrentUnifiedSelectionRef(); sel && sel->group) {
            if (const auto gb = ComputeGroupBounds(*g_doc, *sel);
                gb && gb->width > 0.0 && gb->height > 0.0) {
                const auto outline = GroupOutlineRect(*gb, dr);
                if (outline.right > outline.left && outline.bottom > outline.top) {
                    out.valid = true;
                    out.isGroup = true;
                    out.outline = outline;
                    out.label = UnifiedLayerPrimaryName(*sel);
                    out.showHandles = PsdCanMutate() &&
                        g_workspaceTool == PsdWorkspaceTool::SelectMove &&
                        !g_textEditPending && GroupScaleCapability(*sel, nullptr);
                    return out;
                }
            }
        }
    }
    if (g_selectedLayer >= 0 &&
        static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        const size_t idx = static_cast<size_t>(g_selectedLayer);
        const auto& layer = g_doc->info(idx);
        const auto geom = ComputeLayerCanvasGeometry(*g_doc, UnifiedLayerKind::Text, idx);
        const auto box = (CanEditParagraphTextBox(layer) && geom.layoutBox) ? geom.layoutBox : (geom.inkBounds ? geom.inkBounds : geom.layoutBox);
        if (box) {
            const double sx = static_cast<double>(dr.right - dr.left) /
                std::max<uint32_t>(1u, g_doc->documentWidth());
            const double sy = static_cast<double>(dr.bottom - dr.top) /
                std::max<uint32_t>(1u, g_doc->documentHeight());
            const D2D1_RECT_F outline = D2D1::RectF(
                static_cast<float>(dr.left + box->left * sx),
                static_cast<float>(dr.top + box->top * sy),
                static_cast<float>(dr.left + box->right * sx),
                static_cast<float>(dr.top + box->bottom * sy));
            if (outline.right > outline.left && outline.bottom > outline.top) {
                out.valid = true;
                out.isText = true;
                out.outline = outline;
                if (CanEditParagraphTextBox(layer) && geom.layoutBox && geom.inkBounds &&
                    (std::abs(geom.layoutBox->left - geom.inkBounds->left) > 1 ||
                     std::abs(geom.layoutBox->top - geom.inkBounds->top) > 1 ||
                     std::abs(geom.layoutBox->right - geom.inkBounds->right) > 1 ||
                     std::abs(geom.layoutBox->bottom - geom.inkBounds->bottom) > 1)) {
                    out.hasSecondaryOutline = true;
                    out.secondaryOutline = D2D1::RectF(
                        static_cast<float>(dr.left + geom.inkBounds->left * sx),
                        static_cast<float>(dr.top + geom.inkBounds->top * sy),
                        static_cast<float>(dr.left + geom.inkBounds->right * sx),
                        static_cast<float>(dr.top + geom.inkBounds->bottom * sy));
                }
                if (!geom.isFullBleedBackground && geom.outsideCanvas()) {
                    if (geom.outRight > 0) out.overflowBadge += L"右+" + std::to_wstring(geom.outRight) + L"px ";
                    if (geom.outLeft > 0) out.overflowBadge += L"左+" + std::to_wstring(geom.outLeft) + L"px ";
                    if (geom.outBottom > 0) out.overflowBadge += L"下+" + std::to_wstring(geom.outBottom) + L"px ";
                    if (geom.outTop > 0) out.overflowBadge += L"上+" + std::to_wstring(geom.outTop) + L"px";
                    while (!out.overflowBadge.empty() && out.overflowBadge.back() == L' ') out.overflowBadge.pop_back();
                }
                if (HasTextGeometryTransform(layer) && layer.originalBounds) {
                    const auto& ob = *layer.originalBounds;
                    const double origW = std::max(1.0, static_cast<double>(ob[3] - ob[1]));
                    const double origH = std::max(1.0, static_cast<double>(ob[2] - ob[0]));
                    const double cx = (static_cast<double>(ob[1] + ob[3]) * 0.5) + layer.translationX;
                    const double cy = (static_cast<double>(ob[0] + ob[2]) * 0.5) + layer.translationY;
                    const double hw = origW * layer.scaleX * 0.5;
                    const double hh = origH * layer.scaleY * 0.5;
                    out.outline = D2D1::RectF(
                        static_cast<float>(dr.left + (cx - hw) * sx),
                        static_cast<float>(dr.top + (cy - hh) * sy),
                        static_cast<float>(dr.left + (cx + hw) * sx),
                        static_cast<float>(dr.top + (cy + hh) * sy));
                }
                out.label = L"T  " + (layer.editedName.empty() ? L"(未命名文字层)" : layer.editedName);
                out.showHandles = (CanEditParagraphTextBox(layer) && TextVisualEditCapability(*g_doc, idx).supported) ||
                    PsdTextGeometryScaleEnabled(*g_doc, idx);
                return out;
            }
        }
    }
    return out;
}

D2D1_POINT_2F PsdResizeHandlePoint(const D2D1_RECT_F& r, PsdResizeHandle h) noexcept {
    const float mx = (r.left + r.right) * 0.5f;
    const float my = (r.top + r.bottom) * 0.5f;
    switch (h) {
        case PsdResizeHandle::TopLeft:     return D2D1::Point2F(r.left, r.top);
        case PsdResizeHandle::Top:         return D2D1::Point2F(mx, r.top);
        case PsdResizeHandle::TopRight:    return D2D1::Point2F(r.right, r.top);
        case PsdResizeHandle::Right:       return D2D1::Point2F(r.right, my);
        case PsdResizeHandle::BottomRight: return D2D1::Point2F(r.right, r.bottom);
        case PsdResizeHandle::Bottom:      return D2D1::Point2F(mx, r.bottom);
        case PsdResizeHandle::BottomLeft:  return D2D1::Point2F(r.left, r.bottom);
        case PsdResizeHandle::Left:        return D2D1::Point2F(r.left, my);
        case PsdResizeHandle::None:
        default:                           return D2D1::Point2F(mx, my);
    }
}

bool PsdResizeHandleVisible(const D2D1_RECT_F& r, PsdResizeHandle h, float scale) noexcept {
    const float w = r.right - r.left;
    const float ht = r.bottom - r.top;
    switch (h) {
        case PsdResizeHandle::TopLeft:
        case PsdResizeHandle::TopRight:
        case PsdResizeHandle::BottomRight:
        case PsdResizeHandle::BottomLeft:
            return w >= 12.0f * scale && ht >= 12.0f * scale;
        case PsdResizeHandle::Top:
        case PsdResizeHandle::Bottom:
            return w >= 24.0f * scale;
        case PsdResizeHandle::Left:
        case PsdResizeHandle::Right:
            return ht >= 24.0f * scale;
        case PsdResizeHandle::None:
        default:
            return false;
    }
}

PsdResizeHandle HitTestPsdResizeHandle(HWND hwnd, const PsdSelectionOverlay& overlay, POINT pt) noexcept {
    if (!overlay.valid || !overlay.showHandles) return PsdResizeHandle::None;
    const float scale = static_cast<float>(PsdWorkspaceDpi(hwnd)) / 96.0f;
    const float hitR = 6.0f * scale;
    constexpr PsdResizeHandle kOrder[] = {
        PsdResizeHandle::TopLeft, PsdResizeHandle::TopRight,
        PsdResizeHandle::BottomRight, PsdResizeHandle::BottomLeft,
        PsdResizeHandle::Top, PsdResizeHandle::Right,
        PsdResizeHandle::Bottom, PsdResizeHandle::Left,
    };
    const float px = static_cast<float>(pt.x);
    const float py = static_cast<float>(pt.y);
    for (const PsdResizeHandle h : kOrder) {
        if (!PsdResizeHandleVisible(overlay.outline, h, scale)) continue;
        const D2D1_POINT_2F hp = PsdResizeHandlePoint(overlay.outline, h);
        if (std::fabs(px - hp.x) <= hitR && std::fabs(py - hp.y) <= hitR) {
            return h;
        }
    }
    return PsdResizeHandle::None;
}

LPCWSTR PsdResizeHandleCursor(PsdResizeHandle h) noexcept {
    switch (h) {
        case PsdResizeHandle::TopLeft:
        case PsdResizeHandle::BottomRight:
            return IDC_SIZENWSE;
        case PsdResizeHandle::TopRight:
        case PsdResizeHandle::BottomLeft:
            return IDC_SIZENESW;
        case PsdResizeHandle::Top:
        case PsdResizeHandle::Bottom:
            return IDC_SIZENS;
        case PsdResizeHandle::Left:
        case PsdResizeHandle::Right:
            return IDC_SIZEWE;
        case PsdResizeHandle::None:
        default:
            return IDC_ARROW;
    }
}

LayerContainerState ComputeResizedContainer(
    const LayerContainerState& base,
    PsdResizeHandle handle,
    double totalDx,
    double totalDy,
    bool proportional) noexcept {
    LayerContainerState out = base;
    constexpr double kMinDim = 1.0;
    constexpr double kMaxDim = 100000.0;
    const double baseRight = base.x + base.width;
    const double baseBottom = base.y + base.height;

    const bool affectsLeft = handle == PsdResizeHandle::Left ||
        handle == PsdResizeHandle::TopLeft || handle == PsdResizeHandle::BottomLeft;
    const bool affectsRight = handle == PsdResizeHandle::Right ||
        handle == PsdResizeHandle::TopRight || handle == PsdResizeHandle::BottomRight;
    const bool affectsTop = handle == PsdResizeHandle::Top ||
        handle == PsdResizeHandle::TopLeft || handle == PsdResizeHandle::TopRight;
    const bool affectsBottom = handle == PsdResizeHandle::Bottom ||
        handle == PsdResizeHandle::BottomLeft || handle == PsdResizeHandle::BottomRight;
    const bool isCorner = (affectsLeft || affectsRight) && (affectsTop || affectsBottom);

    double rawW = base.width;
    double rawH = base.height;
    if (affectsLeft) rawW = base.width - totalDx;
    else if (affectsRight) rawW = base.width + totalDx;
    if (affectsTop) rawH = base.height - totalDy;
    else if (affectsBottom) rawH = base.height + totalDy;

    double newW = std::clamp(rawW, kMinDim, kMaxDim);
    double newH = std::clamp(rawH, kMinDim, kMaxDim);
    if (isCorner && proportional && base.width > 0.0 && base.height > 0.0) {
        const double sx = std::max(kMinDim, rawW) / base.width;
        const double sy = std::max(kMinDim, rawH) / base.height;
        double s = (std::fabs(sx - 1.0) >= std::fabs(sy - 1.0)) ? sx : sy;
        const double minS = std::max(kMinDim / base.width, kMinDim / base.height);
        const double maxS = std::min(kMaxDim / base.width, kMaxDim / base.height);
        s = std::clamp(s, minS, std::max(minS, maxS));
        newW = std::clamp(base.width * s, kMinDim, kMaxDim);
        newH = std::clamp(base.height * s, kMinDim, kMaxDim);
    }

    out.width = newW;
    out.height = newH;
    out.x = affectsLeft ? (baseRight - newW) : base.x;
    out.y = affectsTop ? (baseBottom - newH) : base.y;
    out.rotation = base.rotation;
    return out;
}

void DrawPsdSelectionOverlayD2D(HWND hwnd, const RECT& dr) {
    if (!g_previewD2dTarget || !g_previewD2dOutlineBrush) return;
    const float scale = static_cast<float>(PsdWorkspaceDpi(hwnd)) / 96.0f;
    const bool hasClip = PsdPanelRectVisible(g_canvasRect);
    const D2D1_RECT_F clipRect = hasClip
        ? PreviewRectF(g_canvasRect)
        : PreviewRectF(dr);
    if (hasClip) {
        g_previewD2dTarget->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_ALIASED);
    }

    const PsdSelectionOverlay overlay = BuildPsdSelectionOverlay(hwnd, dr);
    if (overlay.valid) {
        const float strokeW = std::max(1.5f, 2.0f * scale);
        if (overlay.contentAdjustSubmode || (overlay.isText && overlay.hasSecondaryOutline)) {
            if (!g_previewD2dDashStroke && g_previewD2dFactory) {
                const float dashes[] = {4.0f, 3.0f};
                D2D1_STROKE_STYLE_PROPERTIES dashProps = D2D1::StrokeStyleProperties();
                dashProps.dashStyle = D2D1_DASH_STYLE_CUSTOM;
                dashProps.dashCap = D2D1_CAP_STYLE_FLAT;
                g_previewD2dFactory->CreateStrokeStyle(
                    dashProps, dashes, 2u, g_previewD2dDashStroke.ReleaseAndGetAddressOf());
            }
            g_previewD2dOutlineBrush->SetColor(InspectorD2DColor(
                overlay.contentAdjustSubmode ? fasticc::UiPalette::kBrandLightText : kSelectionFrameRgb));
            g_previewD2dTarget->DrawRectangle(
                overlay.outline, g_previewD2dOutlineBrush.Get(), strokeW, g_previewD2dDashStroke.Get());
            if (overlay.hasSecondaryOutline) {
                g_previewD2dOutlineBrush->SetColor(InspectorD2DColor(fasticc::UiPalette::kBrandLightText));
                g_previewD2dTarget->DrawRectangle(
                    overlay.secondaryOutline, g_previewD2dOutlineBrush.Get(), std::max(1.0f, strokeW * 0.75f));
            }
        } else {
            g_previewD2dOutlineBrush->SetColor(InspectorD2DColor(kSelectionFrameRgb));
            g_previewD2dTarget->DrawRectangle(overlay.outline, g_previewD2dOutlineBrush.Get(), strokeW);
        }
        if (!overlay.overflowBadge.empty()) {
            const float badgeFont = 10.5f * scale;
            ComPtr<IDWriteFactory> dwBadge;
            ComPtr<IDWriteTextFormat> fmtBadge;
            if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                    reinterpret_cast<IUnknown**>(dwBadge.GetAddressOf()))) && dwBadge &&
                SUCCEEDED(dwBadge->CreateTextFormat(fasticc::UiTypography::family, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, badgeFont, L"zh-cn", &fmtBadge)) && fmtBadge) {
                fmtBadge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                fmtBadge->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmtBadge->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                const std::wstring badgeText = L"超画布 " + overlay.overflowBadge;
                const float bw = std::max(64.0f, static_cast<float>(badgeText.size()) * 8.5f + 16.0f) * scale;
                const float bh = 20.0f * scale;
                const float bx = std::clamp(overlay.outline.right - bw, clipRect.left + 4.0f * scale,
                    std::max(clipRect.left + 4.0f * scale, clipRect.right - bw - 4.0f * scale));
                const float by = std::clamp(overlay.outline.bottom + 6.0f * scale, clipRect.top + 4.0f * scale,
                    std::max(clipRect.top + 4.0f * scale, clipRect.bottom - bh - 4.0f * scale));
                const D2D1_ROUNDED_RECT br = D2D1::RoundedRect(D2D1::RectF(bx, by, bx + bw, by + bh), 4.0f * scale, 4.0f * scale);
                g_previewD2dOutlineBrush->SetColor(D2D1::ColorF(0xC2 / 255.0f, 0x41 / 255.0f, 0x0C / 255.0f, 0.92f));
                g_previewD2dTarget->FillRoundedRectangle(br, g_previewD2dOutlineBrush.Get());
                g_previewD2dOutlineBrush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
                g_previewD2dTarget->DrawTextW(badgeText.c_str(), static_cast<UINT32>(badgeText.size()),
                    fmtBadge.Get(), br.rect, g_previewD2dOutlineBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }

        if (overlay.showHandles) {
            constexpr PsdResizeHandle kAllHandles[] = {
                PsdResizeHandle::TopLeft, PsdResizeHandle::Top, PsdResizeHandle::TopRight,
                PsdResizeHandle::Right, PsdResizeHandle::BottomRight, PsdResizeHandle::Bottom,
                PsdResizeHandle::BottomLeft, PsdResizeHandle::Left,
            };
            const float half = 4.0f * scale;
            const float handleStroke = std::max(1.0f, 1.5f * scale);
            for (const PsdResizeHandle h : kAllHandles) {
                if (!PsdResizeHandleVisible(overlay.outline, h, scale)) continue;
                const D2D1_POINT_2F hp = PsdResizeHandlePoint(overlay.outline, h);
                const D2D1_RECT_F hr = D2D1::RectF(hp.x - half, hp.y - half, hp.x + half, hp.y + half);
                g_previewD2dOutlineBrush->SetColor(InspectorD2DColor(fasticc::UiPalette::kSurfaceCard));
                g_previewD2dTarget->FillRectangle(hr, g_previewD2dOutlineBrush.Get());
                g_previewD2dOutlineBrush->SetColor(InspectorD2DColor(fasticc::UiPalette::kPrimarySubmit));
                g_previewD2dTarget->DrawRectangle(hr, g_previewD2dOutlineBrush.Get(), handleStroke);
            }
        }

        if (!overlay.label.empty()) {
            const float desiredFont = 11.0f * scale;
            ComPtr<IDWriteFactory> dwFactory;
            if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                    reinterpret_cast<IUnknown**>(dwFactory.GetAddressOf()))) && dwFactory) {
                if (!g_previewCapsuleTextFormat ||
                    std::fabs(g_previewCapsuleTextFormat->GetFontSize() - desiredFont) > 0.1f) {
                    g_previewCapsuleTextFormat.Reset();
                    if (SUCCEEDED(dwFactory->CreateTextFormat(
                            fasticc::UiTypography::family, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                            desiredFont, L"zh-cn", &g_previewCapsuleTextFormat)) &&
                        g_previewCapsuleTextFormat) {
                        g_previewCapsuleTextFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                        g_previewCapsuleTextFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        g_previewCapsuleTextFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                        ComPtr<IDWriteInlineObject> trimSign;
                        if (SUCCEEDED(dwFactory->CreateEllipsisTrimmingSign(
                                g_previewCapsuleTextFormat.Get(), &trimSign)) && trimSign) {
                            DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                            g_previewCapsuleTextFormat->SetTrimming(&trimming, trimSign.Get());
                        }
                    }
                }
                if (g_previewCapsuleTextFormat) {
                    const float canvasW = std::max(0.0f, clipRect.right - clipRect.left);
                    const float maxPillW = std::min(220.0f * scale, std::max(64.0f * scale, canvasW - 16.0f * scale));
                    const float padX = 7.0f * scale;
                    const float pillH = 20.0f * scale;
                    float textW = static_cast<float>(overlay.label.size()) * 11.0f * scale;
                    ComPtr<IDWriteTextLayout> layout;
                    if (SUCCEEDED(dwFactory->CreateTextLayout(
                            overlay.label.c_str(), static_cast<UINT32>(overlay.label.size()),
                            g_previewCapsuleTextFormat.Get(), maxPillW, pillH, &layout)) && layout) {
                        DWRITE_TEXT_METRICS metrics{};
                        if (SUCCEEDED(layout->GetMetrics(&metrics))) {
                            textW = metrics.widthIncludingTrailingWhitespace;
                        }
                    }
                    const float pillW = std::min(maxPillW, std::max(28.0f * scale, textW + padX * 2.0f));
                    float left = overlay.outline.left;
                    float top = overlay.outline.top - pillH - 4.0f * scale;
                    if (top < clipRect.top + 4.0f * scale) {
                        top = overlay.outline.top + 4.0f * scale;
                    }
                    const float minX = clipRect.left + 4.0f * scale;
                    const float maxX = std::max(minX, clipRect.right - pillW - 4.0f * scale);
                    const float minY = clipRect.top + 4.0f * scale;
                    const float maxY = std::max(minY, clipRect.bottom - pillH - 4.0f * scale);
                    left = std::clamp(left, minX, maxX);
                    top = std::clamp(top, minY, maxY);
                    const D2D1_RECT_F pillRc = D2D1::RectF(left, top, left + pillW, top + pillH);
                    const D2D1_ROUNDED_RECT roundedPill = D2D1::RoundedRect(pillRc, 4.0f * scale, 4.0f * scale);
                    g_previewD2dOutlineBrush->SetColor(InspectorD2DColor(
                        overlay.contentAdjustSubmode
                            ? fasticc::UiPalette::kBrandLightText
                            : fasticc::UiPalette::kPrimarySubmit));
                    g_previewD2dTarget->FillRoundedRectangle(roundedPill, g_previewD2dOutlineBrush.Get());
                    g_previewD2dOutlineBrush->SetColor(InspectorD2DColor(fasticc::UiPalette::kSurfaceCard));
                    const D2D1_RECT_F textRc = D2D1::RectF(
                        pillRc.left + padX * 0.5f, pillRc.top, pillRc.right - padX * 0.5f, pillRc.bottom);
                    g_previewD2dTarget->DrawTextW(
                        overlay.label.c_str(), static_cast<UINT32>(overlay.label.size()),
                        g_previewCapsuleTextFormat.Get(), textRc, g_previewD2dOutlineBrush.Get(),
                        D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
        }
    }

    if (g_doc && g_selectedLayer >= 0 &&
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

    if (hasClip) {
        g_previewD2dTarget->PopAxisAlignedClip();
    }
}

void DrawPsdSelectionOverlayGdi(HWND hwnd, HDC hdc, const RECT& dr) {
    if (!hdc) return;
    const float scale = static_cast<float>(PsdWorkspaceDpi(hwnd)) / 96.0f;
    const auto px = [scale](int v) { return static_cast<int>(std::lround(v * scale)); };
    const bool hasClip = PsdPanelRectVisible(g_canvasRect);
    const RECT clipRect = hasClip ? g_canvasRect : dr;
    const int saved = SaveDC(hdc);
    if (saved > 0 && hasClip) {
        IntersectClipRect(hdc, clipRect.left, clipRect.top, clipRect.right, clipRect.bottom);
    }

    const PsdSelectionOverlay overlay = BuildPsdSelectionOverlay(hwnd, dr);
    if (overlay.valid) {
        const RECT r{
            static_cast<LONG>(std::lround(overlay.outline.left)),
            static_cast<LONG>(std::lround(overlay.outline.top)),
            static_cast<LONG>(std::lround(overlay.outline.right)),
            static_cast<LONG>(std::lround(overlay.outline.bottom)),
        };
        const int penW = std::max(2, px(2));
        HPEN pen = nullptr;
        if (overlay.contentAdjustSubmode) {
            LOGBRUSH lb{BS_SOLID, RGB(0x8F, 0x54, 0x20), 0};
            pen = ExtCreatePen(PS_GEOMETRIC | PS_DASH | PS_ENDCAP_FLAT, penW, &lb, 0, nullptr);
        } else {
            pen = CreatePen(PS_SOLID, penW, RGB(kSelectionFrameRgb.r, kSelectionFrameRgb.g, kSelectionFrameRgb.b));
        }
        if (pen) {
            const HGDIOBJ oldPen = SelectObject(hdc, pen);
            const HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(HOLLOW_BRUSH));
            Rectangle(hdc, r.left, r.top, r.right, r.bottom);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);
        }

        if (overlay.showHandles) {
            constexpr PsdResizeHandle kAllHandles[] = {
                PsdResizeHandle::TopLeft, PsdResizeHandle::Top, PsdResizeHandle::TopRight,
                PsdResizeHandle::Right, PsdResizeHandle::BottomRight, PsdResizeHandle::Bottom,
                PsdResizeHandle::BottomLeft, PsdResizeHandle::Left,
            };
            const int half = std::max(3, px(4));
            HPEN handlePen = CreatePen(PS_SOLID, std::max(1, static_cast<int>(std::lround(1.5f * scale))),
                qiewer::editorshell::kPrimarySubmit);
            HBRUSH handleBrush = CreateSolidBrush(qiewer::editorshell::kSurfaceCard);
            if (handlePen && handleBrush) {
                const HGDIOBJ oldPen = SelectObject(hdc, handlePen);
                const HGDIOBJ oldBrush = SelectObject(hdc, handleBrush);
                for (const PsdResizeHandle h : kAllHandles) {
                    if (!PsdResizeHandleVisible(overlay.outline, h, scale)) continue;
                    const D2D1_POINT_2F hp = PsdResizeHandlePoint(overlay.outline, h);
                    const int hx = static_cast<int>(std::lround(hp.x));
                    const int hy = static_cast<int>(std::lround(hp.y));
                    Rectangle(hdc, hx - half, hy - half, hx + half + 1, hy + half + 1);
                }
                SelectObject(hdc, oldBrush);
                SelectObject(hdc, oldPen);
            }
            if (handleBrush) DeleteObject(handleBrush);
            if (handlePen) DeleteObject(handlePen);
        }

        if (!overlay.label.empty()) {
            HFONT pillFont = g_uiSmallBoldFont ? g_uiSmallBoldFont : (g_uiBoldFont ? g_uiBoldFont : g_uiFont);
            const HGDIOBJ oldFont = pillFont ? SelectObject(hdc, pillFont) : nullptr;
            SIZE textSz{};
            GetTextExtentPoint32W(hdc, overlay.label.c_str(), static_cast<int>(overlay.label.size()), &textSz);
            const int canvasW = std::max(0L, clipRect.right - clipRect.left);
            const int maxPillW = std::min(px(220), std::max(px(64), canvasW - px(16)));
            const int padX = px(7);
            const int pillH = px(20);
            const int pillW = std::min(maxPillW, std::max(px(28), static_cast<int>(textSz.cx) + padX * 2));
            int left = r.left;
            int top = r.top - pillH - px(4);
            if (top < clipRect.top + px(4)) top = r.top + px(4);
            const int minX = clipRect.left + px(4);
            const int maxX = std::max(minX, static_cast<int>(clipRect.right) - pillW - px(4));
            const int minY = clipRect.top + px(4);
            const int maxY = std::max(minY, static_cast<int>(clipRect.bottom) - pillH - px(4));
            left = std::clamp(left, minX, maxX);
            top = std::clamp(top, minY, maxY);
            RECT pillRc{left, top, left + pillW, top + pillH};
            const COLORREF pillColor = overlay.contentAdjustSubmode
                ? qiewer::editorshell::kBrandLightText
                : qiewer::editorshell::kPrimarySubmit;
            HBRUSH pillBrush = CreateSolidBrush(pillColor);
            HPEN nullPen = CreatePen(PS_NULL, 0, 0);
            if (pillBrush && nullPen) {
                const HGDIOBJ ob = SelectObject(hdc, pillBrush);
                const HGDIOBJ op = SelectObject(hdc, nullPen);
                const int rr = std::max(4, px(8));
                RoundRect(hdc, pillRc.left, pillRc.top, pillRc.right, pillRc.bottom, rr, rr);
                SelectObject(hdc, op);
                SelectObject(hdc, ob);
            }
            if (nullPen) DeleteObject(nullPen);
            if (pillBrush) DeleteObject(pillBrush);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, qiewer::editorshell::kSurfaceCard);
            RECT textRc{pillRc.left + padX / 2, pillRc.top, pillRc.right - padX / 2, pillRc.bottom};
            DrawTextW(hdc, overlay.label.c_str(), -1, &textRc,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            if (oldFont) SelectObject(hdc, oldFont);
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

    if (saved > 0) RestoreDC(hdc, saved);
}

bool PaintImagePreviewCanvasD2D(HWND hwnd) {
    if (!EnsurePreviewD2DTarget(hwnd) || !g_previewD2dTarget) return false;
    const bool hasExact = !g_imagePreviewBgra.empty();
    const bool hasViewportDrag = g_viewportDragPreview.frame &&
        g_viewportDragPreview.revision == g_currentRevision;
    const bool hasViewportScene = g_viewportScene &&
        g_viewportSceneGeneration == g_previewGeneration.load(std::memory_order_relaxed);
    const bool hasPendingViewportHold = !hasViewportScene && g_previewAsyncPending &&
        static_cast<bool>(g_viewportScene) && !g_previewDeviceRecovering &&
        !g_exitAnimationActive && g_psdReadiness == PsdWorkspaceReadiness::PreviewReady;
    const bool useTextMove = !hasViewportDrag && g_textMoveProxyLive && PsdCanMutate() && g_doc &&
        g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
        TextMoveProxyPresentationEligible(*g_doc, static_cast<size_t>(g_selectedLayer)) &&
        TextMoveProxyCurrent(static_cast<size_t>(g_selectedLayer)) && g_doc->documentWidth() &&
        g_doc->documentHeight() && EnsureTextMoveProxyBitmaps();
    if (!hasExact && !hasViewportDrag && !hasViewportScene && !hasPendingViewportHold && !useTextMove) return false;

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
    const bool useBatchTrialFrame =
        g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft() && !g_batchSession.compareBefore &&
        g_batchSession.trialPreviewReady && g_batchSession.trialWidth > 0 && g_batchSession.trialHeight > 0 &&
        !g_batchSession.trialBgra.empty();
    const bool useBatchTrialScene =
        g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft() && !g_batchSession.compareBefore &&
        g_batchSession.trialPreviewReady && static_cast<bool>(g_batchSession.trialViewportScene);
    const bool preferCommittedViewport = !useBatchTrialFrame && !useBatchTrialScene &&
        !g_previewDragging && !g_imageInteractionBaseline && hasViewportScene;
    if (useBatchTrialScene) {
        drewViewportEdit = drawViewport(g_batchSession.trialViewportScene, false);
    }
    if (!drewViewportEdit && useBatchTrialFrame) {
        if (!g_previewD2dBatchTrialBitmap || g_previewD2dBatchTrialSeq != g_batchSession.trialReadySequence) {
            g_previewD2dBatchTrialBitmap.Reset();
            D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            g_previewD2dTarget->CreateBitmap(
                D2D1::SizeU(g_batchSession.trialWidth, g_batchSession.trialHeight),
                g_batchSession.trialBgra.data(),
                g_batchSession.trialWidth * 4u,
                props,
                g_previewD2dBatchTrialBitmap.ReleaseAndGetAddressOf());
            g_previewD2dBatchTrialSeq = g_batchSession.trialReadySequence;
        }
        if (g_previewD2dBatchTrialBitmap) {
            DrawPreviewBitmapD2D(g_previewD2dBatchTrialBitmap.Get(), PreviewRectF(dr), 1.0f, false);
            drewExactBitmap = true;
        }
    }
    if (!drewViewportEdit && !drewExactBitmap && preferCommittedViewport) {
        drewViewportEdit = drawViewport(g_viewportScene, false);
        if (drewViewportEdit) g_viewportDragPreview = {};
    }
    const bool drewViewportDrag = !drewViewportEdit &&
        g_viewportDragPreview.revision == g_currentRevision &&
        drawViewport(g_viewportDragPreview.frame, g_previewDragging || static_cast<bool>(g_viewportDragPreview.base));

    if (!drewViewportEdit && !drewExactBitmap && !drewViewportDrag && useTextMove) {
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
    } else if (!drewViewportEdit && !drewExactBitmap && !drewViewportDrag && (hasViewportScene || hasPendingViewportHold || hasExact)) {
        if (!preferCommittedViewport && hasViewportScene) {
            drewViewportEdit = drawViewport(g_viewportScene, false);
        }
        bool drewViewportHold = false;
        if (!drewViewportEdit && hasPendingViewportHold) {
            // Keep showing the previous GPU scene while the replacement
            // revision renders so toggling visibility or editing does not
            // flash back to a mismatched CPU bitmap. Do not set
            // drewViewportEdit so recovery and generation checks stay strict.
            drewViewportHold = drawViewport(g_viewportScene, false);
        }
        if (!drewViewportEdit && !drewViewportHold && hasExact && EnsurePreviewExactBitmap()) {
            DrawPreviewBitmapD2D(g_previewD2dExactBitmap.Get(), PreviewRectF(dr), 1.0f, false);
            drewExactBitmap = true;
        } else if (!drewViewportEdit && !drewViewportHold) {
            presented = false;
        }
    }

    DrawPsdSelectionOverlayD2D(hwnd, dr);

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

        DrawPsdSelectionOverlayGdi(hwnd, hdc, dr);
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
            if (g_previewResizeHandle != PsdResizeHandle::None && g_groupInteractionBaselineBounds) {
                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                const auto nextBounds = ComputeResizedContainer(
                    *g_groupInteractionBaselineBounds, g_previewResizeHandle, totalDx, totalDy, !shift);
                ScaleGroupDescendantsFromBaseline(
                    *groupSelection, *g_imageInteractionBaseline, *g_groupInteractionBaselineBounds, nextBounds);
            } else {
                ShiftGroupDescendantsFromBaseline(*groupSelection, *g_imageInteractionBaseline, totalDx, totalDy);
            }
            UpdateViewportDragPreview();
            UpdateGroupTransformUi();
            if (g_imagePreview && PsdPanelRectVisible(g_propertyCardRect))
                InvalidateRect(g_imagePreview, &g_propertyCardRect, FALSE);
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
            if (g_previewResizeHandle != PsdResizeHandle::None) {
                if (g_textEditPending && CanEditParagraphTextBox(cur)) {
                    // Double-click text edit mode: drag adjusts paragraph wrap-box only.
                    const auto nextBoxDoc = ComputeResizedContainer(
                        g_previewResizeBaseContainer, g_previewResizeHandle, totalDx, totalDy, false);
                    if (auto spec = g_imageInteractionBaseline->textRenderSpec(i)) {
                        const double ex = std::max(1e-6, std::hypot(spec->transform_xx, spec->transform_xy));
                        const double ey = std::max(1e-6, std::hypot(spec->transform_yx, spec->transform_yy));
                        const double newLocalW = std::max(12.0, nextBoxDoc.width / ex);
                        const double newLocalH = std::max(12.0, nextBoxDoc.height / ey);
                        const double dLeft = nextBoxDoc.x - g_previewResizeBaseContainer.x;
                        const double dTop = nextBoxDoc.y - g_previewResizeBaseContainer.y;
                        SetTextMoveDraft(cur, before.translationX + dLeft, before.translationY + dTop);
                        cur.editedTextBox = std::array<double, 4>{
                            spec->text_box_left, spec->text_box_top,
                            spec->text_box_left + newLocalW, spec->text_box_top + newLocalH};
                        cur.textBoxChanged = true;
                        cur.textBoxLeft = (*cur.editedTextBox)[0];
                        cur.textBoxTop = (*cur.editedTextBox)[1];
                        cur.textBoxRight = (*cur.editedTextBox)[2];
                        cur.textBoxBottom = (*cur.editedTextBox)[3];
                        RecomputeTextLayerDirty(cur);
                        SetDoubleControl(g_containerWEdit, nextBoxDoc.width);
                        SetDoubleControl(g_containerHEdit, nextBoxDoc.height);
                        if (g_imagePreview) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
                    }
                    return;
                }
                if (PsdTextGeometryScaleEnabled(*g_doc, i) && cur.originalBounds) {
                    // Outside text edit mode: drag scales the whole text layer uniformly (or free with Shift/unlocked).
                    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                    const bool lockAspect = cur.aspectLocked && !shift;
                    const auto nextDoc = ComputeResizedContainer(
                        g_previewResizeBaseContainer, g_previewResizeHandle, totalDx, totalDy, lockAspect);
                    const auto& ob = *cur.originalBounds;
                    const double origW = std::max(1.0, static_cast<double>(ob[3] - ob[1]));
                    const double origH = std::max(1.0, static_cast<double>(ob[2] - ob[0]));
                    cur.scaleX = std::clamp(nextDoc.width / origW, 0.05, 20.0);
                    cur.scaleY = std::clamp(nextDoc.height / origH, 0.05, 20.0);
                    const double baseCx = g_previewResizeBaseContainer.x + g_previewResizeBaseContainer.width * 0.5;
                    const double baseCy = g_previewResizeBaseContainer.y + g_previewResizeBaseContainer.height * 0.5;
                    const double nextCx = nextDoc.x + nextDoc.width * 0.5;
                    const double nextCy = nextDoc.y + nextDoc.height * 0.5;
                    SetTextMoveDraft(cur, before.translationX + (nextCx - baseCx), before.translationY + (nextCy - baseCy));
                    RecomputeTextLayerDirty(cur);
                    g_loadingUi = true;
                    SetDoubleControl(g_containerWEdit, origW * cur.scaleX);
                    SetDoubleControl(g_containerHEdit, origH * cur.scaleY);
                    g_loadingUi = false;
                    UpdateViewportDragPreview();
                    if (g_imagePreview) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
                    return;
                }
            }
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

    if (g_previewResizeHandle != PsdResizeHandle::None && g_imageInteractionBaseline &&
        g_imageInteractionLayer == g_selectedImageLayer) {
        const int totalPxDx = now.x - g_previewDragLast.x;
        const int totalPxDy = now.y - g_previewDragLast.y;
        if (totalPxDx == 0 && totalPxDy == 0) return;
        const size_t imgIdx = static_cast<size_t>(g_selectedImageLayer);
        auto& ii = g_doc->imageInfo(imgIdx);
        const auto operation = PsdMoveOperation(*g_doc, ii.stackIndex);
        if (!CheckPsdInteractionCoverage(ii.stackIndex, operation)) return;
        const double totalDx = static_cast<double>(totalPxDx) / displayScaleX;
        const double totalDy = static_cast<double>(totalPxDy) / displayScaleY;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool proportional = ii.containerAspectLocked ? !shift : shift;
        const auto nextContainer = ComputeResizedContainer(
            g_previewResizeBaseContainer, g_previewResizeHandle, totalDx, totalDy, proportional);
        ii.currentContainer = nextContainer;
        SyncImageBoundsFromContainer(ii);
        if (ii.containerMode == ContainerMode::Removed && ii.removedBaseValid &&
            ii.removedBaseContainer.width > 0.0) {
            ii.removedScale = std::clamp(ii.currentContainer.width / ii.removedBaseContainer.width, 0.01, 100.0);
        } else {
            ii.containerMode = ContainerMode::Adjusted;
        }
        ii.pendingRaster.reset();
        ii.dirty = true;
        if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked) {
            const auto linked = CollectAttachedChildrenForBase(*g_doc, ii.stackIndex);
            for (size_t childImgIdx : linked.imageIndices) {
                if (childImgIdx < g_doc->imageLayerCount() &&
                    childImgIdx < g_imageInteractionBaseline->imageLayerCount()) {
                    g_doc->imageInfo(childImgIdx) = g_imageInteractionBaseline->imageInfo(childImgIdx);
                }
            }
            for (size_t childTxtIdx : linked.textIndices) {
                if (childTxtIdx < g_doc->layerCount() &&
                    childTxtIdx < g_imageInteractionBaseline->layerCount()) {
                    g_doc->info(childTxtIdx) = g_imageInteractionBaseline->info(childTxtIdx);
                }
            }
            RelinkAttachedChildrenAfterContainerChange(
                *g_doc, ii.stackIndex, g_previewResizeBaseContainer, ii.currentContainer);
        }
        UpdateViewportDragPreview();
        UpdateImageTransformTextOnly();
        LoadContainerControls();
        if (g_imagePreview && PsdPanelRectVisible(g_propertyCardRect))
            InvalidateRect(g_imagePreview, &g_propertyCardRect, FALSE);
        return;
    }

    const int dx = now.x - g_previewDragLast.x;
    const int dy = now.y - g_previewDragLast.y;
    if (dx == 0 && dy == 0) return;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const bool contentAdjust = PsdImageContentAdjustActive();
    const auto operation = !contentAdjust || ii.containerMode == ContainerMode::Removed
        ? PsdMoveOperation(*g_doc, ii.stackIndex) : psdtext::LayerOperation::TransformContent;
    if (!CheckPsdInteractionCoverage(ii.stackIndex, operation)) return;
    const LayerContainerState prevContainer = ii.currentContainer;
    const double docDx = dx / displayScaleX;
    const double docDy = dy / displayScaleY;
    if (!contentAdjust) {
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
    if (g_imagePreview && PsdPanelRectVisible(g_propertyCardRect)) InvalidateRect(g_imagePreview, &g_propertyCardRect, FALSE);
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
    const bool textMove = g_imageInteractionLayer < -1 && !groupMove;
    const bool wasDragging = g_previewDragging;
    g_previewDragging = false;
    StopImageScaleFrameTimer();
    g_previewDragFramePending = false;
    g_previewScaleFramePending = false;
    KillImagePreviewSettleTimer(g_hwnd);
    g_psdInteractionCoverage = {};
    g_groupInteractionBaselineBounds.reset();
    g_groupInteractionScaling = false;
    g_previewResizeHandle = PsdResizeHandle::None;
    ClearPsdImageNumericScrubState();
    if (hadTransaction || wasDragging) g_viewportDragPreview = {};
    if (hadTransaction) {
        g_doc = std::move(g_imageInteractionBaseline);
        g_imageInteractionLayer = -1;
        if (groupMove) {
            RefreshUnifiedLayerRowsPreserveSelection();
            if (const auto sel = CurrentUnifiedSelectionRef(); sel && sel->group)
                LoadGroupLayerIntoUi(*sel);
        } else if (textMove && g_selectedLayer >= 0 &&
                   static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
            LoadLayerIntoUi(g_selectedLayer);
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
        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT) {
                POINT pt{};
                if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
                    if (g_historyDividerDragging || PtInRect(&g_inspectorSplit.divider, pt)) {
                        SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                        return TRUE;
                    }
                    if (PtInRect(&g_inspectorSplit.header, pt) ||
                        (!IsRectEmpty(&g_propertyCardFontSearchLinkRect) &&
                         PtInRect(&g_propertyCardFontSearchLinkRect, pt) && !g_fontSearchName.empty()) ||
                        (!IsRectEmpty(&g_propertyCardStatusClickRect) &&
                         PtInRect(&g_propertyCardStatusClickRect, pt))) {
                        SetCursor(LoadCursorW(nullptr, IDC_HAND));
                        return TRUE;
                    }
                    if (g_previewDragging && g_previewResizeHandle != PsdResizeHandle::None) {
                        SetCursor(LoadCursorW(nullptr, PsdResizeHandleCursor(g_previewResizeHandle)));
                        return TRUE;
                    }
                    if (g_previewDragging) {
                        SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                        return TRUE;
                    }
                    const bool inCanvas = !(g_canvasRect.right > g_canvasRect.left &&
                        g_canvasRect.bottom > g_canvasRect.top) || PtInRect(&g_canvasRect, pt);
                    if (inCanvas && PsdCanBrowse() && g_doc &&
                        g_workspaceTool == PsdWorkspaceTool::SelectMove &&
                        !PsdImageContentAdjustActive()) {
                        const PsdSelectionOverlay overlay = BuildPsdSelectionOverlay(hwnd, ImagePreviewDrawRect(hwnd));
                        const PsdResizeHandle handle = HitTestPsdResizeHandle(hwnd, overlay, pt);
                        if (handle != PsdResizeHandle::None) {
                            SetCursor(LoadCursorW(nullptr, PsdResizeHandleCursor(handle)));
                            return TRUE;
                        }
                    }
                    if (inCanvas) {
                        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                        return TRUE;
                    }
                }
            }
            break;
        }
        case WM_LBUTTONDOWN: {
            fasticc::numeric_scrub::BlurNumericScrubOnOutsideClick(hwnd);
            if (GetFocus() == g_imageScaleEdit) SetFocus(GetParent(hwnd));
            const POINT chromePoint{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_inspectorSplit.header,chromePoint)) {
                g_historyCollapsed=!g_historyCollapsed; Layout(GetParent(hwnd)); InvalidateRect(hwnd,&g_rightPanelRect,FALSE); return 0;
            }
            if (PtInRect(&g_inspectorSplit.divider,chromePoint)) {
                g_historyCollapsed=false; g_historyDividerDragging=true; SetCapture(hwnd); SetCursor(LoadCursorW(nullptr,IDC_SIZENS)); return 0;
            }
            if (!g_historyCollapsed && PtInRect(&g_inspectorSplit.history, chromePoint)) {
                const float scale = static_cast<float>(PsdWorkspaceDpi(GetParent(hwnd))) / 96.0f;
                const float rowStep = 30.0f * scale;
                const float relY = static_cast<float>(chromePoint.y - g_inspectorSplit.history.top) + g_historyScroll - 4.0f * scale;
                if (relY >= 0.0f && rowStep > 0.0f) {
                    const int rowIndex = static_cast<int>(relY / rowStep);
                    const float inRowY = relY - static_cast<float>(rowIndex) * rowStep;
                    const int count = static_cast<int>(g_undoHistory.size() + g_redoHistory.size() + 1);
                    if (rowIndex >= 0 && rowIndex < count && inRowY <= 26.0f * scale) {
                        if (g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft()) {
                            SetPsdOperationStatus(L"请先应用或取消批量修改");
                        } else {
                            JumpPsdHistoryTo(static_cast<size_t>(rowIndex));
                        }
                    }
                }
                return 0;
            }
            if (!IsRectEmpty(&g_propertyCardFontSearchLinkRect) &&
                PtInRect(&g_propertyCardFontSearchLinkRect, chromePoint) && !g_fontSearchName.empty()) {
                SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(IDC_FONT_WEB_BUTTON, BN_CLICKED), 0);
                return 0;
            }
            if (!IsRectEmpty(&g_propertyCardStatusClickRect) &&
                PtInRect(&g_propertyCardStatusClickRect, chromePoint)) {
                std::wstring reason;
                if (!g_imagePreviewSourceNote.empty()) reason += g_imagePreviewSourceNote;
                if (!g_imageStackApproxNote.empty()) {
                    if (!reason.empty()) reason += L"\n";
                    reason += g_imageStackApproxNote;
                }
                if (reason.empty() && g_infoLabel) reason = GetWindowTextString(g_infoLabel);
                if (reason.empty()) reason = L"当前预览处于降级或失败状态。";
                MessageBoxW(GetParent(hwnd), reason.c_str(), L"预览状态详情", MB_OK | MB_ICONWARNING);
                return 0;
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

            if (g_workspaceTool == PsdWorkspaceTool::Batch) {
                if (BeginBatchTextEditAtCanvasPoint(canvasX, canvasY)) return 0;
                if (!g_batchSession.compareBefore && g_batchSession.activeKey && PsdCanMutate()) {
                    UnifiedLayerKind k{}; size_t idx = 0;
                    if (DecodeBatchKey(*g_batchSession.activeKey, k, idx) && k == UnifiedLayerKind::Image) {
                        if (auto docRc = BatchLayerDocRect(*g_doc, k, idx);
                            docRc && canvasX >= docRc->left && canvasX <= docRc->right &&
                            canvasY >= docRc->top && canvasY <= docRc->bottom) {
                            const auto pit = g_batchPending.find(*g_batchSession.activeKey);
                            const auto& ii = g_doc->imageInfo(idx);
                            g_batchContentDragging = true;
                            g_batchDragKey = *g_batchSession.activeKey;
                            g_batchDragStartPt = pt;
                            g_batchDragStartOffsetX = (pit != g_batchPending.end() && pit->second.transformOverridden) ? pit->second.offsetX : ii.offsetX;
                            g_batchDragStartOffsetY = (pit != g_batchPending.end() && pit->second.transformOverridden) ? pit->second.offsetY : ii.offsetY;
                            SetCapture(hwnd);
                            return 0;
                        }
                    }
                }
                return 0;
            }
            if (g_workspaceTool != PsdWorkspaceTool::SelectMove) return 0;
            if (PsdImageContentAdjustActive()) {
                const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                const bool insideContainer = ii.containerMode == ContainerMode::Removed
                    ? ExactLayerFootprint(ii).contains(canvasX, canvasY)
                    : (canvasX >= ii.currentContainer.x &&
                       canvasX <= ii.currentContainer.x + std::max(0.0, ii.currentContainer.width) &&
                       canvasY >= ii.currentContainer.y &&
                       canvasY <= ii.currentContainer.y + std::max(0.0, ii.currentContainer.height));
                if (insideContainer) {
                    if (PsdCanMutate() && g_selectedImageLayer >= 0 &&
                        static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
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
                    return 0;
                }
                SetImageContentAdjustMode(false);
            }
            if (const PsdSelectionOverlay overlay = BuildPsdSelectionOverlay(hwnd, dr);
                overlay.valid && overlay.showHandles) {
                const PsdResizeHandle handle = HitTestPsdResizeHandle(hwnd, overlay, pt);
                if (handle != PsdResizeHandle::None) {
                    if (overlay.isGroup) {
                        if (const auto selectedGroup = CurrentUnifiedSelectionRef();
                            selectedGroup && selectedGroup->group && PsdCanMutate()) {
                            SetFocus(hwnd);
                            if (BeginPsdGroupInteractionTransaction(*selectedGroup, true)) {
                                g_previewResizeHandle = handle;
                                g_previewDragging = true;
                                g_previewDragLast = g_previewDragLatest = pt;
                                g_previewDragFramePending = false;
                                SetCapture(hwnd);
                                if (GetCapture() != hwnd) CancelPsdImageInteraction();
                            }
                            return 0;
                        }
                    } else if (overlay.isText && PsdCanMutate() && g_selectedLayer >= 0 &&
                        static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
                        const size_t tIdx = static_cast<size_t>(g_selectedLayer);
                        const auto& tli = g_doc->info(tIdx);
                        const bool editWrapBox = g_textEditPending && CanEditParagraphTextBox(tli) &&
                            TextVisualEditCapability(*g_doc, tIdx).supported;
                        const bool scaleText = !editWrapBox && tli.originalBounds.has_value() &&
                            PsdTextGeometryScaleEnabled(*g_doc, tIdx);
                        if (editWrapBox) {
                            if (auto spec = g_doc->textRenderSpec(tIdx)) {
                                const double ex = std::max(1e-6, std::hypot(spec->transform_xx, spec->transform_xy));
                                const double ey = std::max(1e-6, std::hypot(spec->transform_yx, spec->transform_yy));
                                auto baseline = SnapshotPsdDocument(g_selectedLayer);
                                if (baseline) {
                                    g_imageInteractionBaseline = std::move(baseline);
                                    g_imageInteractionLayer = TextInteractionIdentity(g_selectedLayer);
                                    g_previewResizeHandle = handle;
                                    g_previewResizeBaseContainer = LayerContainerState{
                                        spec->origin_x + spec->text_box_left * ex + tli.translationX,
                                        spec->origin_y + spec->text_box_top * ey + tli.translationY,
                                        (spec->text_box_right - spec->text_box_left) * ex,
                                        (spec->text_box_bottom - spec->text_box_top) * ey,
                                        0.0};
                                    g_previewDragging = true;
                                    g_previewDragLast = g_previewDragLatest = pt;
                                    g_previewDragFramePending = false;
                                    SetCapture(hwnd);
                                    if (GetCapture() != hwnd) CancelPsdImageInteraction();
                                    SetFocus(hwnd);
                                    return 0;
                                }
                            }
                        } else if (scaleText) {
                            auto baseline = SnapshotPsdDocument(g_selectedLayer);
                            if (baseline) {
                                g_imageInteractionBaseline = std::move(baseline);
                                g_imageInteractionLayer = TextInteractionIdentity(g_selectedLayer);
                                const auto& ob = *tli.originalBounds;
                                const double origW = std::max(1.0, static_cast<double>(ob[3] - ob[1]));
                                const double origH = std::max(1.0, static_cast<double>(ob[2] - ob[0]));
                                const double cx = (static_cast<double>(ob[1] + ob[3]) * 0.5) + tli.translationX;
                                const double cy = (static_cast<double>(ob[0] + ob[2]) * 0.5) + tli.translationY;
                                const double dw = origW * tli.scaleX;
                                const double dh = origH * tli.scaleY;
                                g_previewResizeHandle = handle;
                                g_previewResizeBaseContainer = LayerContainerState{
                                    cx - dw * 0.5, cy - dh * 0.5, dw, dh, tli.rotationDegrees};
                                auto activeViewportScene = ResolveActiveViewportScene();
                                CancelExactPreviewWork();
                                PrepareViewportDragPreviewBaseFrom(true, std::move(activeViewportScene));
                                g_previewDragging = true;
                                g_previewDragLast = g_previewDragLatest = pt;
                                g_previewDragFramePending = false;
                                SetCapture(hwnd);
                                if (GetCapture() != hwnd) CancelPsdImageInteraction();
                                SetFocus(hwnd);
                                return 0;
                            }
                        }
                    } else if (overlay.isImage && PsdCanMutate() && g_selectedImageLayer >= 0 &&
                        static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount() &&
                        g_doc->imageContainerTransformCapability(static_cast<size_t>(g_selectedImageLayer))) {
                        const size_t imgIdx = static_cast<size_t>(g_selectedImageLayer);
                        const auto& ii = g_doc->imageInfo(imgIdx);
                        std::shared_ptr<const qiewer::psdedit::ViewportScene> activeViewportScene;
                        if (BeginPsdImageInteractionTransaction(
                                PsdMoveOperation(*g_doc, ii.stackIndex), &activeViewportScene)) {
                            KillImagePreviewSettleTimer(g_hwnd);
                            PrepareViewportDragPreviewBaseFrom(true, std::move(activeViewportScene));
                            UpdateViewportDragPreview();
                            SetPsdOperationStatus(L"正在交互预览图层缩放。");
                            g_previewResizeHandle = handle;
                            g_previewResizeBaseContainer = ii.currentContainer;
                            g_previewDragging = true;
                            g_previewDragLast = g_previewDragLatest = pt;
                            g_previewDragFramePending = false;
                            SetCapture(hwnd);
                            if (GetCapture() != hwnd) {
                                CancelPsdImageInteraction();
                                return 0;
                            }
                            SetFocus(hwnd);
                            if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
                        }
                        return 0;
                    }
                }
            }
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
            if (!PtInRect(&dr, pt)) return 0;
            const auto currentStack = []() -> std::optional<size_t> {
                if (!g_doc) return std::nullopt;
                if (g_editorMode == 0 && g_selectedLayer >= 0 &&
                    static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
                    return g_doc->info(static_cast<size_t>(g_selectedLayer)).stackIndex;
                }
                if (g_editorMode == 1 && g_selectedImageLayer >= 0 &&
                    static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
                    return g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer)).stackIndex;
                }
                if (g_editorMode == 2) {
                    if (const auto sel = CurrentUnifiedSelectionRef()) return sel->stackIndex;
                }
                return std::nullopt;
            };
            const auto gapCycleNear = [](POINT a, POINT b) noexcept {
                const int tolX = std::max(6, GetSystemMetrics(SM_CXDRAG));
                const int tolY = std::max(6, GetSystemMetrics(SM_CYDRAG));
                return std::abs(a.x - b.x) <= tolX && std::abs(a.y - b.y) <= tolY;
            };
            const auto prevSelectedStack = currentStack();
            const bool cycleValid = g_gapCycle.active &&
                g_gapCycle.revision == g_currentRevision &&
                prevSelectedStack && *prevSelectedStack == g_gapCycle.lastSelectedStack &&
                gapCycleNear(pt, g_gapCycle.anchorPt);
            if (!cycleValid) {
                g_gapCycle.Reset();
            } else {
                g_gapCycle.drilledOnLastUp = false;
                g_gapCycle.ClearPending();
            }
            bool hitTextBoxGap = false;
            const auto hit = HitTestWorkspaceLayerImpl(
                canvasX, canvasY,
                cycleValid ? std::span<const size_t>(g_gapCycle.skippedStackIndices) : std::span<const size_t>{},
                &hitTextBoxGap);
            if (!hit || g_textEditPending) return 0;
            const bool wasAlreadySelected = prevSelectedStack && *prevSelectedStack == hit->stackIndex;
            if (hitTextBoxGap && wasAlreadySelected) {
                g_gapCycle.pending = true;
                g_gapCycle.pendingDownPt = pt;
                g_gapCycle.pendingDocX = canvasX;
                g_gapCycle.pendingDocY = canvasY;
                g_gapCycle.pendingStackIndex = hit->stackIndex;
            } else if (!hitTextBoxGap) {
                g_gapCycle.Reset();
            }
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
            return 0;
        }
        case WM_LBUTTONUP:
            if (g_historyDividerDragging) {
                g_historyDividerDragging = false;
                if (GetCapture() == hwnd) ReleaseCapture();
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                return 0;
            }
            if (g_gapCycle.pending) {
                const POINT upPt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                const int dragTolX = std::max(4, GetSystemMetrics(SM_CXDRAG));
                const int dragTolY = std::max(4, GetSystemMetrics(SM_CYDRAG));
                const bool withinClickTol =
                    std::abs(upPt.x - g_gapCycle.pendingDownPt.x) <= dragTolX &&
                    std::abs(upPt.y - g_gapCycle.pendingDownPt.y) <= dragTolY;
                const POINT downPt = g_gapCycle.pendingDownPt;
                const double docX = g_gapCycle.pendingDocX;
                const double docY = g_gapCycle.pendingDocY;
                const size_t skipStack = g_gapCycle.pendingStackIndex;
                g_gapCycle.ClearPending();
                if (withinClickTol) {
                    if (g_previewDragging || g_imageInteractionBaseline) {
                        CancelPsdImageInteraction();
                    }
                    if (!g_gapCycle.active || g_gapCycle.revision != g_currentRevision) {
                        g_gapCycle.skippedStackIndices.clear();
                    }
                    if (std::ranges::find(g_gapCycle.skippedStackIndices, skipStack) ==
                        g_gapCycle.skippedStackIndices.end()) {
                        g_gapCycle.skippedStackIndices.push_back(skipStack);
                    }
                    bool nextIsGap = false;
                    const auto nextHit = HitTestWorkspaceLayerImpl(
                        docX, docY, g_gapCycle.skippedStackIndices, &nextIsGap);
                    if (nextHit) {
                        SelectUnifiedLayerByRef(*nextHit);
                        g_gapCycle.active = true;
                        g_gapCycle.anchorPt = downPt;
                        g_gapCycle.revision = g_currentRevision;
                        g_gapCycle.lastSelectedStack = nextHit->stackIndex;
                        g_gapCycle.drilledOnLastUp = true;
                    } else {
                        g_gapCycle.Reset();
                    }
                    return 0;
                }
                g_gapCycle.Reset();
            }
            if (g_batchContentDragging) {
                g_batchContentDragging = false;
                if (GetCapture() == hwnd) ReleaseCapture();
                BuildAndQueueBatchTrial(true);
                UpdateBatchPropertyControls();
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
            g_gapCycle.ClearPending();
            // Capture loss is an interrupted draft, not a release. Restore the
            // baseline without adding a history node.
            CancelPsdImageInteraction();
            return 0;
        case WM_CANCELMODE:
            if (g_historyDividerDragging && GetCapture() == hwnd) ReleaseCapture();
            g_historyDividerDragging = false;
            g_gapCycle.Reset();
            CancelPsdImageInteraction();
            return 0;
        case WM_MOUSEMOVE:
            if (g_batchContentDragging && g_doc) {
                const RECT dr = ImagePreviewDrawRect(hwnd);
                const double sx = (dr.right > dr.left && g_doc->documentWidth() > 0)
                    ? static_cast<double>(dr.right - dr.left) / g_doc->documentWidth() : 1.0;
                const double sy = (dr.bottom > dr.top && g_doc->documentHeight() > 0)
                    ? static_cast<double>(dr.bottom - dr.top) / g_doc->documentHeight() : 1.0;
                const double dxDoc = (GET_X_LPARAM(lParam) - g_batchDragStartPt.x) / std::max(1e-6, sx);
                const double dyDoc = (GET_Y_LPARAM(lParam) - g_batchDragStartPt.y) / std::max(1e-6, sy);
                UnifiedLayerKind k{}; size_t idx = 0;
                if (DecodeBatchKey(g_batchDragKey, k, idx) && k == UnifiedLayerKind::Image && idx < g_doc->imageLayerCount()) {
                    EnsureBatchBaseline();
                    auto& edit = g_batchPending[g_batchDragKey];
                    edit.kind = UnifiedLayerKind::Image;
                    edit.sourceIndex = idx;
                    edit.enabled = true;
                    edit.transformOverridden = true;
                    const auto& ii = g_doc->imageInfo(idx);
                    if (!edit.fitModeOverridden) edit.fitMode = ii.fitMode;
                    edit.userScale = edit.userScale > 0.0 ? edit.userScale : ii.userScale;
                    edit.offsetX = g_batchDragStartOffsetX + dxDoc;
                    edit.offsetY = g_batchDragStartOffsetY + dyDoc;
                    ScheduleBatchTrialPreview();
                    UpdateBatchPropertyControls();
                }
                return 0;
            }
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
            if (wParam == IDT_BATCH_MODE_TOAST) {
                if (!g_batchModeToastActive || g_workspaceTool != PsdWorkspaceTool::Batch) {
                    KillTimer(hwnd, IDT_BATCH_MODE_TOAST);
                    g_batchModeToastActive = false;
                    g_batchModeToastFading = false;
                    InvalidateRect(hwnd, &g_canvasRect, FALSE);
                    return 0;
                }
                const ULONGLONG now = GetTickCount64();
                const ULONGLONG elapsed = now >= g_batchModeToastStartedAt ? (now - g_batchModeToastStartedAt) : 0ull;
                const ULONGLONG totalMs = static_cast<ULONGLONG>(BATCH_MODE_TOAST_HOLD_MS) + BATCH_MODE_TOAST_FADE_MS;
                if (elapsed >= totalMs) {
                    KillTimer(hwnd, IDT_BATCH_MODE_TOAST);
                    g_batchModeToastActive = false;
                    g_batchModeToastFading = false;
                } else if (!g_batchModeToastFading) {
                    if (elapsed >= BATCH_MODE_TOAST_HOLD_MS) {
                        g_batchModeToastFading = true;
                        SetTimer(hwnd, IDT_BATCH_MODE_TOAST, 16, nullptr);
                    } else {
                        const UINT remaining = static_cast<UINT>(std::max<ULONGLONG>(16ull, BATCH_MODE_TOAST_HOLD_MS - elapsed));
                        SetTimer(hwnd, IDT_BATCH_MODE_TOAST, remaining, nullptr);
                    }
                }
                InvalidateRect(hwnd, &g_canvasRect, FALSE);
                return 0;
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
        case WM_LBUTTONDBLCLK: {
            if (!PsdCanMutate() || !g_doc) return 0;
            if (g_workspaceTool != PsdWorkspaceTool::SelectMove) return 0;
            const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (g_canvasRect.right > g_canvasRect.left && g_canvasRect.bottom > g_canvasRect.top &&
                !PtInRect(&g_canvasRect, pt)) return 0;
            if (PsdImageContentAdjustActive()) {
                SetImageContentAdjustMode(false);
                return 0;
            }
            if (g_textEditPending) {
                if (g_textEdit) SetFocus(g_textEdit);
                return 0;
            }
            const RECT dr = ImagePreviewDrawRect(hwnd);
            if (PtInRect(&dr, pt) && g_doc->documentWidth() > 0 && g_doc->documentHeight() > 0 &&
                dr.right > dr.left && dr.bottom > dr.top) {
                const double displayScaleX = static_cast<double>(dr.right - dr.left) / g_doc->documentWidth();
                const double displayScaleY = static_cast<double>(dr.bottom - dr.top) / g_doc->documentHeight();
                const double canvasX = (pt.x - dr.left) / displayScaleX;
                const double canvasY = (pt.y - dr.top) / displayScaleY;
                const int tolX = std::max(6, GetSystemMetrics(SM_CXDRAG));
                const int tolY = std::max(6, GetSystemMetrics(SM_CYDRAG));
                const bool nearCycle = g_gapCycle.active && g_gapCycle.drilledOnLastUp &&
                    g_gapCycle.revision == g_currentRevision &&
                    std::abs(pt.x - g_gapCycle.anchorPt.x) <= tolX &&
                    std::abs(pt.y - g_gapCycle.anchorPt.y) <= tolY;
                if (nearCycle) {
                    g_gapCycle.drilledOnLastUp = false;
                    bool currentIsGap = false;
                    const auto curHit = HitTestWorkspaceLayerImpl(
                        canvasX, canvasY, g_gapCycle.skippedStackIndices, &currentIsGap);
                    if (curHit && currentIsGap && curHit->stackIndex == g_gapCycle.lastSelectedStack) {
                        if (std::ranges::find(g_gapCycle.skippedStackIndices, curHit->stackIndex) ==
                            g_gapCycle.skippedStackIndices.end()) {
                            g_gapCycle.skippedStackIndices.push_back(curHit->stackIndex);
                        }
                        bool nextIsGap = false;
                        if (const auto nextHit = HitTestWorkspaceLayerImpl(
                                canvasX, canvasY, g_gapCycle.skippedStackIndices, &nextIsGap)) {
                            SelectUnifiedLayerByRef(*nextHit);
                            g_gapCycle.lastSelectedStack = nextHit->stackIndex;
                            g_gapCycle.revision = g_currentRevision;
                        } else {
                            g_gapCycle.Reset();
                        }
                    }
                    return 0;
                }
                g_gapCycle.Reset();
                if (const auto hit = HitTestWorkspaceLayer(canvasX, canvasY)) {
                    SelectUnifiedLayerByRef(*hit);
                }
            }
            if (g_editorMode == 0 && g_selectedLayer >= 0 &&
                static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
                const auto cap = TextVisualEditCapability(*g_doc, static_cast<size_t>(g_selectedLayer));
                if (cap && g_fontCatalogReady && g_textEdit && IsWindowEnabled(g_textEdit)) {
                    if (!IsWindowVisible(g_textEdit) && g_hwnd) Layout(g_hwnd);
                    SetFocus(g_textEdit);
                    SendMessageW(g_textEdit, EM_SETSEL, 0, -1);
                } else {
                    SetPsdOperationStatus(!cap ? cap.reason : L"系统字体目录尚未就绪，暂不能编辑文字内容。");
                }
            } else if (g_editorMode == 1 && g_selectedImageLayer >= 0 &&
                       static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
                SetImageContentAdjustMode(true);
            }
            return 0;
        }
        case WM_KEYDOWN: {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (wParam == VK_ESCAPE ||
                (wParam == VK_RETURN && PsdImageContentAdjustActive()) ||
                (ctrl && (wParam == 'Z' || wParam == 'Y' || wParam == 'S'))) {
                // Preview owns focus while manipulating a replacement image. Route
                // workspace-level commands back to the editor instead of silently
                // swallowing Esc/Enter/Undo/Redo/Save in this child HWND.
                if (g_hwnd) SendMessageW(g_hwnd, WM_KEYDOWN, wParam,
                    static_cast<LPARAM>((shift ? 1u : 0u) << 29));
                return 0;
            }
            if (!ctrl && g_workspaceTool == PsdWorkspaceTool::SelectMove &&
                !PsdImageContentAdjustActive() &&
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
            if (!ctrl && g_workspaceTool == PsdWorkspaceTool::SelectMove &&
                !PsdImageContentAdjustActive() && g_selectedLayer >= 0 &&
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

                if (g_workspaceTool == PsdWorkspaceTool::SelectMove && !PsdImageContentAdjustActive()) {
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
        case WM_ERASEBKGND:
            if (!qiewer::editorshell::HighContrastEnabled()) return 1;
            break;
        case TBM_SETPOS: {
            // Suppress ComCtl32's partial native-thumb invalidation/repaint, then
            // invalidate the full slider so the custom hover/press halo never smears.
            const LRESULT res = DefSubclassProc(hwnd, msg, FALSE, lParam);
            if (wParam) InvalidateRect(hwnd, nullptr, FALSE);
            return res;
        }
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
            InvalidateRect(hwnd, nullptr, FALSE);
            SendMessageW(g_hwnd, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, 0), reinterpret_cast<LPARAM>(hwnd));
            return 0;
        }
        case WM_MOUSEMOVE: {
            const bool hoverChanged = !GetPropW(hwnd, L"QiewerPsdSliderHover");
            if (hoverChanged) {
                SetPropW(hwnd, L"QiewerPsdSliderHover", reinterpret_cast<HANDLE>(1));
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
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
        }
        case WM_MOUSELEAVE:
            RemovePropW(hwnd, L"QiewerPsdSliderHover");
            InvalidateRect(hwnd, nullptr, FALSE);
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
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_CAPTURECHANGED:
            RemovePropW(hwnd, kPsdSliderDragProp);
            InvalidateRect(hwnd, nullptr, FALSE);
            if (hwnd == g_imageScaleTrack && g_imageInteractionBaseline &&
                (g_imageInteractionLayer == g_selectedImageLayer ||
                 g_imageInteractionLayer == GroupInteractionIdentity))
                CancelPsdImageInteraction();
            break;
        case WM_CANCELMODE:
            RemovePropW(hwnd, kPsdSliderDragProp);
            InvalidateRect(hwnd, nullptr, FALSE);
            if (hwnd == g_imageScaleTrack && g_imageInteractionBaseline &&
                (g_imageInteractionLayer == g_selectedImageLayer ||
                 g_imageInteractionLayer == GroupInteractionIdentity))
                CancelPsdImageInteraction();
            if (GetCapture() == hwnd) ReleaseCapture();
            break;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case WM_ENABLE:
        case WM_SHOWWINDOW:
            if (!wParam && GetPropW(hwnd, kPsdSliderDragProp)) {
                RemovePropW(hwnd, kPsdSliderDragProp);
                if (hwnd == g_imageScaleTrack && g_imageInteractionBaseline &&
                    (g_imageInteractionLayer == g_selectedImageLayer ||
                     g_imageInteractionLayer == GroupInteractionIdentity))
                    CancelPsdImageInteraction();
                if (GetCapture() == hwnd) ReleaseCapture();
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case WM_KEYDOWN: {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (wParam == VK_ESCAPE ||
                (wParam == VK_RETURN && PsdImageContentAdjustActive()) ||
                (ctrl && (wParam == 'Z' || wParam == 'Y' || wParam == 'S'))) {
                if (g_hwnd) SendMessageW(g_hwnd, WM_KEYDOWN, wParam, lParam);
                return 0;
            }
            break;
        }
        case WM_NCDESTROY:
            RemovePropW(hwnd, kPsdSliderDragProp);
            RemovePropW(hwnd, L"QiewerPsdSliderHover");
            RemoveWindowSubclass(hwnd, ImageScaleTrackSubclassProc, subclassId);
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}
