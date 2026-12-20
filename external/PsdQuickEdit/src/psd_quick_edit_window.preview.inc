RECT ImagePreviewDrawRect(HWND hwnd) {
    if (g_exitAnimationActive && g_hostImageRectValid &&
        g_exitAnimationStartRect.right > g_exitAnimationStartRect.left &&
        g_exitAnimationStartRect.bottom > g_exitAnimationStartRect.top) {
        return qiewer::editorshell::EntryAnimatedRect(
            g_hostImageRect, g_exitAnimationStartRect, g_exitAnimationStartedAt);
    }
    RECT rc{};
    GetClientRect(hwnd, &rc);
    RECT canvas = g_canvasRect;
    if (canvas.right <= canvas.left || canvas.bottom <= canvas.top)
        canvas = rc;
    if (!g_psdDocumentViewportReady && g_hostImageRectValid &&
        g_hostImageRect.right > g_hostImageRect.left &&
        g_hostImageRect.bottom > g_hostImageRect.top) {
        const double sourceW = static_cast<double>(g_hostImageRect.right - g_hostImageRect.left);
        const double sourceH = static_cast<double>(g_hostImageRect.bottom - g_hostImageRect.top);
        const double scale = std::min(
            static_cast<double>(std::max(1L, canvas.right - canvas.left)) / sourceW,
            static_cast<double>(std::max(1L, canvas.bottom - canvas.top)) / sourceH);
        const int width = std::max(1, static_cast<int>(std::lround(sourceW * scale)));
        const int height = std::max(1, static_cast<int>(std::lround(sourceH * scale)));
        const int x = canvas.left + ((canvas.right - canvas.left) - width) / 2;
        const int y = canvas.top + ((canvas.bottom - canvas.top) - height) / 2;
        return qiewer::editorshell::EntryAnimatedRect(RECT{x,y,x+width,y+height},g_hostImageRect,g_entryAnimationStartedAt);
    }
    // RECT fields are Win32 LONG. Avoid STL template deduction entirely.
    int cw = static_cast<int>(canvas.right - canvas.left);
    int ch = static_cast<int>(canvas.bottom - canvas.top);
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;
    RECT out{canvas.left + 8, canvas.top + 8, canvas.right - 8, canvas.bottom - 8};
    if (g_imageCompositedPreview.width == 0 || g_imageCompositedPreview.height == 0) return qiewer::editorshell::EntryAnimatedRect(out,g_hostImageRect,g_entryAnimationStartedAt);
    const double s = std::min(
        static_cast<double>(std::max(1, cw - 16)) / g_imageCompositedPreview.width,
        static_cast<double>(std::max(1, ch - 16)) / g_imageCompositedPreview.height);
    const int dw = std::max(1, static_cast<int>(std::lround(g_imageCompositedPreview.width * s)));
    const int dh = std::max(1, static_cast<int>(std::lround(g_imageCompositedPreview.height * s)));
    out.left = canvas.left + (cw - dw) / 2;
    out.top = canvas.top + (ch - dh) / 2;
    out.right = out.left + dw;
    out.bottom = out.top + dh;
    if (std::isfinite(g_canvasZoom) && g_canvasZoom > 0.0 &&
        std::fabs(g_canvasZoom - 1.0) > 1e-9) {
        const double cx = (out.left + out.right) * 0.5;
        const double cy = (out.top + out.bottom) * 0.5;
        const double zoomedW = static_cast<double>(out.right - out.left) * g_canvasZoom;
        const double zoomedH = static_cast<double>(out.bottom - out.top) * g_canvasZoom;
        out.left = static_cast<LONG>(std::lround(cx - zoomedW * 0.5));
        out.top = static_cast<LONG>(std::lround(cy - zoomedH * 0.5));
        out.right = out.left + std::max<LONG>(1, static_cast<LONG>(std::lround(zoomedW)));
        out.bottom = out.top + std::max<LONG>(1, static_cast<LONG>(std::lround(zoomedH)));
    }
    return qiewer::editorshell::EntryAnimatedRect(out,g_hostImageRect,g_entryAnimationStartedAt);
}

constexpr double kPsdCanvasZoomMinimum = 0.25;
constexpr double kPsdCanvasZoomMaximum = 8.0;

bool ZoomPsdCanvasByWheel(HWND preview, WPARAM wParam, LPARAM lParam) {
    const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
    if (!delta) return false;
    POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    if (!preview || !ScreenToClient(preview, &point)) return false;
    if (g_canvasRect.right > g_canvasRect.left && g_canvasRect.bottom > g_canvasRect.top &&
        !PtInRect(&g_canvasRect, point)) return false;
    const double next = std::clamp(
        g_canvasZoom * std::pow(1.10, static_cast<double>(delta) / WHEEL_DELTA),
        kPsdCanvasZoomMinimum, kPsdCanvasZoomMaximum);
    if (std::fabs(next - g_canvasZoom) < 1e-9) return true;
    g_canvasZoom = next;
    QueueViewportRefinement();
    if (preview) {
        RECT damage = g_canvasRect;
        InvalidateRect(preview, &damage, FALSE);
    }
    return true;
}

uint8_t CheckerboardSample(uint32_t x, uint32_t y) noexcept {
    constexpr uint32_t kTileSize = 10u;
    constexpr uint8_t kLight = 232u;
    constexpr uint8_t kDark = 196u;
    return ((((x / kTileSize) + (y / kTileSize)) & 1u) != 0u) ? kDark : kLight;
}

void ConvertRasterToBgra(const psdtext::RgbRaster& src, std::vector<uint8_t>& dst) {
    dst.resize(static_cast<size_t>(src.width) * src.height * 4u);
    const bool hasAlpha = src.alpha.size() == static_cast<size_t>(src.width) * src.height;
    const size_t pixels = static_cast<size_t>(src.width) * src.height;
    if (!hasAlpha) {
        // Photoshop merged previews are normally opaque. Keep the common path
        // to one tight RGB->BGRA swizzle with no checkerboard divisions.
        for (size_t px = 0; px < pixels; ++px) {
            const size_t i = px * 3u;
            const size_t j = px * 4u;
            dst[j + 0] = src.rgb[i + 2];
            dst[j + 1] = src.rgb[i + 1];
            dst[j + 2] = src.rgb[i + 0];
            dst[j + 3] = 255;
        }
        return;
    }

    // Transparent replacement margins are shown as a checkerboard instead of
    // silently reusing the old Smart Object pixels. Iterate by rows so x/y do
    // not require modulo/division for every pixel.
    for (uint32_t y = 0; y < src.height; ++y) {
        for (uint32_t x = 0; x < src.width; ++x) {
            const size_t px = static_cast<size_t>(y) * src.width + x;
            const size_t i = px * 3u;
            const size_t j = px * 4u;
            const uint32_t a = src.alpha[px];
            const uint8_t checker = CheckerboardSample(x, y);
            const uint32_t ia = 255u - a;
            dst[j + 0] = static_cast<uint8_t>((static_cast<uint32_t>(src.rgb[i + 2]) * a +
                                               static_cast<uint32_t>(checker) * ia + 127u) / 255u);
            dst[j + 1] = static_cast<uint8_t>((static_cast<uint32_t>(src.rgb[i + 1]) * a +
                                               static_cast<uint32_t>(checker) * ia + 127u) / 255u);
            dst[j + 2] = static_cast<uint8_t>((static_cast<uint32_t>(src.rgb[i + 0]) * a +
                                               static_cast<uint32_t>(checker) * ia + 127u) / 255u);
            dst[j + 3] = 255;
        }
    }
}

void ConvertPreviewToBgra() {
    ConvertRasterToBgra(g_imageCompositedPreview, g_imagePreviewBgra);
}

void CompositePremultipliedBgraOverCheckerboard(
    std::vector<uint8_t>& bgra,
    uint32_t width,
    uint32_t height) {
    if (width == 0 || height == 0) return;
    const size_t pixels = static_cast<size_t>(width) * height;
    if (bgra.size() < pixels * 4u) return;
    bool hasAlpha = false;
    for (size_t px = 0; px < pixels; ++px) {
        if (bgra[px * 4u + 3u] < 255u) {
            hasAlpha = true;
            break;
        }
    }
    if (!hasAlpha) return;

    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t j = (static_cast<size_t>(y) * width + x) * 4u;
            const uint32_t a = bgra[j + 3u];
            if (a == 255u) continue;
            const uint8_t checker = CheckerboardSample(x, y);
            const uint32_t bg = (static_cast<uint32_t>(checker) * (255u - a) + 127u) / 255u;
            bgra[j + 0u] = static_cast<uint8_t>((std::min)(255u, static_cast<uint32_t>(bgra[j + 0u]) + bg));
            bgra[j + 1u] = static_cast<uint8_t>((std::min)(255u, static_cast<uint32_t>(bgra[j + 1u]) + bg));
            bgra[j + 2u] = static_cast<uint8_t>((std::min)(255u, static_cast<uint32_t>(bgra[j + 2u]) + bg));
            bgra[j + 3u] = 255u;
        }
    }
}

// Preview parity rule: replacement deltas must be solved at the native merged
// composite resolution. Downscaling the old Photoshop composite first mixes
// transparent/antialiased old Smart Object pixels into neighbouring pixels;
// subtracting the layer afterwards can then leave a visible old-image outline.
// Downscale only the finished composited result, using premultiplied alpha.
psdtext::RgbRaster ResizeRasterForPreview(
    const psdtext::RgbRaster& src,
    uint32_t maxEdge) {
    if (src.width == 0 || src.height == 0 || src.rgb.empty()) return {};
    if (maxEdge == 0 || std::max(src.width, src.height) <= maxEdge) return src;

    const double scale =
        static_cast<double>(maxEdge) /
        static_cast<double>(std::max(src.width, src.height));
    const uint32_t outW = std::max<uint32_t>(
        1u, static_cast<uint32_t>(std::lround(src.width * scale)));
    const uint32_t outH = std::max<uint32_t>(
        1u, static_cast<uint32_t>(std::lround(src.height * scale)));
    const bool hasAlpha =
        src.alpha.size() == static_cast<size_t>(src.width) * src.height;

    psdtext::RgbRaster out;
    out.width = outW;
    out.height = outH;
    out.rgb.resize(static_cast<size_t>(outW) * outH * 3u);
    if (hasAlpha) out.alpha.resize(static_cast<size_t>(outW) * outH);

    struct AxisSample {
        uint32_t i0 = 0;
        uint32_t i1 = 0;
        float w = 0.0f;
    };
    std::vector<AxisSample> xmap(outW);
    for (uint32_t x = 0; x < outW; ++x) {
        const double fx = ((static_cast<double>(x) + 0.5) * src.width / outW) - 0.5;
        const int raw0 = static_cast<int>(std::floor(fx));
        const int raw1 = raw0 + 1;
        xmap[x].i0 = static_cast<uint32_t>(std::clamp(raw0, 0, static_cast<int>(src.width) - 1));
        xmap[x].i1 = static_cast<uint32_t>(std::clamp(raw1, 0, static_cast<int>(src.width) - 1));
        xmap[x].w = static_cast<float>(fx - raw0);
    }

    // Precomputing X taps removes millions of floor/clamp/lambda calls from
    // every exact-preview downscale. Opaque Photoshop merged composites take
    // the simpler RGB-only branch; the alpha branch keeps premultiplied math.
    for (uint32_t y = 0; y < outH; ++y) {
        const double fy = ((static_cast<double>(y) + 0.5) * src.height / outH) - 0.5;
        const int rawY0 = static_cast<int>(std::floor(fy));
        const int rawY1 = rawY0 + 1;
        const uint32_t y0 = static_cast<uint32_t>(std::clamp(rawY0, 0, static_cast<int>(src.height) - 1));
        const uint32_t y1 = static_cast<uint32_t>(std::clamp(rawY1, 0, static_cast<int>(src.height) - 1));
        const float wy = static_cast<float>(fy - rawY0);
        const float iy = 1.0f - wy;
        const uint8_t* row0 = src.rgb.data() + static_cast<size_t>(y0) * src.width * 3u;
        const uint8_t* row1 = src.rgb.data() + static_cast<size_t>(y1) * src.width * 3u;
        const uint8_t* arow0 = hasAlpha ? src.alpha.data() + static_cast<size_t>(y0) * src.width : nullptr;
        const uint8_t* arow1 = hasAlpha ? src.alpha.data() + static_cast<size_t>(y1) * src.width : nullptr;
        uint8_t* dst = out.rgb.data() + static_cast<size_t>(y) * outW * 3u;
        uint8_t* adst = hasAlpha ? out.alpha.data() + static_cast<size_t>(y) * outW : nullptr;

        for (uint32_t x = 0; x < outW; ++x) {
            const auto& xm = xmap[x];
            const float wx = xm.w;
            const float ix = 1.0f - wx;
            const float w00 = ix * iy;
            const float w10 = wx * iy;
            const float w01 = ix * wy;
            const float w11 = wx * wy;
            const uint8_t* p00 = row0 + static_cast<size_t>(xm.i0) * 3u;
            const uint8_t* p10 = row0 + static_cast<size_t>(xm.i1) * 3u;
            const uint8_t* p01 = row1 + static_cast<size_t>(xm.i0) * 3u;
            const uint8_t* p11 = row1 + static_cast<size_t>(xm.i1) * 3u;

            if (!hasAlpha) {
                for (int c = 0; c < 3; ++c) {
                    const float v = w00 * p00[c] + w10 * p10[c] +
                                    w01 * p01[c] + w11 * p11[c];
                    dst[static_cast<size_t>(x) * 3u + static_cast<size_t>(c)] =
                        static_cast<uint8_t>(std::clamp<int>(
                            static_cast<int>(v + 0.5f), 0, 255));
                }
                continue;
            }

            const float a00 = arow0[xm.i0] / 255.0f;
            const float a10 = arow0[xm.i1] / 255.0f;
            const float a01 = arow1[xm.i0] / 255.0f;
            const float a11 = arow1[xm.i1] / 255.0f;
            const float outA = w00 * a00 + w10 * a10 + w01 * a01 + w11 * a11;
            for (int c = 0; c < 3; ++c) {
                const float premul = w00 * p00[c] * a00 + w10 * p10[c] * a10 +
                                     w01 * p01[c] * a01 + w11 * p11[c] * a11;
                const float straight = outA > 1e-8f ? premul / outA : 0.0f;
                dst[static_cast<size_t>(x) * 3u + static_cast<size_t>(c)] =
                    static_cast<uint8_t>(std::clamp<int>(
                        static_cast<int>(straight + 0.5f), 0, 255));
            }
            adst[x] = static_cast<uint8_t>(std::clamp<int>(
                static_cast<int>(outA * 255.0f + 0.5f), 0, 255));
        }
    }
    return out;
}

struct CachedLowerBackdrop {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::vector<uint8_t> rgb;
    std::vector<uint8_t> alpha;
    bool approximate = false;
};

