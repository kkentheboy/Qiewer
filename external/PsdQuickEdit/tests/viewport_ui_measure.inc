namespace {

using ViewportUiClock = std::chrono::steady_clock;
using namespace std::chrono_literals;

double ViewportUiMillis(ViewportUiClock::duration duration) {
    return std::chrono::duration<double, std::milli>(duration).count();
}

bool InViewportUiBuild(const std::filesystem::path& file) {
    for (auto path = file.parent_path(); !path.empty() && path != path.root_path(); path = path.parent_path()) {
        if (_wcsicmp(path.filename().c_str(), L"build") == 0 &&
            std::filesystem::is_regular_file(path.parent_path() / "AGENTS.md") &&
            std::filesystem::is_regular_file(path.parent_path() / "external/PsdQuickEdit/CMakeLists.txt"))
            return true;
    }
    return false;
}

std::wstring ViewportUiWide(const std::string& utf8) {
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.c_str(), -1, nullptr, 0);
    if (length <= 1) return {};
    std::wstring wide(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.c_str(), -1, wide.data(), length);
    wide.pop_back();
    return wide;
}

void ViewportUiTraceWindow(const char* stage, HWND host, HWND preview, POINT screenPoint) {
    const auto describe = [](HWND window) {
        char cls[96]{};
        RECT rect{};
        DWORD cloak = 0;
        WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
        GetClassNameA(window, cls, static_cast<int>(sizeof(cls)));
        GetWindowRect(window, &rect);
        const auto dwm = DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloak, sizeof(cloak));
        GetWindowPlacement(window, &placement);
        std::cout << cls << '@' << window << " rect=" << rect.left << ',' << rect.top << ','
                  << rect.right << ',' << rect.bottom << " visible=" << IsWindowVisible(window)
                  << " enabled=" << IsWindowEnabled(window) << " iconic=" << IsIconic(window)
                  << " show=" << placement.showCmd << " cloak=" << cloak << " dwm=" << std::hex << dwm
                  << std::dec << " topmost=" << !!(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST);
    };
    std::cout << "PSD_UI_PROBE stage=" << stage << " point=" << screenPoint.x << ',' << screenPoint.y << " host=";
    describe(host);
    std::cout << " preview=";
    describe(preview);
    std::cout << " hit=";
    describe(WindowFromPoint(screenPoint));
    std::cout << " physical_hit=";
    describe(WindowFromPhysicalPoint(screenPoint));
    std::cout << " root_of_hit=";
    describe(GetAncestor(WindowFromPoint(screenPoint), GA_ROOT));
    std::cout << " foreground=";
    describe(GetForegroundWindow());
    std::cout << '\n';
}

struct ViewportUiCapture {
    HWND parent;
    HWND preview;
    RECT rect;
    HDC screen = nullptr;
    HDC memory = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    uint32_t* pixels = nullptr;
    size_t count = 0;

    ViewportUiCapture(HWND owner, HWND canvas, RECT crop) : parent(owner), preview(canvas), rect(crop) {}
    ViewportUiCapture(const ViewportUiCapture&) = delete;
    ViewportUiCapture& operator=(const ViewportUiCapture&) = delete;
    ~ViewportUiCapture() {
        if (previous) SelectObject(memory, previous);
        if (bitmap) DeleteObject(bitmap);
        if (memory) DeleteDC(memory);
        if (screen) ReleaseDC(nullptr, screen);
    }

    void Open() {
        const LONG width = rect.right - rect.left, height = rect.bottom - rect.top;
        if (width <= 0 || height <= 0) throw std::runtime_error("empty canvas capture rectangle");
        screen = GetDC(nullptr);
        if (screen) memory = CreateCompatibleDC(screen);
        if (!memory) throw std::runtime_error("cannot acquire desktop capture DC");
        BITMAPINFO spec{};
        spec.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        spec.bmiHeader.biWidth = width;
        spec.bmiHeader.biHeight = -height;
        spec.bmiHeader.biPlanes = 1;
        spec.bmiHeader.biBitCount = 32;
        spec.bmiHeader.biCompression = BI_RGB;
        void* address = nullptr;
        bitmap = CreateDIBSection(memory, &spec, DIB_RGB_COLORS, &address, nullptr, 0);
        if (!bitmap || !address) throw std::runtime_error("cannot allocate desktop capture bitmap");
        previous = SelectObject(memory, bitmap);
        if (!previous || previous == HGDI_ERROR) {
            previous = nullptr;
            throw std::runtime_error("cannot select desktop capture bitmap");
        }
        pixels = static_cast<uint32_t*>(address);
        count = static_cast<size_t>(width) * static_cast<size_t>(height);
    }

    bool IsUnobscured(POINT& blocked) const {
        for (LONG x : {rect.left, (rect.left + rect.right) / 2, rect.right - 1}) {
            for (LONG y : {rect.top, (rect.top + rect.bottom) / 2, rect.bottom - 1}) {
                const HWND hit = WindowFromPhysicalPoint(POINT{x, y});
                if (!hit || GetAncestor(hit, GA_ROOT) != parent) {
                    blocked = {x, y};
                    return false;
                }
            }
        }
        return true;
    }

    void RequireUnobscured() const {
        POINT blocked{};
        if (IsUnobscured(blocked)) return;
        ViewportUiTraceWindow("capture_unavailable", parent, preview, blocked);
        throw std::runtime_error("canvas desktop capture is obscured or outside the test host");
    }

    void Read() const {
        RequireUnobscured();
        if (!BitBlt(memory, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                screen, rect.left, rect.top, SRCCOPY | CAPTUREBLT))
            throw std::runtime_error("could not capture the presented canvas");
        GdiFlush();
    }

    std::vector<uint32_t> Snapshot() const {
        Read();
        return {pixels, pixels + count};
    }

    bool Differs(const std::vector<uint32_t>& baseline) const {
        Read();
        unsigned changed = 0;
        for (size_t i = 0; i < count; ++i) {
            const auto before = baseline[i], after = pixels[i];
            for (unsigned shift : {0u, 8u, 16u}) {
                const int delta = static_cast<int>((after >> shift) & 0xffu) -
                    static_cast<int>((before >> shift) & 0xffu);
                if (std::abs(delta) <= 3) continue;
                if (++changed >= 8) return true;
                break;
            }
        }
        return false;
    }

};

bool ViewportUiOrange(uint32_t pixel) {
    const unsigned blue = pixel & 0xffu, green = (pixel >> 8) & 0xffu, red = (pixel >> 16) & 0xffu;
    return blue <= 40 && green >= 145 && green <= 215 && red >= 245;
}

