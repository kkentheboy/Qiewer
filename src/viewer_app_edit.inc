// PR01 ViewerApp physical split: private implementation fragment.
// Included inside class ViewerApp; this file is not an independent translation unit.

// PR01_MOVED: UpdateRedactControlText
    void UpdateRedactControlText() {
        // Fill and brush size are visual controls: a swatch and a real slider.
        // Keep captions empty so owner-draw never fights those compact visuals.
        if (redactFillButton_) SetControlTextIfChanged(redactFillButton_, L"");
        if (redactBrushSizeButton_) SetControlTextIfChanged(redactBrushSizeButton_, L"");
        if (redactFillButton_) InvalidateRect(redactFillButton_, nullptr, FALSE);
        if (redactBrushSizeButton_) InvalidateRect(redactBrushSizeButton_, nullptr, FALSE);
        UpdateAnnotationToolButtonCaptions();
    }

// PR01_MOVED: ShowRedactFillMenu
    void ShowRedactFillMenu() {
        if (!IsRedactMode() || !redactFillButton_ || editorAnnotationEraserMode_) return;
        if (FullEditorVisible() && !CurrentOperationGate().CanMutateImage().allowed) return;

        // Redact fill is a compact choice control, not a canvas-covering command
        // palette. Use the native popup-menu layout so DPI scaling stays compact
        // and Windows automatically keeps the list inside the current monitor.
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        // Menu presentation is read-only: never obtain mutable Session state here.
        const fasticc::AnnotationObject* selectedObject = nullptr;
        if (editorAnnotationMoveMode_ && editWorkspaceRuntime_.Active() && editorAnnotationSelectedId_ != 0u) {
            for (const auto& object : CurrentEditSessionState().annotation.objects) {
                if (object.id == editorAnnotationSelectedId_) {
                    selectedObject = &object;
                    break;
                }
            }
        }
        const auto currentEffect = selectedObject ? selectedObject->effect : redactEffect_;
        const auto append = [menu, currentEffect](UINT command, fasticc::RedactEffectKind kind, const wchar_t* label) {
            UINT flags = MF_STRING;
            if (currentEffect == kind) flags |= MF_CHECKED;
            AppendMenuW(menu, flags, command, label);
        };
        append(kRedactFillRed, fasticc::RedactEffectKind::SolidRed, L"红色");
        append(kRedactFillGreen, fasticc::RedactEffectKind::SolidGreen, L"绿色");
        append(kRedactFillBlack, fasticc::RedactEffectKind::SolidBlack, L"黑色");
        append(kRedactFillWhite, fasticc::RedactEffectKind::SolidWhite, L"白色");
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        append(kRedactFillMosaic, fasticc::RedactEffectKind::Mosaic, L"马赛克");
        append(kRedactFillBlur, fasticc::RedactEffectKind::Blur, L"模糊");

        RECT button{};
        GetWindowRect(redactFillButton_, &button);
        const UINT selected = fasticc::TrackTogglePopupMenuEx(
            menu,
            TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_RIGHTBUTTON,
            button.left, button.top, hwnd_, redactFillButton_, popupToggleGuard_);
        DestroyMenu(menu);
        if (selected != 0u) {
            SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(selected, 0), 0);
        }
    }

    double AnnotationBrushSourceDiameterFactor() const {
        fasticc::annotation_projection::Extent source{};
        const auto map=EditorAnnotationProjection(&source);
        if (!map.valid || !source.w || !source.h || !map.output.w || !map.output.h) return 0.0;
        const auto axes=map.CircleAxes(1.0,source);
        const double ax=std::hypot(axes.first.x*map.output.w,axes.first.y*map.output.h);
        const double ay=std::hypot(axes.second.x*map.output.w,axes.second.y*map.output.h);
        const double scale=std::min(ax,ay);
        return scale>1e-9 ? 2.0*std::min(map.output.w,map.output.h)/scale : 0.0;
    }

// PR01_MOVED: RedactBrushRadiusFromSlider
    float RedactBrushRadiusFromSlider(int value) const noexcept {
        const float t = static_cast<float>(std::clamp(value, kRedactBrushSliderMinimum, kRedactBrushSliderMaximum)) /
            static_cast<float>(kRedactBrushSliderMaximum - kRedactBrushSliderMinimum);
        // Exponential radius mapping gives the small-size end much finer control.
        // Radius is expressed as a fraction of the shorter displayed image edge.
        constexpr float kMinimumRadius = 0.00035f;
        constexpr float kMaximumRadius = 0.1200f;
        return kMinimumRadius * std::pow(kMaximumRadius / kMinimumRadius, t);
    }

// PR01_MOVED: SetRedactBrushDiameterPercent
    void SetRedactBrushDiameterPercent(int value) {
        const int clamped = std::clamp(value, kRedactBrushSliderMinimum, kRedactBrushSliderMaximum);
        if (editorAnnotationEraserMode_) {
            if (!CanEditAnnotationObjects() || redactGestureActive_ || editorAnnotationEraserDiameterPx_ == clamped + 1) return;
            editorAnnotationEraserDiameterPx_ = clamped + 1;
            SyncAnnotationEraserSizeText();
            if (redactBrushSizeScrubbing_) EnsureRedactBrushPreviewPoint();
            if (redactBrushSizeButton_) InvalidateRect(redactBrushSizeButton_, nullptr, FALSE);
            InvalidateImageViewport();
            return;
        }
        if (redactBrushDiameterPercent_ == clamped && redactBrushRadius_ > 0.0f) return;
        redactBrushDiameterPercent_ = clamped;
        redactBrushRadius_ = RedactBrushRadiusFromSlider(clamped);
        SyncAnnotationEraserSizeText();
        EnsureRedactBrushPreviewPoint();
        if (redactBrushSizeButton_) InvalidateRect(redactBrushSizeButton_, nullptr, FALSE);
        if (IsRedactMode() && redactTool_ == fasticc::RedactToolKind::Brush) InvalidateImageViewport();
    }

