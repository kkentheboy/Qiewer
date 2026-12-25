#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cassert>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "advanced_preview_host.h"
#include "file_identity.h"
#include "path_utils.h"
#include <qiewer_preview/asset_loaders.h>
#include <qiewer_preview/preview_session.h>
#include "qiewer_preview_route.h"

using namespace fasticc;
using namespace qiewer::preview;

static void TestBrowse2DCpuPayloadBasics() {
    Browse2DCpuPayload emptyPayload;
    assert(emptyPayload.empty());
    assert(emptyPayload.ByteSize() == 0u);
    assert(emptyPayload.Width() == 0);
    assert(emptyPayload.Height() == 0);

    auto hdr = std::make_shared<HdrImageData>();
    hdr->width = 128;
    hdr->height = 64;
    hdr->rgba16.resize(128 * 64 * 4, 0x3c00u);
    Browse2DCpuPayload hdrPayload;
    hdrPayload.kind = Browse2DCpuPayload::Kind::Hdr;
    hdrPayload.formatLabel = L"EXR";
    hdrPayload.hdr = hdr;

    assert(!hdrPayload.empty());
    assert(hdrPayload.Width() == 128);
    assert(hdrPayload.Height() == 64);
    assert(hdrPayload.ByteSize() >= 128 * 64 * 4 * sizeof(uint16_t));

    auto tex = std::make_shared<TextureImageData>();
    tex->width = 256;
    tex->height = 256;
    tex->storage = TextureStorage::Rgba8;
    tex->rgba8.resize(256 * 256 * 4, 255u);
    Browse2DCpuPayload texPayload;
    texPayload.kind = Browse2DCpuPayload::Kind::Texture;
    texPayload.formatLabel = L"TGA";
    texPayload.texture = tex;

    assert(!texPayload.empty());
    assert(texPayload.Width() == 256);
    assert(texPayload.Height() == 256);
    assert(texPayload.ByteSize() >= 256 * 256 * 4);
    std::cout << "PASS: TestBrowse2DCpuPayloadBasics\n";
}

static void TestLoaderMetricsAndDecodeBrowse2D() {
    ResetLoaderMetrics();
    const auto initial = GetLoaderMetrics();
    assert(initial.hdrDecodeCount == 0u);
    assert(initial.textureDecodeCount == 0u);
    assert(initial.totalBrowse2DDecodeCount == 0u);

    PreviewSession session;
    Browse2DCpuPayload payload;
    std::wstring error;
    std::filesystem::path samplePath;
    const auto workingDirectory = std::filesystem::current_path();
    for (const auto& root : {workingDirectory, workingDirectory / L"..", workingDirectory / L"../.."}) {
        const auto candidate = root / L"tools/test_assets/pbr_fixture/Fixture_Environment.hdr";
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec) && !ec) {
            samplePath = candidate;
            break;
        }
    }
    assert(!samplePath.empty());
    const std::wstring sample = samplePath.wstring();

    // Use the repository's real HDR fixture so this exercises the production
    // loader and its decode counter without manufacturing a synthetic image.
    assert(session.DecodeBrowse2D(sample, payload, error));
    assert(!payload.empty());
    assert(payload.kind == Browse2DCpuPayload::Kind::Hdr);
    assert(GetLoaderMetrics().hdrDecodeCount == 1u);
    assert(GetLoaderMetrics().totalBrowse2DDecodeCount == 1u);

    // A direct second session decode is still a source decode; retained-host
    // hit tests below cover the path that avoids invoking this loader.
    payload = {};
    assert(session.DecodeBrowse2D(sample, payload, error));
    assert(!payload.empty());
    assert(GetLoaderMetrics().hdrDecodeCount == 2u);
    assert(GetLoaderMetrics().totalBrowse2DDecodeCount == 2u);

    // Decoding unsupported extension fails cleanly
    assert(!session.DecodeBrowse2D(L"C:\\test.png", payload, error));
    assert(payload.empty());
    assert(GetLoaderMetrics().totalBrowse2DDecodeCount == 2u);

    std::cout << "PASS: TestLoaderMetricsAndDecodeBrowse2D\n";
}