LONGLONG ViewportUiCounter() {
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return counter.QuadPart;
}

struct ViewportUiDesktopFrames {
    using Resource = Microsoft::WRL::ComPtr<IDXGIResource>;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> duplication;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    D3D11_BOX crop{};

    struct Observation {
        LONGLONG presented = 0;
        LONGLONG observed = 0;
        LONGLONG previousDesktopFrame = 0;
        UINT accumulated = 0;
    };

    template <typename Match>
    Observation WaitForFrame(LONGLONG input, std::chrono::milliseconds timeout, Match match) const;

    void DiscardPreviousFrame() const {
        DXGI_OUTDUPL_FRAME_INFO frame{};
        Resource resource;
        const auto acquired = duplication->AcquireNextFrame(0, &frame, &resource);
        if (acquired == DXGI_ERROR_WAIT_TIMEOUT) return;
        if (FAILED(acquired)) throw std::runtime_error("cannot clear the previous desktop frame");
        duplication->ReleaseFrame();
    }

    void Open(RECT rect) {
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
            throw std::runtime_error("cannot enumerate displays for desktop frame timing");
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        for (UINT a = 0; factory->EnumAdapters1(a, &adapter) == S_OK; ++a, adapter.Reset()) {
            Microsoft::WRL::ComPtr<IDXGIOutput> output;
            for (UINT o = 0; adapter->EnumOutputs(o, &output) == S_OK; ++o, output.Reset()) {
                DXGI_OUTPUT_DESC display{};
                if (FAILED(output->GetDesc(&display)) || !display.AttachedToDesktop) continue;
                const auto& r = display.DesktopCoordinates;
                if (rect.left < r.left || rect.top < r.top || rect.right > r.right || rect.bottom > r.bottom)
                    continue;
                if (display.Rotation != DXGI_MODE_ROTATION_IDENTITY)
                    throw std::runtime_error("desktop frame timing requires an unrotated display");
                Microsoft::WRL::ComPtr<IDXGIOutput1> output1;
                Microsoft::WRL::ComPtr<ID3D11Device> device;
                if (FAILED(output.As(&output1)) ||
                    FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
                        nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)) ||
                    FAILED(output1->DuplicateOutput(device.Get(), &duplication)))
                    throw std::runtime_error("cannot start desktop frame capture on the test display");
                crop = {static_cast<UINT>(rect.left - r.left), static_cast<UINT>(rect.top - r.top), 0,
                    static_cast<UINT>(rect.right - r.left), static_cast<UINT>(rect.bottom - r.top), 1};
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = crop.right - crop.left;
                desc.Height = crop.bottom - crop.top;
                desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
                desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                desc.Usage = D3D11_USAGE_STAGING;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging)))
                    throw std::runtime_error("cannot allocate desktop frame crop");
                return;
            }
        }
        throw std::runtime_error("test canvas does not fit on a single display");
    }

};

template <typename Match>
ViewportUiDesktopFrames::Observation ViewportUiDesktopFrames::WaitForFrame(
    LONGLONG input, std::chrono::milliseconds timeout, Match match) const {
    const auto deadline = ViewportUiClock::now() + timeout;
    UINT accumulated = 0;
    LONGLONG previousDesktopFrame = 0;
    while (ViewportUiClock::now() < deadline) {
        Resource resource;
        DXGI_OUTDUPL_FRAME_INFO frame{};
        const auto acquired = duplication->AcquireNextFrame(10, &frame, &resource);
        if (acquired == DXGI_ERROR_WAIT_TIMEOUT) continue;
        if (FAILED(acquired)) throw std::runtime_error("desktop frame acquisition failed");
        struct ReleaseFrame {
            IDXGIOutputDuplication* source;
            ~ReleaseFrame() { source->ReleaseFrame(); }
        } release{duplication.Get()};
        if (frame.LastPresentTime.QuadPart < input) continue;
        accumulated = std::max(accumulated, frame.AccumulatedFrames);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        if (FAILED(resource.As(&texture))) throw std::runtime_error("desktop frame has no image");
        context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture.Get(), 0, &crop);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
            throw std::runtime_error("cannot read desktop frame crop");
        const size_t width = crop.right - crop.left;
        const auto* pixels = static_cast<const uint32_t*>(mapped.pData);
        const size_t pitch = mapped.RowPitch / sizeof(*pixels);
        struct Unmap {
            ID3D11DeviceContext* context;
            ID3D11Texture2D* texture;
            ~Unmap() { context->Unmap(texture, 0); }
        } unmap{context.Get(), staging.Get()};
        if (match(frame.LastPresentTime.QuadPart, pixels, width, pitch))
            return {frame.LastPresentTime.QuadPart, ViewportUiCounter(), previousDesktopFrame, accumulated};
        previousDesktopFrame = frame.LastPresentTime.QuadPart;
    }
    return {0, 0, previousDesktopFrame, accumulated};
}

std::vector<size_t> ViewportUiOutline(const std::vector<uint32_t>& expected,
                                    const std::vector<uint32_t>& baseline) {
    std::vector<size_t> outline;
    for (size_t i = 0; i < expected.size(); ++i) {
        if (ViewportUiOrange(expected[i]) && !ViewportUiOrange(baseline[i])) outline.push_back(i);
    }
    if (outline.size() < 8) throw std::runtime_error("target did not have a distinct visible outline");
    return outline;
}

auto ViewportUiWatchOutline(const ViewportUiDesktopFrames& desktop,
                           const std::vector<size_t>& outline, std::future<LONGLONG> start) {
    std::promise<void> armed;
    auto ready = armed.get_future();
    auto capture = std::async(std::launch::async, [&, start = std::move(start), armed = std::move(armed)]() mutable {
        armed.set_value();
        return desktop.WaitForFrame(start.get(), 150ms,
            [&](LONGLONG, const uint32_t* pixels, size_t width, size_t pitch) {
                const auto count = static_cast<size_t>(std::ranges::count_if(outline, [&](size_t pixel) {
                    return ViewportUiOrange(pixels[pixel / width * pitch + pixel % width]);
                }));
                return count >= outline.size() - outline.size() / 10;
            });
    });
    ready.wait();
    return capture;
}

double ViewportUiCounterMillis(LONGLONG ticks) {
    static const auto frequency = [] {
        LARGE_INTEGER value{};
        QueryPerformanceFrequency(&value);
        return value.QuadPart;
    }();
    return 1000.0 * ticks / frequency;
}

