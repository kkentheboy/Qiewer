int LogoCoord(int origin, int size, double value) noexcept {
    return origin + static_cast<int>(std::lround(
        static_cast<double>(size) * value / kLoadingLogoViewSize));
}

HRGN CreateLoadingLogoRegion(int left, int top, int size) {
    // Geometry is the white Q mark from resources/qiwer_logo2_final.svg.
    // The orange rounded-square background is intentionally excluded.
    HRGN outer = CreateEllipticRgn(
        LogoCoord(left, size, 13.874233), LogoCoord(top, size, 13.901411),
        LogoCoord(left, size, 157.874233), LogoCoord(top, size, 157.901411));
    HRGN inner = CreateEllipticRgn(
        LogoCoord(left, size, 34.263820), LogoCoord(top, size, 29.595136),
        LogoCoord(left, size, 106.484646), LogoCoord(top, size, 101.815962));
    HRGN mark = CreateRectRgn(0, 0, 0, 0);
    if (!outer || !inner || !mark) {
        if (mark) DeleteObject(mark);
        if (inner) DeleteObject(inner);
        if (outer) DeleteObject(outer);
        return nullptr;
    }
    CombineRgn(mark, outer, inner, RGN_DIFF);
    POINT tail[] = {
        {LogoCoord(left, size, 118.674847), LogoCoord(top, size, 172.564417)},
        {LogoCoord(left, size, 171.975460), LogoCoord(top, size, 117.791411)},
        {LogoCoord(left, size, 171.975460), LogoCoord(top, size, 172.564417)},
    };
    HRGN tailRegion = CreatePolygonRgn(tail, ARRAYSIZE(tail), WINDING);
    if (tailRegion) {
        CombineRgn(mark, mark, tailRegion, RGN_OR);
        DeleteObject(tailRegion);
    }
    DeleteObject(inner);
    DeleteObject(outer);
    return mark;
}

double LoadingLogoProgress(const WorkspaceState& s, ULONGLONG now = GetTickCount64()) noexcept {
    if (s.loadingStartedAt == 0u || now < s.loadingStartedAt) return 0.0;
    const double elapsed = static_cast<double>(now - s.loadingStartedAt);
    // Opening the PDF-compatible source is the first real stage.  Keep this
    // portion below 62%; it is time-shaped feedback, not a claimed PDFium %.
    double progress = 0.62 * (1.0 - std::exp(-elapsed / 900.0));
    progress = std::clamp(progress, 0.0, 0.62);
    if (s.loadingVectorOpenedAt != 0u && now >= s.loadingVectorOpenedAt) {
        const double renderElapsed = static_cast<double>(now - s.loadingVectorOpenedAt);
        const double t = std::clamp(renderElapsed / 240.0, 0.0, 1.0);
        const double eased = 1.0 - std::pow(1.0 - t, 3.0);
        // The first viewport bitmap is the completion signal.  Never paint a
        // fully-filled logo while PDFium is still rendering; the loading mark
        // is removed as soon as that first preview is adopted.
        progress = std::max(progress, 0.62 + 0.35 * eased);
    }
    return std::clamp(progress, 0.0, 0.97);
}

void CompositePreviewOntoEditorBackground(AiBitmap& bitmap) {
    if (bitmap.Empty()) return;
    const COLORREF background = editorshell::kCanvasColor;
    // Avoid Win32 Get*Value macros here: with a constexpr COLORREF, MSVC 19.44
    // can diagnose the macro's internal BYTE cast as C4310 under /WX. Extract
    // channels in COLORREF's 0x00BBGGRR layout without any narrowing cast.
    const float bgR = static_cast<float>(background & 0xFFu) / 255.0f;
    const float bgG = static_cast<float>((background >> 8u) & 0xFFu) / 255.0f;
    const float bgB = static_cast<float>((background >> 16u) & 0xFFu) / 255.0f;
    for (std::size_t i = 0; i + 3 < bitmap.bgra.size(); i += 4) {
        const float a = bitmap.bgra[i + 3] / 255.0f;
        const float inv = 1.0f - a;
        bitmap.bgra[i] = static_cast<std::uint8_t>(std::lround(
            std::clamp(bitmap.bgra[i] / 255.0f * a + bgB * inv, 0.0f, 1.0f) * 255.0f));
        bitmap.bgra[i + 1] = static_cast<std::uint8_t>(std::lround(
            std::clamp(bitmap.bgra[i + 1] / 255.0f * a + bgG * inv, 0.0f, 1.0f) * 255.0f));
        bitmap.bgra[i + 2] = static_cast<std::uint8_t>(std::lround(
            std::clamp(bitmap.bgra[i + 2] / 255.0f * a + bgR * inv, 0.0f, 1.0f) * 255.0f));
        bitmap.bgra[i + 3] = 255u;
    }
}