// PR01_MOVED: RedactBrushPercentFromSliderX
    int RedactBrushPercentFromSliderX(int x) const {
        if (!redactBrushSizeButton_) return ActiveRedactBrushSliderValue();
        RECT client{};
        GetClientRect(redactBrushSizeButton_, &client);
        const RECT track = RedactBrushTrackRect(client);
        if (track.right <= track.left) return ActiveRedactBrushSliderValue();
        const float t = std::clamp(
            static_cast<float>(x - track.left) / static_cast<float>(track.right - track.left), 0.0f, 1.0f);
        return kRedactBrushSliderMinimum + static_cast<int>(std::lround(
            t * static_cast<float>(kRedactBrushSliderMaximum - kRedactBrushSliderMinimum)));
    }

    static bool IsErasableAnnotationObject(const fasticc::AnnotationObject& object) noexcept {
        return object.enabled && !object.points.empty();
    }

    bool HasErasableEditorAnnotations() const noexcept {
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::Annotation ||
            !editWorkspaceRuntime_.Session().Active()) return false;
        const auto& objects = CurrentEditSessionState().annotation.objects;
        return std::any_of(objects.begin(), objects.end(), IsErasableAnnotationObject);
    }

    // Annotation coordinates are relative to the current render group's input,
    // not necessarily the disk image (a flattened history group may change size).
    fasticc::annotation_projection::Mapping EditorAnnotationProjection(
            fasticc::annotation_projection::Extent* sourcePixels = nullptr) const noexcept {
        using namespace fasticc::annotation_projection;
        const auto& original = editWorkspaceRuntime_.OriginalPreview();
        if (!original || !currentImage_ || !editWorkspaceRuntime_.Session().Active()) return {};
        const auto& state = CurrentEditSessionState();
        Extent input{original->width, original->height};
        Extent logical{original->outputWidth ? original->outputWidth :
                (original->sourceWidth ? original->sourceWidth : original->width),
            original->outputHeight ? original->outputHeight :
                (original->sourceHeight ? original->sourceHeight : original->height)};
        bool proxy=original->displayProxy;
        if (state.renderBaseState && !ReplayGroupInput(*state.renderBaseState,input,logical,proxy)) return {};
        if (sourcePixels) *sourcePixels=logical;
        auto result=Build(input,logical,IsFullResolution(input,logical,proxy),state.crop);
        if (result.output.w!=currentImage_->width || result.output.h!=currentImage_->height) result.valid=false;
        // Do not hit-test a new transform against a retained previous bitmap.
        if (annotationProjectionContext_==editWorkspaceRuntime_.ContextEpoch()) {
            if (!fasticc::CropStateEqual(annotationProjectionCrop_,state.crop) ||
                annotationProjectionBase_!=state.renderBaseState) result.valid=false;
        } else if (!state.crop.IsIdentity() || state.renderBaseState) result.valid=false;
        return result;
    }

    fasticc::annotation_projection::Extent EditorAnnotationSourcePixels() const noexcept {
        fasticc::annotation_projection::Extent size{};
        EditorAnnotationProjection(&size);
        return size;
    }

    bool AnnotationPointMappingSupported() const noexcept {
        return EditorAnnotationProjection().valid;
    }

    std::optional<fasticc::RedactPoint> EditorAnnotationUnproject(
            const fasticc::RedactPoint& p) const noexcept {
        const auto q=EditorAnnotationProjection().Unproject(p.u,p.v);
        if (!q) return std::nullopt;
        return fasticc::RedactPoint{static_cast<float>(q->x),static_cast<float>(q->y)};
    }

    D2D1_POINT_2F EditorAnnotationSourceToScreen(const fasticc::RedactPoint& p) const noexcept {
        const auto map=EditorAnnotationProjection();
        if (!map.valid) return D2D1::Point2F();
        const auto q=map.Project(p.u,p.v);
        const auto d=DestinationRect();
        return D2D1::Point2F(static_cast<float>(d.left+q.x*(d.right-d.left)),
            static_cast<float>(d.top+q.y*(d.bottom-d.top)));
    }

    static fasticc::annotation_raster::Shape EditorRasterShape(fasticc::RedactToolKind tool) noexcept {
        using S=fasticc::annotation_raster::Shape;
        return tool==fasticc::RedactToolKind::Rectangle?S::Rectangle:
            tool==fasticc::RedactToolKind::Lasso?S::Lasso:S::Brush;
    }

    bool CanEditAnnotationObjects() const {
        return HasErasableEditorAnnotations() && AnnotationPointMappingSupported() && FullEditorVisible() &&
            CurrentOperationGate().CanMutateImage().allowed;
    }

    // Do not clamp mouse samples to a hidden or cropped edge. A captured
    // pointer can move over the inspector even when the image extends behind it.
    std::optional<fasticc::RedactPoint> EditorEraserPointFromScreen(int x, int y) const {
        if (!AnnotationPointMappingSupported()) return std::nullopt;
        const RECT viewport = ImageViewportRect();
        if (x < viewport.left || x >= viewport.right || y < viewport.top || y >= viewport.bottom)
            return std::nullopt;
        const auto dest = DestinationRect();
        if (dest.right <= dest.left || dest.bottom <= dest.top) return std::nullopt;
        const auto p = RedactPointFromScreen(x, y, false);
        if (!p) return std::nullopt;
        if (!EditorAnnotationUnproject(*p)) return std::nullopt;
        return p;
    }

    fasticc::RedactEffectKind DisplayedEditorAnnotationEffect() const noexcept {
        const auto* selected = editorAnnotationMoveMode_ && editWorkspaceRuntime_.Active()
            ? EditorAnnotationById(editorAnnotationSelectedId_) : nullptr;
        return selected ? selected->effect : redactEffect_;
    }

    bool NormalizeEditorAnnotationTools() {
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::Annotation) return false;
        const auto* selected = EditorAnnotationById(editorAnnotationSelectedId_);
        if (editorAnnotationSelectedId_ != 0u && (!selected || !IsErasableAnnotationObject(*selected)))
            editorAnnotationSelectedId_ = 0u;
        if ((HasErasableEditorAnnotations() && AnnotationPointMappingSupported()) || (!editorAnnotationEraserMode_ && !editorAnnotationMoveMode_)) return false;
        if (editorAnnotationEraserMode_ && redactGestureActive_) ClearRedactGesture(false);
        CancelEditorAnnotationMove();
        EndRedactBrushSizeScrub();
        editorAnnotationEraserMode_ = false;
        editorAnnotationMoveMode_ = false;
        editorAnnotationSelectedId_ = 0u;
        redactBrushPreviewValid_ = false;
        SetCursor(LoadCursorW(nullptr, IDC_CROSS));
        UpdateAnnotationToolButtonCaptions();
        InvalidateImageViewport();
        return true;
    }

    void SetEditorAnnotationEraser() {
        if (!CanEditAnnotationObjects()) return;
        if (editorAnnotationEraserMode_) return;
        CancelEditorAnnotationMove();
        if (redactRightLoopTracking_) {
            redactRightLoopTracking_ = false;
            redactRightLoopTrail_.clear();
            EndPointerInteraction();
        }
        if (redactGestureActive_) ClearRedactGesture(false);
        EndRedactBrushSizeScrub();
        editorAnnotationMoveMode_ = false;
        editorAnnotationSelectedId_ = 0u;
        editorAnnotationEraserMode_ = true;
        editorAnnotationEraserWheelRemainder_ = 0;
        redactBrushPreviewValid_ = false;
        UpdateAnnotationToolButtonCaptions();
        LayoutToolbarButtons(); UpdateToolbarState(); InvalidateToolbarPanel(); InvalidateImageViewport();
    }

    void DrawEditorAnnotationEraserCircle(D2D1_POINT_2F center, ID2D1SolidColorBrush* brush) {
        fasticc::annotation_projection::Extent source{};
        const auto map=EditorAnnotationProjection(&source);
        if (!map.valid || !brush || !renderTarget_) return;
        const auto axes=map.CircleAxes(0.5*editorAnnotationEraserDiameterPx_,source);
        const auto d=DestinationRect();
        const double w=d.right-d.left,h=d.bottom-d.top;
        D2D1_POINT_2F prev=D2D1::Point2F(static_cast<float>(center.x+axes.first.x*w),
            static_cast<float>(center.y+axes.first.y*h));
        for (unsigned i=1u;i<=64u;++i) {
            const double angle=i*6.28318530717958647692/64.0;
            const double c=std::cos(angle),s=std::sin(angle);
            const auto p=D2D1::Point2F(static_cast<float>(center.x+(axes.first.x*c+axes.second.x*s)*w),
                static_cast<float>(center.y+(axes.first.y*c+axes.second.y*s)*h));
            renderTarget_->DrawLine(prev,p,brush,UiF(1.4f));prev=p;
        }
    }

    // Source-coordinate paths for the current erase gesture. Clear on every new
    // gesture; keep disjoint segments separate across out-of-canvas excursions.
    std::vector<std::vector<fasticc::RedactPoint>> editorAnnotationErasePaths_;

    std::vector<std::uint64_t> EditorAnnotationEraseHits(
        const std::vector<fasticc::RedactPoint>& renderedPath,
        const std::vector<std::uint64_t>* alreadyMarked = nullptr) {
        if (!editorAnnotationEraserMode_ || !HasErasableEditorAnnotations() || !AnnotationPointMappingSupported() || renderedPath.empty()) return {};
        const auto& state = CurrentEditSessionState();
        fasticc::annotation_projection::Extent source{};
        const auto map=EditorAnnotationProjection(&source);
        if (!map.valid) return {};
        const float radius = 0.5f * static_cast<float>(editorAnnotationEraserDiameterPx_);
        std::vector<fasticc::RedactPoint> path;
        path.reserve(renderedPath.size());
        for (const auto& p:renderedPath) {
            const auto q=map.Unproject(p.u,p.v);
            if (!q) return {}; // never bridge through background or clipped corners
            path.push_back({static_cast<float>(q->x),static_cast<float>(q->y)});
        }
        // Start a new path only on a new gesture, not on every initial miss.
        if (!alreadyMarked) editorAnnotationErasePaths_.clear();
        if (path.size()>1 && !editorAnnotationErasePaths_.empty() &&
            editorAnnotationErasePaths_.back().back().u==path.front().u &&
            editorAnnotationErasePaths_.back().back().v==path.front().v) {
            editorAnnotationErasePaths_.back().insert(editorAnnotationErasePaths_.back().end(),
                path.begin()+1,path.end());
        } else editorAnnotationErasePaths_.push_back(path);
        std::vector<std::uint64_t> hits;
        for (auto it = state.annotation.objects.rbegin(); it != state.annotation.objects.rend(); ++it) {
            if (!IsErasableAnnotationObject(*it)) continue;
            if (alreadyMarked && std::find(alreadyMarked->begin(),alreadyMarked->end(),it->id)!=alreadyMarked->end()) continue;
            const bool hit=fasticc::annotation_raster::EraseStrokeHits(EditorRasterShape(it->tool),
                it->points,source.w,source.h,it->brushRadius,it->erasures,path,radius);
            if (hit) hits.push_back(it->id);
        }
        return hits;
    }

    // One pure composition helper for transient preview and committed state.
    bool BuildEditorAnnotationEraseState(const std::vector<std::uint64_t>& hits,
        const std::vector<std::vector<fasticc::RedactPoint>>& paths,
        fasticc::AnnotationState& next) const {
        if (paths.empty() || hits.empty()) return false;
        const auto source=EditorAnnotationSourcePixels();
        if (!source.w||!source.h) return false;
        using namespace fasticc::annotation_raster;
        const float radius=0.5f*static_cast<float>(editorAnnotationEraserDiameterPx_);
        bool changed=false;
        for (const auto id:hits) {
            auto it=std::find_if(next.objects.begin(),next.objects.end(),[&](const auto& o){return o.id==id;});
            if (it==next.objects.end() || !IsErasableAnnotationObject(*it)) continue;
            const auto shape=EditorRasterShape(it->tool);
            const auto frame=ErasureFrame(shape,it->points,source.w,source.h,it->brushRadius);
            bool objectChanged=false;
            for (const auto& path:paths) {
                if (!EraseStrokeHits(shape,it->points,source.w,source.h,it->brushRadius,it->erasures,path,radius)) continue;
                it->erasures.push_back(LocalEraseStroke(frame,path,radius,source.w,source.h));
                objectChanged=changed=true;
            }
            if (objectChanged && !VisitVisibleRows(shape,it->points,source.w,source.h,it->brushRadius,
                    it->erasures,ImageClip(source.w,source.h),[](int,int,int){return true;}))
                next.Remove(id);
        }
        if (changed) ++next.revision;
        return changed;
    }

    bool editorAnnotationGesturePreviewDirty_ = false;
    bool editorAnnotationGesturePreviewActive_ = false;
    bool editorAnnotationGesturePreviewRestore_ = false;

    bool NeedsEditorAnnotationGesturePreview() const noexcept {
        return editorAnnotationEraserMode_ || redactTool_!=fasticc::RedactToolKind::Brush ||
            redactEffect_==fasticc::RedactEffectKind::Mosaic || redactEffect_==fasticc::RedactEffectKind::Blur;
    }

    bool BuildEditorAnnotationGesturePreviewState(fasticc::AnnotationState& next) {
        if (editorAnnotationEraserMode_)
            return BuildEditorAnnotationEraseState(editorAnnotationEraserPendingIds_,editorAnnotationErasePaths_,next);
        auto object=BuildCurrentAnnotationGestureObject();
        if (!object) return false;
        next.Add(std::move(*object));
        return true;
    }

    void PumpEditorAnnotationGesturePreview() {
        if (editorAnnotationGesturePreviewRestore_) {
            editorAnnotationGesturePreviewRestore_ = false;
            if (editWorkspaceRuntime_.Session().Active()) RefreshEditSessionPreview();
        }
        if (!editorAnnotationGesturePreviewDirty_ || pendingRestorePreviewToken_.generation != 0u) return;
        editorAnnotationGesturePreviewDirty_ = false;
        if (!IsRedactMode() || !redactGestureActive_ || !NeedsEditorAnnotationGesturePreview() ||
            editWorkspaceRuntime_.Session().StateVersion()!=redactGestureStartVersion_) return;
        if (editorAnnotationEraserMode_ && editorAnnotationEraserPendingIds_.empty()) {
            if (editorAnnotationGesturePreviewActive_) RefreshEditSessionPreview();
            return;
        }
        RefreshEditSessionPreview(true);
    }

    void QueueEditorAnnotationGesturePreview() {
        // Coalescing must not allow an older valid frame to land once the
        // pointer has crossed back into an invalid rectangle or an empty erase.
        if (editorAnnotationGesturePreviewActive_ &&
            (editorAnnotationEraserMode_ ? editorAnnotationEraserPendingIds_.empty() :
                redactTool_ == fasticc::RedactToolKind::Rectangle && !BuildCurrentAnnotationGestureObject())) {
            RetireEditorAnnotationGesturePreview();
            return;
        }
        editorAnnotationGesturePreviewDirty_ = true;
        PumpEditorAnnotationGesturePreview();
    }

    void RetireEditorAnnotationGesturePreview() noexcept {
        editorAnnotationGesturePreviewDirty_ = false;
        lastPresentedAnnotationGesturePreview_ = {};
        if (!editorAnnotationGesturePreviewActive_) return;
        editorAnnotationGesturePreviewActive_ = false;
        editWorkspaceRuntime_.CancelPreviewRequest();
        pendingRestorePreviewToken_ = {};
        editorAnnotationGesturePreviewRestore_ = true;
        // Reuse the existing preview dispatch, not another worker or cache.
        if (hwnd_ && !shuttingDown_.load(std::memory_order_acquire))
            PostMessageW(hwnd_,kMessageRestorePreviewReady,0,0);
    }

    void CommitEditorAnnotationEraseHits(const std::vector<std::uint64_t>& hits, std::uint64_t expectedVersion) {
        if (hits.empty() || !editorAnnotationEraserMode_ || !CanEditAnnotationObjects() ||
            editWorkspaceRuntime_.Session().StateVersion() != expectedVersion) return;
        for (const auto id : hits) {
            const auto* object = EditorAnnotationById(id);
            if (!object || !IsErasableAnnotationObject(*object)) return;
        }
        auto paths=std::move(editorAnnotationErasePaths_);
        editorAnnotationErasePaths_.clear();
        auto next=CurrentEditSessionState().annotation;
        if (!BuildEditorAnnotationEraseState(hits,paths,next)) return;
        editWorkspaceRuntime_.Session().State().annotation=std::move(next);
        editorAnnotationSelectedId_ = 0u;
        editWorkspaceRuntime_.Session().Checkpoint(L"橡皮擦：局部擦除批注");
        dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        RefreshEditSessionPreview(); UpdateToolbarState(); UpdateTitle();
        InvalidateImageViewport();
    }

    void ApplyEditorAnnotationEraseGesture(const std::vector<fasticc::RedactPoint>& renderedPath) {
        if (!editorAnnotationEraserMode_ || !CanEditAnnotationObjects() || renderedPath.empty()) return;
        const auto version = editWorkspaceRuntime_.Session().StateVersion();
        CommitEditorAnnotationEraseHits(EditorAnnotationEraseHits(renderedPath), version);
    }

    int ActiveRedactBrushSliderValue() const noexcept {
        return editorAnnotationEraserMode_ ? editorAnnotationEraserDiameterPx_ - 1 : redactBrushDiameterPercent_;
    }

    RECT RedactBrushTrackRect(const RECT& bounds) const noexcept {
        const auto span = fasticc::BuildParameterTrackSpan(
            static_cast<int>(bounds.right - bounds.left), 0, Ui(10), Ui(10), Ui(10));
        if (span.right <= span.left || bounds.bottom <= bounds.top) return {};
        return RECT{bounds.left + span.left, bounds.top, bounds.left + span.right, bounds.bottom};
    }

    int CurrentAnnotationDiameterPixels() const {
        if (editorAnnotationEraserMode_) return editorAnnotationEraserDiameterPx_;
        const double factor=AnnotationBrushSourceDiameterFactor();
        return factor>0.0 ? static_cast<int>(std::lround(std::clamp(factor*redactBrushRadius_,1.0,32768.0))) : 1;
    }

    // Share the existing number edit for original-pixel brush and eraser size.
    void SyncAnnotationEraserSizeText() {
        if (redactEraserSizeEdit_)
            SetControlTextIfChanged(redactEraserSizeEdit_,std::to_wstring(CurrentAnnotationDiameterPixels()));
    }

    void SetAnnotationBrushDiameterPixels(long requested) {
        if (redactGestureActive_ || editorAnnotationMoveMode_ || editorAnnotationEraserMode_ ||
            !IsRedactMode() || redactTool_!=fasticc::RedactToolKind::Brush) return;
        if (FullEditorVisible() && !CurrentOperationGate().CanMutateImage().allowed) return;
        const double factor=AnnotationBrushSourceDiameterFactor();
        if (!(factor>0.0)) return;
        const double maxPx=std::max(1.0,std::floor(factor*0.12));
        const double diameter=std::clamp(static_cast<double>(requested),1.0,std::min(32768.0,maxPx));
        redactBrushRadius_=static_cast<float>(std::min(0.12,diameter/factor));
        const double lo=RedactBrushRadiusFromSlider(kRedactBrushSliderMinimum);
        const double hi=RedactBrushRadiusFromSlider(kRedactBrushSliderMaximum);
        const double ratio=std::clamp(std::log(std::max<double>(redactBrushRadius_,lo)/lo)/std::log(hi/lo),0.0,1.0);
        redactBrushDiameterPercent_=static_cast<int>(std::lround(kRedactBrushSliderMinimum+
            ratio*(kRedactBrushSliderMaximum-kRedactBrushSliderMinimum)));
        SyncAnnotationEraserSizeText();
        EnsureRedactBrushPreviewPoint();
        if (redactBrushSizeButton_) InvalidateRect(redactBrushSizeButton_,nullptr,FALSE);
        InvalidateImageViewport();
    }

    void CommitAnnotationEraserSizeInput() {
        if (!redactEraserSizeEdit_) return;
        if (!redactGestureActive_) {
            wchar_t buffer[16]{};
            const int count=GetWindowTextW(redactEraserSizeEdit_,buffer,static_cast<int>(std::size(buffer)));
            if (editorAnnotationEraserMode_ && CanEditAnnotationObjects()) {
                const int diameter=fasticc::annotation_geometry::ParseEraserDiameter(buffer,
                    static_cast<std::size_t>(std::max(0,count)),editorAnnotationEraserDiameterPx_);
                SetRedactBrushDiameterPercent(diameter-1);
            } else if (count>0) {
                wchar_t* end=nullptr;
                const long requested=wcstol(buffer,&end,10);
                // Blur also follows Escape. An unchanged rounded label must
                // not quantize the fractional radius selected on the slider.
                if (end == buffer + count && requested != CurrentAnnotationDiameterPixels())
                    SetAnnotationBrushDiameterPixels(requested);
            }
        }
        SyncAnnotationEraserSizeText();
    }

    static LRESULT CALLBACK AnnotationEraserSizeSubclassProc(HWND control, UINT message,
        WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data) {
        auto* app = reinterpret_cast<ViewerApp*>(data);
        if (message == WM_GETDLGCODE)
            return DefSubclassProc(control,message,wParam,lParam) | DLGC_WANTALLKEYS;
        if (app && message == WM_KEYDOWN) {
            if (wParam == VK_RETURN || wParam == VK_ESCAPE) {
                if (wParam == VK_RETURN) app->CommitAnnotationEraserSizeInput();
                else app->SyncAnnotationEraserSizeText();
                SetFocus(app->hwnd_);
                return 0;
            }
            if (wParam == VK_UP || wParam == VK_DOWN) {
                app->CommitAnnotationEraserSizeInput();
                const int step = (GetKeyState(VK_SHIFT)&0x8000) ? 10 : 1;
                if (!app->redactGestureActive_) {
                    if (app->editorAnnotationEraserMode_ && app->CanEditAnnotationObjects())
                        app->SetRedactBrushDiameterPercent(app->ActiveRedactBrushSliderValue()+(wParam==VK_UP?step:-step));
                    else app->SetAnnotationBrushDiameterPixels(app->CurrentAnnotationDiameterPixels()+(wParam==VK_UP?step:-step));
                }
                return 0;
            }
        }
        if (message == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE)) return 0;
        if (message == WM_NCDESTROY) RemoveWindowSubclass(control,AnnotationEraserSizeSubclassProc,id);
        return DefSubclassProc(control,message,wParam,lParam);
    }

    void UpdateAnnotationToolButtonCaptions() {
        // Selection is represented by the existing owner-drawn checked background,
        // not a suffix which makes the four equal-width buttons clip at narrow DPI.
        SetControlTextIfChanged(redactRectButton_, L"矩形");
        SetControlTextIfChanged(redactLassoButton_, L"套索");
        SetControlTextIfChanged(redactBrushButton_, L"画笔");
        SetControlTextIfChanged(redactEraserButton_, L"橡皮擦");
        SetControlTextIfChanged(editorAnnotationMoveButton_, L"移动对象");
    }