void ViewportUiSettle(std::chrono::milliseconds delay) {
    const auto until = ViewportUiClock::now() + delay;
    pumpUntil([&] { return ViewportUiClock::now() >= until; }, delay + 75ms);
}

struct ViewportUiGeometry {
    RECT canvas{};
    RECT image{};
    double scale = 0;
};

ViewportUiGeometry ViewportUiFit(HWND workspace, HWND preview, const psdtext::Document& document) {
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    qiewer::psdedit::ControlledCanvasMeasurement measurement;
    if (qiewer::psdedit::ReadControlledCanvasMeasurement(workspace, measurement) &&
        measurement.image.right > measurement.image.left) {
        return {measurement.canvas, measurement.image,
            static_cast<double>(measurement.image.right - measurement.image.left) / document.width()};
    }
#else
    (void)workspace;
#endif
    RECT client{};
    if (!GetClientRect(preview, &client) || client.right <= 0 || client.bottom <= 0)
        throw std::runtime_error("invalid PSD preview rectangle");
    const int dpi = static_cast<int>(std::max(96u, GetDpiForWindow(preview)));
    const int logicalWidth = MulDiv(client.right, 96, dpi);
    const int logicalHeight = MulDiv(client.bottom, 96, dpi);
    const int rail = qiewer::editorshell::kRailWidth;
    const int inspector = std::min(qiewer::editorshell::kInspectorWidth, std::max(160, logicalWidth - rail - 1));
    ViewportUiGeometry result;
    result.canvas = {MulDiv(rail, dpi, 96), 0, MulDiv(std::max(rail + 1, logicalWidth - inspector), dpi, 96),
        MulDiv(std::max(0, logicalHeight - qiewer::editorshell::kBottomPanelHeight), dpi, 96)};
    const int width = result.canvas.right - result.canvas.left, height = result.canvas.bottom;
    result.scale = std::min(static_cast<double>(std::max(1, width - 16)) / document.width(),
        static_cast<double>(std::max(1, height - 16)) / document.height());
    const LONG imageWidth = std::max(1l, std::lround(document.width() * result.scale));
    const LONG imageHeight = std::max(1l, std::lround(document.height() * result.scale));
    const LONG left = result.canvas.left + (width - imageWidth) / 2;
    const LONG top = (height - imageHeight) / 2;
    result.image = {left, top, left + imageWidth, top + imageHeight};
    return result;
}

RECT ViewportUiLayerRect(const ViewportUiGeometry& fit, psdtext::LayerBounds bounds) {
    return {fit.image.left + std::lround(bounds.left * fit.scale),
        fit.image.top + std::lround(bounds.top * fit.scale),
        fit.image.left + std::lround(bounds.right * fit.scale),
        fit.image.top + std::lround(bounds.bottom * fit.scale)};
}

RECT ViewportUiScreenRect(HWND preview, RECT client, RECT limit) {
    RECT clipped{};
    if (!IntersectRect(&clipped, &client, &limit)) throw std::runtime_error("layer is outside the canvas");
    POINT topLeft{clipped.left, clipped.top}, bottomRight{clipped.right, clipped.bottom};
    if (!ClientToScreen(preview, &topLeft) || !ClientToScreen(preview, &bottomRight))
        throw std::runtime_error("cannot map canvas crop to the desktop");
    return {topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
}

int ViewportUiRow(HWND list, const psdtext::LayerRecordInfo& layer, const wchar_t* type) {
    const std::wstring name = ViewportUiWide(layer.name_utf8);
    if (name.empty()) return -1;
    const auto count = static_cast<int>(SendMessageW(list, LB_GETCOUNT, 0, 0));
    for (int row = 0; row < count; ++row) {
        const std::wstring label = listBoxText(list, row);
        if (label.find(type) != std::wstring::npos && label.find(name) != std::wstring::npos)
            return row;
    }
    return -1;
}

void ViewportUiSelectRow(HWND workspace, HWND list, int row) {
    SendMessageW(list, LB_SETCURSEL, static_cast<WPARAM>(row), 0);
    sendCommand(workspace, kLayerListControlId, LBN_SELCHANGE, list);
}

void ViewportUiReport(const char* metric, std::vector<double> samples, size_t attempted) {
    std::ranges::sort(samples);
    std::cout << "PSD_UI metric=" << metric << " captured=" << samples.size() << " attempted=" << attempted;
    if (!samples.empty()) {
        const auto percentile = [&](double p) {
            const auto rank = static_cast<size_t>(std::ceil(p * static_cast<double>(samples.size())));
            return samples[rank - 1];
        };
        std::cout << " p50_ms=" << percentile(0.50) << " p95_ms=" << percentile(0.95);
    }
    std::cout << '\n';
}

struct ViewportUiDragTarget {
    psdtext::LayerRecordInfo layer;
    POINT hit{};
    RECT imageBounds{};
};

ViewportUiDragTarget ViewportUiFindDrag(HWND workspace, HWND list, HWND preview,
    const psdtext::Document& document, const ViewportUiGeometry& fit) {
    const HWND undo = GetDlgItem(workspace, kUndoControlId);
    for (size_t i = document.layerRecordCount(); i > 0; --i) {
        auto layer = document.layerRecordInfo(i - 1);
        if (!layer.visible || !layer.image_index || layer.clipping || !layer.bounds.valid() ||
            !document.operationCapability(i - 1, psdtext::LayerOperation::MoveContainer).canCommitEdit)
            continue;
        const int row = ViewportUiRow(list, layer, L"[图像]");
        if (row < 0) continue;
        ViewportUiSelectRow(workspace, list, row);
        const auto ready = ViewportUiClock::now() + 100ms;
        pumpUntil([&] { return ViewportUiClock::now() >= ready; }, 150ms);
        RECT bounds = ViewportUiLayerRect(fit, layer.bounds);
        if (!IntersectRect(&bounds, &bounds, &fit.image) ||
            bounds.right - bounds.left < 24 || bounds.bottom - bounds.top < 16) continue;
        const int width = bounds.right - bounds.left;
        const int height = bounds.bottom - bounds.top;
        for (int rowPart : {2, 1, 3}) {
            for (int columnPart : {2, 1, 3}) {
                const POINT hit{bounds.left + width * columnPart / 4, bounds.top + height * rowPart / 4};
                const LPARAM start = MAKELPARAM(hit.x, hit.y);
                SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, start);
                const bool captured = GetCapture() == preview;
                const bool selected = SendMessageW(list, LB_GETCURSEL, 0, 0) == row;
                const LPARAM end = MAKELPARAM(hit.x + (captured && selected ? 8 : 0), hit.y);
                SendMessageW(preview, WM_LBUTTONUP, 0, end);
                if (!captured || !selected || !qiewer::psdedit::IsDirty(workspace)) continue;
                sendCommand(workspace, kUndoControlId, BN_CLICKED, undo);
                if (qiewer::psdedit::IsDirty(workspace))
                    throw std::runtime_error("test drag could not undo to the source baseline");
                return {std::move(layer), hit, bounds};
            }
        }
    }
    throw std::runtime_error("no permitted visible image layer accepted native canvas capture and committed a reversible drag");
}