void DrawLoadingLogoMark(WorkspaceState& s, HDC dc, const RECT& rc) {
    const int size = std::max(UiPx(s.hwnd, 72), 52);
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2 - UiPx(s.hwnd, 18);
    const int left = cx - size / 2;
    const int top = cy - size / 2;
    HRGN mark = CreateLoadingLogoRegion(left, top, size);
    if (!mark) return;

    HBRUSH gray = CreateSolidBrush(RGB(143, 143, 143));
    if (gray) {
        FillRgn(dc, mark, gray);
        DeleteObject(gray);
    }

    const double progress = LoadingLogoProgress(s);
    if (progress > 0.0) {
        const int fillTop = top + static_cast<int>(std::floor(
            static_cast<double>(size) * (1.0 - progress)));
        const int saved = SaveDC(dc);
        SelectClipRgn(dc, mark);
        IntersectClipRect(dc, left, std::max(top, fillTop), left + size, top + size);
        // Match the official SVG's vertical #FFD373 -> #D98700 gradient. The
        // gradient is anchored to the complete mark while only the revealed
        // lower portion is clipped in, so the final 100% state matches the logo.
        TRIVERTEX vertices[2] = {
            {left, top, 0xFF00, 0xD300, 0x7300, 0xFF00},
            {left + size, top + size, 0xD900, 0x8700, 0x0000, 0xFF00},
        };
        GRADIENT_RECT gradient{0, 1};
        GradientFill(dc, vertices, ARRAYSIZE(vertices), &gradient, 1, GRADIENT_FILL_RECT_V);
        RestoreDC(dc, saved);
    }
    DeleteObject(mark);

    RECT textRect{rc.left, cy + size / 2 + UiPx(s.hwnd, 18), rc.right,
        cy + size / 2 + UiPx(s.hwnd, 50)};
    const wchar_t* text = s.opened ? L"正在渲染 AI 矢量内容…" : L"正在打开 AI 矢量源…";
    DrawTextW(dc, text, -1, &textRect, DT_CENTER | DT_TOP | DT_SINGLELINE);
}

void ReleasePaintBackbuffer(WorkspaceState& s) noexcept {
    if (s.backbufferDc) {
        if (s.backbufferOldBitmap) SelectObject(s.backbufferDc, s.backbufferOldBitmap);
        s.backbufferOldBitmap = nullptr;
        if (s.backbufferBitmap) DeleteObject(s.backbufferBitmap);
        s.backbufferBitmap = nullptr;
        DeleteDC(s.backbufferDc);
        s.backbufferDc = nullptr;
    }
    s.backbufferWidth = 0;
    s.backbufferHeight = 0;
}

void ReleaseD2DResources(WorkspaceState& s) noexcept {
    s.d2dHandleFillBrush.Reset();
    s.d2dTransformBrush.Reset();
    s.d2dSelectionBrush.Reset();
    s.d2dCanvasBrush.Reset();
    s.d2dDetailBitmap.Reset();
    s.d2dPreviewBitmap.Reset();
    s.d2dGdiInterop.Reset();
    s.d2dContext.Reset();
    s.d2dTarget.Reset();
    s.d2dPreviewDirty = true;
    s.d2dDetailDirty = true;
}