struct CachedTransmittance {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::vector<uint8_t> values;
    bool usedApproximation = false;
    bool vectorMaskApprox = false;
    bool clippingHandled = false;
};

struct PreviewCompositorCache {
    std::unordered_map<uint64_t, std::shared_ptr<const CachedLowerBackdrop>> lowerBackdrops;
    std::unordered_map<uint64_t, std::shared_ptr<const CachedTransmittance>> transmittance;

    void trim() {
        // The cache is worker-local. Four entries cover the common selected
        // Smart Object/shared-instance cases without retaining many native-size
        // alpha/backdrop buffers after the user moves to unrelated layers.
        if (lowerBackdrops.size() > 4) lowerBackdrops.clear();
        if (transmittance.size() > 4) transmittance.clear();
    }
};

uint64_t PreviewHashMix(uint64_t h, uint64_t v) {
    return h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2));
}

uint64_t PreviewHashDouble(double v) {
    return static_cast<uint64_t>(std::hash<double>{}(v));
}

uint64_t PreviewHashImageLayer(uint64_t h, const ImageLayerUiInfo& ii) {
    h = PreviewHashMix(h, ii.stackIndex);
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.visible));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.adjustmentOrFill));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.curvesAdjustment));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.left));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.top));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.right));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.bottom));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.opacity));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.clipping));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.hasPixelMask));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.hasVectorMask));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.hasLayerEffects));
    h = PreviewHashMix(h, static_cast<uint64_t>(std::hash<std::string>{}(ii.blendMode)));
    h = PreviewHashMix(h, reinterpret_cast<uintptr_t>(ii.sourceImage.get()));
    h = PreviewHashMix(h, reinterpret_cast<uintptr_t>(ii.originalRaster.get()));
    h = PreviewHashMix(h, static_cast<uint64_t>(std::hash<std::wstring>{}(ii.replacementPath)));
    h = PreviewHashMix(h, static_cast<uint64_t>(std::hash<std::wstring>{}(ii.smartObjectId)));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.dirty));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.sourceWidth));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.sourceHeight));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.fitMode));
    h = PreviewHashMix(h, PreviewHashDouble(ii.userScale));
    h = PreviewHashMix(h, PreviewHashDouble(ii.offsetX));
    h = PreviewHashMix(h, PreviewHashDouble(ii.offsetY));
    h = PreviewHashMix(h, PreviewHashDouble(ii.imageRotation));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.containerMode));
    h = PreviewHashMix(h, PreviewHashDouble(ii.currentContainer.x));
    h = PreviewHashMix(h, PreviewHashDouble(ii.currentContainer.y));
    h = PreviewHashMix(h, PreviewHashDouble(ii.currentContainer.width));
    h = PreviewHashMix(h, PreviewHashDouble(ii.currentContainer.height));
    h = PreviewHashMix(h, PreviewHashDouble(ii.currentContainer.rotation));
    if (ii.curvesAdjustment && ii.curves.valid) {
        for (size_t c = 0; c < ii.curves.has_lut.size(); ++c) {
            h = PreviewHashMix(h, static_cast<uint64_t>(ii.curves.has_lut[c]));
            if (!ii.curves.has_lut[c]) continue;
            // Four 256-byte LUTs are tiny compared with even a single image row;
            // hash them so cache reuse never survives a Curves content change.
            for (uint8_t v : ii.curves.lut[c]) h = PreviewHashMix(h, v);
        }
    }
    return h;
}

uint64_t PreviewHashTextLayer(uint64_t h, const LayerInfo& li) {
    h = PreviewHashMix(h, li.stackIndex);
    h = PreviewHashMix(h, static_cast<uint64_t>(li.visible));
    h = PreviewHashMix(h, static_cast<uint64_t>(li.opacity));
    h = PreviewHashMix(h, static_cast<uint64_t>(li.clipping));
    h = PreviewHashMix(h, static_cast<uint64_t>(li.hasVectorMask));
    h = PreviewHashMix(h, static_cast<uint64_t>(li.hasLayerEffects));
    h = PreviewHashMix(h, static_cast<uint64_t>(std::hash<std::string>{}(li.blendMode)));
    h = PreviewHashMix(h, static_cast<uint64_t>(std::hash<std::wstring>{}(li.editedText)));
    h = PreviewHashMix(h, static_cast<uint64_t>(li.fontChanged));
    h = PreviewHashMix(h, static_cast<uint64_t>(li.fontSizeChanged));
    h = PreviewHashMix(h, PreviewHashDouble(li.editedFontSize));
    if (li.chosenFontPs) {
        h = PreviewHashMix(h, static_cast<uint64_t>(std::hash<std::wstring>{}(*li.chosenFontPs)));
    }
    return h;
}

uint64_t LowerBackdropCacheKey(
    const ITextDocument& doc, size_t targetIndex, uint32_t canvasW, uint32_t canvasH,
    int roiX0, int roiY0, int roiX1, int roiY1) {
    const auto& target = doc.imageInfo(targetIndex);
    uint64_t h = 0xcbf29ce484222325ull;
    h = PreviewHashMix(h, 0x4c4f574552ull); // LOWER
    h = PreviewHashMix(h, targetIndex);
    h = PreviewHashMix(h, target.stackIndex);
    h = PreviewHashMix(h, canvasW);
    h = PreviewHashMix(h, canvasH);
    h = PreviewHashMix(h, doc.documentWidth());
    h = PreviewHashMix(h, doc.documentHeight());
    h = PreviewHashMix(h, static_cast<uint64_t>(roiX0));
    h = PreviewHashMix(h, static_cast<uint64_t>(roiY0));
    h = PreviewHashMix(h, static_cast<uint64_t>(roiX1));
    h = PreviewHashMix(h, static_cast<uint64_t>(roiY1));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.x));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.y));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.width));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.height));
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        const auto& ii = doc.imageInfo(i);
        if (ii.visible && ii.stackIndex < target.stackIndex) {
            h = PreviewHashMix(h, i);
            h = PreviewHashImageLayer(h, ii);
        }
    }
    for (size_t i = 0; i < doc.layerCount(); ++i) {
        const auto& li = doc.info(i);
        if (li.visible && li.stackIndex < target.stackIndex) {
            h = PreviewHashMix(h, i);
            h = PreviewHashTextLayer(h, li);
        }
    }
    return h;
}

uint64_t TransmittanceCacheKey(
    const ITextDocument& doc, size_t targetIndex, uint32_t canvasW, uint32_t canvasH) {
    const auto& target = doc.imageInfo(targetIndex);
    uint64_t h = 0xcbf29ce484222325ull;
    h = PreviewHashMix(h, 0x5550504552ull); // UPPER
    h = PreviewHashMix(h, targetIndex);
    h = PreviewHashMix(h, target.stackIndex);
    h = PreviewHashMix(h, static_cast<uint64_t>(target.left));
    h = PreviewHashMix(h, static_cast<uint64_t>(target.top));
    h = PreviewHashMix(h, static_cast<uint64_t>(target.right));
    h = PreviewHashMix(h, static_cast<uint64_t>(target.bottom));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.x));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.y));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.width));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.height));
    h = PreviewHashMix(h, canvasW);
    h = PreviewHashMix(h, canvasH);
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        if (i == targetIndex) continue;
        const auto& ii = doc.imageInfo(i);
        if (ii.visible && ii.stackIndex > target.stackIndex && !ii.adjustmentOrFill) {
            h = PreviewHashMix(h, i);
            h = PreviewHashImageLayer(h, ii);
        }
    }
    for (size_t i = 0; i < doc.layerCount(); ++i) {
        const auto& li = doc.info(i);
        if (li.visible && li.stackIndex > target.stackIndex) {
            h = PreviewHashMix(h, i);
            h = PreviewHashTextLayer(h, li);
        }
    }
    return h;
}