bool ViewportUiDrag(HWND parent, HWND workspace, HWND list, HWND preview,
    const psdtext::Document& document, const ViewportUiGeometry& fit) {
    const auto target = ViewportUiFindDrag(workspace, list, preview, document, fit);
    const HWND undo = GetDlgItem(workspace, kUndoControlId);
    const int selectedRow = ViewportUiRow(list, target.layer, L"[图像]");
    if (selectedRow < 0) throw std::runtime_error("drag target row is no longer visible");
    std::cout << "PSD_UI drag_record=" << target.layer.stack_index << '\n';
    int alternateRow = -1;
    const auto rowCount = static_cast<int>(SendMessageW(list, LB_GETCOUNT, 0, 0));
    for (int row = 0; row < rowCount; ++row) {
        if (row != selectedRow && listBoxText(list, row).find(L"[图像]") != std::wstring::npos) {
            alternateRow = row;
            break;
        }
    }
    if (alternateRow < 0) throw std::runtime_error("no alternate image selection was visible");
    ViewportUiCapture frame(parent, preview, ViewportUiScreenRect(preview, fit.image, fit.canvas));
    frame.Open();
    ViewportUiDesktopFrames desktop;
    desktop.Open(frame.rect);
    const auto settleSelection = [&](int row) {
        ViewportUiSelectRow(workspace, list, row);
        ViewportUiSettle(75ms);
        return frame.Snapshot();
    };
    const auto expected = settleSelection(selectedRow);
    const auto alternate = settleSelection(alternateRow);
    const auto outline = ViewportUiOutline(expected, alternate);
    const LPARAM hit = MAKELPARAM(target.hit.x, target.hit.y);
    std::vector<double> selection, observation, dispatched, beforeEndDraw, afterEndDraw;
    constexpr size_t selectionAttempts = 16;
    UINT accumulated = 0;
    for (size_t i = 0; i < selectionAttempts; ++i) {
        ViewportUiSelectRow(workspace, list, alternateRow);
        ViewportUiSettle(75ms + 3ms * i);
        frame.RequireUnobscured();
        desktop.DiscardPreviousFrame();
        std::promise<LONGLONG> startCapture;
        auto capture = ViewportUiWatchOutline(desktop, outline, startCapture.get_future());
        DWM_TIMING_INFO composition{sizeof(DWM_TIMING_INFO)};
        const bool hasCompositionTiming = SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &composition)) &&
            composition.qpcRefreshPeriod > 0;
        const auto input = ViewportUiCounter();
        startCapture.set_value(input);
        ViewportUiSelectRow(workspace, list, selectedRow);
        dispatched.push_back(ViewportUiCounterMillis(ViewportUiCounter() - input));
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        qiewer::psdedit::ControlledCanvasMeasurement draw;
        if (qiewer::psdedit::ReadControlledCanvasMeasurement(workspace, draw) && draw.endDrawStart >= input) {
            beforeEndDraw.push_back(ViewportUiCounterMillis(draw.endDrawStart - input));
            afterEndDraw.push_back(ViewportUiCounterMillis(draw.endDrawComplete - input));
        }
#endif
        if (pumpUntil([&] { return capture.wait_for(0ms) == std::future_status::ready; }, 175ms)) {
            const auto sample = capture.get();
            accumulated = std::max(accumulated, sample.accumulated);
            if (sample.presented) {
                frame.RequireUnobscured();
                const auto latency = ViewportUiCounterMillis(sample.presented - input);
                selection.push_back(latency);
                observation.push_back(ViewportUiCounterMillis(sample.observed - input));
                std::cout << "PSD_UI selection_sample=" << i + 1 << " desktop_ms=" << latency
                          << " dispatch_ms=" << dispatched.back() << " accumulated=" << sample.accumulated;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
                if (draw.endDrawStart >= input)
                    std::cout << " end_draw_ms=" << ViewportUiCounterMillis(draw.endDrawComplete - input);
#endif
                if (sample.previousDesktopFrame)
                    std::cout << " earlier_nonmatching_ms=" << ViewportUiCounterMillis(sample.previousDesktopFrame - input);
                if (hasCompositionTiming) {
                    const auto period = static_cast<LONGLONG>(composition.qpcRefreshPeriod);
                    const auto reference = static_cast<LONGLONG>(composition.qpcVBlank);
                    const auto phase = ((input - reference) % period + period) % period;
                    std::cout << " refresh_ms=" << ViewportUiCounterMillis(period)
                              << " input_since_vblank_ms=" << ViewportUiCounterMillis(phase);
                }
                std::cout << '\n';
            }
        }
        if (qiewer::psdedit::IsDirty(workspace)) throw std::runtime_error("a no-motion selection dirtied the document");
    }
    std::cout << "PSD_UI selection_observation=DXGI_desktop_frame_qpc expected_outline_pixels=" << outline.size()
              << " max_accumulated_frames=" << accumulated << '\n';
    ViewportUiReport("selection_dispatch_return", dispatched, selectionAttempts);
    ViewportUiReport("selection_to_end_draw_start", beforeEndDraw, selectionAttempts);
    ViewportUiReport("selection_to_end_draw_complete", afterEndDraw, selectionAttempts);
    ViewportUiReport("selection_to_canvas_frame", selection, selectionAttempts);
    ViewportUiReport("selection_to_capture_observed", observation, selectionAttempts);

    const auto contentBounds = target.imageBounds;
    const auto insetX = std::max(4l, (contentBounds.right - contentBounds.left) / 4);
    const auto insetY = std::max(4l, (contentBounds.bottom - contentBounds.top) / 4);
    RECT contentRect = contentBounds;
    InflateRect(&contentRect, -insetX, -insetY);
    ViewportUiCapture content(parent, preview, ViewportUiScreenRect(preview, contentRect, fit.image));
    content.Open();
    ViewportUiSelectRow(workspace, list, selectedRow);
    SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, hit);
    if (GetCapture() != preview) throw std::runtime_error("measured drag did not capture its canvas");
    ViewportUiSettle(75ms);
    const auto originalOutline = frame.Snapshot();
    const LPARAM offsetHit = MAKELPARAM(target.hit.x + 16, target.hit.y);
    SendMessageW(preview, WM_MOUSEMOVE, MK_LBUTTON, offsetHit);
    ViewportUiSettle(75ms);
    const auto movedOutline = ViewportUiOutline(frame.Snapshot(), originalOutline);
    std::vector<double> transform;
    UINT transformAccumulated = 0;
    for (size_t i = 0; i < selectionAttempts; ++i) {
        SendMessageW(preview, WM_MOUSEMOVE, MK_LBUTTON, hit);
        ViewportUiSettle(75ms + 3ms * i);
        frame.RequireUnobscured();
        desktop.DiscardPreviousFrame();
        std::promise<LONGLONG> startCapture;
        auto capture = ViewportUiWatchOutline(desktop, movedOutline, startCapture.get_future());
        const auto input = ViewportUiCounter();
        startCapture.set_value(input);
        SendMessageW(preview, WM_MOUSEMOVE, MK_LBUTTON, offsetHit);
        if (pumpUntil([&] { return capture.wait_for(0ms) == std::future_status::ready; }, 175ms)) {
            const auto sample = capture.get();
            transformAccumulated = std::max(transformAccumulated, sample.accumulated);
            if (sample.presented) {
                frame.RequireUnobscured();
                transform.push_back(ViewportUiCounterMillis(sample.presented - input));
            }
        }
    }
    std::cout << "PSD_UI transform_observation=DXGI_desktop_frame_qpc expected_outline_pixels="
              << movedOutline.size() << " max_accumulated_frames=" << transformAccumulated << '\n';
    ViewportUiReport("drag_input_to_transform_frame", transform, selectionAttempts);
    SendMessageW(preview, WM_MOUSEMOVE, MK_LBUTTON, hit);
    ViewportUiSettle(75ms);
    constexpr size_t motionAttempts = 60;
    std::vector<double> motion;
    auto lastVisible = content.Snapshot();
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    qiewer::psdedit::ControlledCanvasMeasurement beforeDrag;
    qiewer::psdedit::ReadControlledCanvasMeasurement(workspace, beforeDrag);