bool EnsureD2DTarget(WorkspaceState& s) noexcept {
    if (!s.hwnd || !IsWindow(s.hwnd)) return false;
    if (!s.d2dFactory) {
        if (FAILED(D2D1CreateFactory(
                D2D1_FACTORY_TYPE_SINGLE_THREADED,
                s.d2dFactory.ReleaseAndGetAddressOf()))) {
            return false;
        }
    }
    RECT rc{};
    GetClientRect(s.hwnd, &rc);
    const UINT width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    const UINT height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
    if (!s.d2dTarget) {
        const auto hwndProps = D2D1::HwndRenderTargetProperties(
            s.hwnd, D2D1::SizeU(width, height), D2D1_PRESENT_OPTIONS_NONE);
        const auto pixelFmt = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE);
        HRESULT hr = s.d2dFactory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_HARDWARE, pixelFmt, 96.0f, 96.0f,
                D2D1_RENDER_TARGET_USAGE_GDI_COMPATIBLE),
            hwndProps, s.d2dTarget.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            hr = s.d2dFactory->CreateHwndRenderTarget(
                D2D1::RenderTargetProperties(
                    D2D1_RENDER_TARGET_TYPE_DEFAULT, pixelFmt, 96.0f, 96.0f,
                    D2D1_RENDER_TARGET_USAGE_GDI_COMPATIBLE),
                hwndProps, s.d2dTarget.ReleaseAndGetAddressOf());
        }
        if (FAILED(hr) || !s.d2dTarget) return false;
        s.d2dTarget->SetDpi(96.0f, 96.0f);
        s.d2dContext.Reset();
        s.d2dTarget.As(&s.d2dContext);
        if (FAILED(s.d2dTarget.As(&s.d2dGdiInterop)) || !s.d2dGdiInterop) {
            ReleaseD2DResources(s);
            return false;
        }
        const COLORREF canvasRef = editorshell::kCanvasColor;
        const auto d2dColor = [](COLORREF c) {
            return D2D1::ColorF(static_cast<float>(c & 0xFFu) / 255.0f, static_cast<float>((c >> 8u) & 0xFFu) / 255.0f, static_cast<float>((c >> 16u) & 0xFFu) / 255.0f);
        };
        if (FAILED(s.d2dTarget->CreateSolidColorBrush(d2dColor(canvasRef), s.d2dCanvasBrush.ReleaseAndGetAddressOf())) ||
            FAILED(s.d2dTarget->CreateSolidColorBrush(d2dColor(editorshell::kBrandAccent), s.d2dSelectionBrush.ReleaseAndGetAddressOf())) ||
            FAILED(s.d2dTarget->CreateSolidColorBrush(d2dColor(editorshell::kBrandAccent), s.d2dTransformBrush.ReleaseAndGetAddressOf())) ||
            FAILED(s.d2dTarget->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f), s.d2dHandleFillBrush.ReleaseAndGetAddressOf()))) {
            ReleaseD2DResources(s);
            return false;
        }
        s.d2dPreviewDirty = true;
        s.d2dDetailDirty = true;
    } else {
        const D2D1_SIZE_U current = s.d2dTarget->GetPixelSize();
        if (current.width != width || current.height != height) {
            if (FAILED(s.d2dTarget->Resize(D2D1::SizeU(width, height)))) {
                ReleaseD2DResources(s);
                return EnsureD2DTarget(s);
            }
        }
    }
    return true;
}

bool EnsureD2DAiBitmap(WorkspaceState& s, const AiBitmap& src,
    Microsoft::WRL::ComPtr<ID2D1Bitmap>& out, bool& dirty) noexcept {
    if (!s.d2dTarget || src.Empty() || src.width == 0u || src.height == 0u ||
        src.bgra.size() != static_cast<std::size_t>(src.width) * src.height * 4u) {
        out.Reset();
        dirty = false;
        return false;
    }
    if (!dirty && out) {
        const D2D1_SIZE_U sz = out->GetPixelSize();
        if (sz.width == src.width && sz.height == src.height) return true;
    }
    const auto props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
    const HRESULT hr = s.d2dTarget->CreateBitmap(
        D2D1::SizeU(src.width, src.height), src.bgra.data(), src.width * 4u,
        props, out.ReleaseAndGetAddressOf());
    dirty = FAILED(hr);
    return SUCCEEDED(hr);
}