static FileIdentityRecord TestIdentity(const std::wstring& path, std::uint64_t fileIndex) {
    FileIdentityRecord identity;
    identity.logicalPathKey = LogicalPathKey::PresentationToken(path);
    identity.fileSize = 128u;
    identity.volumeSerialNumber = 7u;
    identity.fileIndex = fileIndex;
    identity.hasStableFileId = true;
    identity.valid = true;
    return identity;
}

static Browse2DCpuPayload TestPayload(std::size_t bytes) {
    auto image = std::make_shared<TextureImageData>();
    image->width = 1;
    image->height = 1;
    image->storage = TextureStorage::Rgba8;
    image->rgba8.resize(bytes, 0x7fu);
    Browse2DCpuPayload payload;
    payload.kind = Browse2DCpuPayload::Kind::Texture;
    payload.formatLabel = L"test-retained";
    payload.texture = std::move(image);
    return payload;
}

static void TestRetainedCacheBudgetAndEviction() {
    AdvancedPreviewHost host;
    host.SetKeyResolver([](const std::wstring& path) {
        return LogicalPathKey::PresentationToken(path);
    });
    host.ClearRetained2D();
    assert(host.Retained2DRecordCount() == 0u);
    assert(host.Retained2DCpuBytes() == 0u);

    host.SetMaxRetained2DRecords(2);
    host.SetMaxRetained2DCpuBytes(128 * 1024 * 1024);

    const std::wstring a = L"A.hdr";
    const std::wstring b = L"B.tga";
    const std::wstring c = L"C.dds";
    const std::wstring d = L"D.hdr";
    const auto identityA = TestIdentity(a, 1u);
    const auto identityB = TestIdentity(b, 2u);
    const auto identityC = TestIdentity(c, 3u);
    const auto identityD = TestIdentity(d, 4u);
    const auto payloadA = TestPayload(16u);
    const auto payloadB = TestPayload(32u);
    const auto payloadC = TestPayload(48u);
    const auto payloadD = TestPayload(64u);

    // Unknown identity is never enough to publish a retained record.
    host.OnCurrentFileChanged(a, 1u);
    host.StoreRetained2DForTest(a, FileIdentityRecord{}, payloadA);
    assert(host.Retained2DRecordCount() == 0u);

    // The current record is protected while at most two inactive records are
    // retained.  A is current; B and C are the inactive LRU set.
    host.StoreRetained2DForTest(a, identityA, payloadA);
    host.StoreRetained2DForTest(b, identityB, payloadB);
    host.StoreRetained2DForTest(c, identityC, payloadC);
    assert(host.Retained2DRecordCount() == 3u);

    // Touch B, navigate away, and add D.  A is now the oldest inactive
    // record and must be evicted; the new current D remains protected.
    host.StoreRetained2DForTest(b, identityB, payloadB);
    host.OnCurrentFileChanged(d, 2u);
    host.StoreRetained2DForTest(d, identityD, payloadD);
    assert(host.Retained2DRecordCount() == 3u);
    // Invalidation is a public observation point: a no-op for A proves the
    // oldest inactive record was the one evicted, leaving B/C/D present.
    host.InvalidateRetained2D(a);
    assert(host.Retained2DRecordCount() == 3u);

    // A byte budget evicts inactive records first, then removes a current
    // record that is itself over a newly reduced quota.
    host.SetMaxRetained2DCpuBytes(payloadD.ByteSize());
    assert(host.Retained2DRecordCount() == 1u);
    assert(host.Retained2DCpuBytes() == payloadD.ByteSize());
    host.SetMaxRetained2DCpuBytes(1u);
    assert(host.Retained2DRecordCount() == 0u);
    assert(host.Retained2DCpuBytes() == 0u);

    // An oversize current decode is displayed by its caller but is never
    // inserted as a second retained CPU record. Its actual working-set size
    // forces inactive records out immediately; the current record stays
    // protected until navigation makes it inactive.
    host.SetMaxRetained2DCpuBytes(4096u);
    host.OnCurrentFileChanged(a, 3u);
    host.StoreRetained2DForTest(a, identityA, payloadA);
    host.StoreRetained2DForTest(b, identityB, payloadB);
    host.StoreRetained2DForTest(c, identityC, payloadC);
    assert(host.Retained2DRecordCount() == 3u);
    host.StoreRetained2DForTest(a, identityA, TestPayload(8192u));
    assert(host.Retained2DRecordCount() == 1u);
    assert(host.Retained2DCpuBytes() == payloadA.ByteSize());
    host.OnCurrentFileChanged(d, 4u);
    host.SetMaxRetained2DCpuBytes(1u);
    assert(host.Retained2DRecordCount() == 0u);
    assert(host.Retained2DCpuBytes() == 0u);

    // Completion identity is part of the final no-I/O qualification.  A
    // changed file identity rejects the old completion even at the same path
    // and generation.
    host.SetMaxRetained2DCpuBytes(128 * 1024 * 1024);
    host.OnCurrentFileChanged(a, 5u);
    AdvancedPreviewHost::Completion completion;
    completion.kind = AdvancedPreviewHost::CompletionKind::Browse2D;
    completion.path = a;
    completion.generation = 5u;
    completion.serial = 5u;
    completion.success = true;
    completion.identity = identityA;
    assert(host.CompletionStillCurrent(completion, 5u, a, identityA));
    assert(host.CompletionStillCurrent(completion, 5u, a, {}));
    assert(!host.CompletionStillCurrent(completion, 5u, a, TestIdentity(a, 99u)));
    // A cold frame whose worker identity was unknown may reach the surface,
    // but the empty identity must remain currentness-safe and cannot become a
    // source stamp through the UI receiver.
    AdvancedPreviewHost::Completion coldCompletion;
    coldCompletion.kind = completion.kind;
    coldCompletion.path = completion.path;
    coldCompletion.generation = completion.generation;
    coldCompletion.serial = completion.serial;
    coldCompletion.success = true;
    coldCompletion.identity = {};
    assert(host.CompletionStillCurrent(coldCompletion, 5u, a, identityA));
    AdvancedPreviewHost::Completion failedCompletion;
    failedCompletion.kind = completion.kind;
    failedCompletion.path = completion.path;
    failedCompletion.generation = completion.generation;
    failedCompletion.serial = completion.serial;
    failedCompletion.success = false;
    failedCompletion.identity = {};
    assert(host.CompletionStillCurrent(failedCompletion, 5u, a, {}));

    // Cancellation/navigation only removes pending work.  A completed valid
    // retained record remains available until normal budget invalidation.
    host.StoreRetained2DForTest(a, identityA, payloadA);
    const auto retainedBytes = host.Retained2DCpuBytes();
    host.RequestStop();
    assert(host.Retained2DRecordCount() == 1u);
    assert(host.Retained2DCpuBytes() == retainedBytes);

    // Verify initial clean state
    assert(host.Retained2DRecordCount() == 1u);
    assert(host.Retained2DCpuBytes() == retainedBytes);

    // Test InvalidateRetained2D
    host.InvalidateRetained2D(a);
    assert(host.Retained2DRecordCount() == 0u);

    // Test ClearRetained2D
    host.ClearRetained2D();
    assert(host.Retained2DRecordCount() == 0u);
    assert(host.Retained2DCpuBytes() == 0u);

    std::cout << "PASS: TestRetainedCacheBudgetAndEviction\n";
}