#endif
    const auto start = ViewportUiClock::now();
    LPARAM last = hit;
    for (size_t i = 0; i < motionAttempts; ++i) {
        const int offset = static_cast<int>((i + 1) % 18);
        const int delta = offset > 9 ? 18 - offset : offset;
        last = MAKELPARAM(target.hit.x + 4 * delta, target.hit.y);
        const auto input = ViewportUiClock::now();
        const auto nextInput = start + std::chrono::duration_cast<ViewportUiClock::duration>(
            std::chrono::duration<double, std::ratio<1, 60>>(i + 1));
        SendMessageW(preview, WM_MOUSEMOVE, MK_LBUTTON, last);
        bool captured = false;
        pumpUntil([&] {
            if (!captured && content.Differs(lastVisible)) {
                motion.push_back(ViewportUiMillis(ViewportUiClock::now() - input));
                std::copy_n(content.pixels, content.count, lastVisible.begin());
                captured = true;
            }
            return ViewportUiClock::now() >= nextInput;
        }, 25ms);
    }
    const double seconds = std::chrono::duration<double>(ViewportUiClock::now() - start).count();
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    qiewer::psdedit::ControlledCanvasMeasurement afterDrag;
    if (qiewer::psdedit::ReadControlledCanvasMeasurement(workspace, afterDrag)) {
        std::cout << "PSD_UI gpu_drag_paints=" << afterDrag.gpuDragPaints - beforeDrag.gpuDragPaints
                  << " gpu_drag_paints_per_s="
                  << static_cast<double>(afterDrag.gpuDragPaints - beforeDrag.gpuDragPaints) / seconds
                  << " d2d_device_context=" << afterDrag.deviceContext
                  << " original_viewport_prepared=" << afterDrag.originalViewportPrepared << '\n';
    }
#endif
    SendMessageW(preview, WM_LBUTTONUP, 0, last);
    if (!qiewer::psdedit::IsDirty(workspace))
        throw std::runtime_error("measured drag failed to commit a displacement");
    sendCommand(workspace, kUndoControlId, BN_CLICKED, undo);
    if (qiewer::psdedit::IsDirty(workspace))
        throw std::runtime_error("measured drag could not undo to the source baseline");
    ViewportUiReport("drag_input_to_content", motion, motionAttempts);
    std::cout << "PSD_UI input_per_s=" << static_cast<double>(motionAttempts) / seconds
              << " distinct_observed_frames=" << motion.size() << " duration_s=" << seconds;
    if (!motion.empty()) std::cout << " drag_content_fps=" << static_cast<double>(motion.size()) / seconds;
    std::cout << '\n';
    if (selection.empty()) std::cout << "PSD_UI selection_missing=no frame pixel change in the observation windows\n";
    if (motion.empty()) std::cout << "PSD_UI drag_missing=no artwork pixel change while the canvas had mouse capture\n";
    return selection.size() == selectionAttempts && transform.size() == selectionAttempts && !motion.empty();
}