bool CompositeImageEditsIntoDocument(
    const ITextDocument& doc,
    psdtext::RgbRaster& canvas,
    const std::unordered_set<size_t>* transparentReplacementLayers = nullptr,
    std::wstring* outNote = nullptr,
    const std::atomic<uint64_t>* generation = nullptr,
    uint64_t expectedGeneration = 0,
    const psdtext::RgbRaster* mergedTruthSource = nullptr,
    PreviewCompositorCache* compositorCache = nullptr,
    bool useInteractionSourcePreview = false) {
    auto cancelled = [&]() -> bool {
        return generation && generation->load(std::memory_order_relaxed) != expectedGeneration;
    };
    if (canvas.width == 0 || canvas.height == 0 || cancelled()) return false;
    const uint32_t docW = doc.documentWidth();
    const uint32_t docH = doc.documentHeight();
    if (docW == 0 || docH == 0) return false;
    std::wstring noteOut;

    std::vector<size_t> replacements;
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        const auto& image = doc.imageInfo(i);
        const bool suppressed = transparentReplacementLayers &&
            transparentReplacementLayers->contains(i);
        if (image.sourceImage || ImageContentTransformChanged(image) ||
            ImageContainerChanged(image) || suppressed) replacements.push_back(i);
    }
    if (replacements.empty()) {
        if (outNote) outNote->clear();
        return true;
    }

    // The Photoshop-saved merged composite is the visual source of truth.
    // Rebuilding the whole PSD stack ourselves loses adjustment layers, group
    // semantics, Smart Filters and vector masks. Instead, compute each edited
    // image layer's old-to-current contribution delta over the union of its
    // original/current bounds and attenuate it by the alpha coverage above it.
    // Preview callers already own an immutable Photoshop merged baseline. Use
    // that buffer directly instead of cloning the full RGB frame a second time.
    // Export/standalone callers can omit it and keep the old self-contained path.
    std::vector<uint8_t> mergedTruthOwned;
    const std::vector<uint8_t>* mergedTruthPtr = nullptr;
    if (mergedTruthSource &&
        mergedTruthSource->width == canvas.width &&
        mergedTruthSource->height == canvas.height &&
        mergedTruthSource->rgb.size() == canvas.rgb.size()) {
        mergedTruthPtr = &mergedTruthSource->rgb;
    } else {
        mergedTruthOwned = canvas.rgb;
        mergedTruthPtr = &mergedTruthOwned;
    }
    const auto& mergedTruth = *mergedTruthPtr;
    const double sxDoc = static_cast<double>(canvas.width) / docW;
    const double syDoc = static_cast<double>(canvas.height) / docH;
    const size_t canvasPixels = static_cast<size_t>(canvas.width) * canvas.height;

    bool usedApproximation = false;
    bool alphaChanged = false;
    bool unsupportedTargetBlend = false;
    bool vectorMaskApprox = false;
    bool clippingApprox = false;
    bool clippingHandled = false;
    bool curvesApplied = false;
    bool curvesSkipped = false;
    bool alphaDropBackdropSolved = false;
    bool lowerBackdropApprox = false;

    // Cache current image rasters. For edited layers this is the transformed
    // source at preview/export resolution; otherwise it is the original
    // Photoshop layer pixel cache (with ordinary pixel mask already applied by
    // psd_text_core).
    std::vector<std::optional<psdtext::ImageRaster>> currentImage(
        doc.imageLayerCount());
    std::vector<std::optional<psdtext::AlphaMaskRaster>> layerMasks(
        doc.imageLayerCount());
    std::vector<bool> layerMaskFetched(doc.imageLayerCount(), false);

    auto getLayerMask = [&](size_t index) -> const psdtext::AlphaMaskRaster* {
        if (index >= layerMasks.size()) return nullptr;
        if (!layerMaskFetched[index]) {
            layerMaskFetched[index] = true;
            layerMasks[index] = doc.originalImageMask(index);
        }
        return layerMasks[index] ? &*layerMasks[index] : nullptr;
    };

    auto getCurrentImage = [&](size_t index) -> const psdtext::ImageRaster* {
        if (index >= currentImage.size()) return nullptr;
        if (currentImage[index]) return &*currentImage[index];

        auto& ii = doc.imageInfo(index);
        const bool suppressed = transparentReplacementLayers && transparentReplacementLayers->contains(index);
        const bool needsTransform = ii.sourceImage || ImageContentTransformChanged(ii) || ImageContainerChanged(ii);
        if (suppressed) {
            const int64_t fullW = static_cast<int64_t>(ii.right) - ii.left;
            const int64_t fullH = static_cast<int64_t>(ii.bottom) - ii.top;
            if (fullW <= 0 || fullH <= 0) return nullptr;
            const uint32_t tw = std::max<uint32_t>(1u, static_cast<uint32_t>(std::max<long long>(1ll, std::llround(fullW * sxDoc))));
            const uint32_t th = std::max<uint32_t>(1u, static_cast<uint32_t>(std::max<long long>(1ll, std::llround(fullH * syDoc))));
            psdtext::ImageRaster transparent;
            transparent.width = tw;
            transparent.height = th;
            transparent.rgba.assign(static_cast<size_t>(tw) * th * 4u, 0u);
            currentImage[index] = std::move(transparent);
            return &*currentImage[index];
        }
        if (needsTransform) {
            const int64_t fullW = static_cast<int64_t>(ii.right) - ii.left;
            const int64_t fullH = static_cast<int64_t>(ii.bottom) - ii.top;
            if (fullW <= 0 || fullH <= 0) return nullptr;
            const uint32_t tw = std::max<uint32_t>(
                1u, static_cast<uint32_t>(std::max<long long>(
                    1ll, std::llround(fullW * sxDoc))));
            const uint32_t th = std::max<uint32_t>(
                1u, static_cast<uint32_t>(std::max<long long>(
                    1ll, std::llround(fullH * syDoc))));

            std::shared_ptr<DecodedReplacementImage> effectiveSource = ii.sourceImage;
            if (!effectiveSource && useInteractionSourcePreview) {
                effectiveSource = ii.interactionSourcePreview;
                if (!effectiveSource && ii.originalRaster) {
                    auto decoded = std::make_shared<DecodedReplacementImage>();
                    decoded->width = ii.originalRaster->width;
                    decoded->height = ii.originalRaster->height;
                    decoded->rgba = ii.originalRaster->rgba;
                    effectiveSource = std::move(decoded);
                }
            }
            if (!effectiveSource) {
                if (useInteractionSourcePreview) return nullptr;
                auto original = doc.originalImageRaster(index);
                if (!original) return nullptr;
                auto decoded = std::make_shared<DecodedReplacementImage>();
                decoded->width = original->width;
                decoded->height = original->height;
                decoded->rgba = std::move(original->rgba);
                effectiveSource = std::move(decoded);
            }
            ImageTransform transform;
            transform.fit_mode = ii.sourceImage ? ii.fitMode : ImageFitMode::Stretch;
            transform.scale = ii.userScale;
            transform.offset_x = ii.offsetX * sxDoc;
            transform.offset_y = ii.offsetY * syDoc;
            transform.rotation_degrees = ii.imageRotation + ii.currentContainer.rotation;
            try {
                currentImage[index] = TransformReplacementImage(
                    *effectiveSource, tw, th, transform, generation, expectedGeneration);
                if (cancelled()) return nullptr;
            } catch (...) {
                usedApproximation = true;
                return nullptr;
            }
        } else {
            if (useInteractionSourcePreview) {
                if (ii.interactionSourcePreview) {
                    currentImage[index] = psdtext::ImageRaster{
                        ii.interactionSourcePreview->width, ii.interactionSourcePreview->height,
                        ii.interactionSourcePreview->rgba};
                } else if (ii.originalRaster) {
                    currentImage[index] = *ii.originalRaster;
                } else {
                    return nullptr;
                }
            } else {
                auto original = doc.originalImageRaster(index);
                if (!original) return nullptr;
                currentImage[index] = std::move(*original);
            }
        }
        return &*currentImage[index];
    };

    auto sampleLayer = [&](const psdtext::ImageRaster& raster,
                           int32_t left, int32_t top,
                           int32_t right, int32_t bottom,
                           int x, int y,
                           uint8_t& r, uint8_t& g, uint8_t& b, uint8_t& a) -> bool {
        if (right <= left || bottom <= top || raster.width == 0 || raster.height == 0) return false;
        const double docX = (static_cast<double>(x) + 0.5) / sxDoc;
        const double docY = (static_cast<double>(y) + 0.5) / syDoc;
        if (docX < left || docX >= right || docY < top || docY >= bottom) return false;
        const double fw = static_cast<double>(right - left);
        const double fh = static_cast<double>(bottom - top);
        int sx = static_cast<int>(std::floor((docX - left) * raster.width / fw));
        int sy = static_cast<int>(std::floor((docY - top) * raster.height / fh));
        sx = std::clamp(sx, 0, static_cast<int>(raster.width) - 1);
        sy = std::clamp(sy, 0, static_cast<int>(raster.height) - 1);
        const size_t sp =
            (static_cast<size_t>(sy) * raster.width + static_cast<size_t>(sx)) * 4u;
        r = raster.rgba[sp + 0];
        g = raster.rgba[sp + 1];
        b = raster.rgba[sp + 2];
        a = raster.rgba[sp + 3];
        return true;
    };

    auto multiplyCoverage = [&](std::vector<uint8_t>& transmittance,
                                int roiX0, int roiY0, int roiX1, int roiY1,
                                const psdtext::ImageRaster& raster,
                                int32_t left, int32_t top,
                                int32_t right, int32_t bottom,
                                uint8_t opacity) {
        if (right <= left || bottom <= top || raster.width == 0 || raster.height == 0) return;
        const int roiW = std::max(0, roiX1 - roiX0);
        if (roiW == 0 || roiY1 <= roiY0) return;
        const int x0 = std::max<int>(roiX0, static_cast<int>(std::floor(left * sxDoc)));
        const int y0 = std::max<int>(roiY0, static_cast<int>(std::floor(top * syDoc)));
        const int x1 = std::min<int>(roiX1, static_cast<int>(std::ceil(right * sxDoc)));
        const int y1 = std::min<int>(roiY1, static_cast<int>(std::ceil(bottom * syDoc)));
        for (int y = y0; y < y1; ++y) {
            if (cancelled()) return;
            const size_t row = static_cast<size_t>(y - roiY0) * static_cast<size_t>(roiW);
            for (int x = x0; x < x1; ++x) {
                uint8_t r = 0, g = 0, b = 0, a = 0;
                if (!sampleLayer(raster, left, top, right, bottom, x, y, r, g, b, a)) continue;
                const uint32_t effectiveA =
                    (static_cast<uint32_t>(a) * opacity + 127u) / 255u;
                const size_t k = row + static_cast<size_t>(x - roiX0);
                transmittance[k] = static_cast<uint8_t>(
                    (static_cast<uint32_t>(transmittance[k]) * (255u - effectiveA) + 127u) / 255u);
            }
        }
    };

    auto sampleMaskValue = [&](const psdtext::AlphaMaskRaster* mask, int x, int y) -> uint8_t {
        if (!mask) return 255;
        const int32_t docX = static_cast<int32_t>(std::floor((static_cast<double>(x) + 0.5) / sxDoc));
        const int32_t docY = static_cast<int32_t>(std::floor((static_cast<double>(y) + 0.5) / syDoc));
        if (docX < mask->left || docX >= mask->right || docY < mask->top || docY >= mask->bottom) {
            return mask->default_value;
        }
        const uint32_t mw = static_cast<uint32_t>(mask->right - mask->left);
        const uint32_t mx = static_cast<uint32_t>(docX - mask->left);
        const uint32_t my = static_cast<uint32_t>(docY - mask->top);
        const size_t k = static_cast<size_t>(my) * mw + mx;
        return k < mask->alpha.size() ? mask->alpha[k] : mask->default_value;
    };

    auto hasCompositedContentBetween = [&](size_t lowerStack, size_t upperStack) -> bool {
        for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
            const auto& layer = doc.imageInfo(i);
            if (!layer.visible || layer.stackIndex <= lowerStack || layer.stackIndex >= upperStack) continue;
            if (layer.adjustmentOrFill) continue;
            if (layer.right > layer.left && layer.bottom > layer.top) return true;
        }
        for (size_t i = 0; i < doc.layerCount(); ++i) {
            const auto& layer = doc.info(i);
            if (!layer.visible || layer.stackIndex <= lowerStack || layer.stackIndex >= upperStack) continue;
            return true;
        }
        return false;
    };

    auto applyCurveLuts = [&](const psdtext::CurvesAdjustmentInfo& curves,
                              uint8_t& r, uint8_t& g, uint8_t& b) {
        if (curves.has_lut[1]) r = curves.lut[1][r];
        if (curves.has_lut[2]) g = curves.lut[2][g];
        if (curves.has_lut[3]) b = curves.lut[3][b];
        if (curves.has_lut[0]) {
            r = curves.lut[0][r];
            g = curves.lut[0][g];
            b = curves.lut[0][b];
        }
    };

    using LowerBackdrop = CachedLowerBackdrop;

    // Alpha-drop replacement needs the colour *below* the edited layer.  The
    // Photoshop merged composite cannot provide that colour because it already
    // contains the old target.  Reconstruct only this local lower backdrop,
    // solely for the missing alpha term; the final renderer still starts from
    // Photoshop's merged composite and patches only the user's replacement.
    auto buildLowerBackdrop = [&](const ImageLayerUiInfo& target,
                                  int roiX0, int roiY0, int roiX1, int roiY1) -> LowerBackdrop {
        (void)target;
        LowerBackdrop bg;
        bg.x0 = std::max(0, roiX0);
        bg.y0 = std::max(0, roiY0);
        bg.x1 = std::min(static_cast<int>(canvas.width), roiX1);
        bg.y1 = std::min(static_cast<int>(canvas.height), roiY1);
        const int bw = std::max(0, bg.x1 - bg.x0);
        const int bh = std::max(0, bg.y1 - bg.y0);
        const size_t pixels = static_cast<size_t>(bw) * static_cast<size_t>(bh);
        bg.rgb.assign(pixels * 3u, 0u);
        bg.alpha.assign(pixels, 0u);
        if (bw == 0 || bh == 0) return bg;

        struct Event {
            size_t stack = 0;
            bool text = false;
            size_t index = 0;
        };
        std::vector<Event> events;
        for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
            const auto& layer = doc.imageInfo(i);
            if (layer.visible && layer.stackIndex < target.stackIndex)
                events.push_back(Event{layer.stackIndex, false, i});
        }
        for (size_t i = 0; i < doc.layerCount(); ++i) {
            const auto& layer = doc.info(i);
            if (layer.visible && layer.stackIndex < target.stackIndex)
                events.push_back(Event{layer.stackIndex, true, i});
        }
        std::sort(events.begin(), events.end(), [](const Event& a, const Event& b) {
            return a.stack < b.stack;
        });

        auto overRaster = [&](const psdtext::ImageRaster& raster,
                              int32_t left, int32_t top, int32_t right, int32_t bottom,
                              uint8_t opacity, uint8_t clipping,
                              const std::string& blendMode) {
            if (blendMode != "norm" && blendMode != "pass") bg.approximate = true;
            if (right <= left || bottom <= top) return;
            const int lx0 = std::max(bg.x0, static_cast<int>(std::floor(left * sxDoc)));
            const int ly0 = std::max(bg.y0, static_cast<int>(std::floor(top * syDoc)));
            const int lx1 = std::min(bg.x1, static_cast<int>(std::ceil(right * sxDoc)));
            const int ly1 = std::min(bg.y1, static_cast<int>(std::ceil(bottom * syDoc)));
            for (int y = ly0; y < ly1; ++y) {
                if (cancelled()) return;
                for (int x = lx0; x < lx1; ++x) {
                    uint8_t sr = 0, sg = 0, sb = 0, sa8 = 0;
                    if (!sampleLayer(raster, left, top, right, bottom, x, y, sr, sg, sb, sa8)) continue;
                    const size_t k = static_cast<size_t>(y - bg.y0) * static_cast<size_t>(bw) +
                                     static_cast<size_t>(x - bg.x0);
                    uint32_t sa = (static_cast<uint32_t>(sa8) * opacity + 127u) / 255u;
                    if (clipping != 0) {
                        // A clipped lower layer is shaped by the already-rendered
                        // base below it and does not create new backdrop coverage.
                        sa = (sa * static_cast<uint32_t>(bg.alpha[k]) + 127u) / 255u;
                        bg.approximate = true;
                    }
                    if (sa == 0) continue;
                    const uint32_t da = bg.alpha[k];
                    const uint32_t outA = sa + (da * (255u - sa) + 127u) / 255u;
                    const size_t p = k * 3u;
                    auto over = [&](uint8_t sc, uint8_t dc) -> uint8_t {
                        if (outA == 0) return 0;
                        const uint64_t premul =
                            static_cast<uint64_t>(sc) * sa * 255u +
                            static_cast<uint64_t>(dc) * da * (255u - sa);
                        return static_cast<uint8_t>(std::clamp<uint64_t>(
                            (premul + static_cast<uint64_t>(outA) * 127u) /
                                (static_cast<uint64_t>(outA) * 255u),
                            0u, 255u));
                    };
                    bg.rgb[p + 0] = over(sr, bg.rgb[p + 0]);
                    bg.rgb[p + 1] = over(sg, bg.rgb[p + 1]);
                    bg.rgb[p + 2] = over(sb, bg.rgb[p + 2]);
                    bg.alpha[k] = static_cast<uint8_t>(outA);
                }
            }
        };

        for (const auto& event : events) {
            if (cancelled()) return bg;
            if (event.text) {
                const auto& layer = doc.info(event.index);
                auto text = doc.currentTextRaster(event.index);
                if (!text) { bg.approximate = true; continue; }
                if (layer.hasVectorMask || layer.hasLayerEffects) bg.approximate = true;
                overRaster(text->raster, text->left, text->top, text->right, text->bottom,
                           layer.opacity, layer.clipping, layer.blendMode);
                if (cancelled()) return bg;
                continue;
            }

            const auto& layer = doc.imageInfo(event.index);
            if (layer.adjustmentOrFill) {
                if (!layer.curvesAdjustment || !layer.curves.valid ||
                    layer.blendMode != "norm" || layer.hasVectorMask) {
                    bg.approximate = true;
                    continue;
                }
                const psdtext::AlphaMaskRaster* mask = getLayerMask(event.index);
                for (int y = bg.y0; y < bg.y1; ++y) {
                    if (cancelled()) return bg;
                    for (int x = bg.x0; x < bg.x1; ++x) {
                        const size_t k = static_cast<size_t>(y - bg.y0) * static_cast<size_t>(bw) +
                                         static_cast<size_t>(x - bg.x0);
                        if (bg.alpha[k] == 0) continue;
                        const size_t p = k * 3u;
                        uint8_t cr = bg.rgb[p + 0], cg = bg.rgb[p + 1], cb = bg.rgb[p + 2];
                        applyCurveLuts(layer.curves, cr, cg, cb);
                        const uint32_t maskA = sampleMaskValue(mask, x, y);
                        const uint32_t adjA =
                            (maskA * static_cast<uint32_t>(layer.opacity) + 127u) / 255u;
                        auto mix = [&](uint8_t original, uint8_t curved) -> uint8_t {
                            return static_cast<uint8_t>(
                                (static_cast<uint32_t>(original) * (255u - adjA) +
                                 static_cast<uint32_t>(curved) * adjA + 127u) / 255u);
                        };
                        bg.rgb[p + 0] = mix(bg.rgb[p + 0], cr);
                        bg.rgb[p + 1] = mix(bg.rgb[p + 1], cg);
                        bg.rgb[p + 2] = mix(bg.rgb[p + 2], cb);
                    }
                }
                continue;
            }

            const auto& imageLayer = doc.imageInfo(event.index);
            const double roiDocLeft = static_cast<double>(bg.x0) / sxDoc;
            const double roiDocTop = static_cast<double>(bg.y0) / syDoc;
            const double roiDocRight = static_cast<double>(bg.x1) / sxDoc;
            const double roiDocBottom = static_cast<double>(bg.y1) / syDoc;
            if (imageLayer.right <= roiDocLeft || imageLayer.left >= roiDocRight ||
                imageLayer.bottom <= roiDocTop || imageLayer.top >= roiDocBottom) continue;
            const auto* raster = getCurrentImage(event.index);
            if (!raster) { bg.approximate = true; continue; }
            if (layer.hasVectorMask || layer.hasLayerEffects) bg.approximate = true;
            overRaster(*raster, layer.left, layer.top, layer.right, layer.bottom,
                       layer.opacity, layer.clipping, layer.blendMode);
            if (cancelled()) return bg;
        }
        return bg;
    };

    // Lower edited image layers first. When two edits overlap, the upper edited
    // layer participates in the lower one's transmittance mask.
    std::sort(replacements.begin(), replacements.end(), [&](size_t a, size_t b) {
        // Raw PSD layer records in this parser run background -> foreground.
        // Smaller stackIndex is lower; larger stackIndex is visually above it.
        return doc.imageInfo(a).stackIndex < doc.imageInfo(b).stackIndex;
    });

    for (size_t targetIndex : replacements) {
        if (cancelled()) return false;
        const auto& target = doc.imageInfo(targetIndex);
        const bool targetSuppressed = transparentReplacementLayers &&
            transparentReplacementLayers->contains(targetIndex);
        if (!target.visible || (!target.sourceImage &&
            !ImageContentTransformChanged(target) && !ImageContainerChanged(target) && !targetSuppressed)) continue;

        const psdtext::ImageRaster* newRaster = getCurrentImage(targetIndex);
        if (!newRaster) {
            usedApproximation = true;
            continue;
        }
        if (target.emptyLayer) {
            const psdtext::LayerBounds bounds{target.top, target.left, target.bottom, target.right};
            if (!targetSuppressed && !psdtext::CompositeImportedTopLayer(
                    canvas, *newRaster, bounds, target.opacity, sxDoc, syDoc, cancelled)) return false;
            continue;
        }
        std::shared_ptr<psdtext::ImageRaster> fetchedOriginalRaster;
        const psdtext::ImageRaster* oldRasterPtr = target.originalRaster.get();
        if (!oldRasterPtr && useInteractionSourcePreview && target.interactionSourcePreview) {
            fetchedOriginalRaster = std::make_shared<psdtext::ImageRaster>();
            fetchedOriginalRaster->width = target.interactionSourcePreview->width;
            fetchedOriginalRaster->height = target.interactionSourcePreview->height;
            fetchedOriginalRaster->rgba = target.interactionSourcePreview->rgba;
            oldRasterPtr = fetchedOriginalRaster.get();
        }
        if (!oldRasterPtr && !useInteractionSourcePreview) {
            auto old = doc.originalImageRaster(targetIndex);
            if (old) {
                fetchedOriginalRaster =
                    std::make_shared<psdtext::ImageRaster>(std::move(*old));
                oldRasterPtr = fetchedOriginalRaster.get();
            }
        }
        if (!oldRasterPtr) {
            usedApproximation = true;
            continue;
        }
        const auto& oldRaster = *oldRasterPtr;
        std::shared_ptr<const LowerBackdrop> lowerBackdrop;

        if (target.blendMode != "norm" && target.blendMode != "pass") {
            unsupportedTargetBlend = true;
        }
        if (target.hasVectorMask) vectorMaskApprox = true;
        if (target.clipping != 0) clippingApprox = true;

        std::vector<size_t> directCurves;
        for (size_t ai = 0; ai < doc.imageLayerCount(); ++ai) {
            const auto& adj = doc.imageInfo(ai);
            if (!adj.visible || !adj.curvesAdjustment || !adj.curves.valid) continue;
            if (adj.stackIndex <= target.stackIndex) continue;
            if (adj.clipping != 0 || adj.blendMode != "norm" || adj.hasVectorMask) {
                curvesSkipped = true;
                continue;
            }
            // A pixel-wise Curves adjustment can be pushed into the old/new
            // target delta exactly only while no rendered layer has been
            // composited between the target and the adjustment.  This is the
            // common background + Curves case in the user's template.
            if (hasCompositedContentBetween(target.stackIndex, adj.stackIndex)) {
                curvesSkipped = true;
                continue;
            }
            directCurves.push_back(ai);
        }
        std::sort(directCurves.begin(), directCurves.end(), [&](size_t a, size_t b) {
            return doc.imageInfo(a).stackIndex < doc.imageInfo(b).stackIndex;
        });

        const double oldLeft = target.originalContainer.x;
        const double oldTop = target.originalContainer.y;
        const double oldRight = oldLeft + target.originalContainer.width;
        const double oldBottom = oldTop + target.originalContainer.height;
        const double newLeft = static_cast<double>(target.left);
        const double newTop = static_cast<double>(target.top);
        const double newRight = static_cast<double>(target.right);
        const double newBottom = static_cast<double>(target.bottom);
        const double roiLeft = std::min(oldLeft, newLeft);
        const double roiTop = std::min(oldTop, newTop);
        const double roiRight = std::max(oldRight, newRight);
        const double roiBottom = std::max(oldBottom, newBottom);
        const int x0 = std::max<int>(0, static_cast<int>(std::floor(roiLeft * sxDoc)));
        const int y0 = std::max<int>(0, static_cast<int>(std::floor(roiTop * syDoc)));
        const int x1 = std::min<int>(static_cast<int>(canvas.width),
            static_cast<int>(std::ceil(roiRight * sxDoc)));
        const int y1 = std::min<int>(static_cast<int>(canvas.height),
            static_cast<int>(std::ceil(roiBottom * syDoc)));
        const int roiW = std::max(0, x1 - x0);
        const int roiH = std::max(0, y1 - y0);
        if (roiW == 0 || roiH == 0 || oldRaster.width == 0 || oldRaster.height == 0 ||
            newRaster->width == 0 || newRaster->height == 0 ||
            oldRight <= oldLeft || oldBottom <= oldTop ||
            newRight <= newLeft || newBottom <= newTop) continue;

        // Old pixels live in the original PSD bounds; transformed pixels live
        // in the current bounds. Sampling both against one rectangle leaves a
        // ghost at the old position whenever the container moves or resizes.
        constexpr uint32_t kOutside = std::numeric_limits<uint32_t>::max();
        std::vector<uint32_t> oldX(static_cast<size_t>(roiW), kOutside);
        std::vector<uint32_t> newX(static_cast<size_t>(roiW), kOutside);
        std::vector<uint32_t> maskX(static_cast<size_t>(roiW), kOutside);
        std::vector<uint32_t> oldY(static_cast<size_t>(roiH), kOutside);
        std::vector<uint32_t> newY(static_cast<size_t>(roiH), kOutside);
        std::vector<uint32_t> maskY(static_cast<size_t>(roiH), kOutside);
        for (int x = x0; x < x1; ++x) {
            const double docX = (static_cast<double>(x) + 0.5) / sxDoc;
            const size_t kx = static_cast<size_t>(x - x0);
            if (docX >= oldLeft && docX < oldRight) {
                const double u = (docX - oldLeft) / (oldRight - oldLeft);
                oldX[kx] = static_cast<uint32_t>(std::clamp(
                    static_cast<int>(std::floor(u * oldRaster.width)),
                    0, static_cast<int>(oldRaster.width) - 1));
            }
            if (docX >= newLeft && docX < newRight) {
                const double u = (docX - newLeft) / (newRight - newLeft);
                newX[kx] = static_cast<uint32_t>(std::clamp(
                    static_cast<int>(std::floor(u * newRaster->width)),
                    0, static_cast<int>(newRaster->width) - 1));
                if (target.hasPixelMask && target.sourceImage) {
                    maskX[kx] = static_cast<uint32_t>(std::clamp(
                        static_cast<int>(std::floor(u * oldRaster.width)),
                        0, static_cast<int>(oldRaster.width) - 1));
                }
            }
        }
        for (int y = y0; y < y1; ++y) {
            const double docY = (static_cast<double>(y) + 0.5) / syDoc;
            const size_t ky = static_cast<size_t>(y - y0);
            if (docY >= oldTop && docY < oldBottom) {
                const double v = (docY - oldTop) / (oldBottom - oldTop);
                oldY[ky] = static_cast<uint32_t>(std::clamp(
                    static_cast<int>(std::floor(v * oldRaster.height)),
                    0, static_cast<int>(oldRaster.height) - 1));
            }
            if (docY >= newTop && docY < newBottom) {
                const double v = (docY - newTop) / (newBottom - newTop);
                newY[ky] = static_cast<uint32_t>(std::clamp(
                    static_cast<int>(std::floor(v * newRaster->height)),
                    0, static_cast<int>(newRaster->height) - 1));
                if (target.hasPixelMask && target.sourceImage) {
                    maskY[ky] = static_cast<uint32_t>(std::clamp(
                        static_cast<int>(std::floor(v * oldRaster.height)),
                        0, static_cast<int>(oldRaster.height) - 1));
                }
            }
        }

        // T=1 where the target is directly visible; T=0 underneath fully
        // opaque content above it. Keep it target-local and cache it across
        // transform-only settles. Upper-layer coverage does not change when the
        // selected Smart Object moves/scales, so recomputing it every settle was
        // pure CPU work. The key includes all upper edit state; shared instances
        // above the target invalidate the cache automatically when they move.
        std::shared_ptr<const CachedTransmittance> cachedT;
        uint64_t transmittanceKey = 0;
        if (compositorCache) {
            transmittanceKey = TransmittanceCacheKey(
                doc, targetIndex, canvas.width, canvas.height);
            transmittanceKey = PreviewHashMix(
                transmittanceKey, reinterpret_cast<uintptr_t>(mergedTruthSource));
            const auto hit = compositorCache->transmittance.find(transmittanceKey);
            if (hit != compositorCache->transmittance.end()) cachedT = hit->second;
        }

        if (!cachedT) {
            auto built = std::make_shared<CachedTransmittance>();
            built->x0 = x0; built->y0 = y0; built->x1 = x1; built->y1 = y1;
            built->values.assign(
                static_cast<size_t>(roiW) * static_cast<size_t>(roiH), 255);

            for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
                if (i == targetIndex) continue;
                const auto& upper = doc.imageInfo(i);
                if (!upper.visible || upper.stackIndex <= target.stackIndex) continue;
                if (upper.adjustmentOrFill) continue; // adjustments do not add coverage themselves
                const double roiDocLeft = static_cast<double>(x0) / sxDoc;
                const double roiDocTop = static_cast<double>(y0) / syDoc;
                const double roiDocRight = static_cast<double>(x1) / sxDoc;
                const double roiDocBottom = static_cast<double>(y1) / syDoc;
                if (upper.right <= roiDocLeft || upper.left >= roiDocRight ||
                    upper.bottom <= roiDocTop || upper.top >= roiDocBottom) continue;
                const auto* r = getCurrentImage(i);
                if (!r) {
                    built->usedApproximation = true;
                    continue;
                }
                if (upper.hasVectorMask) built->vectorMaskApprox = true;
                if (upper.clipping != 0) {
                    // A clipped layer cannot increase the clipping group's shape.
                    // Its base layer is already included in T, so multiplying the
                    // clipped layer alpha again falsely protects the old backdrop.
                    built->clippingHandled = true;
                    continue;
                }
                multiplyCoverage(
                    built->values, x0, y0, x1, y1,
                    *r, upper.left, upper.top, upper.right, upper.bottom, upper.opacity);
            }

            for (size_t i = 0; i < doc.layerCount(); ++i) {
                const auto& upper = doc.info(i);
                if (!upper.visible || upper.stackIndex <= target.stackIndex) continue;
                auto text = doc.currentTextRaster(i);
                if (!text) continue;
                if (upper.hasVectorMask) built->vectorMaskApprox = true;
                if (upper.clipping != 0) {
                    built->clippingHandled = true;
                    continue;
                }
                multiplyCoverage(
                    built->values, x0, y0, x1, y1,
                    text->raster,
                    text->left, text->top, text->right, text->bottom,
                    upper.opacity);
            }

            if (compositorCache) {
                compositorCache->trim();
                compositorCache->transmittance[transmittanceKey] = built;
            }
            cachedT = std::move(built);
        }

        usedApproximation = usedApproximation || cachedT->usedApproximation;
        vectorMaskApprox = vectorMaskApprox || cachedT->vectorMaskApprox;
        clippingHandled = clippingHandled || cachedT->clippingHandled;
        const auto& T = cachedT->values;

        for (int y = y0; y < y1; ++y) {
            if (cancelled()) return false;
            for (int x = x0; x < x1; ++x) {
                const size_t localX = static_cast<size_t>(x - x0);
                const size_t localY = static_cast<size_t>(y - y0);
                const bool oldInside = oldX[localX] != kOutside && oldY[localY] != kOutside;
                const bool newInside = newX[localX] != kOutside && newY[localY] != kOutside;
                uint8_t or_ = 0, og = 0, ob = 0, oa8 = 0;
                uint8_t nr = 0, ng = 0, nb = 0, na8 = 0;
                if (oldInside) {
                    const size_t op =
                        (static_cast<size_t>(oldY[localY]) * oldRaster.width + oldX[localX]) * 4u;
                    or_ = oldRaster.rgba[op + 0];
                    og = oldRaster.rgba[op + 1];
                    ob = oldRaster.rgba[op + 2];
                    oa8 = oldRaster.rgba[op + 3];
                }
                if (newInside) {
                    const size_t np =
                        (static_cast<size_t>(newY[localY]) * newRaster->width + newX[localX]) * 4u;
                    nr = newRaster->rgba[np + 0];
                    ng = newRaster->rgba[np + 1];
                    nb = newRaster->rgba[np + 2];
                    na8 = newRaster->rgba[np + 3];
                }
                const uint8_t rawOr = or_, rawOg = og, rawOb = ob;
                const uint8_t rawNr = nr, rawNg = ng, rawNb = nb;

                for (size_t ai : directCurves) {
                    const auto& adj = doc.imageInfo(ai);
                    uint8_t cor = or_, cog = og, cob = ob;
                    uint8_t cnr = nr, cng = ng, cnb = nb;
                    applyCurveLuts(adj.curves, cor, cog, cob);
                    applyCurveLuts(adj.curves, cnr, cng, cnb);
                    const uint32_t maskA = sampleMaskValue(getLayerMask(ai), x, y);
                    const uint32_t adjA = (maskA * static_cast<uint32_t>(adj.opacity) + 127u) / 255u;
                    auto mix = [&](uint8_t original, uint8_t curved) -> uint8_t {
                        return static_cast<uint8_t>(
                            (static_cast<uint32_t>(original) * (255u - adjA) +
                             static_cast<uint32_t>(curved) * adjA + 127u) / 255u);
                    };
                    or_ = mix(or_, cor); og = mix(og, cog); ob = mix(ob, cob);
                    nr = mix(nr, cnr); ng = mix(ng, cng); nb = mix(nb, cnb);
                    curvesApplied = true;
                }

                uint32_t oa = (static_cast<uint32_t>(oa8) * target.opacity + 127u) / 255u;
                uint32_t na = (static_cast<uint32_t>(na8) * target.opacity + 127u) / 255u;

                // Existing layer masks belong to the PSD layer, not to the new
                // source image.  originalImageRaster already contains the pixel
                // mask; use its alpha as an additional guard for replacements on
                // masked layers so the new image cannot leak outside the template.
                if (target.hasPixelMask && target.sourceImage) {
                    uint8_t maskAlpha = 0;
                    if (maskX[localX] != kOutside && maskY[localY] != kOutside) {
                        const size_t maskOffset =
                            (static_cast<size_t>(maskY[localY]) * oldRaster.width + maskX[localX]) * 4u;
                        maskAlpha = oldRaster.rgba[maskOffset + 3u];
                    }
                    na = (na * maskAlpha + 127u) / 255u;
                }
                if (oa != na) alphaChanged = true;

                const size_t k = static_cast<size_t>(y) * canvas.width + static_cast<size_t>(x);
                const size_t p = k * 3u;
                const size_t tk =
                    static_cast<size_t>(y - y0) * static_cast<size_t>(roiW) +
                    static_cast<size_t>(x - x0);
                const int trans = T[tk];
                if (trans == 0) continue;

                if (oa != na) {
                    // Post-v36 alpha-drop path: solve against the reconstructed lower
                    // backdrop, not against mergedTruth (which already contains
                    // the old target and therefore causes old-image ghosts).
                    if (!lowerBackdrop) {
                        if (compositorCache) {
                            uint64_t key = LowerBackdropCacheKey(
                                doc, targetIndex, canvas.width, canvas.height, x0, y0, x1, y1);
                            key = PreviewHashMix(
                                key, reinterpret_cast<uintptr_t>(mergedTruthSource));
                            const auto hit = compositorCache->lowerBackdrops.find(key);
                            if (hit != compositorCache->lowerBackdrops.end()) {
                                lowerBackdrop = hit->second;
                            } else {
                                auto built = std::make_shared<LowerBackdrop>(
                                    buildLowerBackdrop(target, x0, y0, x1, y1));
                                compositorCache->trim();
                                compositorCache->lowerBackdrops[key] = built;
                                lowerBackdrop = std::move(built);
                            }
                        } else {
                            lowerBackdrop = std::make_shared<LowerBackdrop>(
                                buildLowerBackdrop(target, x0, y0, x1, y1));
                        }
                        if (lowerBackdrop->approximate) lowerBackdropApprox = true;
                    }
                    const auto& bg = *lowerBackdrop;
                    const int bw = std::max(0, bg.x1 - bg.x0);
                    if (x >= bg.x0 && x < bg.x1 && y >= bg.y0 && y < bg.y1 && bw > 0) {
                        const size_t bk =
                            static_cast<size_t>(y - bg.y0) * static_cast<size_t>(bw) +
                            static_cast<size_t>(x - bg.x0);
                        const size_t bp = bk * 3u;
                        const uint8_t br = bg.rgb[bp + 0];
                        const uint8_t bgc = bg.rgb[bp + 1];
                        const uint8_t bb = bg.rgb[bp + 2];
                        const uint32_t ba = bg.alpha[bk];

                        const double tf = trans / 255.0;
                        const double oaf = oa / 255.0;
                        const double naf = na / 255.0;
                        const double baf = ba / 255.0;
                        const double oldBelowA = oaf + (1.0 - oaf) * baf;
                        const double newBelowA = naf + (1.0 - naf) * baf;
                        const double oldFinalA = 1.0 - tf * (1.0 - oldBelowA);
                        const double newFinalA = 1.0 - tf * (1.0 - newBelowA);

                        auto belowStraight = [&](uint8_t targetC, uint8_t backdropC,
                                                 double targetA, double belowA) -> uint8_t {
                            if (belowA <= 1e-8) return 0;
                            const double premul =
                                targetA * (targetC / 255.0) +
                                (1.0 - targetA) * baf * (backdropC / 255.0);
                            return static_cast<uint8_t>(std::clamp<long>(
                                std::lround((premul / belowA) * 255.0), 0l, 255l));
                        };

                        uint8_t oldBelowR = belowStraight(rawOr, br, oaf, oldBelowA);
                        uint8_t oldBelowG = belowStraight(rawOg, bgc, oaf, oldBelowA);
                        uint8_t oldBelowB = belowStraight(rawOb, bb, oaf, oldBelowA);
                        uint8_t newBelowR = belowStraight(rawNr, br, naf, newBelowA);
                        uint8_t newBelowG = belowStraight(rawNg, bgc, naf, newBelowA);
                        uint8_t newBelowB = belowStraight(rawNb, bb, naf, newBelowA);

                        // Curves directly above the target act on the already
                        // composited target+backdrop colour.  Applying the LUT
                        // here avoids the old error of curving the target alone.
                        for (size_t ai : directCurves) {
                            const auto& adj = doc.imageInfo(ai);
                            uint8_t cor = oldBelowR, cog = oldBelowG, cob = oldBelowB;
                            uint8_t cnr = newBelowR, cng = newBelowG, cnb = newBelowB;
                            applyCurveLuts(adj.curves, cor, cog, cob);
                            applyCurveLuts(adj.curves, cnr, cng, cnb);
                            const uint32_t maskA = sampleMaskValue(getLayerMask(ai), x, y);
                            const uint32_t adjA =
                                (maskA * static_cast<uint32_t>(adj.opacity) + 127u) / 255u;
                            auto mixBelow = [&](uint8_t original, uint8_t curved) -> uint8_t {
                                return static_cast<uint8_t>(
                                    (static_cast<uint32_t>(original) * (255u - adjA) +
                                     static_cast<uint32_t>(curved) * adjA + 127u) / 255u);
                            };
                            oldBelowR = mixBelow(oldBelowR, cor);
                            oldBelowG = mixBelow(oldBelowG, cog);
                            oldBelowB = mixBelow(oldBelowB, cob);
                            newBelowR = mixBelow(newBelowR, cnr);
                            newBelowG = mixBelow(newBelowG, cng);
                            newBelowB = mixBelow(newBelowB, cnb);
                        }

                        auto solve = [&](int oldBelowC, int newBelowC, int mergedC) -> uint8_t {
                            const double oldBelowPremul = oldBelowA * (oldBelowC / 255.0);
                            const double newBelowPremul = newBelowA * (newBelowC / 255.0);
                            const double oldFinalPremul = (mergedC / 255.0) * oldFinalA;
                            const double upperPremul = oldFinalPremul - tf * oldBelowPremul;
                            const double newPremul = upperPremul + tf * newBelowPremul;
                            if (newFinalA <= 1e-8) return 0;
                            return static_cast<uint8_t>(std::clamp<long>(
                                std::lround((std::clamp(newPremul, 0.0, newFinalA) / newFinalA) * 255.0),
                                0l, 255l));
                        };
                        canvas.rgb[p + 0] = solve(oldBelowR, newBelowR, mergedTruth[p + 0]);
                        canvas.rgb[p + 1] = solve(oldBelowG, newBelowG, mergedTruth[p + 1]);
                        canvas.rgb[p + 2] = solve(oldBelowB, newBelowB, mergedTruth[p + 2]);
                        if (newFinalA < 1.0 - 1e-8 || !canvas.alpha.empty()) {
                            if (canvas.alpha.empty()) canvas.alpha.assign(canvasPixels, 255u);
                            canvas.alpha[k] = static_cast<uint8_t>(std::clamp<long>(
                                std::lround(newFinalA * 255.0), 0l, 255l));
                        }
                        alphaDropBackdropSolved = true;
                        continue;
                    }
                    lowerBackdropApprox = true;
                }

                auto apply = [&](int oldC, int newC, int bgC, int currentC) -> uint8_t {
                    // Same-alpha replacement does not need the hidden lower
                    // backdrop term.  Keep the small merged-truth delta path.
                    const int inner =
                        static_cast<int>(na) * newC -
                        static_cast<int>(oa) * oldC +
                        (static_cast<int>(oa) - static_cast<int>(na)) * bgC;
                    const int64_t scaled = static_cast<int64_t>(trans) * inner;
                    const int delta = static_cast<int>(
                        scaled >= 0
                            ? (scaled + 32512) / 65025
                            : -((-scaled + 32512) / 65025));
                    return static_cast<uint8_t>(std::clamp(currentC + delta, 0, 255));
                };
                canvas.rgb[p + 0] = apply(or_, nr, mergedTruth[p + 0], canvas.rgb[p + 0]);
                canvas.rgb[p + 1] = apply(og, ng, mergedTruth[p + 1], canvas.rgb[p + 1]);
                canvas.rgb[p + 2] = apply(ob, nb, mergedTruth[p + 2], canvas.rgb[p + 2]);
            }
        }
    }

    noteOut = L"合成：merged真值 + 图层贡献delta";
    bool hasTransparentResult = !canvas.alpha.empty() &&
        std::any_of(canvas.alpha.begin(), canvas.alpha.end(), [](uint8_t a) { return a < 255; });
    if (hasTransparentResult) {
        noteOut += L" · Smart Object透明留边已真正移除旧图";
    }
    if (alphaDropBackdropSolved && !hasTransparentResult) {
        noteOut += L" · 透明留边已按下方背景扣除旧图";
    }
    if (alphaChanged && lowerBackdropApprox) {
        noteOut += L" · 下方复杂图层使透明度变化为近似";
    }
    if (unsupportedTargetBlend) {
        noteOut += L" · 被替换层非Normal混合为近似";
    }
    if (vectorMaskApprox) {
        noteOut += L" · 矢量蒙版仅保留merged结果";
    }
    if (clippingHandled) {
        noteOut += L" · clipping组shape已保留";
    }
    if (clippingApprox) {
        noteOut += L" · 被替换层自身clipping为近似";
    }
    if (curvesApplied) {
        noteOut += L" · Curves+Mask已进入delta";
    }
    if (curvesSkipped) {
        noteOut += L" · 复杂Curves位置为近似";
    }
    if (usedApproximation) {
        noteOut += L" · 部分上层Alpha不可解";
    }
    const bool approximate = (alphaChanged && lowerBackdropApprox) ||
        unsupportedTargetBlend || vectorMaskApprox || clippingApprox ||
        curvesSkipped || usedApproximation;
    if (outNote) {
        if (useInteractionSourcePreview && !approximate) outNote->clear();
        else *outNote = std::move(noteOut);
    }
    return !cancelled();

}