void DrawAiBitmapD2D(WorkspaceState& s, ID2D1Bitmap* bmp, const RECT& dstRect, bool interactive) noexcept {
    if (!bmp || dstRect.right <= dstRect.left || dstRect.bottom <= dstRect.top) return;
    const D2D1_RECT_F destF = D2D1::RectF(
        static_cast<float>(dstRect.left), static_cast<float>(dstRect.top),
        static_cast<float>(dstRect.right), static_cast<float>(dstRect.bottom));
    const D2D1_SIZE_U srcSize = bmp->GetPixelSize();
    const float scale = std::max(
        (destF.right - destF.left) / std::max(1.0f, static_cast<float>(srcSize.width)),
        (destF.bottom - destF.top) / std::max(1.0f, static_cast<float>(srcSize.height)));
    if (s.d2dContext) {
        const D2D1_INTERPOLATION_MODE interp = interactive
            ? D2D1_INTERPOLATION_MODE_LINEAR
            : (scale >= 3.0f ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                             : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        s.d2dContext->DrawBitmap(bmp, &destF, 1.0f, interp);
    } else if (s.d2dTarget) {
        const D2D1_BITMAP_INTERPOLATION_MODE interp = (!interactive && scale >= 3.0f)
            ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
            : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
        s.d2dTarget->DrawBitmap(bmp, &destF, 1.0f, interp);
    }
}

bool PaintWithD2D(WorkspaceState& s) {
    if (!EnsureD2DTarget(s) || !s.d2dTarget || !s.d2dGdiInterop) return false;
    RECT rc{};
    GetClientRect(s.hwnd, &rc);
    if (rc.right <= rc.left || rc.bottom <= rc.top) return true;

    RECT imageRect{};
    const bool hasCanvas = s.canvasRect.right > s.canvasRect.left && s.canvasRect.bottom > s.canvasRect.top;
    const COLORREF bg = editorshell::kCanvasColor;
    const bool interactive = s.panning || s.transformDragKind != TransformDragKind::None ||
        s.entryAnimationStartedAt != 0u || s.exitAnimationActive;

    s.d2dTarget->BeginDraw();
    s.d2dTarget->SetTransform(D2D1::Matrix3x2F::Identity());
    s.d2dTarget->Clear(D2D1::ColorF(static_cast<float>(bg & 0xFFu) / 255.0f, static_cast<float>((bg >> 8u) & 0xFFu) / 255.0f, static_cast<float>((bg >> 16u) & 0xFFu) / 255.0f));

    if (!s.preview.Empty() && hasCanvas) {
        const D2D1_RECT_F canvasClip = D2D1::RectF(
            static_cast<float>(s.canvasRect.left), static_cast<float>(s.canvasRect.top),
            static_cast<float>(s.canvasRect.right), static_cast<float>(s.canvasRect.bottom));
        s.d2dTarget->PushAxisAlignedClip(canvasClip, D2D1_ANTIALIAS_MODE_ALIASED);
        imageRect = FitBitmapRect(s);
        if (EnsureD2DAiBitmap(s, s.preview, s.d2dPreviewBitmap, s.d2dPreviewDirty)) {
            DrawAiBitmapD2D(s, s.d2dPreviewBitmap.Get(), imageRect, interactive);
        }
        if (!s.detailPreview.Empty() && s.detailPagePixelWidth && s.detailPagePixelHeight &&
            s.detailViewWidth && s.detailViewHeight) {
            const double sx = static_cast<double>(imageRect.right - imageRect.left) / s.detailPagePixelWidth;
            const double sy = static_cast<double>(imageRect.bottom - imageRect.top) / s.detailPagePixelHeight;
            const RECT detailRect{
                imageRect.left + static_cast<int>(std::lround(s.detailViewX * sx)),
                imageRect.top + static_cast<int>(std::lround(s.detailViewY * sy)),
                imageRect.left + static_cast<int>(std::lround((s.detailViewX + s.detailViewWidth) * sx)),
                imageRect.top + static_cast<int>(std::lround((s.detailViewY + s.detailViewHeight) * sy))
            };
            if (EnsureD2DAiBitmap(s, s.detailPreview, s.d2dDetailBitmap, s.d2dDetailDirty)) {
                DrawAiBitmapD2D(s, s.d2dDetailBitmap.Get(), detailRect, interactive);
            }
        }
        const auto* page = CurrentPage(s);
        if (page) {
            const float selStroke = std::max(1.0f, static_cast<float>(UiPx(s.hwnd, 2)));
            if (s.d2dSelectionBrush) {
                for (const auto id : s.selection) {
                    const auto* e = FindElement(s, id);
                    if (!e || !e->bounds.Valid()) continue;
                    const RECT box = PageBoundsToClientRect(s, e->bounds);
                    s.d2dTarget->DrawRectangle(
                        D2D1::RectF(static_cast<float>(box.left), static_cast<float>(box.top),
                                    static_cast<float>(box.right), static_cast<float>(box.bottom)),
                        s.d2dSelectionBrush.Get(), selStroke);
                }
            }
            if (s.toolMode == ToolMode::Transform && s.supportsTransform && !s.selection.empty() &&
                s.d2dTransformBrush && s.d2dHandleFillBrush) {
                const AiRectF unionBounds = SelectionUnionBounds(s);
                if (unionBounds.Valid()) {
                    const RECT box = PageBoundsToClientRect(s, unionBounds);
                    const float xformStroke = std::max(1.0f, static_cast<float>(UiPx(s.hwnd, 1)));
                    s.d2dTarget->DrawRectangle(
                        D2D1::RectF(static_cast<float>(box.left), static_cast<float>(box.top),
                                    static_cast<float>(box.right), static_cast<float>(box.bottom)),
                        s.d2dTransformBrush.Get(), xformStroke);
                    const float radius = static_cast<float>(std::max(3, UiPx(s.hwnd, 4)));
                    const auto drawHandle = [&](int hx, int hy) {
                        const D2D1_RECT_F hr = D2D1::RectF(
                            static_cast<float>(hx) - radius, static_cast<float>(hy) - radius,
                            static_cast<float>(hx) + radius + 1.0f, static_cast<float>(hy) + radius + 1.0f);
                        s.d2dTarget->FillRectangle(hr, s.d2dHandleFillBrush.Get());
                        s.d2dTarget->DrawRectangle(hr, s.d2dTransformBrush.Get(), xformStroke);
                    };
                    drawHandle(box.left, box.top);
                    drawHandle(box.right, box.top);
                    drawHandle(box.left, box.bottom);
                    drawHandle(box.right, box.bottom);
                }
            }
        }
        s.d2dTarget->PopAxisAlignedClip();
    }

    if (s.preview.Empty() || !s.exitAnimationActive) {
        HDC interopDc = nullptr;
        if (SUCCEEDED(s.d2dGdiInterop->GetDC(D2D1_DC_INITIALIZE_MODE_COPY, &interopDc)) && interopDc) {
            if (s.preview.Empty()) {
                SetBkMode(interopDc, TRANSPARENT);
                SetTextColor(interopDc, editorshell::kTextSecondary);
                SelectObject(interopDc, UiFont(s));
                RECT messageRect = s.canvasRect;
                const bool openTimedOut = s.openWatchdogExpired &&
                    s.openWatchdogExpired->load(std::memory_order_acquire);
                if (!s.canvasError.empty() || openTimedOut) {
                    const std::wstring reason = !s.canvasError.empty() ? s.canvasError :
                        L"解析超过 8 秒，文件的 PDF 对象结构过于复杂或 PDFium 未能返回";
                    const std::wstring text = L"无法显示 AI / PDF 编辑内容\n" + reason +
                        L"\n\n请退出编辑后重试";
                    const int inset = std::max(24, UiPx(s.hwnd, 80));
                    InflateRect(&messageRect, -inset, -inset);
                    DrawTextW(interopDc, text.c_str(), -1, &messageRect,
                        DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
                } else {
                    DrawLoadingLogoMark(s, interopDc, s.canvasRect);
                }
            }
            if (!s.exitAnimationActive) {
                editorshell::DrawDockedFrame(interopDc, rc, s.canvasRect);
                const float scale = static_cast<float>(WorkspaceDpi(s.hwnd)) / 96.0f;
                editorshell::DrawInspectorHeader(
                    interopDc, s.inspectorHeaderRect,
                    s.sectionFont ? s.sectionFont : s.uiFont,
                    s.toolMode == ToolMode::SingleColor ? L"单色修改"
                        : s.toolMode == ToolMode::ColorCluster ? L"颜色簇"
                        : s.toolMode == ToolMode::Transform ? L"移动 / 缩放"
                        : L"选择 / 移动",
                    scale);
                if (s.hasPropertyCard && s.propertyCardRect.right > s.propertyCardRect.left &&
                    s.propertyCardRect.bottom > s.propertyCardRect.top) {
                    editorshell::PaintSmoothRoundRect(
                        interopDc, s.propertyCardRect, 10.0f * scale,
                        editorshell::kPanelColor, true, editorshell::kSurfaceCard,
                        true, editorshell::kDividerColor, std::max(1.0f, scale));
                }
                editorshell::DrawHistoryPane(interopDc, s.inspectorSplit, s.uiFont, s.historyCollapsed,
                    static_cast<int>(s.history.size() + 1), static_cast<int>(s.historyCursor),
                    s.historyScroll, scale,
                    [&s](int i) -> std::wstring {
                        if (i == 0) return L"原始状态";
                        switch (s.history[static_cast<std::size_t>(i - 1)].kind) {
                            case HistoryEntry::Kind::Visibility: return L"图层可见性";
                            case HistoryEntry::Kind::Adjustment: return L"色彩调整";
                            case HistoryEntry::Kind::FillColorBatch: return L"修改颜色";
                            case HistoryEntry::Kind::Transform: return L"变换元素";
                        }
                        return L"编辑操作";
                    });
            }
            s.d2dGdiInterop->ReleaseDC(nullptr);
        }
    }

    const HRESULT endHr = s.d2dTarget->EndDraw();
    if (endHr == D2DERR_RECREATE_TARGET) {
        ReleaseD2DResources(s);
        return false;
    }
    return SUCCEEDED(endHr);
}

bool EnsurePaintBackbuffer(WorkspaceState& s, HDC target, int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (s.backbufferDc && s.backbufferBitmap && s.backbufferWidth == width && s.backbufferHeight == height)
        return true;
    ReleasePaintBackbuffer(s);
    s.backbufferDc = CreateCompatibleDC(target);
    if (!s.backbufferDc) return false;
    s.backbufferBitmap = CreateCompatibleBitmap(target, width, height);
    if (!s.backbufferBitmap) { ReleasePaintBackbuffer(s); return false; }
    s.backbufferOldBitmap = SelectObject(s.backbufferDc, s.backbufferBitmap);
    s.backbufferWidth = width;
    s.backbufferHeight = height;
    return true;
}

void PaintToSurface(WorkspaceState& s, HDC dc) {
    RECT rc{}; GetClientRect(s.hwnd, &rc);
    RECT imageRect{};
    {
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::AiPaintBase,
            AiMetricContext(s.generation, L"paint_base", s.previewGeneration, s.pageIndex,
                s.snapshot.pages.size(), s.preview.width, s.preview.height,
                CurrentPage(s) ? CurrentPage(s)->elements.size() : 0));
        // Keep the editor on Qiewer's normal light canvas instead of switching to
        // a separate dark application surface when edit mode starts.
        HBRUSH bg = CreateSolidBrush(editorshell::kCanvasColor);
        FillRect(dc, &rc, bg); DeleteObject(bg);

        if (s.preview.Empty()) {
            // Never paint a captured browser/XMP bitmap in AI edit mode.  Until the
            // first PDFium vector-source render is ready, show an explicit loading
            // state so a raster preview can never masquerade as editable artwork.
            SetBkMode(dc, TRANSPARENT); SetTextColor(dc, editorshell::kTextSecondary);
            SelectObject(dc, UiFont(s));
            RECT messageRect = s.canvasRect;
            const bool openTimedOut = s.openWatchdogExpired &&
                s.openWatchdogExpired->load(std::memory_order_acquire);
            if (!s.canvasError.empty() || openTimedOut) {
                const std::wstring reason = !s.canvasError.empty() ? s.canvasError :
                    L"解析超过 8 秒，文件的 PDF 对象结构过于复杂或 PDFium 未能返回";
                const std::wstring text = L"无法显示 AI / PDF 编辑内容\n" + reason +
                    L"\n\n请退出编辑后重试";
                const int inset = std::max(24, UiPx(s.hwnd, 80));
                InflateRect(&messageRect, -inset, -inset);
                DrawTextW(dc, text.c_str(), -1, &messageRect,
                    DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
            } else {
                DrawLoadingLogoMark(s, dc, s.canvasRect);
            }
        } else {
            imageRect = FitBitmapRect(s);
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = static_cast<LONG>(s.preview.width);
            bmi.bmiHeader.biHeight = -static_cast<LONG>(s.preview.height);
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(dc, HALFTONE);
            StretchDIBits(dc, imageRect.left, imageRect.top, imageRect.right - imageRect.left, imageRect.bottom - imageRect.top,
                0, 0, static_cast<int>(s.preview.width), static_cast<int>(s.preview.height), s.preview.bgra.data(), &bmi,
                DIB_RGB_COLORS, SRCCOPY);
        }
    }

    if (!s.preview.Empty()) {
        if (!s.detailPreview.Empty() && s.detailPagePixelWidth && s.detailPagePixelHeight &&
            s.detailViewWidth && s.detailViewHeight) {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::AiPaintDetail,
                AiMetricContext(s.generation, L"paint_detail", s.previewGeneration, s.pageIndex,
                    s.snapshot.pages.size(), s.detailPreview.width, s.detailPreview.height,
                    CurrentPage(s) ? CurrentPage(s)->elements.size() : 0));
            const double sx = static_cast<double>(imageRect.right - imageRect.left) / s.detailPagePixelWidth;
            const double sy = static_cast<double>(imageRect.bottom - imageRect.top) / s.detailPagePixelHeight;
            RECT detailRect{
                imageRect.left + static_cast<int>(std::lround(s.detailViewX * sx)),
                imageRect.top + static_cast<int>(std::lround(s.detailViewY * sy)),
                imageRect.left + static_cast<int>(std::lround((s.detailViewX + s.detailViewWidth) * sx)),
                imageRect.top + static_cast<int>(std::lround((s.detailViewY + s.detailViewHeight) * sy))
            };
            BITMAPINFO detailInfo{};
            detailInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            detailInfo.bmiHeader.biWidth = static_cast<LONG>(s.detailPreview.width);
            detailInfo.bmiHeader.biHeight = -static_cast<LONG>(s.detailPreview.height);
            detailInfo.bmiHeader.biPlanes = 1;
            detailInfo.bmiHeader.biBitCount = 32;
            detailInfo.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(dc, HALFTONE);
            StretchDIBits(dc, detailRect.left, detailRect.top, detailRect.right - detailRect.left,
                detailRect.bottom - detailRect.top, 0, 0, static_cast<int>(s.detailPreview.width),
                static_cast<int>(s.detailPreview.height), s.detailPreview.bgra.data(), &detailInfo,
                DIB_RGB_COLORS, SRCCOPY);
        }

        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::AiPaintOverlay,
                AiMetricContext(s.generation, L"paint_overlay", s.previewGeneration, s.pageIndex,
                    s.snapshot.pages.size(), 0, 0,
                    CurrentPage(s) ? CurrentPage(s)->elements.size() : 0));
            const auto* page = CurrentPage(s);
            if (page) {
            HPEN pen = CreatePen(PS_SOLID, std::max(1, UiPx(s.hwnd, 2)), editorshell::kBrandAccent);
            const HGDIOBJ oldPen = SelectObject(dc, pen);
            const HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
            for (const auto id : s.selection) {
                const auto* e = FindElement(s, id);
                if (!e || !e->bounds.Valid()) continue;
                const RECT box = PageBoundsToClientRect(s, e->bounds);
                Rectangle(dc, box.left, box.top, box.right, box.bottom);
            }
            if (s.toolMode == ToolMode::Transform && s.supportsTransform && !s.selection.empty()) {
                const AiRectF unionBounds = SelectionUnionBounds(s);
                if (unionBounds.Valid()) {
                    const RECT box = PageBoundsToClientRect(s, unionBounds);
                    HPEN transformPen = CreatePen(PS_SOLID, std::max(1, UiPx(s.hwnd, 1)), editorshell::kBrandAccent);
                    const HGDIOBJ previousPen = SelectObject(dc, transformPen);
                    Rectangle(dc, box.left, box.top, box.right, box.bottom);
                    const int radius = std::max(3, UiPx(s.hwnd, 4));
                    HBRUSH handleBrush = CreateSolidBrush(RGB(255,255,255));
                    const HGDIOBJ previousBrush = SelectObject(dc, handleBrush);
                    const auto handle = [&](int x, int y) {
                        Rectangle(dc, x-radius, y-radius, x+radius+1, y+radius+1);
                    };
                    handle(box.left,box.top); handle(box.right,box.top);
                    handle(box.left,box.bottom); handle(box.right,box.bottom);
                    SelectObject(dc, previousBrush);
                    SelectObject(dc, previousPen);
                    DeleteObject(handleBrush);
                    DeleteObject(transformPen);
                }
            }
            SelectObject(dc, oldBrush); SelectObject(dc, oldPen); DeleteObject(pen);
            }
        }
    }

    if (!s.exitAnimationActive) {
        // Paint one square, contiguous shell around the hollow canvas. Child HWNDs
        // remain the owners of their controls; this is presentation only.
        editorshell::DrawDockedFrame(dc, rc, s.canvasRect);
        const float scale = static_cast<float>(WorkspaceDpi(s.hwnd))/96.0f;
        editorshell::DrawInspectorHeader(
            dc, s.inspectorHeaderRect,
            s.sectionFont ? s.sectionFont : s.uiFont,
            s.toolMode == ToolMode::SingleColor ? L"单色修改"
                : s.toolMode == ToolMode::ColorCluster ? L"颜色簇"
                : s.toolMode == ToolMode::Transform ? L"移动 / 缩放"
                : L"选择 / 移动",
            scale);
        if (s.hasPropertyCard && s.propertyCardRect.right > s.propertyCardRect.left &&
            s.propertyCardRect.bottom > s.propertyCardRect.top) {
            editorshell::PaintSmoothRoundRect(
                dc, s.propertyCardRect, 10.0f * scale,
                editorshell::kPanelColor, true, editorshell::kSurfaceCard,
                true, editorshell::kDividerColor, std::max(1.0f, scale));
        }
        editorshell::DrawHistoryPane(dc,s.inspectorSplit,s.uiFont,s.historyCollapsed,
            static_cast<int>(s.history.size()+1),static_cast<int>(s.historyCursor),s.historyScroll,scale,
            [&s](int i) -> std::wstring {
                if (i==0) return L"原始状态";
                switch (s.history[static_cast<std::size_t>(i-1)].kind) {
                    case HistoryEntry::Kind::Visibility: return L"图层可见性";
                    case HistoryEntry::Kind::Adjustment: return L"色彩调整";
                    case HistoryEntry::Kind::FillColorBatch: return L"修改颜色";
                    case HistoryEntry::Kind::Transform: return L"变换元素";
                }
                return L"编辑操作";
            });
    }
}