bool ViewportUiScale(HWND parent, HWND workspace, HWND list, HWND preview,
    const psdtext::Document& document, const ViewportUiGeometry& fit) {
    const HWND track = GetDlgItem(workspace, kImageScaleTrackControlId);
    const HWND undo = GetDlgItem(workspace, kUndoControlId);
    sendCommand(workspace, kToolTransformControlId, BN_CLICKED, GetDlgItem(workspace, kToolTransformControlId));
    if (!track || !undo) throw std::runtime_error("scale controls unavailable");
    std::optional<psdtext::LayerRecordInfo> target;
    for (size_t i = document.layerRecordCount(); i > 0; --i) {
        auto layer = document.layerRecordInfo(i - 1);
        if (!layer.visible || !layer.image_index || layer.kind != psdtext::LayerKind::Raster ||
            layer.clipping || layer.has_pixel_mask || layer.has_vector_mask || layer.has_layer_effects ||
            !layer.bounds.valid() || !document.operationCapability(i - 1,
                psdtext::LayerOperation::TransformContent).canCommitEdit) continue;
        RECT bounds = ViewportUiLayerRect(fit, layer.bounds), visible{};
        if (!IntersectRect(&visible, &bounds, &fit.image) || visible.right - visible.left < 24 ||
            visible.bottom - visible.top < 16 || ViewportUiRow(list, layer, L"[图像]") < 0) continue;
        target = std::move(layer);
        break;
    }
    if (!target) throw std::runtime_error("no visible unmasked raster layer for scale");
    ViewportUiSelectRow(workspace, list, ViewportUiRow(list, *target, L"[图像]"));
    ViewportUiSettle(120ms);
    ViewportUiCapture frame(parent, preview, ViewportUiScreenRect(preview, fit.image, fit.canvas));
    frame.Open();
    ViewportUiDesktopFrames desktop;
    desktop.Open(frame.rect);
    std::vector<double> latency;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    std::optional<uint64_t> scaleUploads;
    qiewer::psdedit::ControlledCanvasMeasurement beforeScale{};
    if (!qiewer::psdedit::ReadControlledCanvasMeasurement(workspace, beforeScale))
        throw std::runtime_error("scale GPU counters unavailable");
#endif
    for (int i = 0; i < 8; ++i) {
        const auto previous = frame.Snapshot();
        desktop.DiscardPreviousFrame();
        std::promise<LONGLONG> start;
        auto startTime = start.get_future();
        auto observation = std::async(std::launch::async, [&] {
            return desktop.WaitForFrame(startTime.get(), 250ms,
                [&](LONGLONG, const uint32_t* pixels, size_t width, size_t pitch) {
                    size_t changed = 0;
                    for (size_t j = 0; j < previous.size(); ++j) {
                        const auto a = previous[j], b = pixels[j / width * pitch + j % width];
                        if (std::abs(int(a & 255u) - int(b & 255u)) > 8 ||
                            std::abs(int((a >> 8) & 255u) - int((b >> 8) & 255u)) > 8 ||
                            std::abs(int((a >> 16) & 255u) - int((b >> 16) & 255u)) > 8) {
                            if (++changed >= 32) return true;
                        }
                    }
                    return false;
                });
        });
        const auto input = ViewportUiCounter();
        start.set_value(input);
        SendMessageW(track, TBM_SETPOS, TRUE, i % 2 ? 90 : 80);
        SendMessageW(workspace, WM_HSCROLL, TB_THUMBTRACK, reinterpret_cast<LPARAM>(track));
        if (pumpUntil([&] { return observation.wait_for(0ms) == std::future_status::ready; }, 350ms)) {
            const auto sample = observation.get();
            if (sample.presented) latency.push_back(ViewportUiCounterMillis(sample.presented - input));
        }
        ViewportUiSettle(45ms);
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        qiewer::psdedit::ControlledCanvasMeasurement afterScale{};
        if (!qiewer::psdedit::ReadControlledCanvasMeasurement(workspace, afterScale) ||
            afterScale.gpuScalePaints <= beforeScale.gpuScalePaints)
            throw std::runtime_error("scale did not present through the GPU viewport");
        if (scaleUploads && afterScale.viewportUploads != *scaleUploads)
            throw std::runtime_error("scale reuploaded unchanged viewport pixels");
        scaleUploads = afterScale.viewportUploads;
        beforeScale = afterScale;
#endif
    }
    ViewportUiReport("scale_input_to_canvas", latency, 8);
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    std::cout << "PSD_UI scale_gpu_paints=" << beforeScale.gpuScalePaints
              << " scale_subsequent_uploads=0\n";
#endif
    SendMessageW(preview, WM_KEYDOWN, VK_ESCAPE, 0);
    ViewportUiSettle(100ms);
    if (qiewer::psdedit::IsDirty(workspace)) throw std::runtime_error("scale cancellation changed the document");
    SendMessageW(track, TBM_SETPOS, TRUE, 90);
    SendMessageW(workspace, WM_HSCROLL, TB_THUMBTRACK, reinterpret_cast<LPARAM>(track));
    SendMessageW(workspace, WM_HSCROLL, TB_ENDTRACK, reinterpret_cast<LPARAM>(track));
    if (!qiewer::psdedit::IsDirty(workspace)) throw std::runtime_error("scale did not commit");
    sendCommand(workspace, kUndoControlId, BN_CLICKED, undo);
    if (qiewer::psdedit::IsDirty(workspace)) throw std::runtime_error("scale undo did not restore the document");
    std::cout << "PSD_UI scale_record=" << target->stack_index << " cancel_commit_undo=pass\n";
    return latency.size() == 8;
}