bool ComposeImageEditsForSave(const ITextDocument& doc, psdtext::RgbRaster& canvas, std::wstring& note) {
    const auto operation = DescribePreviewOperation(doc);
    if (!operation.supported) {
        note = operation.unsupportedReason;
        return false;
    }
    if (!CompositeImageEditsIntoDocument(doc, canvas, nullptr, &note)) {
        if (note.empty()) note = L"PSD 精确合成失败";
        return false;
    }
    return true;
}

bool CompositeImageEditsInto(
    psdtext::RgbRaster& canvas,
    const std::unordered_set<size_t>* transparentReplacementLayers = nullptr,
    const psdtext::RgbRaster* mergedTruthSource = nullptr,
    bool useInteractionSourcePreview = false) {
    if (!g_doc) return false;
    const auto operation = DescribePreviewOperation(*g_doc);
    if (!operation.supported) {
        g_imageStackApproxNote = operation.unsupportedReason;
        return false;
    }
    std::wstring note;
    const bool composed = CompositeImageEditsIntoDocument(
        *g_doc, canvas, transparentReplacementLayers, &note,
        nullptr, 0, mergedTruthSource, nullptr, useInteractionSourcePreview);
    if (!composed && note.empty()) note = L"PSD 精确合成失败。";
    g_imageStackApproxNote = std::move(note);
    return composed;
}