void Paint(WorkspaceState& s, HDC dc) {
    RECT rc{}; GetClientRect(s.hwnd, &rc);
    const int width = rc.right - rc.left;
    const int height = rc.bottom - rc.top;
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::AiPaint,
        AiMetricContext(s.generation, L"paint", s.previewGeneration, s.pageIndex,
            s.snapshot.pages.size(), static_cast<std::uint32_t>(std::max(width, 0)),
            static_cast<std::uint32_t>(std::max(height, 0)),
            CurrentPage(s) ? CurrentPage(s)->elements.size() : 0));
    if (PaintWithD2D(s)) return;
    if (!EnsurePaintBackbuffer(s, dc, width, height)) {
        PaintToSurface(s, dc);
        return;
    }
    // Compose background, vector bitmap and selection chrome off-screen, then
    // publish one BitBlt.  This removes the visible background->bitmap flash
    // that previously happened on every click/drag/slider interaction.
    PaintToSurface(s, s.backbufferDc);
    {
        fasticc::ScopedPerformanceStage bitBltTiming(
            fasticc::PerformanceStage::AiBitBlt,
            AiMetricContext(s.generation, L"bitblt", s.previewGeneration, s.pageIndex,
                s.snapshot.pages.size(), static_cast<std::uint32_t>(std::max(width, 0)),
                static_cast<std::uint32_t>(std::max(height, 0)),
                CurrentPage(s) ? CurrentPage(s)->elements.size() : 0));
        BitBlt(dc, 0, 0, width, height, s.backbufferDc, 0, 0, SRCCOPY);
    }
}