bool ViewportUiText(HWND parent, HWND workspace, HWND list, HWND preview,
    const psdtext::Document& document, const ViewportUiGeometry& fit, bool verifyOutput) {
#if !defined(QIEWER_ENABLE_TEST_HOOKS)
    (void)parent;
    (void)workspace;
    (void)list;
    (void)preview;
    (void)document;
    (void)fit;
    (void)verifyOutput;
    throw std::runtime_error("text measurement needs the controlled GPU paint-generation observation");
#else
    const HWND edit = GetDlgItem(workspace, kTextEditControlId);
    const HWND tool = GetDlgItem(workspace, kToolTextControlId);
    const HWND cancel = GetDlgItem(workspace, kTextCancelControlId);
    if (!edit || !tool || !cancel) throw std::runtime_error("native text controls are missing");
    const auto readCanvas = [&] {
        qiewer::psdedit::ControlledCanvasMeasurement measurement;
        if (!qiewer::psdedit::ReadControlledCanvasMeasurement(workspace, measurement))
            throw std::runtime_error("controlled canvas measurement is unavailable");
        return measurement;
    };
    const auto channelDelta = [](uint32_t a, uint32_t b) {
        int distance = 0;
        for (unsigned shift : {0u, 8u, 16u}) {
            const int lhs = static_cast<int>((a >> shift) & 0xffu);
            const int rhs = static_cast<int>((b >> shift) & 0xffu);
            distance = std::max(distance, std::abs(lhs - rhs));
        }
        return distance;
    };
    sendCommand(workspace, kToolTextControlId, BN_CLICKED, tool);
    for (size_t i = 0; i < document.layerRecordCount(); ++i) {
        const auto layer = document.layerRecordInfo(i);
        if (!layer.visible || !layer.text_index || !layer.bounds.valid() ||
            !document.operationCapability(i, psdtext::LayerOperation::EditText).canCommitEdit)
            continue;
        const auto& names = document.textLayer(*layer.text_index).font_postscript_names;
        if (std::ranges::find(names, "NotoSansSC-Medium") == names.end()) continue;
        const int row = ViewportUiRow(list, layer, L"[文字]");
        if (row < 0) continue;
        ViewportUiSelectRow(workspace, list, row);
        if (!pumpUntil([&] { return IsWindowEnabled(edit) && !windowText(edit).empty(); }, 5s)) continue;
        const auto baseline = windowText(edit);
        auto textRect = ViewportUiLayerRect(fit, layer.bounds);
        InflateRect(&textRect, 20, 16);
        ViewportUiCapture glyphs(parent, preview, ViewportUiScreenRect(preview, textRect, fit.image));
        glyphs.Open();
        ViewportUiDesktopFrames desktop;
        desktop.Open(glyphs.rect);
        const auto restore = [&] {
            sendCommand(workspace, kTextCancelControlId, BN_CLICKED, cancel);
            if (!pumpUntil([&] {
                return windowText(edit) == baseline && !qiewer::psdedit::IsDirty(workspace);
            }, 1s))
                throw std::runtime_error("native text cancellation did not restore the original text");
            ViewportUiSettle(150ms);
        };
        const auto insert = [&](const std::wstring& prefix) {
            // Insert at the caret. Replacing a selected range can emit separate
            // deletion and insertion notifications on the native multiline edit.
            SendMessageW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(prefix.c_str()));
            if (windowText(edit) != prefix + baseline || !qiewer::psdedit::IsDirty(workspace))
                throw std::runtime_error("native text control did not insert the expected draft");
        };
        const auto hasPresentedDraft = [&](uint64_t previous) {
            const auto canvas = readCanvas();
            return canvas.previewGeneration > previous &&
                canvas.gpuViewportGeneration == canvas.previewGeneration;
        };
        const std::array<std::wstring, 2> prefixes{L"W ", L"M "};
        std::array<std::vector<uint32_t>, 2> templates;
        std::array<std::vector<size_t>, 2> glyphPositions;
        struct GlyphObservation {
            LONGLONG presented;
            std::vector<uint32_t> pixels;
        };
        std::vector<GlyphObservation> firstEdit;
        LONGLONG firstInput = 0;
        ViewportUiSettle(150ms);
        const auto original = glyphs.Snapshot();
        for (size_t variant = 0; variant < prefixes.size(); ++variant) {
            const auto before = readCanvas().previewGeneration;
            SendMessageW(edit, EM_SETSEL, 0, 0);
            if (variant == 0) {
                desktop.DiscardPreviousFrame();
                std::promise<LONGLONG> startCapture;
                auto capture = std::async(std::launch::async, [&, start = startCapture.get_future()]() mutable {
                    return desktop.WaitForFrame(start.get(), 250ms,
                        [&](LONGLONG presented, const uint32_t* pixels, size_t width, size_t pitch) {
                            GlyphObservation sample{presented, std::vector<uint32_t>(glyphs.count)};
                            for (size_t row = 0; row < sample.pixels.size() / width; ++row)
                                std::copy_n(pixels + row * pitch, width, sample.pixels.data() + row * width);
                            firstEdit.push_back(std::move(sample));
                            return false;
                        });
                });
                firstInput = ViewportUiCounter();
                startCapture.set_value(firstInput);
                insert(prefixes[variant]);
                if (!pumpUntil([&] { return capture.wait_for(0ms) == std::future_status::ready; }, 1s))
                    throw std::runtime_error("first text desktop capture did not complete");
                capture.get();
            } else {
                insert(prefixes[variant]);
            }
            if (!pumpUntil([&] { return hasPresentedDraft(before); }, 1s))
                throw std::runtime_error("GPU viewport did not present the calibration draft generation");
            ViewportUiSettle(80ms);
            templates[variant] = glyphs.Snapshot();
            restore();
        }
        for (size_t variant = 0; variant < prefixes.size(); ++variant) {
            for (size_t pixel = 0; pixel < original.size(); ++pixel) {
                const auto value = templates[variant][pixel];
                if (channelDelta(value, templates[1 - variant][pixel]) >= 12 &&
                    channelDelta(value, original[pixel]) >= 12)
                    glyphPositions[variant].push_back(pixel);
            }
            if (glyphPositions[variant].size() < 8)
                throw std::runtime_error("calibration could not distinguish the inserted glyphs from each other and the original");
        }
        const size_t glyphWidth = glyphs.rect.right - glyphs.rect.left;
        const auto matchesGlyphs = [&](size_t variant, const uint32_t* pixels, size_t pitch) {
            size_t matching = 0;
            const auto& positions = glyphPositions[variant];
            for (const auto pixel : positions) {
                if (channelDelta(pixels[pixel / glyphWidth * pitch + pixel % glyphWidth],
                        templates[variant][pixel]) <= 5) ++matching;
            }
            return matching * 10 >= positions.size() * 9;
        };
        const auto cold = std::ranges::find_if(firstEdit, [&](const GlyphObservation& sample) {
            return matchesGlyphs(0, sample.pixels.data(), glyphWidth);
        });
        std::vector<double> coldChanges;
        if (cold != firstEdit.end()) coldChanges.push_back(ViewportUiCounterMillis(cold->presented - firstInput));
        ViewportUiReport("first_text_input_to_canvas_glyphs", coldChanges, 1);
        std::vector<double> changes;
        constexpr size_t attempts = 8;
        for (size_t attempt = 0; attempt < attempts; ++attempt) {
            const size_t variant = attempt % prefixes.size();
            glyphs.Read();
            if (matchesGlyphs(variant, glyphs.pixels, glyphWidth))
                throw std::runtime_error("restored desktop canvas still shows the upcoming glyphs");
            const auto before = readCanvas().previewGeneration;
            SendMessageW(edit, EM_SETSEL, 0, 0);
            desktop.DiscardPreviousFrame();
            std::promise<LONGLONG> startCapture;
            auto capture = std::async(std::launch::async, [&, start = startCapture.get_future()]() mutable {
                return desktop.WaitForFrame(start.get(), 1s,
                    [&](LONGLONG, const uint32_t* pixels, size_t, size_t pitch) {
                        return matchesGlyphs(variant, pixels, pitch);
                    });
            });
            const auto input = ViewportUiCounter();
            startCapture.set_value(input);
            insert(prefixes[variant]);
            const bool presented = pumpUntil([&] {
                return capture.wait_for(0ms) == std::future_status::ready && hasPresentedDraft(before);
            }, 1100ms);
            if (presented) {
                const auto sample = capture.get();
                if (sample.presented) {
                    glyphs.RequireUnobscured();
                    changes.push_back(ViewportUiCounterMillis(sample.presented - input));
                }
            }
            restore();
            if (!presented) {
                std::cout << "PSD_UI text_missing=current GPU generation and matching glyph pixels not both observed within 1000 ms\n";
                break;
            }
        }
        ViewportUiReport("text_input_to_canvas_glyphs", changes, attempts);
        std::cout << "PSD_UI repeated_text_calibration=warmed_gpu glyph_pattern_W_pixels=" << glyphPositions[0].size()
                  << " glyph_pattern_M_pixels=" << glyphPositions[1].size() << '\n';
        if (verifyOutput) {
            const auto before = readCanvas().previewGeneration;
            SendMessageW(edit, EM_SETSEL, 0, 0);
            insert(prefixes[0]);
            if (!pumpUntil([&] { return hasPresentedDraft(before); }, 1s))
                throw std::runtime_error("GPU viewport did not present the real text output draft");
            LRESULT result = -2;
            if (!pumpUntil([&] {
                    result = qiewer::psdedit::RunControlledTextOutput(workspace);
                    return result != -2;
                }, 8s) || result < 0) throw std::runtime_error("real text output fidelity check failed");
            std::cout << "PSD_TEXT_OUTPUT real_document=" << document.width() << 'x' << document.height()
                      << " gpu_current=1 source_unchanged=1 fallback=" << (result ? "verified_native" : "provisional")
                      << " save_copy_and_png=" << (result ? "pixel_equal_after_reopen" : "both_blocked") << '\n';
        }
        return changes.size() == attempts && !coldChanges.empty();
    }
    throw std::runtime_error("no visible NotoSansSC-Medium layer reached the enabled native text editor");