static bool HasInteractiveWindowStation() {
    HWINSTA station = GetProcessWindowStation();
    if (!station) return false;
    USEROBJECTFLAGS flags{};
    DWORD needed = 0u;
    if (!GetUserObjectInformationW(station, UOI_FLAGS, &flags, sizeof(flags), &needed)) {
        return false;
    }
    return (flags.dwFlags & WSF_VISIBLE) != 0u;
}

static void TestSurfaceZOrderAboveBackdrop() {
    if (!HasInteractiveWindowStation()) {
        std::cout << "SKIP: TestSurfaceZOrderAboveBackdrop (non-interactive window station has no DWM/DXGI flip-model surface)\n";
        return;
    }
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    constexpr wchar_t kOwnerClass[] = L"QiewerDeferredPreview2DTestOwner";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = kOwnerClass;
    RegisterClassExW(&wc);

    HWND owner = CreateWindowExW(
        0u, kOwnerClass, L"", WS_OVERLAPPEDWINDOW,
        0, 0, 320, 240, nullptr, nullptr, instance, nullptr);
    assert(owner != nullptr);

    HWND button = CreateWindowExW(
        0u, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        8, 8, 64, 24, owner, nullptr, instance, nullptr);
    HWND backdrop = CreateWindowExW(
        0u, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, 320, 240, owner, nullptr, instance, nullptr);
    assert(button != nullptr && backdrop != nullptr);
    SetWindowPos(backdrop, HWND_BOTTOM, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOREDRAW);

    constexpr UINT kCompletionMsg = WM_APP + 42u;
    AdvancedPreviewHost host;
    host.Initialize(owner, instance, kCompletionMsg);
    host.SetBackdropWindow(backdrop);

    RECT viewport{0, 0, 320, 240};
    std::wstring error;
    assert(host.EnsureSurface(viewport, error));
    HWND surface = host.SurfaceWindow();
    assert(surface != nullptr);

    // Resize must place surface directly above backdrop and below toolbar controls.
    host.Resize(RECT{0, 0, 300, 220}, false);
    assert(GetWindow(backdrop, GW_HWNDNEXT) == nullptr);
    assert(GetWindow(backdrop, GW_HWNDPREV) == surface);
    assert(GetWindow(surface, GW_HWNDPREV) == button);

    // Commit a real HDR sample so SurfaceShouldBeVisible() becomes true and
    // Zoom/Render exercise RefreshSurfaceVisibility() on the hot path.
    std::filesystem::path samplePath;
    const auto workingDirectory = std::filesystem::current_path();
    for (const auto& root : {workingDirectory, workingDirectory / L"..", workingDirectory / L"../.."}) {
        const auto candidate = root / L"tools/test_assets/pbr_fixture/Fixture_Environment.hdr";
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec) && !ec) {
            samplePath = candidate;
            break;
        }
    }
    assert(!samplePath.empty());
    const std::wstring sample = samplePath.wstring();
    host.OnCurrentFileChanged(sample, 1u);
    assert(host.RequestBrowse2D(sample, 1u, {}, 300u, 220u));

    bool committed = false;
    const ULONGLONG deadline = GetTickCount64() + 15000u;
    while (!committed && GetTickCount64() < deadline) {
        MSG msg{};
        while (PeekMessageW(&msg, owner, kCompletionMsg, kCompletionMsg, PM_REMOVE)) {
            if (msg.wParam == 2u && msg.lParam == 0) {
                if (auto retained = host.TakeRetainedWorkCompletion()) {
                    if (host.ApplyCompletion(*retained, 1u, sample, {}, false)) committed = true;
                }
            } else if (msg.lParam != 0) {
                std::unique_ptr<AdvancedPreviewHost::Completion> completion(
                    reinterpret_cast<AdvancedPreviewHost::Completion*>(msg.lParam));
                if (host.ApplyCompletion(*completion, 1u, sample, {}, false)) committed = true;
            }
        }
        if (!committed) Sleep(10u);
    }
    assert(committed);
    assert((GetWindowLongPtrW(surface, GWL_STYLE) & WS_VISIBLE) != 0);
    assert(GetWindow(backdrop, GW_HWNDNEXT) == nullptr);
    assert(GetWindow(backdrop, GW_HWNDPREV) == surface);
    assert(GetWindow(surface, GW_HWNDPREV) == button);

    // Deferred initial present: apply the exact destination rect before the
    // first render so Browse2D never flashes full-bleed before WM_PAINT.
    const RECT expectedRect{18, 18, 282, 202};
    host.PresentBrowse2DInRect(expectedRect, true);
    RECT bounds{};
    assert(host.Browse2DImageBounds(bounds));
    assert(EqualRect(&bounds, &expectedRect));

    // Resize must apply the new presentation rect before rendering.
    const RECT resizedRect{20, 20, 290, 210};
    host.Resize(RECT{0, 0, 310, 230}, true, &resizedRect);
    assert(host.Browse2DImageBounds(bounds));
    assert(EqualRect(&bounds, &resizedRect));

    // HDR360 promotion + exit back to Browse2D must restore the exact rect.
    assert(host.PromoteBrowse2DToHdr360());
    host.LeaveAdvanced(true);
    assert(host.Browse2DActive());
    assert(host.Browse2DImageBounds(bounds));
    assert(EqualRect(&bounds, &resizedRect));

    // Repeated Zoom/Render calls must never demote surface behind backdrop or
    // invalidate backdrop.
    ValidateRect(backdrop, nullptr);
    for (int i = 0; i < 6; ++i) {
        host.Zoom(i % 2 == 0 ? 120.0f : -120.0f);
        assert(GetWindow(backdrop, GW_HWNDNEXT) == nullptr);
        assert(GetWindow(backdrop, GW_HWNDPREV) == surface);
        assert(GetWindow(surface, GW_HWNDPREV) == button);
        assert(GetUpdateRect(backdrop, nullptr, FALSE) == FALSE);
    }

    // Even if backdrop is perturbed above surface, RefreshSurfaceVisibility
    // must restore button > surface > backdrop without demoting surface below backdrop.
    SetWindowPos(backdrop, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOREDRAW);
    host.RefreshSurfaceVisibility();
    assert(GetWindow(backdrop, GW_HWNDNEXT) == nullptr);
    assert(GetWindow(backdrop, GW_HWNDPREV) == surface);
    assert(GetWindow(surface, GW_HWNDPREV) == button);

    // Legacy fallback (no visible Flip-Model backdrop) keeps surface at HWND_BOTTOM.
    ShowWindow(backdrop, SW_HIDE);
    host.SetBackdropWindow(nullptr);
    SetWindowPos(surface, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOREDRAW);
    host.RefreshSurfaceVisibility();
    assert(GetWindow(surface, GW_HWNDNEXT) == nullptr);

    host.Shutdown();
    DestroyWindow(owner);
    UnregisterClassW(kOwnerClass, instance);
    std::cout << "PASS: TestSurfaceZOrderAboveBackdrop\n";
}

int main() {
    // SVG was admitted by folder image policy but rejected by the production
    // browse route. Restoring its Shell route must not create a sequence owner.
    assert(qiewer::integration::ShouldIncludeInBrowse(L"logo.SVG"));
    assert(qiewer::integration::DecideBrowseRoute(L"logo.SVG", false).route ==
        qiewer::integration::BrowseRoute::QiewerRaster);
    assert(!qiewer::integration::ShouldRunSequenceDetection(L"logo.SVG"));
    assert(qiewer::integration::ShouldRunSequenceDetection(L"layout.PSD"));
    assert(!qiewer::integration::ShouldRunSequenceDetection(L"illustration.AI"));
    TestBrowse2DCpuPayloadBasics();
    TestLoaderMetricsAndDecodeBrowse2D();
    TestRetainedCacheBudgetAndEviction();
    TestSurfaceZOrderAboveBackdrop();
    std::cout << "All DeferredPreview2D tests PASSED.\n";
    return 0;
}