bool PostPreviewAsyncResult(HWND hwnd, std::unique_ptr<PreviewAsyncResult> result) {
    if (!hwnd || !result) return false;
    const auto context = PsdMetricsContext(
        result->sessionGeneration,
        result->documentGeneration,
        result->requestGeneration,
        result->layer,
        result->revision);
    auto* raw = result.release();
    if (!PostMessageW(hwnd, WM_APP_IMAGE_PREVIEW_READY, 0, reinterpret_cast<LPARAM>(raw))) {
        delete raw;
        EmitPsdMetricsOutcome(
            fasticc::PerformanceStage::PsdExactPreview, context, L"post_failed");
        return false;
    }
    EmitPsdMetricsOutcome(
        fasticc::PerformanceStage::PsdExactPreview, context, L"posted");
    return true;
}

std::vector<RECT> CollectImagePreviewNativeRois(
    const ITextDocument& doc, uint32_t canvasW, uint32_t canvasH) {
    std::vector<RECT> rois;
    const uint32_t docW = doc.documentWidth();
    const uint32_t docH = doc.documentHeight();
    if (docW == 0 || docH == 0 || canvasW == 0 || canvasH == 0) return rois;
    const double sx = static_cast<double>(canvasW) / docW;
    const double sy = static_cast<double>(canvasH) / docH;
    rois.reserve(doc.imageLayerCount());
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        const auto& ii = doc.imageInfo(i);
        if (!ii.sourceImage && !ImageContentTransformChanged(ii) && !ImageContainerChanged(ii)) continue;
        const double oldLeft = ii.originalContainer.x;
        const double oldTop = ii.originalContainer.y;
        const double oldRight = oldLeft + ii.originalContainer.width;
        const double oldBottom = oldTop + ii.originalContainer.height;
        const double left = std::min(oldLeft, static_cast<double>(ii.left));
        const double top = std::min(oldTop, static_cast<double>(ii.top));
        const double right = std::max(oldRight, static_cast<double>(ii.right));
        const double bottom = std::max(oldBottom, static_cast<double>(ii.bottom));
        RECT r{
            std::max<LONG>(0, static_cast<LONG>(std::floor(left * sx))),
            std::max<LONG>(0, static_cast<LONG>(std::floor(top * sy))),
            std::min<LONG>(static_cast<LONG>(canvasW), static_cast<LONG>(std::ceil(right * sx))),
            std::min<LONG>(static_cast<LONG>(canvasH), static_cast<LONG>(std::ceil(bottom * sy)))};
        if (r.right > r.left && r.bottom > r.top) rois.push_back(r);
    }
    return rois;
}

void RestorePreviewScratchRois(
    psdtext::RgbRaster& scratch, const psdtext::RgbRaster& base,
    const std::vector<RECT>& rois) {
    if (scratch.width != base.width || scratch.height != base.height ||
        scratch.rgb.size() != base.rgb.size()) {
        scratch = base;
        return;
    }
    const size_t pixels = static_cast<size_t>(base.width) * base.height;
    const bool baseHasAlpha = base.alpha.size() == pixels;
    const bool scratchHasAlpha = scratch.alpha.size() == pixels;
    for (const RECT& r : rois) {
        const int x0 = std::clamp<int>(r.left, 0, static_cast<int>(base.width));
        const int x1 = std::clamp<int>(r.right, 0, static_cast<int>(base.width));
        const int y0 = std::clamp<int>(r.top, 0, static_cast<int>(base.height));
        const int y1 = std::clamp<int>(r.bottom, 0, static_cast<int>(base.height));
        if (x1 <= x0 || y1 <= y0) continue;
        const size_t rgbBytes = static_cast<size_t>(x1 - x0) * 3u;
        for (int y = y0; y < y1; ++y) {
            const size_t pixel = static_cast<size_t>(y) * base.width + static_cast<size_t>(x0);
            std::memcpy(scratch.rgb.data() + pixel * 3u,
                        base.rgb.data() + pixel * 3u, rgbBytes);
            if (scratchHasAlpha) {
                if (baseHasAlpha) {
                    std::memcpy(scratch.alpha.data() + pixel,
                                base.alpha.data() + pixel,
                                static_cast<size_t>(x1 - x0));
                } else {
                    std::fill_n(scratch.alpha.data() + pixel,
                                static_cast<size_t>(x1 - x0), static_cast<uint8_t>(255));
                }
            }
        }
    }
}