#endif
}

} // namespace

int MeasureRealViewportUi(const std::filesystem::path& path, bool verifyTextOutput = false) {
    try {
        const auto previousDpiContext =
            SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (!previousDpiContext) throw std::runtime_error("cannot match the production canvas DPI mode");
        struct RestoreDpiContext {
            DPI_AWARENESS_CONTEXT previous;
            ~RestoreDpiContext() { SetThreadDpiAwarenessContext(previous); }
        } restoreDpi{previousDpiContext};
        const auto source = std::filesystem::canonical(path);
        if (!InViewportUiBuild(source)) throw std::runtime_error("stage a disposable PSD copy inside this project's build directory");
        if (verifyTextOutput) {
            const auto root = source.parent_path();
            const auto stem = L"qiewer-text-output-" + std::to_wstring(GetCurrentProcessId()) +
                L"-" + std::to_wstring(GetTickCount64());
            const auto png = root / (stem + L".png");
            const auto copy = root / (stem + source.extension().wstring());
            if (!SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", root.c_str()) ||
                !SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_RENDER_EXPORT_PATH", png.c_str()) ||
                !SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_PATH", copy.c_str()) ||
                !SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_CANCEL", nullptr))
                throw std::runtime_error("could not configure controlled real text output paths");
        }
        const auto document = psdtext::Document::load(source);
        RECT work{};
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0))
            throw std::runtime_error("cannot locate desktop work area");
        auto instance = GetModuleHandleW(nullptr);
        ControlledPsdGuiEnvironment controlled;
        PsdQuickEditUiSession session;
        WNDCLASSW hostClass{};
        hostClass.lpfnWndProc = DefWindowProcW;
        hostClass.hInstance = instance;
        hostClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
        hostClass.lpszClassName = L"QiewerPsdViewportMeasurement";
        if (!RegisterClassW(&hostClass))
            throw std::runtime_error("could not register the PSD measurement host window");
        const int width = std::min(1180, static_cast<int>(work.right - work.left));
        const int height = std::min(920, static_cast<int>(work.bottom - work.top));
        session.parent = CreateWindowExW(WS_EX_TOPMOST, hostClass.lpszClassName, L"Qiewer PSD viewport measurement",
            WS_POPUP | WS_CLIPCHILDREN,
            work.left, work.top, width, height, nullptr, nullptr, instance, nullptr);
        if (!session.parent || !SetWindowPos(session.parent, HWND_TOPMOST, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW))
            throw std::runtime_error("could not show the owned PSD measurement host");
        qiewer::psdedit::OpenOptions options;
        options.parent = session.parent;
        options.instance = instance;
        options.path = source.wstring();
        options.generation = 1;
        options.animateEntry = false;
        options.deferShowUntilReady = true;
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("could not open the PSD workspace");
        HWND list = nullptr, preview = nullptr;
        if (!pumpUntil([&] {
                list = GetDlgItem(session.workspace, kLayerListControlId);
                preview = GetDlgItem(session.workspace, kImagePreviewControlId);
                return list && preview && SendMessageW(list, LB_GETCOUNT, 0, 0) > 0 &&
                    IsWindowEnabled(GetDlgItem(session.workspace, 1491));
            }, 8s))
            throw std::runtime_error("the PSD workspace did not reach PreviewReady");
        if (!SetWindowPos(session.workspace, nullptr, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW) ||
            !SetWindowPos(session.parent, HWND_TOPMOST, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW) ||
            !IsWindowVisible(preview))
            throw std::runtime_error("could not reveal the native PSD canvas");
        selectCompleteLayerView(session.workspace);
        SetWindowPos(session.parent, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetForegroundWindow(session.parent);
        const auto fit = ViewportUiFit(session.workspace, preview, document);
        const ViewportUiCapture visibility(session.parent, preview, ViewportUiScreenRect(preview, fit.image, fit.canvas));
        POINT blocked{};
        if (!pumpUntil([&] { return visibility.IsUnobscured(blocked); }, 1500ms))
            visibility.RequireUnobscured();
        std::cout << "PSD_UI source=" << document.width() << 'x' << document.height()
                  << " fit=" << fit.image.right - fit.image.left << 'x' << fit.image.bottom - fit.image.top
                  << " dpi=" << GetDpiForWindow(preview)
                  << " input=Win32_message_injection observation=owned_desktop_canvas_pixels\n";
        bool drag = false, scale = false, text = false;
        try {
            drag = ViewportUiDrag(session.parent, session.workspace, list, preview, document, fit);
        } catch (const std::exception& error) {
            if (GetCapture() == preview) SendMessageW(preview, WM_KEYDOWN, VK_ESCAPE, 0);
            std::cout << "PSD_UI drag_or_selection_missing=" << error.what() << '\n';
        }
        try {
            scale = ViewportUiScale(session.parent, session.workspace, list, preview, document, fit);
        } catch (const std::exception& error) {
            SendMessageW(preview, WM_KEYDOWN, VK_ESCAPE, 0);
            std::cout << "PSD_UI scale_missing=" << error.what() << '\n';
        }
        try {
            text = ViewportUiText(session.parent, session.workspace, list, preview, document, fit, verifyTextOutput);
        } catch (const std::exception& error) {
            std::cout << "PSD_UI text_missing=" << error.what() << '\n';
        }
        return drag && scale && text ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "PSD_UI failed=" << error.what() << '\n';
        return 1;
    }
}