// PR01_MOVED: SetRedactTool
    void SetRedactTool(fasticc::RedactToolKind tool) {
        if (!IsRedactMode()) return;
        if (FullEditorVisible() && !CurrentOperationGate().CanMutateImage().allowed) return;
        if (redactRightLoopTracking_) {
            redactRightLoopTracking_ = false;
            redactRightLoopTrail_.clear();
            EndPointerInteraction();
        }
        const bool leavingMoveMode = editorAnnotationMoveMode_;
        const bool leavingEraserMode = editorAnnotationEraserMode_;
        if (leavingMoveMode) {
            CancelEditorAnnotationMove();
            editorAnnotationMoveMode_ = false;
            editorAnnotationSelectedId_ = 0u;
        }
        if (leavingEraserMode) {
            EndRedactBrushSizeScrub();
            editorAnnotationEraserMode_ = false;
            redactBrushPreviewValid_ = false;
        }
        if (redactTool_ == tool && !leavingMoveMode && !leavingEraserMode) {
            UpdateAnnotationToolButtonCaptions();
            return;
        }
        // Discard an unfinished gesture before changing the tool interpreting its points.
        if (redactGestureActive_) ClearRedactGesture(false);
        redactTool_ = tool;
        UpdateAnnotationToolButtonCaptions();
        EndRedactBrushSizeScrub();
        if (tool == fasticc::RedactToolKind::Brush) EnsureRedactBrushPreviewPoint();
        for (HWND control : {redactRectButton_, redactLassoButton_, redactBrushButton_, redactEraserButton_, redactBrushSizeButton_, editorAnnotationMoveButton_}) {
            if (!control) continue;
            SendMessageW(control, BM_SETSTATE, FALSE, 0);
            RedrawWindow(control, nullptr, nullptr,
                RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
        }
        LayoutToolbarButtons();
        UpdateToolbarState();
        InvalidateToolbarPanel();
        InvalidateImageViewport();
    }

// PR01_MOVED: EnsureRedactBrushPreviewPoint
    void EnsureRedactBrushPreviewPoint() {
        const D2D1_RECT_F destination = DestinationRect();
        if (destination.right <= destination.left || destination.bottom <= destination.top) return;
        redactBrushPreviewPoint_ = D2D1::Point2F(
            (destination.left + destination.right) * 0.5f,
            (destination.top + destination.bottom) * 0.5f);
        redactBrushPreviewValid_ = true;
    }

// PR01_MOVED: BeginRedactBrushSizeScrub
    void BeginRedactBrushSizeScrub(int x) {
        if (!redactBrushSizeButton_ || !IsWindowEnabled(redactBrushSizeButton_) ||
            !IsWindowVisible(redactBrushSizeButton_) || !IsRedactMode() || editorAnnotationMoveMode_ ||
            (editorAnnotationEraserMode_ ? (!CanEditAnnotationObjects() || redactGestureActive_) : redactTool_ != fasticc::RedactToolKind::Brush)) return;
        RECT client{};
        GetClientRect(redactBrushSizeButton_, &client);
        const RECT track = RedactBrushTrackRect(client);
        if (track.right <= track.left) return;
        SetFocus(redactBrushSizeButton_);
        SetCapture(redactBrushSizeButton_);
        if (GetCapture() != redactBrushSizeButton_) return;
        redactBrushSizeScrubbing_ = true;
        EnsureRedactBrushPreviewPoint();
        SetRedactBrushDiameterPercent(RedactBrushPercentFromSliderX(x));
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        InvalidateImageViewport();
    }

// PR01_MOVED: UpdateRedactBrushSizeScrub
    void UpdateRedactBrushSizeScrub(int x) {
        if (!redactBrushSizeScrubbing_ || GetCapture() != redactBrushSizeButton_ ||
            !IsWindowEnabled(redactBrushSizeButton_) || !IsWindowVisible(redactBrushSizeButton_)) return;
        SetRedactBrushDiameterPercent(RedactBrushPercentFromSliderX(x));
    }

// PR01_MOVED: EndRedactBrushSizeScrub
    void EndRedactBrushSizeScrub(bool releaseCapture = true) {
        if (!redactBrushSizeScrubbing_) return;
        redactBrushSizeScrubbing_ = false;
        if (editorAnnotationEraserMode_) redactBrushPreviewValid_ = false;
        if (releaseCapture && GetCapture() == redactBrushSizeButton_) ReleaseCapture();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        if (redactBrushSizeButton_) InvalidateRect(redactBrushSizeButton_, nullptr, FALSE);
        InvalidateImageViewport();
    }

// PR01_MOVED: EnsureRedactControls
    void EnsureRedactControls() {
        if (redactExitButton_) return;
        // Initialize the first-use tool settings through the same slider mapping
        // as subsequent user changes; a ~1 MP image needs a genuinely fine pen.
        redactEffect_ = fasticc::RedactEffectKind::SolidRed;
        redactBrushDiameterPercent_ = 60;
        redactBrushRadius_ = RedactBrushRadiusFromSlider(redactBrushDiameterPercent_);
        redactExitButton_ = CreateOwnerButton(L"取消", kButtonRedactExit, 50);
        redactConfirmButton_ = CreateOwnerButton(L"应用", kButtonRedactConfirm, 54);
        redactFillButton_ = CreateOwnerButton(L"", kButtonRedactFill, 48);
        redactRectButton_ = CreateOwnerButton(L"选框", kButtonRedactRect, 52);
        redactLassoButton_ = CreateOwnerButton(L"套索", kButtonRedactLasso, 52);
        redactBrushButton_ = CreateOwnerButton(L"画笔", kButtonRedactBrush, 52);
        redactEraserButton_ = CreateOwnerButton(L"橡皮擦", kEditorAnnotationEraser, 52);
        SetControlEnabledIfChanged(redactEraserButton_, false);
        redactBrushSizeButton_ = CreateOwnerButton(L"", kButtonRedactBrushSize, 118);
        redactEraserSizeEdit_ = CreateWindowExW(0,L"EDIT",L"12",
            WS_CHILD|WS_TABSTOP|ES_NUMBER|ES_RIGHT|ES_AUTOHSCROLL,
            0,0,Ui(56),Ui(qiewer::editorshell::kInputHeight),hwnd_,reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditAnnotationEraserSize)),instance_,nullptr);
        if (redactEraserSizeEdit_) {
            SendMessageW(redactEraserSizeEdit_,EM_SETLIMITTEXT,5,0);
            fasticc::MakeEditControlVerticallyCentered(redactEraserSizeEdit_);
            fasticc::EnableCenteredEditRoundedBorder(redactEraserSizeEdit_);
            fasticc::SetCenteredEditRoundedBorderBaseColor(redactEraserSizeEdit_,RGB(255,255,255));
            SetWindowSubclass(redactEraserSizeEdit_,AnnotationEraserSizeSubclassProc,
                kEditAnnotationEraserSize,reinterpret_cast<DWORD_PTR>(this));
            SyncAnnotationEraserSizeText();
            SetControlEnabledIfChanged(redactEraserSizeEdit_,false);
            AddToolbarTooltip(redactEraserSizeEdit_,L"笔尖直径（原图像素）：输入数字后回车确认，Esc 取消");
        }
        ApplyToolbarFonts();
        AddToolbarTooltip(redactExitButton_, L"取消本次批注打码；已有修改时先确认是否放弃");
        AddToolbarTooltip(redactConfirmButton_, L"应用本次批注打码并返回浏览；不会直接覆盖原文件");
        AddToolbarTooltip(redactFillButton_, L"颜色/填充类型：红、绿、黑、白、马赛克或模糊");
        AddToolbarTooltip(redactRectButton_, L"选框：拖出矩形批注区域");
        AddToolbarTooltip(redactLassoButton_, L"套索：拖动圈出任意批注区域");
        AddToolbarTooltip(redactBrushButton_, L"画笔：拖动涂抹批注区域");
        AddToolbarTooltip(redactEraserButton_, L"橡皮擦：擦除经过的笔迹区域，保留其余部分，可撤销");
        AddToolbarTooltip(redactBrushSizeButton_, L"画笔大小：拖动滑块或滚轮细调；拖动滑块时在画面中心预览画笔直径");
        UpdateRedactControlText();
    }

    bool FullEditorVisible() const noexcept {
        return editWorkspaceRuntime_.Active() && editorPresentation_ == EditorPresentation::FullEditor;
    }

    // The quick resize surface is an existing editor presentation, not a
    // second workspace/session. Only its Inspector is exposed.
    bool QuickResizeInspectorVisible() const noexcept {
        return editWorkspaceRuntime_.Active() && editorPresentation_ == EditorPresentation::QuickOverlay &&
            quickEditAction_ == QuickEditAction::Resize && editActiveTool_ == fasticc::EditTool::CropTransform;
    }

    bool EditorInspectorSurfaceVisible() const noexcept {
        return FullEditorVisible() || QuickResizeInspectorVisible();
    }

    void EnsureEditorExitControl() {
        if (!editorExitButton_) editorExitButton_ = CreateOwnerButton(L"退出", kEditorExit, 54);
    }

    void EnsureEditorRecoveryControl() {
        if (!editorRecoveryButton_) editorRecoveryButton_ = CreateOwnerButton(L"完整编辑", kEditorRecovery, 70);
    }

    bool PromoteQuickEditor() {
        if (!editWorkspaceRuntime_.Active() || QuickResizeInspectorVisible() || editWorkspaceRuntime_.SaveBusy() ||
            editCommitCoordinator_.Active() || !CurrentOperationGate().CanMutateImage().allowed) return false;
        // Presentation only: the same source, Session/history and revision survive.
        const auto enterRect = CurrentNormalRectVisual(DestinationRect());
        quickEditAction_ = QuickEditAction::None;
        editorPresentation_ = EditorPresentation::FullEditor;
        if (editActiveTool_ == fasticc::EditTool::None) editActiveTool_ = fasticc::EditTool::ColorAdjustment;
        editorInspectorVisible_ = true;
        editorInspectorScrollOffset_ = editorToolScrollOffsets_[static_cast<std::size_t>(editActiveTool_)];
        EnsureEditorWorkspaceControls();
        fitMode_ = true; panX_ = 0.0f; panY_ = 0.0f;
        StartNormalRectVisualAnimation(enterRect, 280u);
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    void ShowQuickEditorMenu() {
        if (!editWorkspaceRuntime_.Active()) return;
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        const bool mutate = CurrentOperationGate().CanMutateImage().allowed && !editCommitCoordinator_.Active();
        const bool commit = CurrentOperationGate().CanCommit().allowed;
        HMENU file = CreatePopupMenu(), edit = CreatePopupMenu(), view = CreatePopupMenu();
        if (!file || !edit || !view) {
            if (file) DestroyMenu(file); if (edit) DestroyMenu(edit); if (view) DestroyMenu(view);
            DestroyMenu(menu); return;
        }
        AppendMenuW(file, MF_STRING | (commit && editWorkspaceRuntime_.Session().HasUnsavedChanges() ? 0 : MF_GRAYED), kEditorSave, L"保存	Ctrl+S");
        AppendMenuW(file, MF_STRING | (commit ? 0 : MF_GRAYED), kEditorSaveCopy, L"保存副本…");
        if (!lastEditCopyOutputPath_.empty()) {
            AppendMenuW(file, MF_STRING, kContextRevealLastEditCopy, L"打开最近保存副本所在位置");
        }
        if (HMENU defaultFormatMenu = CreatePopupMenu()) {
            const int currentPref = std::clamp(settings_.editDefaultSaveFormat, 0, fasticc::kEditDefaultSaveFormatMax);
            AppendMenuW(defaultFormatMenu, MF_STRING | (currentPref == 0 ? MF_CHECKED : 0),
                kEditorDefaultCopyFormatBase, L"自动（跟随设置）");
            for (const auto& info : fasticc::kSaveCopyFormats) {
                AppendMenuW(defaultFormatMenu,
                    MF_STRING | (currentPref == info.preferenceValue ? MF_CHECKED : 0),
                    kEditorDefaultCopyFormatBase + static_cast<UINT>(info.preferenceValue),
                    info.label);
            }
            AppendMenuW(file, MF_POPUP, reinterpret_cast<UINT_PTR>(defaultFormatMenu), L"副本默认格式");
        }
        AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(file, MF_STRING | (mutate ? 0 : MF_GRAYED), kEditorExit, L"退出编辑	Esc");
        AppendMenuW(edit, MF_STRING | (mutate && editWorkspaceRuntime_.Session().CanUndo() ? 0 : MF_GRAYED), kEditorUndo, L"撤回	Ctrl+Z");
        AppendMenuW(edit, MF_STRING | (mutate && editWorkspaceRuntime_.Session().CanRedo() ? 0 : MF_GRAYED), kEditorRedo, L"重做	Ctrl+Shift+Z");
        if (!FullEditorVisible()) AppendMenuW(edit, MF_STRING | (mutate ? 0 : MF_GRAYED), kButtonAutoOptimize, L"打开完整编辑");
        AppendMenuW(view, MF_STRING, kEditorFit, L"适应窗口");
        AppendMenuW(view, MF_STRING, kEditorActual, L"100%");
        AppendMenuW(view, MF_STRING | (editEffectsHidden_ ? MF_CHECKED : 0),
            kEditorToggleOriginal, editEffectsHidden_ ? L"查看编辑结果" : L"查看原图");
        if (editActiveTool_ == fasticc::EditTool::CropTransform) {
            AppendMenuW(edit, MF_STRING | (mutate && HasAppliedEditorCrop() ? 0 : MF_GRAYED),
                kEditorClearAppliedCrop, L"清除已应用裁剪");
        }
        if (FullEditorVisible()) {
            AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(view, MF_STRING, kEditorInspector, L"显示/收起参数");
            AppendMenuW(view, MF_STRING | (editorHistoryVisible_ ? MF_CHECKED : 0), kEditorHistory, L"历史记录");
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"文件");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(edit), L"编辑");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"视图");
        RECT button{}; GetWindowRect(editorRecoveryButton_, &button);
        const UINT command = fasticc::TrackTogglePopupMenuEx(
            menu, TPM_RIGHTBUTTON, button.left, button.bottom,
            hwnd_, editorRecoveryButton_, popupToggleGuard_);
        DestroyMenu(menu);
        if (command) SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(command, BN_CLICKED), 0);
    }

    fasticc::EditorShellLayout CurrentEditorShellLayout() const {
        RECT client{}; GetClientRect(hwnd_, &client);
        const LONG topOffset = std::min<LONG>(client.bottom, CustomTitleBarHeightPx());
        fasticc::EditorShellLayoutInput input{};
        input.client = {static_cast<float>(client.left), static_cast<float>(client.top + topOffset),
            static_cast<float>(client.right), static_cast<float>(client.bottom)};
        input.uiScale = UiF(1.0f);
        input.railWidthDip = QuickResizeInspectorVisible() ? 0.0f : qiewer::editorshell::kRailWidth;
        input.inspectorWidthDip = qiewer::editorshell::kInspectorWidth;
        input.minimumInspectorWidthDip = qiewer::editorshell::kRightPanelMinimumWidth;
        input.bottomHeightDip = QuickResizeInspectorVisible() ? 0.0f : qiewer::editorshell::kBottomPanelHeight;
        // Full Editor reserves the right side even before a tool is selected.
        // Toggling parameter content never changes the central opening.
        input.inspectorVisible = true;
        input.historyVisible = !QuickResizeInspectorVisible();
        input.historyCollapsed = !editorHistoryVisible_;
        input.historyHeightDip = editorHistoryHeightDip_;
        return fasticc::BuildEditorShellLayout(input);
    }

    fasticc::RecipeDimensions EditorTransformOriginalLogicalDimensions() const noexcept {
        const auto& source=editWorkspaceRuntime_.OriginalPreview();
        if (!source) return {};
        return {source->outputWidth ? source->outputWidth : (source->sourceWidth ? source->sourceWidth : source->width),
            source->outputHeight ? source->outputHeight : (source->sourceHeight ? source->sourceHeight : source->height)};
    }

    fasticc::RecipeDimensions EditorTransformGroupSourceDimensions() const noexcept {
        if (!editWorkspaceRuntime_.Session().Active()) return {};
        return fasticc::ResolveRenderGroupInputDimensions(
            EditorTransformOriginalLogicalDimensions(), CurrentEditSessionState());
    }

    fasticc::EditorInspectorLayout CurrentEditorInspectorLayout(const fasticc::EditorShellLayout& shell) const {
        fasticc::EditorInspectorLayoutInput input{};
        input.shell = shell;
        input.tool = editActiveTool_;
        input.uiScale = UiF(1.0f);
        input.scrollOffsetPx = editorInspectorScrollOffset_;
        input.contentMarginDip = qiewer::editorshell::kMargin;
        input.rowHeightDip = kButtonSize;
        input.annotationBrushActive = redactTool_ == fasticc::RedactToolKind::Brush;
        input.annotationMoveMode = editorAnnotationMoveMode_;
        input.annotationEraserActive = editorAnnotationEraserMode_ && HasErasableEditorAnnotations();
        input.cropTransformMode = editorTransformSubMode_;
        input.cropTransformSingleMode = QuickResizeInspectorVisible();
        input.cropTransformResizeNeedsFitChoice = CurrentTransformResizeNeedsFitChoice();
        input.cropTransformResizeContain =
            editorTransformResizeFitMode_ == fasticc::CanvasResizeFitMode::Contain;
        if (editActiveTool_ == fasticc::EditTool::CropTransform && editWorkspaceRuntime_.Active()) {
            const auto source = editWorkspaceRuntime_.OriginalPreview();
            if (source) {
                const auto dimensions = SourceDimensionsForImage(*source);
                input.transformOriginalDimensions = {dimensions.first, dimensions.second};
                input.transformOriginalDpi = editSourceDpi_ >= 1u && editSourceDpi_ <= 2400u
                    ? editSourceDpi_ : 72u;
                auto projected = EditorCropOrientation();
                bool validProjection = true;
                const auto sourceDimensions = EditorTransformGroupSourceDimensions();
                if (editorTransformSubMode_ == fasticc::CropTransformSubMode::FixedSize ||
                    editorTransformSubMode_ == fasticc::CropTransformSubMode::ExpandMargins) {
                    const auto draft = ProjectCurrentEditorCanvasTransform();
                    validProjection = draft.has_value();
                    if (draft) projected = *draft;
                } else if (CropOverlayInteractive() && cropHasSelection_ && currentImage_ &&
                    currentImage_->width && currentImage_->height) {
                    const auto crop = EditorCropOverlayProposal();
                    const auto draft = fasticc::ProjectCanvasCropDraft(sourceDimensions, crop,
                        crop.left, crop.top, crop.right, crop.bottom, crop.rotationDegrees, 1.0);
                    validProjection = draft.has_value();
                    if (draft) projected = *draft;
                }
                if (validProjection) {
                    input.transformOutputDpi = projected.outputDpi ? projected.outputDpi : input.transformOriginalDpi;
                    input.transformOutputDimensions = fasticc::ResolveCropOutputDimensions(
                        sourceDimensions.width, sourceDimensions.height, projected);
                }
            }
        }
        for (std::size_t i = 1; i < editorParameterWidgets_.size(); ++i)
            input.expandedParameters[i] = editorParameterWidgets_[i].expanded;
        return fasticc::BuildEditorInspectorLayout(input);
    }

    HWND ShowEditorInspectorHandoffCover(const RECT& area) {
        if (!hwnd_ || !IsWindow(hwnd_) || !IsWindowVisible(hwnd_) ||
            windowMinimized_ || usingFlipModelPipeline_ || ControlledGuiValidationMode()) {
            return nullptr;
        }
        const int width = area.right - area.left;
        const int height = area.bottom - area.top;
        if (width <= 0 || height <= 0) return nullptr;

        POINT screenPos{area.left, area.top};
        if (!ClientToScreen(hwnd_, &screenPos)) return nullptr;

        HDC srcDc = GetDCEx(hwnd_, nullptr, DCX_CACHE);
        if (!srcDc) return nullptr;
        HDC memDc = CreateCompatibleDC(srcDc);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width;
        bmi.bmiHeader.biHeight = -height;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP dib = memDc ? CreateDIBSection(srcDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        HGDIOBJ oldBmp = (memDc && dib) ? SelectObject(memDc, dib) : nullptr;
        HWND cover = nullptr;
        if (oldBmp && oldBmp != HGDI_ERROR && bits &&
            BitBlt(memDc, 0, 0, width, height, srcDc, area.left, area.top, SRCCOPY)) {
            GdiFlush();
            auto* pixels = static_cast<std::uint32_t*>(bits);
            const std::size_t count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
            for (std::size_t i = 0u; i < count; ++i) {
                pixels[i] |= 0xFF000000u;
            }
            cover = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                L"STATIC", nullptr, WS_POPUP,
                screenPos.x, screenPos.y, width, height,
                hwnd_, nullptr, instance_, nullptr);
            if (cover) {
                POINT srcPt{};
                SIZE sz{width, height};
                BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
                if (UpdateLayeredWindow(cover, nullptr, &screenPos, &sz, memDc, &srcPt, 0, &blend, ULW_ALPHA)) {
                    ShowWindow(cover, SW_SHOWNOACTIVATE);
                    DwmFlush();
                } else {
                    DestroyWindow(cover);
                    cover = nullptr;
                }
            }
        }
        if (memDc) {
            if (oldBmp && oldBmp != HGDI_ERROR) SelectObject(memDc, oldBmp);
            DeleteDC(memDc);
        }
        if (dib) DeleteObject(dib);
        ReleaseDC(hwnd_, srcDc);
        return cover;
    }

    bool editorLayoutRedrawBarrierActive_ = false;
    bool editorImmediatePresentRequested_ = false;
    struct ScopedEditorLayoutRedraw {
        ViewerApp* app = nullptr;
        bool active = false;
        bool fullRedraw = false;
        RECT initialDirty{};
        HWND handoffCover = nullptr;
        explicit ScopedEditorLayoutRedraw(ViewerApp* owner = nullptr, bool full = false, bool useCover = false) noexcept
            : app(owner), fullRedraw(full) {
            if (app && !app->editorLayoutRedrawBarrierActive_ && !app->inPaint_ &&
                app->EditorInspectorSurfaceVisible() && app->hwnd_ && IsWindow(app->hwnd_) &&
                IsWindowVisible(app->hwnd_)) {
                const auto shell = app->CurrentEditorShellLayout();
                initialDirty = RECT{
                    static_cast<LONG>(std::floor(std::min(shell.inspector.left, shell.history.left))),
                    static_cast<LONG>(std::floor(shell.inspector.top)),
                    static_cast<LONG>(std::ceil(std::max(shell.inspector.right, shell.history.right))),
                    static_cast<LONG>(std::ceil(std::max(shell.inspector.bottom, shell.history.bottom)))};
                if (useCover && !full) {
                    handoffCover = app->ShowEditorInspectorHandoffCover(initialDirty);
                }
                app->editorLayoutRedrawBarrierActive_ = true;
                active = true;
            }
        }
        ~ScopedEditorLayoutRedraw() {
            if (!active || !app) {
                if (handoffCover && IsWindow(handoffCover)) DestroyWindow(handoffCover);
                return;
            }
            app->editorLayoutRedrawBarrierActive_ = false;
            if (!app->EditorInspectorSurfaceVisible() || !app->hwnd_ || !IsWindow(app->hwnd_) ||
                !IsWindowVisible(app->hwnd_) || app->inPaint_) {
                if (handoffCover && IsWindow(handoffCover)) DestroyWindow(handoffCover);
                return;
            }
            if (app->usingFlipModelPipeline_) app->SyncD2dCanvasRegion();
            if (fullRedraw) {
                RedrawWindow(app->hwnd_, nullptr, nullptr,
                    RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
                if (handoffCover && IsWindow(handoffCover)) {
                    GdiFlush();
                    DwmFlush();
                    DestroyWindow(handoffCover);
                }
                return;
            }
            const auto shell = app->CurrentEditorShellLayout();
            const RECT postDirty{
                static_cast<LONG>(std::floor(std::min(shell.inspector.left, shell.history.left))),
                static_cast<LONG>(std::floor(shell.inspector.top)),
                static_cast<LONG>(std::ceil(std::max(shell.inspector.right, shell.history.right))),
                static_cast<LONG>(std::ceil(std::max(shell.inspector.bottom, shell.history.bottom)))};
            RECT dirty{};
            UnionRect(&dirty, &initialDirty, &postDirty);
            RedrawWindow(app->hwnd_, &dirty, nullptr,
                RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
            if (handoffCover && IsWindow(handoffCover)) {
                GdiFlush();
                DwmFlush();
                DestroyWindow(handoffCover);
            }
        }
    };

    void ScrollEditorInspector(float delta) {
        if (!EditorInspectorSurfaceVisible()) return;
        const float maximum = CurrentEditorInspectorLayout(CurrentEditorShellLayout()).maximumScrollOffsetPx;
        const float next = std::clamp(editorInspectorScrollOffset_ + delta, 0.0f, maximum);
        if (std::fabs(next - editorInspectorScrollOffset_) < 0.01f) return;
        ScopedEditorLayoutRedraw redraw(this);
        editorInspectorScrollOffset_ = next;
        LayoutToolbarButtons();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    bool HandleEditorInspectorWheel(int x, int y, short delta) {
        if (!EditorInspectorSurfaceVisible() || !IsPointInsideRect(EditorOptionPanelRect(), static_cast<float>(x), static_cast<float>(y))) return false;
        ScrollEditorInspector(delta > 0 ? -UiF(80.0f) : UiF(80.0f));
        return true;
    }

    static D2D1_RECT_F EditorRect(const fasticc::ToolbarRectF& r) noexcept {
        return D2D1::RectF(r.left, r.top, r.right, r.bottom);
    }

// PR01_MOVED: EditorToolRailRect
    D2D1_RECT_F EditorToolRailRect() const {
        return FullEditorVisible() ? EditorRect(CurrentEditorShellLayout().rail) : D2D1::RectF();
    }

// PR01_MOVED: EditorToolRailAnimatedRect
    D2D1_RECT_F EditorToolRailAnimatedRect() const noexcept {
        // The rail contains live child HWNDs. Sliding those controls frame-by-frame
        // exposes their white host slots before every button repaints, which reads as
        // an asynchronous/unfinished animation. Keep the rail atomic instead: geometry
        // is final before the first visible frame, and Esc hides it immediately while
        // the canvas/bottom-bar exit transition can continue independently.
        if (editWorkspaceExitVisualActive_) return D2D1::RectF();
        return EditorToolRailRect();
    }

// PR01_MOVED: EditorOptionDesiredWidthDip
    float EditorOptionDesiredWidthDip() const noexcept {
        switch (editActiveTool_) {
            case fasticc::EditTool::AutoOptimize: return 330.0f;
            case fasticc::EditTool::ColorAdjustment: return 760.0f;
            case fasticc::EditTool::CropTransform: return 540.0f;
            case fasticc::EditTool::Mask: return 660.0f;
            case fasticc::EditTool::Annotation: return 520.0f;
            case fasticc::EditTool::None:
            default: return 0.0f;
        }
    }

// PR01_MOVED: EditorOptionPanelRect
    D2D1_RECT_F EditorOptionPanelRect() const {
        return EditorInspectorSurfaceVisible() ? EditorRect(CurrentEditorShellLayout().inspectorViewport) : D2D1::RectF();
    }

// PR01_MOVED: EditorHistoryPanelRect
    D2D1_RECT_F EditorHistoryPanelRect() const {
        if (!FullEditorVisible()) return D2D1::RectF();
        return EditorRect(CurrentEditorShellLayout().history);
    }

// PR01_MOVED: EditHistoryMaximumScroll
    float EditHistoryMaximumScroll(const D2D1_RECT_F& panel, std::size_t count) const noexcept {
        const float contentHeight = UiF(12.0f) + static_cast<float>(count) * UiF(30.0f);
        return std::max(0.0f, contentHeight - (panel.bottom - panel.top));
    }

    void FollowEditorHistoryTailIfAdded(std::uint64_t tailNodeId, std::size_t count,
        const D2D1_RECT_F& panel) {
        if (!FullEditorVisible() || !editWorkspaceRuntime_.Active() || !editorHistoryVisible_) {
            lastObservedEditorHistoryTailNodeId_ = 0u;
            return;
        }
        if (tailNodeId == lastObservedEditorHistoryTailNodeId_) return;
        lastObservedEditorHistoryTailNodeId_ = tailNodeId;
        editHistoryScrollOffset_ = EditHistoryMaximumScroll(panel, count);
        LayoutToolbarButtons();
    }

// PR01_MOVED: HandleEditHistoryClick
    bool HandleEditHistoryClick(int x, int y) {
        if (!FullEditorVisible()) return false;
        const auto shell = CurrentEditorShellLayout();
        if (IsPointInsideRect(EditorRect(shell.historyHeader),static_cast<float>(x),static_cast<float>(y))) {
            ScopedEditorLayoutRedraw redraw(this, false, FullEditorVisible());
            editorHistoryVisible_=!editorHistoryVisible_;
            editorHistoryManualOverride_ = true;
            LayoutToolbarButtons();InvalidateRect(hwnd_,nullptr,FALSE);return true;
        }
        if (IsPointInsideRect(EditorRect(shell.historyDivider),static_cast<float>(x),static_cast<float>(y))) {
            editorHistoryVisible_=true;
            editorHistoryManualOverride_ = true;
            BeginPointerInteraction(fasticc::PointerInteractionOwner::EditorHistoryDivider);
            SetCursor(LoadCursorW(nullptr,IDC_SIZENS));return true;
        }
        const D2D1_RECT_F panel = EditorHistoryPanelRect();
        if (!IsPointInsideRect(panel, static_cast<float>(x), static_cast<float>(y))) return false;
        const auto history = editWorkspaceRuntime_.Session().History();
        const float localY = static_cast<float>(y) - panel.top - UiF(6.0f) + editHistoryScrollOffset_;
        const int index = static_cast<int>(std::floor(localY / UiF(30.0f)));
        if (index >= 0 && static_cast<std::size_t>(index) < history.size() &&
            PrepareEditorHistoryNavigation() && editWorkspaceRuntime_.Session().JumpToHistory(static_cast<std::size_t>(index))) {
            RefreshEditSessionAfterHistoryNavigation();
        }
        const RECT dirty{static_cast<LONG>(std::floor(panel.left)), static_cast<LONG>(std::floor(panel.top)),
            static_cast<LONG>(std::ceil(panel.right)), static_cast<LONG>(std::ceil(panel.bottom))};
        InvalidateRect(hwnd_, &dirty, FALSE);
        return true;
    }

// PR01_MOVED: HandleEditHistoryWheel
    bool HandleEditHistoryWheel(int x, int y, short delta) {
        const D2D1_RECT_F panel = EditorHistoryPanelRect();
        if (!IsPointInsideRect(panel, static_cast<float>(x), static_cast<float>(y)) || delta == 0) return false;
        const auto history = editWorkspaceRuntime_.Session().History();
        const float step = UiF(60.0f);
        const float next = std::clamp(editHistoryScrollOffset_ - (delta > 0 ? step : -step),
            0.0f, EditHistoryMaximumScroll(panel, history.size()));
        if (std::fabs(next - editHistoryScrollOffset_) < 0.01f) return true;
        ScopedEditorLayoutRedraw redraw(this);
        editHistoryScrollOffset_ = next;
        LayoutToolbarButtons();
        const RECT dirty{static_cast<LONG>(std::floor(panel.left)), static_cast<LONG>(std::floor(panel.top)),
            static_cast<LONG>(std::ceil(panel.right)), static_cast<LONG>(std::ceil(panel.bottom))};
        InvalidateRect(hwnd_, &dirty, FALSE);
        return true;
    }

// PR01_MOVED: EditorChromeContainsPoint
    bool EditorChromeContainsPoint(int x, int y) const noexcept {
        if (!editWorkspaceRuntime_.Active()) return false;
        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);
        const auto in = [fx, fy](const D2D1_RECT_F& r) {
            return r.right > r.left && r.bottom > r.top && fx >= r.left && fx <= r.right && fy >= r.top && fy <= r.bottom;
        };
        return in(EditorToolRailAnimatedRect()) || in(EditorOptionPanelRect()) || in(EditorHistoryPanelRect()) || in(ToolbarPanelRect());
    }

    fasticc::EditorCardId HitTestEditorCardHeader(float x, float y) const {
        if (!EditorInspectorSurfaceVisible() || !editorInspectorVisible_ || editActiveTool_ == fasticc::EditTool::None)
            return fasticc::EditorCardId::None;
        const auto shell = CurrentEditorShellLayout();
        if (!IsPointInsideRect(EditorRect(shell.inspectorViewport), x, y))
            return fasticc::EditorCardId::None;
        const auto inspector = CurrentEditorInspectorLayout(shell);
        return fasticc::HitTestEditorCardHeader(inspector, x, y);
    }

    fasticc::EditorCardId HitTestEditorCardReset(float x, float y) const {
        if (!EditorInspectorSurfaceVisible() || !editorInspectorVisible_ || editActiveTool_ == fasticc::EditTool::None)
            return fasticc::EditorCardId::None;
        const auto shell = CurrentEditorShellLayout();
        const auto inspector = CurrentEditorInspectorLayout(shell);
        if (!IsPointInsideRect(EditorRect(inspector.clip), x, y)) return fasticc::EditorCardId::None;
        for (const auto& card : inspector.cards) {
            if (card.canReset && IsPointInsideRect(EditorRect(fasticc::EditorCardResetBounds(card)), x, y))
                return card.id;
        }
        return fasticc::EditorCardId::None;
    }

    bool HitTestResettableEditorCardHeader(float x, float y) const {
        if (!EditorInspectorSurfaceVisible() || !editorInspectorVisible_ || editActiveTool_ == fasticc::EditTool::None)
            return false;
        const auto shell = CurrentEditorShellLayout();
        if (!IsPointInsideRect(EditorRect(shell.inspectorViewport), x, y))
            return false;
        const auto inspector = CurrentEditorInspectorLayout(shell);
        const auto id = fasticc::HitTestEditorCardHeader(inspector, x, y);
        if (id == fasticc::EditorCardId::None) return false;
        for (const auto& card : inspector.cards) {
            if (card.id == id) return card.canReset;
        }
        return false;
    }

    void UpdateAnnotationToolTooltip(HWND control, const wchar_t* text) {
        UpdateAnnotationToolButtonCaptions();
        if (!control || !tooltipWindow_ || !text || !*text) return;
        TOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = GetParent(control);
        tool.uId = reinterpret_cast<UINT_PTR>(control);
        if (SendMessageW(tooltipWindow_, TTM_GETTOOLINFOW, 0, reinterpret_cast<LPARAM>(&tool))) {
            // GETTOOLINFO establishes existence; GETTEXT copies into owned
            // storage. Never dereference a returned resource ID or callback.
            wchar_t currentText[256]{};
            TOOLINFOW read{};
            read.cbSize = sizeof(read);
            read.hwnd = tool.hwnd;
            read.uId = tool.uId;
            read.lpszText = currentText;
            SendMessageW(tooltipWindow_, TTM_GETTEXTW, std::size(currentText), reinterpret_cast<LPARAM>(&read));
            currentText[std::size(currentText) - 1] = L'\0';
            if (std::wcscmp(currentText, text) == 0) return;
            tool.hinst = nullptr;
            tool.lpszText = const_cast<LPWSTR>(text);
            SendMessageW(tooltipWindow_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
            return;
        }
        AddToolbarTooltip(control, text);
    }

    HWND EditorControlForInspectorAction(fasticc::EditorInspectorActionId action) {
        using fasticc::EditorInspectorActionId;
        switch (action) {
            case EditorInspectorActionId::AutoToggle: return editorAutoToggleButton_;
            case EditorInspectorActionId::AutoReset: return editorAutoResetButton_;
            case EditorInspectorActionId::ColorInvert: return editorColorInvertButton_;
            case EditorInspectorActionId::ColorReset: return editorColorResetButton_;
            case EditorInspectorActionId::CropAspect: return cropAspectButton_;
            case EditorInspectorActionId::CropWidth: return cropPixelWidthEdit_;
            case EditorInspectorActionId::CropAspectLock: return cropAspectLockButton_;
            case EditorInspectorActionId::CropHeight: return cropPixelHeightEdit_;
            case EditorInspectorActionId::CropFlipHorizontal: return editorCropFlipHorizontalButton_;
            case EditorInspectorActionId::CropFlipVertical: return editorCropFlipVerticalButton_;
            case EditorInspectorActionId::CropReset: return editorCropResetButton_;
            case EditorInspectorActionId::CropClearApplied: return editorCropClearAppliedButton_;
            case EditorInspectorActionId::CropCancel: return editorCropCancelButton_;
            case EditorInspectorActionId::CropConfirm: return editorCropConfirmButton_;
            case EditorInspectorActionId::MaskGlobal: return chromaGlobalButton_;
            case EditorInspectorActionId::MaskLocal: return chromaLocalButton_;
            case EditorInspectorActionId::MaskAdd: return chromaAddButton_;
            case EditorInspectorActionId::MaskSubtract: return chromaSubtractButton_;
            case EditorInspectorActionId::MaskTolerance: return chromaToleranceScrubButton_;
            case EditorInspectorActionId::MaskToleranceValue: return chromaToleranceEdit_;
            case EditorInspectorActionId::MaskConnectivity: return chromaConnectivityScrubButton_;
            case EditorInspectorActionId::MaskConnectivityValue: return chromaConnectivityEdit_;
            case EditorInspectorActionId::MaskBackgroundTransparent: return chromaBackgroundTransparentButton_;
            case EditorInspectorActionId::MaskBackgroundColor: return chromaBackgroundColorButton_;
            case EditorInspectorActionId::MaskReset: return editorMaskResetButton_;
            case EditorInspectorActionId::AnnotationRect:
                UpdateAnnotationToolTooltip(redactRectButton_, L"矩形：拖动框选区域并应用当前遮盖效果");
                return redactRectButton_;
            case EditorInspectorActionId::AnnotationLasso:
                UpdateAnnotationToolTooltip(redactLassoButton_, L"套索（自由选区）：沿目标轮廓拖动，松开后闭合选区");
                return redactLassoButton_;
            case EditorInspectorActionId::AnnotationBrush:
                UpdateAnnotationToolTooltip(redactBrushButton_, L"手绘：按住并拖动，用当前遮盖效果自由涂抹");
                return redactBrushButton_;
            case EditorInspectorActionId::AnnotationEraser:
                UpdateAnnotationToolTooltip(redactEraserButton_, L"橡皮擦：擦除经过的笔迹区域，保留其余部分，可撤销");
                return redactEraserButton_;
            case EditorInspectorActionId::AnnotationMove:
                UpdateAnnotationToolTooltip(editorAnnotationMoveButton_, L"移动对象：点击已有批注并拖动；不会新建标注");
                return editorAnnotationMoveButton_;
            case EditorInspectorActionId::AnnotationFill:
                UpdateAnnotationToolTooltip(redactFillButton_, L"批注颜色或打码效果；高度敏感信息优先使用实色遮挡");
                return redactFillButton_;
            case EditorInspectorActionId::AnnotationBrushSize:
                UpdateAnnotationToolTooltip(redactBrushSizeButton_, editorAnnotationEraserMode_
                    ? L"橡皮擦直径（原图像素）：滑块或滚轮调节；只擦除经过的区域"
                    : L"画笔直径（原图像素）：滑块粗调，数字精调；在画布上预览实际尺寸");
                return redactBrushSizeButton_;
            case EditorInspectorActionId::AnnotationEraserSizeValue:
                if (GetFocus() != redactEraserSizeEdit_) SyncAnnotationEraserSizeText();
                return redactEraserSizeEdit_;
            case EditorInspectorActionId::AnnotationDeleteLast:
                UpdateAnnotationToolTooltip(editorAnnotationDeleteLastButton_,
                    L"删除对象：删除当前选中的批注；未选中时删除最近添加的对象");
                return editorAnnotationDeleteLastButton_;
            case EditorInspectorActionId::TransformCurrentInfo: return nullptr;
            case EditorInspectorActionId::TransformUnit: return transformUnitButton_;
            case EditorInspectorActionId::TransformDpi: return transformDpiEdit_;
            case EditorInspectorActionId::TransformPreset: return transformPresetButton_;
            case EditorInspectorActionId::TransformSwapOrientation: return transformSwapOrientationButton_;
            case EditorInspectorActionId::TransformResizeWidth: return transformResizeWidthEdit_;
            case EditorInspectorActionId::TransformResizeLock: return transformResizeLockButton_;
            case EditorInspectorActionId::TransformResizeHeight: return transformResizeHeightEdit_;
            case EditorInspectorActionId::TransformExpandWidth: return transformExpandWidthEdit_;
            case EditorInspectorActionId::TransformExpandHeight: return transformExpandHeightEdit_;
            case EditorInspectorActionId::TransformExpandTop: return transformExpandTopEdit_;
            case EditorInspectorActionId::TransformExpandBottom: return transformExpandBottomEdit_;
            case EditorInspectorActionId::TransformExpandLeft: return transformExpandLeftEdit_;
            case EditorInspectorActionId::TransformExpandRight: return transformExpandRightEdit_;
            case EditorInspectorActionId::TransformExpandBgTransparent: return transformExpandBgTransparentButton_;
            case EditorInspectorActionId::TransformExpandBgWhite: return transformExpandBgWhiteButton_;
            case EditorInspectorActionId::TransformExpandBgColor: return transformExpandBgColorButton_;
            case EditorInspectorActionId::TransformOutputHint: return nullptr;
            case EditorInspectorActionId::TransformReset: return nullptr;
            case EditorInspectorActionId::TransformApply:
                SetControlTextIfChanged(transformApplyButton_, L"确认");
                UpdateAnnotationToolTooltip(transformApplyButton_, L"确认当前缩放变换或扩展画布（Enter）");
                return transformApplyButton_;
            case EditorInspectorActionId::TransformTabCrop: return transformTabCropButton_;
            case EditorInspectorActionId::TransformTabFixedSize:
                SetControlTextIfChanged(transformTabFixedSizeButton_, L"变换");
                UpdateAnnotationToolTooltip(transformTabFixedSizeButton_, L"缩放变换：按目标尺寸调整画布，保留原图内容");
                return transformTabFixedSizeButton_;
            case EditorInspectorActionId::TransformTabExpand:
                SetControlTextIfChanged(transformTabExpandButton_, L"扩展");
                UpdateAnnotationToolTooltip(transformTabExpandButton_, L"扩展画布：调整四边边距，继承当前有效 DPI");
                return transformTabExpandButton_;
            case EditorInspectorActionId::TransformFitContain: return transformFitContainButton_;
            case EditorInspectorActionId::TransformFitCover: return transformFitCoverButton_;
            default: return nullptr;
        }
    }

    bool ResetEditorCardParameters(fasticc::EditorCardId card) {
        if (!editWorkspaceRuntime_.Active() || !CurrentOperationGate().CanMutateImage().allowed) return false;
        using fasticc::EditorCardId;
        if (card == EditorCardId::CropModule || card == EditorCardId::CanvasTransformModule) {
            // Draft reset must avoid the mutable Session accessor, which advances StateVersion.
            if (card == EditorCardId::CropModule) {
                ResetPendingEditorCropSelection();
                dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
                UpdateTitle();
            } else {
                ResetEditorCanvasTransformState();
            }
            editorCardResetFeedback_ = card;
            if (hwnd_ && IsWindow(hwnd_)) SetTimer(hwnd_, kEditorCardResetFeedbackTimerId, 1500u, nullptr);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return true;
        }
        auto& session = editWorkspaceRuntime_.Session();
        auto& state = session.State();
        switch (card) {
            case EditorCardId::BasicLighting:
                state.color.exposureEv = 0.0f;
                state.color.contrast = 0.0f;
                state.color.highlights = 0.0f;
                state.color.shadows = 0.0f;
                session.Checkpoint(L"重置基础光影");
                break;
            case EditorCardId::WhiteBalance:
                state.color.temperature = 0.0f;
                state.color.tint = 0.0f;
                session.Checkpoint(L"重置白平衡");
                break;
            case EditorCardId::Saturation:
                state.color.vibrance = 0.0f;
                state.color.saturation = 0.0f;
                session.Checkpoint(L"重置饱和度");
                break;
            case EditorCardId::AdvancedColor:
                state.color.hslHueDegrees = 0.0f;
                state.color.hslSaturation = 0.0f;
                state.color.hslLightness = 0.0f;
                session.Checkpoint(L"重置高级色彩");
                break;
            case EditorCardId::Effects:
                state.color.texture = 0.0f;
                state.color.clarity = 0.0f;
                state.color.dehaze = 0.0f;
                state.color.vignette = 0.0f;
                state.color.grain = 0.0f;
                state.color.grainSize = fasticc::kGrainSizeDefault;
                session.Checkpoint(L"重置效果");
                break;
            case EditorCardId::AutoOptimizeParameters:
                state.autoOptimize.strength = 0.80f;
                state.autoOptimize.luminanceStrength = 1.0f;
                state.autoOptimize.colorStrength = 1.0f;
                state.autoOptimize.intent = fasticc::AutoOptimizeIntent{state.autoOptimize.enabled, 0.80f, 1.0f, 1.0f};
                state.autoOptimize.intentValid = true;
                session.Checkpoint(L"重置优化参数");
                break;
            case EditorCardId::CropAspect:
                cropAspectSelection_ = CropAspectPreset::Free;
                SetControlTextIfChanged(cropAspectButton_, L"比例: 自由");
                if (currentImage_) {
                    cropRectImage_ = D2D1::RectF(0.0f, 0.0f, static_cast<float>(currentImage_->width), static_cast<float>(currentImage_->height));
                    cropHasSelection_ = true; cropRotationDegrees_ = 0.0f;
                    UpdateCropDimensionsDisplay();
                    InvalidateImageViewport();
                }
                break;
            case EditorCardId::CropDimensions:
                if (currentImage_) {
                    cropRectImage_ = D2D1::RectF(0.0f, 0.0f, static_cast<float>(currentImage_->width), static_cast<float>(currentImage_->height));
                    cropHasSelection_ = true; cropRotationDegrees_ = 0.0f;
                    UpdateCropDimensionsDisplay();
                    InvalidateImageViewport();
                }
                break;
            case EditorCardId::CropFlip:
                SetEditorCropDraftFlips(CurrentEditSessionState().crop.flipHorizontal,
                    CurrentEditSessionState().crop.flipVertical);
                break;
            case EditorCardId::MaskSampling:
            case EditorCardId::MaskRefinement:
                fasticc::ClearSessionMasks(session.State());
                session.Checkpoint(L"恢复全部抠像");
                InitializeEditorMaskTool();
                break;
            default:
                return false;
        }

        dirty_ = session.HasUnsavedChanges();
        if (card == EditorCardId::CropAspect || card == EditorCardId::CropDimensions)
            preservePendingCropOverlayOnce_ = true;
        if (card != EditorCardId::CropFlip) RefreshEditSessionPreview();
        UpdateEditorControlTexts();
        editorCardResetFeedback_ = card;
        if (hwnd_ && IsWindow(hwnd_)) {
            SetTimer(hwnd_, kEditorCardResetFeedbackTimerId, 1500u, nullptr);
        }
        UpdateToolbarState();
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

// ViewerApp presentation only. Values, preview requests and history remain in
// the existing DocumentSession/EditWorkspaceRuntime parameter path.
    static float EditorParameterSliderScale(EditorParameterKind kind) noexcept {
        if (kind == EditorParameterKind::Exposure) return 100.0f;
        if (kind == EditorParameterKind::GrainSize) return 1.0f;
        return 10.0f;
    }

    bool EditorParameterInputAllowed() const {
        return !shuttingDown_.load(std::memory_order_acquire) && FullEditorVisible() && editWorkspaceRuntime_.Active() &&
            !editWorkspaceRuntime_.PrepareBusy() && !editWorkspaceRuntime_.SaveBusy() &&
            !editWorkspaceExitVisualActive_ && CurrentOperationGate().CanMutateImage().allowed;
    }

    static LRESULT CALLBACK EditorParameterValueSubclassProc(HWND control, UINT message,
        WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data) {
        auto* app = reinterpret_cast<ViewerApp*>(data);
        TrackEditImeComposition(control, message);
        const auto kind = static_cast<EditorParameterKind>(id);
        if (message == WM_GETDLGCODE) return DefSubclassProc(control, message, wParam, lParam) | DLGC_WANTALLKEYS;
        if (message == WM_KEYDOWN && !EditImeComposing(control)) {
            if (wParam == VK_RETURN || wParam == VK_ESCAPE) {
                if (wParam == VK_RETURN) app->CommitEditorParameterInput(kind);
                else {
                    app->editorParameterWidgets_[static_cast<std::size_t>(kind)].valueDraftDirty = false;
                    app->SyncEditorParameterWidgets(kind, true);
                }
                SetFocus(app->hwnd_);
                return 0;
            }
            if (wParam == VK_TAB) {
                app->CommitEditorParameterInput(kind);
                HWND next = GetNextDlgTabItem(app->hwnd_, control, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
                SetFocus(next ? next : app->hwnd_);
                return 0;
            }
        }
        if (message == WM_SETFOCUS) {
            app->editorParameterWidgets_[static_cast<std::size_t>(kind)].valueDraftDirty = false;
            return DefSubclassProc(control, message, wParam, lParam);
        }
        if (message == WM_KILLFOCUS) {
            app->CommitEditorParameterInput(kind);
            return DefSubclassProc(control, message, wParam, lParam);
        }
        if (message == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == VK_TAB)) return 0;
        if (message == WM_NCDESTROY) RemoveWindowSubclass(control, EditorParameterValueSubclassProc, id);
        return DefSubclassProc(control, message, wParam, lParam);
    }

    void EnsureEditorParameterWidgets() {
        for (std::size_t i = 1; i < kEditorParameterCount; ++i) {
            auto& widget = editorParameterWidgets_[i];
            if (widget.value) continue;
            const auto kind = static_cast<EditorParameterKind>(i);
            widget.value = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP |
                ES_RIGHT | ES_AUTOHSCROLL, 0, 0, 1, 1, hwnd_,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditorParameterValueBase + i)), instance_, nullptr);
            SendMessageW(widget.value, WM_SETFONT, reinterpret_cast<WPARAM>(controlFont_), FALSE);
            SendMessageW(widget.value, EM_SETLIMITTEXT, 32, 0);
            fasticc::MakeEditControlVerticallyCentered(widget.value);
            fasticc::EnableCenteredEditRoundedBorder(widget.value);
            SetWindowSubclass(widget.value, EditorParameterValueSubclassProc, i, reinterpret_cast<DWORD_PTR>(this));
            AttachEditorParameterNumericScrub(widget.value, kind);
            // Derive range hints from the existing parameter authority; do
            // not reserve a persistent range row or duplicate parameter bounds.
            const auto steps = EditorParameterScrubSpec(kind);
            wchar_t rangeHint[160]{};
            std::swprintf(rangeHint, std::size(rangeHint), L"范围：%g ～ %g；双击全选，Alt+单击重置。数值框可输入或左右拖动（Shift 粗调 / Ctrl 精调）",
                steps.minValue, steps.maxValue);
            widget.rangeTooltip = std::wstring(EditorParameterLabel(kind)) + L" · " + rangeHint;
            AddToolbarTooltip(widget.value, widget.rangeTooltip.c_str());
            widget.slider = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_TABSTOP |
                TBS_HORZ | TBS_NOTICKS, 0, 0, 1, 1, hwnd_,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditorParameterSliderBase + i)), instance_, nullptr);
            const float scale = EditorParameterSliderScale(kind);
            SendMessageW(widget.slider, TBM_SETRANGEMIN, FALSE,
                static_cast<LPARAM>(std::lround(EditorClampParameter(kind, -10000.0f) * scale)));
            SendMessageW(widget.slider, TBM_SETRANGEMAX, FALSE,
                static_cast<LPARAM>(std::lround(EditorClampParameter(kind, 10000.0f) * scale)));
            SendMessageW(widget.slider, TBM_SETLINESIZE, 0,
                static_cast<LPARAM>(std::max(1l, std::lround(steps.normalStep * scale))));
            SendMessageW(widget.slider, TBM_SETPAGESIZE, 0,
                static_cast<LPARAM>(std::max(1l, std::lround(steps.shiftStep * scale))));
            SetWindowSubclass(widget.slider, EditorParameterSliderSubclassProc, i, reinterpret_cast<DWORD_PTR>(this));
            AddToolbarTooltip(widget.slider, widget.rangeTooltip.c_str());
            widget.collapse = CreateOwnerButton(L"", kEditorParameterCollapseBase + static_cast<UINT>(i), 20);
            AddToolbarTooltip(widget.collapse, L"收起滑轨详情；再次点击参数名称也可收起");
            const auto boundText = [](float value) {
                return std::to_wstring(static_cast<int>(value));
            };
            widget.minimum = CreateWindowExW(0, L"STATIC", boundText(EditorClampParameter(kind, -10000.0f)).c_str(),
                WS_CHILD | SS_LEFT, 0, 0, 1, 1, hwnd_, nullptr, instance_, nullptr);
            widget.maximum = CreateWindowExW(0, L"STATIC", boundText(EditorClampParameter(kind, 10000.0f)).c_str(),
                WS_CHILD | SS_RIGHT, 0, 0, 1, 1, hwnd_, nullptr, instance_, nullptr);
            for (HWND label : {widget.minimum, widget.maximum})
                SendMessageW(label, WM_SETFONT, reinterpret_cast<WPARAM>(controlFont_), FALSE);
            SyncEditorParameterWidgets(kind);
        }
    }

    static LRESULT CALLBACK EditorParameterSliderSubclassProc(HWND control, UINT message,
        WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data) {
        auto* app = reinterpret_cast<ViewerApp*>(data);
        // A focused native trackbar must route the workspace's configured
        // original/result and undo/redo shortcuts, but retain its own arrow-key behavior.
        if (app && app->hwnd_ && app->editWorkspaceRuntime_.Active()) {
            const bool controlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (message == WM_KEYDOWN &&
                (app->ShortcutMatches(app->settings_.shortcutEditToggleOriginal, wParam) ||
                 app->ShortcutMatchesWithControl(app->settings_.shortcutUndo, wParam, controlDown) ||
                 app->MatchesEditRedo(wParam, controlDown))) {
                return SendMessageW(app->hwnd_, message, wParam, lParam);
            }
            if (message == WM_KEYUP && app->editOriginalActiveKey_ != 0 &&
                app->editOriginalActiveKey_ == wParam) {
                return SendMessageW(app->hwnd_, message, wParam, lParam);
            }
        }
        if (message == WM_ERASEBKGND) return 1;
        if (message == WM_MOUSEWHEEL) {
            if (app && app->hwnd_) {
                return SendMessageW(app->hwnd_, message, wParam, lParam);
            }
            return 0;
        }
        constexpr wchar_t kSliderDragProp[] = L"QiewerSliderDragging";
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
        auto finishDrag = [&](bool commit, bool releaseCapture, bool updateFromX, int x) {
            RemovePropW(control, kSliderDragProp);
            if (commit && updateFromX && app && app->EditorParameterInputAllowed() && IsWindowEnabled(control)) {
                const int pos = trackbarPosFromX(control, x);
                if (pos != static_cast<int>(SendMessageW(control, TBM_GETPOS, 0, 0))) {
                    SendMessageW(control, TBM_SETPOS, TRUE, pos);
                    app->HandleEditorParameterSlider(control, TB_THUMBTRACK);
                }
            }
            if (app) {
                if (commit) {
                    app->HandleEditorParameterSlider(control, TB_ENDTRACK);
                } else if (app->editorParameterScrubKind_ == static_cast<EditorParameterKind>(id)) {
                    app->EndEditorParameterScrub(false);
                }
            }
            if (releaseCapture && GetCapture() == control) ReleaseCapture();
            InvalidateRect(control, nullptr, FALSE);
        };
        if (message == WM_LBUTTONDOWN) {
            if (!app || !app->EditorParameterInputAllowed() || !IsWindowEnabled(control)) return 0;
            SetFocus(control);
            if (!IsWindow(control) || !IsWindowEnabled(control) || !app->EditorParameterInputAllowed()) return 0;
            SetPropW(control, kSliderDragProp, reinterpret_cast<HANDLE>(1));
            SetCapture(control);
            if (GetCapture() != control) {
                RemovePropW(control, kSliderDragProp);
                return 0;
            }
            const int pos = trackbarPosFromX(control, GET_X_LPARAM(lParam));
            SendMessageW(control, TBM_SETPOS, TRUE, pos);
            app->HandleEditorParameterSlider(control, TB_THUMBTRACK);
            InvalidateRect(control, nullptr, FALSE);
            return 0;
        }
        if (message == WM_MOUSEMOVE) {
            const bool hoverChanged = !GetPropW(control, L"QiewerSliderHover");
            if (hoverChanged) {
                SetPropW(control, L"QiewerSliderHover", reinterpret_cast<HANDLE>(1));
                TRACKMOUSEEVENT tracking{};
                tracking.cbSize = sizeof(tracking);
                tracking.dwFlags = TME_LEAVE;
                tracking.hwndTrack = control;
                TrackMouseEvent(&tracking);
            }
            if (GetPropW(control, kSliderDragProp) && GetCapture() == control) {
                if (!app || !app->EditorParameterInputAllowed() || !IsWindowEnabled(control)) {
                    finishDrag(false, true, false, 0);
                    return 0;
                }
                const int pos = trackbarPosFromX(control, GET_X_LPARAM(lParam));
                if (pos != static_cast<int>(SendMessageW(control, TBM_GETPOS, 0, 0))) {
                    SendMessageW(control, TBM_SETPOS, TRUE, pos);
                    app->HandleEditorParameterSlider(control, TB_THUMBTRACK);
                }
                InvalidateRect(control, nullptr, FALSE);
                return 0;
            }
            const LRESULT result = DefSubclassProc(control, message, wParam, lParam);
            if (hoverChanged || GetCapture() == control) {
                InvalidateRect(control, nullptr, FALSE);
            }
            return result;
        } else if (message == WM_LBUTTONUP) {
            if (GetPropW(control, kSliderDragProp)) {
                finishDrag(true, true, GetCapture() == control, GET_X_LPARAM(lParam));
                return 0;
            }
            const LRESULT result = DefSubclassProc(control, message, wParam, lParam);
            InvalidateRect(control, nullptr, FALSE);
            return result;
        } else if (message == WM_CANCELMODE) {
            if (GetPropW(control, kSliderDragProp)) {
                finishDrag(false, true, false, 0);
                return 0;
            }
        } else if ((message == WM_ENABLE || message == WM_SHOWWINDOW) && !wParam) {
            if (GetPropW(control, kSliderDragProp)) {
                finishDrag(false, true, false, 0);
            }
        } else if (message == WM_MOUSELEAVE) {
            RemovePropW(control, L"QiewerSliderHover");
            InvalidateRect(control, nullptr, FALSE);
        } else if (message == WM_KEYDOWN || message == WM_KEYUP ||
                   message == WM_ENABLE || message == WM_SIZE ||
                   message == TBM_SETPOS) {
            if (message == WM_KEYDOWN && wParam == VK_ESCAPE && GetPropW(control, kSliderDragProp)) {
                finishDrag(false, true, false, 0);
                return 0;
            }
            const LRESULT result = DefSubclassProc(control, message, wParam, lParam);
            InvalidateRect(control, nullptr, FALSE);
            return result;
        } else if (message == WM_LBUTTONDBLCLK) {
            const auto kind = static_cast<EditorParameterKind>(id);
            if (HWND labelControl = app->EditorControlForParameter(kind)) {
                app->ResetEditorParameter(labelControl);
            }
            return 0;
        }
        if (message == WM_PAINT) {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(control, &paint);
            RECT client{}, channel{}, thumb{};
            GetClientRect(control, &client);
            SendMessageW(control, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
            SendMessageW(control, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));

            const int width = std::max(0L, client.right - client.left);
            const int height = std::max(0L, client.bottom - client.top);
            HDC memDc = (width > 0 && height > 0) ? CreateCompatibleDC(dc) : nullptr;
            HBITMAP memBmp = memDc ? CreateCompatibleBitmap(dc, width, height) : nullptr;
            HGDIOBJ oldBmp = (memDc && memBmp) ? SelectObject(memDc, memBmp) : nullptr;
            HDC paintDc = (oldBmp && oldBmp != HGDI_ERROR) ? memDc : dc;

            FillRect(paintDc, &client, reinterpret_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
            const int cy = (client.top + client.bottom) / 2;
            const int cx = std::clamp<int>(
                (thumb.left + thumb.right) / 2, channel.left, std::max(channel.left, channel.right));
            const bool isHovered = GetPropW(control, L"QiewerSliderHover") != nullptr;
            const bool isPressed = GetCapture() == control;
            const int maxRadius = std::max(3, (height - 2) / 2);
            const int radius = std::min(maxRadius, std::max(4, app->Ui(5)));
            const int haloRadius = std::min(maxRadius, radius + std::max(2, app->Ui(2)));
            const bool enabled = IsWindowEnabled(control) != FALSE;
            const int trackHeight = std::max(1, app->Ui(2));
            const int trackTop = cy - trackHeight / 2;
            const float trackRadius = static_cast<float>(trackHeight) * 0.5f;
            const RECT trackRect{channel.left, trackTop, channel.right, trackTop + trackHeight};
            app->roundRectSurfaceCache_.Paint(
                paintDc, trackRect, trackRadius,
                RGB(255, 255, 255), true, qiewer::editorshell::ToColorRef(fasticc::UiPalette::kProgressTrack), false, 0);
            const int rangeMin = static_cast<int>(SendMessageW(control, TBM_GETRANGEMIN, 0, 0));
            const int rangeMax = static_cast<int>(SendMessageW(control, TBM_GETRANGEMAX, 0, 0));
            int originX = channel.left;
            if (rangeMin < 0 && rangeMax > 0 && channel.right > channel.left) {
                originX = channel.left + static_cast<int>(std::llround(
                    static_cast<double>(channel.right - channel.left) *
                    static_cast<double>(-rangeMin) /
                    static_cast<double>(rangeMax - rangeMin)));
                const int tickHalfH = std::max(3, app->Ui(3));
                const RECT zeroTick{originX, cy - tickHalfH, originX + 1, cy + tickHalfH + 1};
                HBRUSH tickBrush = CreateSolidBrush(qiewer::editorshell::kControlBorder);
                if (tickBrush) {
                    FillRect(paintDc, &zeroTick, tickBrush);
                    DeleteObject(tickBrush);
                }
            }
            const int activeLeft = std::clamp<int>(std::min(originX, cx), channel.left, channel.right);
            const int activeRight = std::clamp<int>(std::max(originX, cx), channel.left, channel.right);
            if (activeRight > activeLeft) {
                const RECT activeTrack{activeLeft, trackTop, activeRight, trackTop + trackHeight};
                app->roundRectSurfaceCache_.Paint(
                    paintDc, activeTrack, trackRadius,
                    RGB(255, 255, 255), true,
                    enabled ? qiewer::editorshell::kBrandAccent : qiewer::editorshell::kTextDisabled, false, 0);
            }
            if (enabled && (isHovered || isPressed)) {
                qiewer::editorshell::PaintSmoothCircle(
                    paintDc,
                    static_cast<float>(cx),
                    static_cast<float>(cy),
                    static_cast<float>(haloRadius),
                    qiewer::editorshell::ToColorRef(isPressed ? fasticc::UiPalette::kBrandPressedFill : fasticc::UiPalette::kBrandHoverFill),
                    false, 0, 0.0f);
            }
            qiewer::editorshell::PaintSmoothCircle(
                paintDc,
                static_cast<float>(cx),
                static_cast<float>(cy),
                static_cast<float>(radius),
                enabled ? (isPressed ? qiewer::editorshell::kPrimarySubmitPress : qiewer::editorshell::kBrandAccent) : qiewer::editorshell::kTextDisabled,
                true,
                enabled ? qiewer::editorshell::kPrimarySubmit : qiewer::editorshell::kTextDisabled,
                1.0f);

            if (GetFocus() == control && enabled) {
                RECT focus = client;
                InflateRect(&focus, -1, -1);
                if (focus.right > focus.left && focus.bottom > focus.top) DrawFocusRect(paintDc, &focus);
            }
            if (paintDc == memDc) {
                BitBlt(dc, 0, 0, width, height, memDc, 0, 0, SRCCOPY);
            }
            if (oldBmp && oldBmp != HGDI_ERROR) SelectObject(memDc, oldBmp);
            if (memBmp) DeleteObject(memBmp);
            if (memDc) DeleteDC(memDc);
            EndPaint(control, &paint);
            return 0;
        }
        if (message == WM_CAPTURECHANGED || message == WM_KILLFOCUS) {
            RemovePropW(control, kSliderDragProp);
            if (app && app->editorParameterScrubKind_ == static_cast<EditorParameterKind>(id)) {
                app->EndEditorParameterScrub(false);
            }
            InvalidateRect(control, nullptr, FALSE);
        } else if (message == WM_SETFOCUS) {
            InvalidateRect(control, nullptr, FALSE);
        }
        if (message == WM_NCDESTROY) {
            RemovePropW(control, kSliderDragProp);
            RemovePropW(control, L"QiewerSliderHover");
            RemoveWindowSubclass(control, EditorParameterSliderSubclassProc, id);
        }
        return DefSubclassProc(control, message, wParam, lParam);
    }

    bool IsEditorParameterRangeLabel(HWND control) const noexcept {
        if (!control) return false;
        for (const auto& widget : editorParameterWidgets_)
            if (control == widget.minimum || control == widget.maximum) return true;
        return false;
    }

    bool IsEditorParameterValueEdit(HWND control) const noexcept {
        if (!control) return false;
        for (std::size_t i = 1; i < kEditorParameterCount; ++i)
            if (control == editorParameterWidgets_[i].value) return true;
        return false;
    }

    void SyncEditorParameterWidgets(EditorParameterKind kind, bool forceText = false) {
        auto& widget = editorParameterWidgets_[static_cast<std::size_t>(kind)];
        if (!widget.value || !editWorkspaceRuntime_.Active()) return;
        const float value = EditorParameterValue(kind);
        const bool scrubbing = editorParameterScrubKind_ == kind;
        const bool preserveDraft = GetFocus() == widget.value && widget.valueDraftDirty && !forceText && !scrubbing;
        if (!preserveDraft) {
            if (forceText) widget.valueDraftDirty = false;
            widget.syncingValueText = true;
            SetControlTextIfChanged(widget.value, EditorParameterValueText(kind));
            widget.syncingValueText = false;
            if (scrubbing) {
                widget.valueDraftDirty = false;
                RedrawWindow(widget.value, nullptr, nullptr,
                    RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            }
        }
        const LPARAM position = static_cast<LPARAM>(std::lround(value * EditorParameterSliderScale(kind)));
        if (SendMessageW(widget.slider, TBM_GETPOS, 0, 0) != position)
            SendMessageW(widget.slider, TBM_SETPOS, TRUE, position);
    }

    void CommitEditorParameterInput(EditorParameterKind kind) {
        auto& widget = editorParameterWidgets_[static_cast<std::size_t>(kind)];
        if (editorParameterInputCommitting_) return;
        if (!widget.valueDraftDirty) { SyncEditorParameterWidgets(kind, true); return; }
        if (!EditorParameterInputAllowed() || !IsWindowEnabled(widget.value)) {
            widget.valueDraftDirty = false;
            SyncEditorParameterWidgets(kind, true);
            return;
        }
        wchar_t text[64]{};
        GetWindowTextW(widget.value, text, static_cast<int>(std::size(text)));
        wchar_t* end = nullptr;
        const float value = std::wcstof(text, &end);
        while (end && iswspace(*end)) ++end;
        if (end == text || !end || *end != L'\0' || !std::isfinite(value)) {
            widget.valueDraftDirty = false;
            SyncEditorParameterWidgets(kind, true);
            return;
        }
        editorParameterInputCommitting_ = true;
        ExpandEditorParameterSlider(kind);
        editorParameterScrubChanged_ = false;
        SetEditorParameterValue(kind, value, false);
        if (editorParameterScrubChanged_) {
            editWorkspaceRuntime_.Session().Checkpoint(EditorParameterHistoryLabel(kind));
            RefreshEditSessionPreview();
            dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
            editorParameterScrubChanged_ = false;
            ExpandEditorParameterSlider(kind);
            UpdateToolbarState();
            UpdateTitle();
        }
        widget.valueDraftDirty = false;
        SyncEditorParameterWidgets(kind, true);
        editorParameterInputCommitting_ = false;
    }

    void ExpandEditorParameterSlider(EditorParameterKind kind) {
        (void)kind;
    }

    bool HandleEditorParameterWidgetCommand(UINT id, UINT notification) {
        // Native EDIT notifications must not fall through the toolbar's focus
        // restoration, otherwise EN_SETFOCUS immediately steals the caret.
        if (id > kEditorParameterValueBase && id < kEditorParameterValueBase + kEditorParameterCount) {
            const auto index = id - kEditorParameterValueBase;
            auto& widget = editorParameterWidgets_[index];
            if (notification == EN_CHANGE && GetFocus() == widget.value && !widget.syncingValueText)
                widget.valueDraftDirty = true;
            return true;
        }
        if (id <= kEditorParameterCollapseBase || id >= kEditorParameterCollapseBase + kEditorParameterCount)
            return false;
        if (notification == BN_CLICKED && EditorParameterInputAllowed()) {
            ScopedEditorLayoutRedraw redraw(this, false, FullEditorVisible());
            const auto index = id - kEditorParameterCollapseBase;
            editorParameterWidgets_[index].expanded = false;
            LayoutToolbarButtons();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return true;
    }

    bool HandleEditorParameterSlider(HWND slider, UINT code) {
        for (std::size_t i = 1; i < kEditorParameterCount; ++i) {
            if (!slider || slider != editorParameterWidgets_[i].slider) continue;
            if (!EditorParameterInputAllowed() || !IsWindowEnabled(slider)) return true;
            if (code == TB_ENDTRACK) { EndEditorParameterScrub(false); return true; }
            const auto kind = static_cast<EditorParameterKind>(i);
            if (editorParameterScrubKind_ != EditorParameterKind::None && editorParameterScrubKind_ != kind)
                EndEditorParameterScrub(false);
            if (editorParameterScrubKind_ == EditorParameterKind::None)
                BeginEditorParameterScrub(EditorControlForParameter(kind), 0, false);
            SetEditorParameterValue(kind, static_cast<float>(SendMessageW(slider, TBM_GETPOS, 0, 0)) /
                EditorParameterSliderScale(kind), false);
            QueueEditorParameterPreview();
            if (code != TB_THUMBTRACK && code != TB_THUMBPOSITION) EndEditorParameterScrub(false);
            return true;
        }
        return false;
    }

    void QueueEditorParameterPreview() {
        editorParameterPreviewDirty_ = true;
        if (!editorParameterPreviewTimerArmed_) {
            editorParameterPreviewTimerArmed_ = SetTimer(hwnd_, kEditorParameterPreviewTimerId, 32u, nullptr) != 0;
            if (!editorParameterPreviewTimerArmed_) RefreshEditSessionPreview();
        }
    }

    void EnsureEditorPaneScrollBars() {
        if (!editorInspectorScrollBar_)
            editorInspectorScrollBar_ = CreateWindowExW(0, L"SCROLLBAR", L"", WS_CHILD | SBS_VERT,
                0, 0, 1, 1, hwnd_, nullptr, instance_, nullptr);
        if (!editorHistoryScrollBar_)
            editorHistoryScrollBar_ = CreateWindowExW(0, L"SCROLLBAR", L"", WS_CHILD | SBS_VERT,
                0, 0, 1, 1, hwnd_, nullptr, instance_, nullptr);
    }

    void UpdateEditorPaneScrollInfo(HWND control, float maximum, float position, float visibleHeight) {
        if (!control) return;
        SCROLLINFO info{sizeof(SCROLLINFO)};
        info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        info.nMin = 0;
        info.nPage = static_cast<UINT>(std::max(1.0f, std::ceil(visibleHeight)));
        info.nMax = static_cast<int>(std::ceil(maximum)) + static_cast<int>(info.nPage) - 1;
        info.nPos = static_cast<int>(std::lround(position));
        SCROLLINFO previous{sizeof(SCROLLINFO)};
        previous.fMask = info.fMask;
        if (!GetScrollInfo(control, SB_CTL, &previous) || previous.nMax != info.nMax ||
            previous.nPage != info.nPage || previous.nPos != info.nPos)
            SetScrollInfo(control, SB_CTL, &info, TRUE);
    }

    bool HandleEditorPaneScroll(HWND control, UINT code) {
        const bool inspector = control && control == editorInspectorScrollBar_;
        if (!inspector && (!control || control != editorHistoryScrollBar_)) return false;
        if (!EditorInspectorSurfaceVisible() || (!inspector && !FullEditorVisible())) return true;
        const auto layout = CurrentEditorShellLayout();
        const auto inspectorLayout = inspector ? CurrentEditorInspectorLayout(layout) : fasticc::EditorInspectorLayout{};
        const auto historyPanel = EditorRect(layout.history);
        const float maximum = inspector ? inspectorLayout.maximumScrollOffsetPx :
            EditHistoryMaximumScroll(historyPanel, editWorkspaceRuntime_.Session().History().size());
        float& position = inspector ? editorInspectorScrollOffset_ : editHistoryScrollOffset_;
        float next = position;
        const float page = inspector ? inspectorLayout.scrollPagePx :
            std::max(UiF(30.0f), historyPanel.bottom - historyPanel.top - UiF(8.0f));
        switch (code) {
            case SB_TOP: next = 0.0f; break;
            case SB_BOTTOM: next = maximum; break;
            case SB_LINEUP: next -= UiF(30.0f); break;
            case SB_LINEDOWN: next += UiF(30.0f); break;
            case SB_PAGEUP: next -= page; break;
            case SB_PAGEDOWN: next += page; break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION: {
                SCROLLINFO info{sizeof(SCROLLINFO)}; info.fMask = SIF_TRACKPOS;
                if (GetScrollInfo(control, SB_CTL, &info)) next = static_cast<float>(info.nTrackPos);
                break;
            }
            default: return true;
        }
        const float clamped = std::clamp(next, 0.0f, maximum);
        if (std::fabs(clamped - position) < 0.01f) return true;
        ScopedEditorLayoutRedraw redraw(this);
        position = clamped;
        LayoutToolbarButtons();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