void PreviewWorkerMain() {
    // Text rasterization creates a WIC factory on this executor. COM
    // apartments are thread-local; the UI apartment cannot initialize it.
    const HRESULT apartmentResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct ApartmentScope {
        HRESULT result;
        ~ApartmentScope() { if (SUCCEEDED(result)) CoUninitialize(); }
    } apartment{apartmentResult};
    // Exact preview is quality refinement, never more important than input.
    // Keep it at the lowest normal scheduling priority so a 13MP native pass
    // cannot steal responsiveness from Direct2D/UI input.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    psdtext::RgbRaster exactScratch;
    std::shared_ptr<const psdtext::RgbRaster> scratchBaseOwner;
    std::vector<RECT> scratchDirtyRois;
    PreviewCompositorCache compositorCache;
    qiewer::psdedit::ViewportResources viewportResources;
    for (;;) {
        PreviewAsyncJob job;
        {
            std::unique_lock<std::mutex> lock(g_previewWorkerMutex);
            g_previewWorkerCv.wait(lock, [] {
                return g_previewWorkerStop || g_previewRetireViewportResources || g_previewPendingJob.has_value();
            });
            if (g_previewWorkerStop) return;
            if (g_previewRetireViewportResources) {
                g_previewRetireViewportResources = false;
                lock.unlock();
                viewportResources.Reset();
                continue;
            }
            job = std::move(*g_previewPendingJob);
            g_previewPendingJob.reset();
        }

        auto stale = [&]() {
            return g_previewGeneration.load(std::memory_order_relaxed) != job.generation ||
                (job.viewportOnly &&
                 g_previewViewportRequest.load(std::memory_order_relaxed) != job.viewportRequest);
        };
        auto makeResult = [&]() {
            auto result = std::make_unique<PreviewAsyncResult>();
            result->generation = job.generation;
            result->operationKind = job.operation.kind;
            result->sessionGeneration = job.sessionGeneration;
            result->documentGeneration = job.documentGeneration;
            result->requestGeneration = job.requestGeneration;
            result->revision = job.revision;
            result->layer = job.layer;
            result->viewportRequest = job.viewportRequest;
            result->viewportSampling = job.viewportSampling;
            return result;
        };
        const auto metricsContext = PsdMetricsContext(
            job.sessionGeneration,
            job.documentGeneration,
            job.requestGeneration,
            job.layer,
            job.revision);
        const bool staleBeforeStart = stale();
        if (staleBeforeStart) {
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"stale");
            continue;
        }
        if (!job.document) {
            RecordPreviewDeliveryFailure(job, L"PSD 精确预览任务缺少不可变文档快照。");
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"failed");
            continue;
        }
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::PsdExactPreview, metricsContext);
        try {
        ITextDocument::ViewportPreparation viewport{viewportResources, stale,
            [&](const std::shared_ptr<const qiewer::psdedit::ViewportScene>& scene) {
                auto result = makeResult();
                result->viewportScene = scene;
                std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
                if (!stale()) PostPreviewAsyncResult(job.notifyWindow, std::move(result));
            }, {}, job.viewportSampling, job.viewportOnly};
        if (job.viewportOnly) {
            if (job.operation.hasTextEdit) {
                std::string note;
                job.document->editedTextPreview(0, note, nullptr, &viewport);
            } else {
                job.document->prepareViewport(viewport);
            }
            continue;
        }
        std::shared_ptr<psdtext::RgbRaster> textEditedBase;
        std::wstring exactNote;
        TextOverflowWarnings overflowWarnings;
        auto textFidelity = psdtext::TextCompositeFidelity::Native;
        if (job.operation.hasTextEdit) {
            // Publish the edited viewport after rasterizing the glyphs, before
            // any native merged-base hydration needed by the exact fallback.
            std::string textNote;
            auto textPreview = job.document->editedTextPreview(0, textNote, &overflowWarnings, &viewport,
                &textFidelity);
            if (!textPreview || stale()) {
                if (!textPreview && !stale())
                    RecordPreviewDeliveryFailure(job,
                        (L"PSD 文字精确预览失败：" + Utf8ToWide(textNote)).c_str());
                if (!textPreview && fasticc::PerformanceMetrics::Global().EventSinkEnabled()) {
                    try {
                        EmitPsdMetricsOutcome(fasticc::PerformanceStage::PsdExactPreview,
                            metricsContext + L" phase=text reason=" + Utf8ToWide(textNote), L"failed");
                    } catch (...) {}
                }
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview,
                    metricsContext,
                    stale() ? L"stale" : L"failed");
                continue;
            }
            textEditedBase = std::make_shared<psdtext::RgbRaster>(std::move(*textPreview));
            if (!textNote.empty()) exactNote = Utf8ToWide(textNote);
        }
        std::shared_ptr<const psdtext::RgbRaster> hydratedNativeBase = job.nativeBase;
        if (!hydratedNativeBase) {
            std::string baseNote;
            auto native = job.document->mergedPreview(0, baseNote);
            if (!native && job.compositeDecoder && !stale()) {
                psdtext::RgbRaster decoded;
                if (job.compositeDecoder(job.path, 0u, decoded, baseNote, stale))
                    native = std::move(decoded);
            }
            if (!native || stale()) {
                if (!native && !stale())
                    RecordPreviewDeliveryFailure(job,
                        (L"无法生成 PSD merged composite：" + Utf8ToWide(baseNote)).c_str());
                if (!native && fasticc::PerformanceMetrics::Global().EventSinkEnabled()) {
                    try {
                        EmitPsdMetricsOutcome(fasticc::PerformanceStage::PsdExactPreview,
                            metricsContext + L" phase=base reason=" + Utf8ToWide(baseNote), L"failed");
                    } catch (...) {}
                }
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview,
                    metricsContext,
                    stale() ? L"stale" : L"failed");
                continue;
            }
            hydratedNativeBase = std::make_shared<const psdtext::RgbRaster>(std::move(*native));
        }

        const std::shared_ptr<const psdtext::RgbRaster> effectiveBase =
            textEditedBase ? std::shared_ptr<const psdtext::RgbRaster>(std::move(textEditedBase)) : hydratedNativeBase;
        if (!job.operation.hasTextEdit) {
            job.document->prepareViewport(viewport);
            if (stale()) continue;
        }

        // Keep one native scratch alive without memcpying the complete merged
        // frame after every transform-only settle. Text edits intentionally
        // produce a new immutable effective base, while image-only transforms
        // keep reusing the original merged truth and ROI restoration.
        if (scratchBaseOwner != effectiveBase ||
            exactScratch.width != effectiveBase->width ||
            exactScratch.height != effectiveBase->height ||
            exactScratch.rgb.size() != effectiveBase->rgb.size()) {
            exactScratch = *effectiveBase;
            scratchBaseOwner = effectiveBase;
            scratchDirtyRois.clear();
            compositorCache.lowerBackdrops.clear();
            compositorCache.transmittance.clear();
        } else {
            RestorePreviewScratchRois(exactScratch, *effectiveBase, scratchDirtyRois);
        }

        if (job.operation.hasImageEdits()) {
            // Restore the union of each edited layer's original/current footprint
            // before applying this revision. This is required for moves/resizes,
            // where the old contribution must be erased as well as the new one drawn.
            scratchDirtyRois = CollectImagePreviewNativeRois(
                *job.document, exactScratch.width, exactScratch.height);
            std::wstring imageNote;
            if (!CompositeImageEditsIntoDocument(
                    *job.document, exactScratch, nullptr, &imageNote,
                    &g_previewGeneration, job.generation,
                    effectiveBase.get(), &compositorCache) || stale()) {
                if (!stale()) RecordPreviewDeliveryFailure(job,
                    imageNote.empty() ? L"PSD 图片变换/替换精确合成失败。" : imageNote.c_str());
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview,
                    metricsContext,
                    stale() ? L"stale" : L"failed");
                continue;
            }
            if (!imageNote.empty()) {
                if (!exactNote.empty()) exactNote += L" · ";
                exactNote += imageNote;
            }
        } else {
            scratchDirtyRois.clear();
        }

        auto exactResult = makeResult();
        exactResult->exactReady = true;
        exactResult->textFidelity = textFidelity;
        exactResult->exactPreview = ResizeRasterForPreview(exactScratch, job.previewMaxEdge);
        ConvertRasterToBgra(exactResult->exactPreview, exactResult->exactBgra);
        exactResult->exactNote = std::move(exactNote);
        exactResult->overflowWarnings = std::move(overflowWarnings);
        exactResult->viewportScene = std::move(viewport.scene);
        if (!job.nativeBase) exactResult->nativeBase = std::move(hydratedNativeBase);
        if (!stale() &&
            g_controlledPreviewPostPause.load(std::memory_order_acquire) &&
            PsdControlledGuiValidationMode()) {
            g_controlledPreviewPostPaused.store(true, std::memory_order_release);
            while (g_controlledPreviewPostPause.load(std::memory_order_acquire) &&
                   PsdControlledGuiValidationMode()) {
                Sleep(1);
            }
            g_controlledPreviewPostPaused.store(false, std::memory_order_release);
        }

        // StopPreviewWorker() takes this same mutex while invalidating the
        // generation and clearing the pending job. Holding it across the
        // final check and PostMessage makes close/drain and producer posting a
        // single ordered event. PostPreviewAsyncResult does not take this
        // mutex, so this is intentionally not recursive locking.
        std::lock_guard<std::mutex> postLock(g_previewWorkerMutex);
        if (g_previewGeneration.load(std::memory_order_relaxed) == job.generation) {
            const bool posted = PostPreviewAsyncResult(job.notifyWindow, std::move(exactResult));
            g_controlledPreviewPostAccepted.store(posted, std::memory_order_release);
            if (!posted) StorePreviewDeliveryFailureLocked(
                job, L"PSD 精确预览结果未能投递到工作区；当前修改已保留，但预览不可用。");
        } else {
            g_controlledPreviewPostAccepted.store(false, std::memory_order_release);
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"stale");
        }

        // Do not launch a second native-resolution neutral-backdrop pass here.
        // That pass doubled memory bandwidth/CPU after every settle and was the
        // main reason the UI still felt heavy while the worker was running.
        // Interactive backdrop generation stays bounded to preview resolution.
        } catch (const std::exception& error) {
            if (!job.viewportOnly && !stale()) {
                const std::wstring reason = L"PSD 精确预览工作线程异常：" + Utf8ToWide(error.what());
                RecordPreviewDeliveryFailure(job, reason.c_str());
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"failed");
            }
        } catch (...) {
            if (!job.viewportOnly && !stale()) {
                RecordPreviewDeliveryFailure(job, L"PSD 精确预览工作线程发生未知异常。");
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"failed");
            }
        }
    }
}

bool EnsurePreviewWorkerStarted() {
    std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
    if (g_previewWorker.joinable()) return true;
    try {
        g_previewWorkerStop = false;
        g_previewWorker = std::thread(PreviewWorkerMain);
        return true;
    } catch (...) {
        return false;
    }
}

void CancelExactPreviewWork() {
    g_viewportDragPreview = {};
    g_textMoveProxyLive = false;
    if (g_hwnd) {
        KillTimer(g_hwnd, IDT_IMAGE_EXACT_PREVIEW_QUEUE);
        if (!g_readyNotificationPending) KillTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY);
    }
    std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
    g_previewGeneration.fetch_add(1, std::memory_order_relaxed);
    g_previewPendingJob.reset();
    g_previewDeliveryFailure.reset();
    g_previewAsyncPending = false;
}

std::optional<psdtext::LayerRasterRequest> CurrentViewportSampling() {
    if (!g_doc || !g_imagePreview ||
        static_cast<uint64_t>(g_doc->documentWidth()) * g_doc->documentHeight() <= 8'388'608)
        return std::nullopt;
    const RECT draw = ImagePreviewDrawRect(g_imagePreview);
    RECT client{}, visible{};
    GetClientRect(g_imagePreview, &client);
    if (draw.right <= draw.left || draw.bottom <= draw.top ||
        !IntersectRect(&visible, &client, &g_canvasRect)) return std::nullopt;
    const auto request = qiewer::psdedit::SelectLayerRasterRequest(
        g_doc->documentWidth(), g_doc->documentHeight(), PreviewRectF(draw), PreviewRectF(visible));
    return request.area.valid() ? std::optional(request) : std::nullopt;
}

void QueueViewportPreparation(PreviewOperation operation,
    std::optional<psdtext::LayerRasterRequest> sampling) {
    if (!PsdCanMutate() || g_previewAsyncPending) return;
    if (!EnsurePreviewWorkerStarted()) return;
    try {
        PreviewAsyncJob job;
        job.document = g_doc->snapshot();
        if (!job.document) return;
        job.operation = std::move(operation);
        job.generation = g_previewGeneration.load(std::memory_order_relaxed);
        job.sessionGeneration = g_sessionGeneration;
        job.documentGeneration = g_documentGeneration;
        job.requestGeneration = job.generation;
        job.revision = g_currentRevision;
        job.notifyWindow = g_hwnd;
        job.viewportOnly = true;
        job.viewportSampling = sampling;
        {
            std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
            if ((g_previewPendingJob && !g_previewPendingJob->viewportOnly) || g_previewWorkerStop) return;
            job.viewportRequest = g_previewViewportRequest.fetch_add(1, std::memory_order_relaxed) + 1;
            g_previewPendingJob = std::move(job);
        }
        g_previewWorkerCv.notify_one();
    } catch (const std::exception&) {
        // The merged preview is ready independently of this background warmup.
    }
}

void PrimeOriginalViewportAsync() {
    if (!PsdCanMutate() || g_originalViewportScene ||
        static_cast<uint64_t>(g_doc->documentWidth()) * g_doc->documentHeight() > 8'388'608) return;
    QueueViewportPreparation({}, std::nullopt);
}

void QueueViewportRefinement() {
    if (!PsdCanMutate()) return;
    const auto sampling = CurrentViewportSampling();
    if (!sampling) return;
    if (g_viewportScene && g_viewportScene->sampling == sampling) {
        std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
        g_previewViewportRequest.fetch_add(1, std::memory_order_relaxed);
        if (g_previewPendingJob && g_previewPendingJob->viewportOnly)
            g_previewPendingJob.reset();
        return;
    }
    const auto operation = DescribePreviewOperation(*g_doc);
    if (operation.hasVisualEdits() && operation.supported)
        QueueViewportPreparation(operation, sampling);
}

constexpr wchar_t kPsdExactPreviewRendering[] =
    L"正在渲染精确预览，画布可能显示上一版本。";

void SetExactPreviewRenderingStatus() {
    SetPsdOperationStatus(kPsdExactPreviewRendering);
}

void QueueExactPreviewAsync() {
    if (!g_doc) return;
    const PreviewOperation operation = DescribePreviewOperation(*g_doc);
    if (!operation.hasVisualEdits()) return;
    if (!operation.supported) {
        g_psdReadiness = PsdWorkspaceReadiness::PreviewDegraded;
        g_psdDocumentViewportReady = false;
        g_previewGpuLive = false;
        SetPsdOperationStatus(operation.unsupportedReason.empty()
            ? L"当前 PSD 变换无法安全生成预览，已保留最后一次有效画面。"
            : operation.unsupportedReason);
        UpdatePsdWorkspaceReadinessUiState();
        return;
    }
    if (!EnsurePreviewWorkerStarted()) {
        g_psdReadiness = PsdWorkspaceReadiness::PreviewDegraded;
        g_psdDocumentViewportReady = false;
        SetPsdOperationStatus(L"无法启动 PSD 精确预览线程；当前修改已保留，编辑已暂停。");
        UpdatePsdWorkspaceReadinessUiState();
        return;
    }

    PreviewAsyncJob job;
    job.generation = g_previewGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
    {
        std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
        g_previewPendingJob.reset();
        g_previewDeliveryFailure.reset();
        g_previewAsyncPending = false;
    }
    job.operation = operation;
    job.sessionGeneration = g_sessionGeneration;
    job.documentGeneration = g_documentGeneration;
    job.requestGeneration = job.generation;
    job.revision = g_currentRevision;
    job.layer = g_selectedLayer >= 0 ? g_selectedLayer : g_selectedImageLayer;
    job.notifyWindow = g_hwnd;
    job.document = SnapshotPsdDocument(job.layer);
    if (!job.document) {
        g_psdReadiness = PsdWorkspaceReadiness::PreviewDegraded;
        g_psdDocumentViewportReady = false;
        SetPsdOperationStatus(L"无法创建 PSD 精确预览快照；当前修改已保留，编辑已暂停。");
        UpdatePsdWorkspaceReadinessUiState();
        return;
    }
    job.nativeBase = g_imageNativeBasePreview;
    job.path = g_openPath;
    job.compositeDecoder = g_compositePreviewDecoder;
    job.previewMaxEdge = CurrentPreviewBudgetEdge();
    job.viewportSampling = CurrentViewportSampling();


    if (!g_hwnd || !SetTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY, 100, nullptr)) {
        g_psdReadiness = PsdWorkspaceReadiness::PreviewDegraded;
        g_psdDocumentViewportReady = false;
        g_previewGpuLive = false;
        SetPsdOperationStatus(L"无法启动 PSD 预览恢复定时器；当前修改已保留，编辑已暂停。");
        UpdatePsdWorkspaceReadinessUiState();
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
        // Latest-only queue: rapid drag/scale changes replace queued stale work.
        g_previewDeliveryFailure.reset();
        g_previewPendingJob = std::move(job);
        g_previewAsyncPending = true;
    }
    g_previewWorkerCv.notify_one();
    SetExactPreviewRenderingStatus();
}

void ScheduleExactPreviewAsync() {
    // A running job for the previous draft is stale immediately, not after the
    // debounce. This also invalidates cached overflow bounds.
    CancelExactPreviewWork();
    const bool hasTextEdit = g_doc && g_doc->hasVisualTextEdit();
    const bool hasImageEdit = HasPendingImagePreviewEdit();
    if (hasTextEdit && !hasImageEdit) {
        QueueExactPreviewAsync();
        RefreshTextOverflowWarningUi();
        return;
    }
    RefreshTextOverflowWarningUi();
    if (g_doc && !hasTextEdit && !hasImageEdit) {
        g_imageStackApproxNote.clear();
        RebuildImagePreviewCache();
        UpdateImagePreviewHint();
        return;
    }
    if (!g_hwnd) {
        QueueExactPreviewAsync();
        return;
    }
    KillTimer(g_hwnd, IDT_IMAGE_EXACT_PREVIEW_QUEUE);
    if (!SetTimer(g_hwnd, IDT_IMAGE_EXACT_PREVIEW_QUEUE,
            IMAGE_EXACT_PREVIEW_DEBOUNCE_MS, nullptr)) {
        // Debounce timer exhaustion must not silently suppress exact preview.
        QueueExactPreviewAsync();
    }
}

void StopPreviewWorker() {
    // Session close must never wait for a full-resolution exact preview. Invalidate
    // the generation and drop queued work, but keep the single process-lifetime
    // worker alive; an in-flight pass sees the stale generation at its existing
    // cancellation checkpoints and retires without touching the closed workspace.
    if (g_hwnd) KillTimer(g_hwnd, IDT_IMAGE_EXACT_PREVIEW_QUEUE);
    if (g_hwnd) KillTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY);
    {
        std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
        g_previewGeneration.fetch_add(1, std::memory_order_relaxed);
        g_previewPendingJob.reset();
        g_previewDeliveryFailure.reset();
        g_previewAsyncPending = false;
        g_previewRetireViewportResources = true;
    }
    EmitPsdMetricsOutcome(
        fasticc::PerformanceStage::PsdExactPreview,
        CurrentPsdMetricsContext(g_previewGeneration.load(std::memory_order_relaxed)),
        L"close");
    g_previewWorkerCv.notify_all();
}

void ShutdownPreviewWorker() {
    {
        std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
        g_previewGeneration.fetch_add(1, std::memory_order_relaxed);
        g_previewWorkerStop = true;
        g_previewPendingJob.reset();
        g_previewDeliveryFailure.reset();
        g_previewAsyncPending = false;
    }
    g_previewWorkerCv.notify_all();
    if (g_previewWorker.joinable()) g_previewWorker.join();
}

bool DocumentHasPendingImageReplacement(const ITextDocument& doc) {
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        if (doc.imageInfo(i).sourceImage) return true;
    }
    return false;
}

bool HasPendingImageReplacement() {
    return g_doc && DocumentHasPendingImageReplacement(*g_doc);
}

bool DocumentHasPendingImagePreviewEdit(const ITextDocument& doc) {
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        const auto& image = doc.imageInfo(i);
        if (image.sourceImage || ImageContentTransformChanged(image) || ImageContainerChanged(image))
            return true;
    }
    return false;
}

bool HasPendingImagePreviewEdit() {
    return g_doc && DocumentHasPendingImagePreviewEdit(*g_doc);
}

std::optional<psdtext::RgbRaster> NativeImagePreviewBase(std::string& note) {
    if (!g_doc) return std::nullopt;

    // Text mutations require the document's edited composite. A retained
    // original/native base must never hide unsupported or changed text.
    if (g_doc->hasVisualTextEdit()) {
        psdtext::TextCompositeFidelity fidelity{};
        auto base = g_doc->editedTextPreview(0, note, nullptr, nullptr, &fidelity);
        if (fidelity == psdtext::TextCompositeFidelity::Provisional) return std::nullopt;
        return base;
    }

    // RefreshImageBasePreview keeps the native Photoshop composite cached.
    // Copying that raster for a settled delta is far cheaper than decoding the
    // PSD merged image again after every drag/zoom settle.
    if (g_imageNativeBasePreview &&
        g_imageNativeBasePreview->width != 0 &&
        g_imageNativeBasePreview->height != 0 &&
        !g_imageNativeBasePreview->rgb.empty()) {
        note = "native merged preview cache";
        return *g_imageNativeBasePreview;
    }

    // Safety fallback if a caller reaches here before the base preview cache.
    auto base = g_doc->editedTextPreview(0, note);
    if (base) return base;
    // Only original merged truth can use the host decoder; unsupported text
    // mutations must not be replaced by an unedited source composite.
    if (!g_doc->hasVisualTextEdit() && g_compositePreviewDecoder) {
        psdtext::RgbRaster decoded;
        if (g_compositePreviewDecoder(g_openPath, 0u, decoded, note, {})) return decoded;
    }

    // Native output cannot silently substitute an embedded thumbnail.
    return std::nullopt;
}


void ReleasePreviewD2DTarget() {
    g_viewportCompositor.Reset();
    g_previewHistoryTextFormat.Reset();
    g_previewHistorySelectedBrush.Reset();
    g_previewHistoryEdgeBrush.Reset();
    g_previewHistoryTextBrush.Reset();
    g_previewChromeBorderBrush.Reset();
    g_previewChromeFillBrush.Reset();
    g_previewD2dContext.Reset();
    g_previewD2dOutlineBrush.Reset();
    g_previewD2dExactBitmap.Reset();
    g_previewD2dBackdropBitmap.Reset();
    g_previewD2dSourceBitmap.Reset();
    g_textMoveBackgroundBitmap.Reset();
    g_textMoveGlyphBitmap.Reset();
    g_previewD2dTarget.Reset();
    g_previewD2dSourceIdentity = nullptr;
    g_previewExactBitmapDirty = true;
    g_previewBackdropBitmapDirty = true;
    g_previewSourceBitmapDirty = true;
}

constexpr UINT_PTR kPreviewDeviceRecoveryTimer = 0x55e1u;

bool IsPreviewDeviceLoss(HRESULT hr) noexcept {
    return hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED ||
        hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG ||
        hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

void HandlePreviewDeviceLoss(HWND hwnd) {
    ReleasePreviewD2DTarget();
    if (!g_previewDeviceRecovering) {
        g_previewDeviceRecovering = true;
        g_previewDeviceRecoveryAttempts = 0;
        UpdatePsdWorkspaceReadinessUiState();
    }
    // Retry after WM_PAINT has validated the update region.
    if (g_previewDeviceRecoveryAttempts < 3 && hwnd && !g_closing) {
        ++g_previewDeviceRecoveryAttempts;
        SetTimer(hwnd, kPreviewDeviceRecoveryTimer, 50, nullptr);
        SetPsdOperationStatus(L"图形资源丢失，正在恢复。编辑和保存已暂停。");
    } else {
        SetPsdOperationStatus(L"图形资源恢复失败。编辑和保存已暂停。");
    }
}

bool EnsurePreviewD2DTarget(HWND hwnd) {
    if (!hwnd) return false;
    if (!g_previewD2dFactory) {
        HRESULT hr = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            g_previewD2dFactory.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return false;
    }

    RECT rc{};
    GetClientRect(hwnd, &rc);
    const UINT width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    const UINT height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));

    if (!g_previewD2dTarget) {
        // WM_PAINT already coalesces drag updates. Submit the result without
        // waiting for another refresh at the HWND render target.
        const auto hwndProps = D2D1::HwndRenderTargetProperties(
            hwnd, D2D1::SizeU(width, height), D2D1_PRESENT_OPTIONS_IMMEDIATELY);
        HRESULT hr = g_previewD2dFactory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_HARDWARE),
            hwndProps, g_previewD2dTarget.ReleaseAndGetAddressOf());
        g_previewD2dHardware = SUCCEEDED(hr);
        if (FAILED(hr)) {
            hr = g_previewD2dFactory->CreateHwndRenderTarget(
                D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT),
                hwndProps, g_previewD2dTarget.ReleaseAndGetAddressOf());
            g_previewD2dHardware = false;
        }
        if (FAILED(hr) || !g_previewD2dTarget) {
            if (IsPreviewDeviceLoss(hr) || g_previewDeviceRecovering) HandlePreviewDeviceLoss(hwnd);
            return false;
        }
        // Layout and bitmap destinations are expressed in device pixels. Keep
        // Direct2D on the same coordinate system at every monitor DPI.
        g_previewD2dTarget->SetDpi(96.0f, 96.0f);
        g_previewD2dContext.Reset();
        g_previewD2dTarget.As(&g_previewD2dContext);
        g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(246.0f / 255.0f, 246.0f / 255.0f, 246.0f / 255.0f, 1.0f),
            g_previewChromeFillBrush.ReleaseAndGetAddressOf());
        g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(205.0f / 255.0f, 205.0f / 255.0f, 205.0f / 255.0f, 0.92f),
            g_previewChromeBorderBrush.ReleaseAndGetAddressOf());
        g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(42.0f / 255.0f, 42.0f / 255.0f, 42.0f / 255.0f),
            g_previewHistoryTextBrush.ReleaseAndGetAddressOf());
        g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(205.0f / 255.0f, 205.0f / 255.0f, 205.0f / 255.0f),
            g_previewHistoryEdgeBrush.ReleaseAndGetAddressOf());
        g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(232.0f / 255.0f, 226.0f / 255.0f, 218.0f / 255.0f),
            g_previewHistorySelectedBrush.ReleaseAndGetAddressOf());

        hr = g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(1.0f, 186.0f / 255.0f, 0.0f),
            g_previewD2dOutlineBrush.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            ReleasePreviewD2DTarget();
            return false;
        }
        g_previewExactBitmapDirty = true;
        g_previewBackdropBitmapDirty = true;
        g_previewSourceBitmapDirty = true;
        g_previewD2dSourceIdentity = nullptr;
    } else {
        const D2D1_SIZE_U current = g_previewD2dTarget->GetPixelSize();
        if (current.width != width || current.height != height) {
            const HRESULT hr = g_previewD2dTarget->Resize(D2D1::SizeU(width, height));
            if (FAILED(hr)) {
                if (IsPreviewDeviceLoss(hr)) {
                    HandlePreviewDeviceLoss(hwnd);
                    return false;
                }
                ReleasePreviewD2DTarget();
                return EnsurePreviewD2DTarget(hwnd);
            }
        }
    }
    return true;
}

HRESULT CreatePreviewD2DBitmap(
    const std::vector<uint8_t>& bgra,
    uint32_t width,
    uint32_t height,
    D2D1_ALPHA_MODE alphaMode,
    ComPtr<ID2D1Bitmap>& out) {
    out.Reset();
    if (!g_previewD2dTarget || width == 0 || height == 0 ||
        bgra.size() != static_cast<size_t>(width) * height * 4u) {
        return E_INVALIDARG;
    }
    const auto props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, alphaMode));
    return g_previewD2dTarget->CreateBitmap(
        D2D1::SizeU(width, height), bgra.data(), width * 4u, props, out.ReleaseAndGetAddressOf());
}

bool EnsureTextMoveProxyBitmaps() {
    if (!g_textMoveProxy || !g_previewD2dTarget) return false;
    if (g_textMoveBackgroundBitmap && g_textMoveGlyphBitmap) return true;
    const auto& proxy = *g_textMoveProxy;
    if (FAILED(CreatePreviewD2DBitmap(proxy.backgroundBgra, proxy.width, proxy.height,
            D2D1_ALPHA_MODE_IGNORE, g_textMoveBackgroundBitmap)) ||
        FAILED(CreatePreviewD2DBitmap(proxy.glyphBgra, proxy.glyphWidth, proxy.glyphHeight,
            D2D1_ALPHA_MODE_PREMULTIPLIED, g_textMoveGlyphBitmap))) {
        g_textMoveBackgroundBitmap.Reset();
        g_textMoveGlyphBitmap.Reset();
        return false;
    }
    return true;
}

bool EnsurePreviewExactBitmap() {
    if (!g_previewD2dTarget || g_imagePreviewBgra.empty() ||
        g_imageCompositedPreview.width == 0 || g_imageCompositedPreview.height == 0) {
        return false;
    }
    if (!g_previewExactBitmapDirty && g_previewD2dExactBitmap) return true;
    const HRESULT hr = CreatePreviewD2DBitmap(
        g_imagePreviewBgra,
        g_imageCompositedPreview.width,
        g_imageCompositedPreview.height,
        D2D1_ALPHA_MODE_IGNORE,
        g_previewD2dExactBitmap);
    g_previewExactBitmapDirty = FAILED(hr);
    return SUCCEEDED(hr);
}

bool EnsurePreviewBackdropBitmap() {
    if (!g_previewD2dTarget || g_imageFastBackdropBgra.empty() ||
        g_imageFastBackdropPreview.width == 0 || g_imageFastBackdropPreview.height == 0) {
        return false;
    }
    if (!g_previewBackdropBitmapDirty && g_previewD2dBackdropBitmap) return true;
    const HRESULT hr = CreatePreviewD2DBitmap(
        g_imageFastBackdropBgra,
        g_imageFastBackdropPreview.width,
        g_imageFastBackdropPreview.height,
        D2D1_ALPHA_MODE_IGNORE,
        g_previewD2dBackdropBitmap);
    g_previewBackdropBitmapDirty = FAILED(hr);
    return SUCCEEDED(hr);
}

bool EnsurePreviewSourceBitmap() {
    if (!g_previewD2dTarget || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) {
        return false;
    }
    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const auto source = ii.sourceImage ? ii.sourceImage : ii.interactionSourcePreview;
    if (!source || source->width == 0 || source->height == 0 ||
        source->rgba.size() != static_cast<size_t>(source->width) * source->height * 4u) {
        return false;
    }
    if (!g_previewSourceBitmapDirty && g_previewD2dSourceBitmap &&
        g_previewD2dSourceIdentity == source.get()) {
        return true;
    }

    const auto& src = *source;
    const UINT deviceMax = g_previewD2dTarget->GetMaximumBitmapSize();
    const uint32_t interactionMax = std::min<uint32_t>(
        deviceMax, std::min<uint32_t>(
            IMAGE_INTERACTION_SOURCE_MAX_EDGE, CurrentPreviewBudgetEdge()));
    const double scale = std::min(
        1.0,
        static_cast<double>(interactionMax) /
            std::max<uint32_t>(1u, std::max(src.width, src.height)));
    const uint32_t outW = std::max<uint32_t>(1u,
        static_cast<uint32_t>(std::lround(src.width * scale)));
    const uint32_t outH = std::max<uint32_t>(1u,
        static_cast<uint32_t>(std::lround(src.height * scale)));

    // GPU interaction never needs the full replacement source. Sample directly
    // into a <=1024 px/current-preview-budget premultiplied bitmap so a 13MP/40MP
    // source does not cause a giant CPU
    // conversion and PCIe upload on the first mouse move.
    std::vector<uint8_t> premulBgra(static_cast<size_t>(outW) * outH * 4u);
    struct SourceAxisSample {
        uint32_t i0 = 0;
        uint32_t i1 = 0;
        float w = 0.0f;
    };
    std::vector<SourceAxisSample> xmap(outW);
    for (uint32_t x = 0; x < outW; ++x) {
        const double fx = ((static_cast<double>(x) + 0.5) * src.width / outW) - 0.5;
        const int raw0 = static_cast<int>(std::floor(fx));
        const int raw1 = raw0 + 1;
        xmap[x].i0 = static_cast<uint32_t>(std::clamp(raw0, 0, static_cast<int>(src.width) - 1));
        xmap[x].i1 = static_cast<uint32_t>(std::clamp(raw1, 0, static_cast<int>(src.width) - 1));
        xmap[x].w = static_cast<float>(fx - raw0);
    }
    for (uint32_t y = 0; y < outH; ++y) {
        const double fy = ((static_cast<double>(y) + 0.5) * src.height / outH) - 0.5;
        const int rawY0 = static_cast<int>(std::floor(fy));
        const int rawY1 = rawY0 + 1;
        const uint32_t y0 = static_cast<uint32_t>(std::clamp(rawY0, 0, static_cast<int>(src.height) - 1));
        const uint32_t y1 = static_cast<uint32_t>(std::clamp(rawY1, 0, static_cast<int>(src.height) - 1));
        const float wy = static_cast<float>(fy - rawY0);
        const float iy = 1.0f - wy;
        const uint8_t* row0 = src.rgba.data() + static_cast<size_t>(y0) * src.width * 4u;
        const uint8_t* row1 = src.rgba.data() + static_cast<size_t>(y1) * src.width * 4u;
        uint8_t* dst = premulBgra.data() + static_cast<size_t>(y) * outW * 4u;
        for (uint32_t x = 0; x < outW; ++x) {
            const auto& xm = xmap[x];
            const float wx = xm.w;
            const float ix = 1.0f - wx;
            const float w00 = ix * iy;
            const float w10 = wx * iy;
            const float w01 = ix * wy;
            const float w11 = wx * wy;
            const uint8_t* p00 = row0 + static_cast<size_t>(xm.i0) * 4u;
            const uint8_t* p10 = row0 + static_cast<size_t>(xm.i1) * 4u;
            const uint8_t* p01 = row1 + static_cast<size_t>(xm.i0) * 4u;
            const uint8_t* p11 = row1 + static_cast<size_t>(xm.i1) * 4u;
            const float a00 = p00[3] / 255.0f;
            const float a10 = p10[3] / 255.0f;
            const float a01 = p01[3] / 255.0f;
            const float a11 = p11[3] / 255.0f;
            const float a = w00 * a00 + w10 * a10 + w01 * a01 + w11 * a11;
            const size_t d = static_cast<size_t>(x) * 4u;
            // D2D wants premultiplied BGRA. Keep premultiplication inside the
            // four source taps so transparent RGB never bleeds into edges.
            for (int dc = 0; dc < 3; ++dc) {
                const int sc = dc == 0 ? 2 : (dc == 2 ? 0 : 1);
                const float v = w00 * p00[sc] * a00 + w10 * p10[sc] * a10 +
                                w01 * p01[sc] * a01 + w11 * p11[sc] * a11;
                dst[d + static_cast<size_t>(dc)] = static_cast<uint8_t>(std::clamp<int>(
                    static_cast<int>(v + 0.5f), 0, 255));
            }
            dst[d + 3u] = static_cast<uint8_t>(std::clamp<int>(
                static_cast<int>(a * 255.0f + 0.5f), 0, 255));
        }
    }
    const HRESULT hr = CreatePreviewD2DBitmap(
        premulBgra, outW, outH,
        D2D1_ALPHA_MODE_PREMULTIPLIED,
        g_previewD2dSourceBitmap);
    if (FAILED(hr)) {
        g_previewSourceBitmapDirty = true;
        g_previewD2dSourceIdentity = nullptr;
        return false;
    }
    g_previewSourceBitmapDirty = false;
    g_previewD2dSourceIdentity = source.get();
    return true;
}

D2D1_RECT_F PreviewRectF(const RECT& rc) {
    return D2D1::RectF(
        static_cast<FLOAT>(rc.left), static_cast<FLOAT>(rc.top),
        static_cast<FLOAT>(rc.right), static_cast<FLOAT>(rc.bottom));
}

D2D1_RECT_F FastReplacementDestRect(
    const ImageLayerUiInfo& ii,
    const DecodedReplacementImage& source,
    const RECT& previewRect) {
    const double targetW = std::max<double>(1.0, static_cast<double>(ii.right - ii.left));
    const double targetH = std::max<double>(1.0, static_cast<double>(ii.bottom - ii.top));
    const ImageFitMode fitMode = ii.sourceImage ? ii.fitMode : ImageFitMode::Stretch;
    const ImagePlacement placement = ResolveImagePlacement(
        static_cast<double>(source.width), static_cast<double>(source.height),
        targetW, targetH, fitMode, ii.userScale, ii.offsetX, ii.offsetY);
    const double drawW = placement.width;
    const double drawH = placement.height;
    const double localX = placement.offset_x;
    const double localY = placement.offset_y;

    const double sx = static_cast<double>(previewRect.right - previewRect.left) /
        std::max<uint32_t>(1u, g_doc->documentWidth());
    const double sy = static_cast<double>(previewRect.bottom - previewRect.top) /
        std::max<uint32_t>(1u, g_doc->documentHeight());
    return D2D1::RectF(
        static_cast<FLOAT>(previewRect.left + (ii.left + localX) * sx),
        static_cast<FLOAT>(previewRect.top + (ii.top + localY) * sy),
        static_cast<FLOAT>(previewRect.left + (ii.left + localX + drawW) * sx),
        static_cast<FLOAT>(previewRect.top + (ii.top + localY + drawH) * sy));
}

D2D1_RECT_F FastReplacementClipRect(const ImageLayerUiInfo& ii, const RECT& previewRect) {
    const double sx = static_cast<double>(previewRect.right - previewRect.left) /
        std::max<uint32_t>(1u, g_doc->documentWidth());
    const double sy = static_cast<double>(previewRect.bottom - previewRect.top) /
        std::max<uint32_t>(1u, g_doc->documentHeight());
    return D2D1::RectF(
        static_cast<FLOAT>(previewRect.left + ii.left * sx),
        static_cast<FLOAT>(previewRect.top + ii.top * sy),
        static_cast<FLOAT>(previewRect.left + ii.right * sx),
        static_cast<FLOAT>(previewRect.top + ii.bottom * sy));
}

void InvalidateFastInteractionBackdrop() {
    g_previewFastBackdropLayer = -1;
    g_previewFastBackdropSourceIdentity = nullptr;
    g_imageFastBackdropPreview = {};
    g_imageFastBackdropBgra.clear();
    g_previewFastSuppressedLayers.clear();
    g_previewFastOccluderBounds.clear();
    g_previewBackdropBitmapDirty = true;
    g_previewD2dBackdropBitmap.Reset();
}

bool BuildFastInteractionBackdrop() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount() ||
        g_imageBasePreview.width == 0 || g_imageBasePreview.height == 0 ||
        g_imageBasePreview.rgb.empty()) {
        return false;
    }
    const auto& selected = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    if (selected.right <= selected.left || selected.bottom <= selected.top) return false;
    const auto sourceIdentity = selected.sourceImage
        ? selected.sourceImage.get() : selected.interactionSourcePreview.get();
    if (!sourceIdentity || (!selected.originalRaster && !selected.interactionSourcePreview)) return false;
    const auto operation = DescribePreviewOperation(*g_doc);
    // The fast image-only compositor cannot replay committed text raster
    // edits. Keep the last accepted frame and let the exact worker settle.
    if (!operation.supported || operation.hasTextEdit) return false;

    // The D2D overlay is above the merged backdrop. It is safe around ordinary
    // upper layers only while the moving target does not intersect their bounds.
    g_previewFastOccluderBounds.clear();
    for (size_t i = 0; i < g_doc->rawLayerCount(); ++i) {
        const auto raw = g_doc->rawLayerInfo(i);
        if (!raw.visible || raw.stack_index <= selected.stackIndex) continue;
        if (raw.section_type == psdtext::LayerSectionType::GroupEnd) continue;
        if (raw.section_type == psdtext::LayerSectionType::GroupOpen ||
            raw.section_type == psdtext::LayerSectionType::GroupClosed || raw.adjustment_or_fill) continue;
        if (raw.text_index && raw.image_index) continue;
        if (raw.text_index) {
            if (*raw.text_index >= g_doc->layerCount()) continue;
            const auto& upper = g_doc->info(*raw.text_index);
            if (!upper.visible || upper.opacity == 0) continue;
            if (upper.originalBounds) {
                const auto& b = *upper.originalBounds;
                if (b[3] > b[1] && b[2] > b[0])
                    g_previewFastOccluderBounds.push_back({b[1] + upper.translationX, b[0] + upper.translationY,
                                                           b[3] + upper.translationX, b[2] + upper.translationY});
            }
            continue;
        }
        if (raw.image_index) {
            if (*raw.image_index >= g_doc->imageLayerCount()) continue;
            const auto& upper = g_doc->imageInfo(*raw.image_index);
            if (!upper.visible || upper.opacity == 0 || upper.clipping != 0) continue;
            if (upper.right <= upper.left || upper.bottom <= upper.top) continue;
            g_previewFastOccluderBounds.push_back({upper.left, upper.top, upper.right, upper.bottom});
            continue;
        }
    }

    // A fast backdrop is allowed to consume only the bounded source proxy that
    // the thumbnail worker prepared. Never decode the full PSD layer on the UI.
    if (g_previewFastBackdropLayer == g_selectedImageLayer &&
        g_previewFastBackdropSourceIdentity == sourceIdentity &&
        !g_imageFastBackdropBgra.empty() &&
        g_imageFastBackdropPreview.width == g_imageBasePreview.width &&
        g_imageFastBackdropPreview.height == g_imageBasePreview.height) {
        return true;
    }

    g_previewFastSuppressedLayers =
        selected.smartObjectEmbedded && !selected.smartObjectId.empty()
            ? SharedEmbeddedSmartObjectInstances(static_cast<size_t>(g_selectedImageLayer))
            : std::vector<size_t>{static_cast<size_t>(g_selectedImageLayer)};
    if (selected.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked) {
        const auto attached = CollectAttachedChildrenForBase(*g_doc, selected.stackIndex);
        for (size_t childIdx : attached.imageIndices) {
            if (std::find(g_previewFastSuppressedLayers.begin(), g_previewFastSuppressedLayers.end(), childIdx) ==
                g_previewFastSuppressedLayers.end()) {
                g_previewFastSuppressedLayers.push_back(childIdx);
            }
        }
    }
    std::unordered_set<size_t> suppressed(
        g_previewFastSuppressedLayers.begin(), g_previewFastSuppressedLayers.end());

    // Never run the native-resolution delta synchronously from mouse/slider
    // input. A preview-sized neutral backdrop is cheap enough for the first
    // frame; the worker replaces it with the native-quality backdrop later.
    const std::wstring settledNote = g_imageStackApproxNote;
    // Incremental fast composition always starts from the original-sized
    // accepted base. Reusing an already composited preview as the next base
    // stack folded the previous gesture's pixels into every new frame (ghosts).
    const psdtext::RgbRaster& baseCanvas = g_imageBasePreview;
    g_imageFastBackdropPreview = baseCanvas;
    const bool composed = CompositeImageEditsInto(
        g_imageFastBackdropPreview, &suppressed, &baseCanvas, true);
    g_imageStackApproxNote = settledNote;
    if (!composed) {
        g_imageFastBackdropPreview = baseCanvas;
    }
    ConvertRasterToBgra(g_imageFastBackdropPreview, g_imageFastBackdropBgra);
    g_previewFastBackdropLayer = g_selectedImageLayer;
    g_previewFastBackdropSourceIdentity = sourceIdentity;
    g_previewBackdropBitmapDirty = true;
    g_previewD2dBackdropBitmap.Reset();
    return !g_imageFastBackdropBgra.empty();
}

// Determine whether the current image target intersects any supported upper-layer bounds.
bool FastImageOverlayOccludedByUpperLayer() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return true;
    const auto& target = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const qiewer::psdedit::PreviewLayerBounds targetBounds{
        target.left, target.top, target.right, target.bottom};
    return std::any_of(g_previewFastOccluderBounds.begin(), g_previewFastOccluderBounds.end(),
        [&](const auto& upper) {
            return qiewer::psdedit::PreviewLayerBoundsOverlap(targetBounds, upper);
        });
}

void UpdateFastImageOverlayOcclusionState() {
    if (g_previewFastBackdropLayer != g_selectedImageLayer) return;
    // During an active drag or scale gesture, always keep the live GPU overlay
    // visible so the user sees real-time pixel movement instead of only a yellow
    // outline; exact upper-layer occlusion is composited on release/settle.
    const bool canDrawFast = g_previewDragging || !FastImageOverlayOccludedByUpperLayer();
    if (canDrawFast == g_previewFastInteraction) return;
    g_previewFastInteraction = canDrawFast;
    g_previewGpuLive = canDrawFast;
}
