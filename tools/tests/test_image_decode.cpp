#include "decoded_image_surface_adapter.h"
#include "image_decode.h"
#include "image_surface.h"
#include "performance_metrics.h"
#include "resource_budget.h"
#include "wic_image_decode.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {

int failures = 0;
std::vector<std::wstring> phaseEvents;
bool phaseObserverFailed = false;

void ObserveStructuredPhase(const wchar_t* category, const std::wstring& message) noexcept {
    try {
        if (std::wstring(category) != L"STRUCTURED_EDIT_PHASE") phaseObserverFailed = true;
        // Diagnostic consumers may query the aggregate; emission must not hold
        // that aggregate's mutex or turn observation into a deadlock.
        (void)fasticc::PerformanceMetrics::Global().FormatSummary();
        phaseEvents.push_back(message);
    } catch (...) {
        phaseObserverFailed = true;
    }
}
#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "CHECK failed at line " << __LINE__ << ": " #condition "\n"; ++failures; } } while (false)

}  // namespace

int main() {
    using namespace fasticc;
    UINT width = 0u, height = 0u;
    ComputeScaledDimensions(4000u, 3000u, 1000u, width, height);
    CHECK(width == 1000u && height == 750u);
    ComputeScaledDimensions(640u, 480u, 1000u, width, height);
    CHECK(width == 640u && height == 480u);
    CHECK(OrientationToTransform(6u) == WICBitmapTransformRotate90);
    CHECK(OrientationToTransform(99u) == WICBitmapTransformRotate0);

    ImageDecodeRequest request;
    request.path = L"fixture.png";
    auto* fakeFactory = reinterpret_cast<IWICImagingFactory*>(1);
    auto ok = DecodeRasterImage(fakeFactory, request,
        [](IWICImagingFactory*, const ImageDecodeRequest& seen,
           std::shared_ptr<DecodedImage>& output) {
            CHECK(seen.path == L"fixture.png");
            output = std::make_shared<DecodedImage>();
            output->width = 2u;
            output->height = 1u;
            return S_OK;
        });
    CHECK(ok.status == ImageDecodeStatus::Ok);
    CHECK(ok.image && ok.image->width == 2u);

    request.shouldCancel = [] { return true; };
    bool called = false;
    auto cancelled = DecodeRasterImage(fakeFactory, request,
        [&called](IWICImagingFactory*, const ImageDecodeRequest&,
                  std::shared_ptr<DecodedImage>&) {
            called = true;
            return S_OK;
        });
    CHECK(cancelled.status == ImageDecodeStatus::Cancelled);
    CHECK(cancelled.hr == HRESULT_FROM_WIN32(ERROR_CANCELLED));
    CHECK(!called);

    request.shouldCancel = {};
    auto unsupported = DecodeRasterImage(fakeFactory, request,
        [](IWICImagingFactory*, const ImageDecodeRequest&,
           std::shared_ptr<DecodedImage>&) { return WINCODEC_ERR_UNKNOWNIMAGEFORMAT; });
    CHECK(unsupported.status == ImageDecodeStatus::Unsupported);
    CHECK(!unsupported.image);

    // PR04: current raster decode remains a full-frame/bounded-output backend.
    // Region=false is deliberate: maximumEdge scaling is not partial source I/O.
    const ImageSourceCapabilities rasterCapabilities = RasterDecodeCapabilities();
    CHECK(rasterCapabilities.metadata);
    CHECK(rasterCapabilities.preview);
    CHECK(rasterCapabilities.full);
    CHECK(!rasterCapabilities.region);
    CHECK(!rasterCapabilities.nativePyramid);

    const LargeRasterPlan legacyPlan = BuildLargeRasterPlan(rasterCapabilities);
    CHECK(legacyPlan.count == 3u);
    CHECK(legacyPlan.stages[0] == LargeRasterStage::Preview);
    CHECK(legacyPlan.stages[1] == LargeRasterStage::FullHighQuality);
    CHECK(legacyPlan.stages[2] == LargeRasterStage::ImmediateNeighbor);
    CHECK(!legacyPlan.Contains(LargeRasterStage::VisibleRegion));

    const ImageSourceCapabilities realRegionCapabilities{true, true, true, true, true};
    const LargeRasterPlan regionPlan = BuildLargeRasterPlan(realRegionCapabilities);
    CHECK(regionPlan.count == 4u);
    CHECK(regionPlan.stages[0] == LargeRasterStage::Preview);
    CHECK(regionPlan.stages[1] == LargeRasterStage::VisibleRegion);
    CHECK(regionPlan.stages[2] == LargeRasterStage::FullHighQuality);
    CHECK(regionPlan.stages[3] == LargeRasterStage::ImmediateNeighbor);

    unsigned priorityOrder[] = {
        static_cast<unsigned>(PriorityClass::VisibleViewport),
        static_cast<unsigned>(PriorityClass::ForegroundFull),
        static_cast<unsigned>(PriorityClass::ImmediateNeighbor),
        static_cast<unsigned>(PriorityClass::ShortRetention),
        static_cast<unsigned>(PriorityClass::Thumbnail),
        static_cast<unsigned>(PriorityClass::Background)};
    CHECK(priorityOrder[0] < priorityOrder[1]);
    CHECK(priorityOrder[1] < priorityOrder[2]);
    CHECK(priorityOrder[2] < priorityOrder[3]);
    CHECK(priorityOrder[3] < priorityOrder[4]);
    CHECK(priorityOrder[4] < priorityOrder[5]);

    RegionRequest regionRequest;
    regionRequest.sourceId.value = L"fixture-source";
    regionRequest.rect = {10u, 20u, 300u, 200u};
    regionRequest.resolutionLevel = 2u;
    regionRequest.halo = 8u;
    regionRequest.quality = RegionQuality::HighQuality;
    regionRequest.generation = GenerationTag(31u);
    CHECK(!regionRequest.sourceId.Empty());
    CHECK(regionRequest.rect.width == 300u && regionRequest.halo == 8u);
    CHECK(regionRequest.resolutionLevel == 2u);
    CHECK(regionRequest.generation.Value() == 31u);

    // ResourceBudgetCoordinator is observation + soft-pressure only. Owner
    // callbacks execute outside its lock, so callbacks may query/report or even
    // unregister themselves without introducing a second cache authority.
    ResourceBudgetCoordinator budgetCoordinator;
    std::size_t observedUsage = 120u;
    std::size_t reclaimCalls = 0u;
    auto callbackLifetime = std::make_shared<int>(7);
    std::weak_ptr<int> weakCallbackLifetime = callbackLifetime;
    ResourceBudgetOwnerId ownerId = 0u;
    ownerId = budgetCoordinator.RegisterOwner({
        "fixture-cache",
        100u,
        [&]() {
            const auto duringUsage = budgetCoordinator.Snapshot();
            CHECK(duringUsage.size() == 1u);
            return observedUsage;
        },
        [&, callbackLifetime](const ResourcePressure& pressure) {
            ++reclaimCalls;
            CHECK(pressure.usageBytes == 120u);
            CHECK(pressure.softQuotaBytes == 100u);
            CHECK(pressure.overageBytes == 20u);
            const auto duringReclaim = budgetCoordinator.Snapshot();
            CHECK(duringReclaim.size() == 1u);
            CHECK(budgetCoordinator.ReportUsage(ownerId, pressure.softQuotaBytes));
        }});
    callbackLifetime.reset();
    CHECK(!weakCallbackLifetime.expired());

    auto budgetSnapshot = budgetCoordinator.RefreshUsage();
    CHECK(budgetSnapshot.size() == 1u);
    CHECK(budgetSnapshot[0].usageBytes == 120u);
    CHECK(budgetSnapshot[0].softQuotaBytes == 100u);
    CHECK(budgetSnapshot[0].OverSoftQuota());
    CHECK(budgetCoordinator.RequestSoftReclaim() == 1u);
    CHECK(reclaimCalls == 1u);
    CHECK(budgetCoordinator.Snapshot()[0].usageBytes == 100u);
    CHECK(budgetCoordinator.UpdateSoftQuota(ownerId, 160u));
    observedUsage = 120u;
    CHECK(budgetCoordinator.RequestSoftReclaim() == 0u);
    CHECK(budgetCoordinator.UnregisterOwner(ownerId));
    CHECK(weakCallbackLifetime.expired());
    CHECK(budgetCoordinator.Snapshot().empty());

    ResourceBudgetOwnerId selfRemovingOwner = 0u;
    selfRemovingOwner = budgetCoordinator.RegisterOwner({
        "self-removing",
        32u,
        []() { return std::size_t{64u}; },
        [&](const ResourcePressure&) {
            CHECK(budgetCoordinator.UnregisterOwner(selfRemovingOwner));
        }});
    CHECK(budgetCoordinator.RequestSoftReclaim() == 1u);
    CHECK(budgetCoordinator.Snapshot().empty());

    // Multi-owner coordination across cache subsystems (CPU, GPU, Thumbnail, PDF, Compare, Retained 2D)
    {
        ResourceBudgetCoordinator multiCoordinator;
        std::size_t cpuUsage = 500u;
        std::size_t gpuUsage = 200u;
        std::size_t thumbUsage = 150u;
        std::size_t pdfUsage = 80u;
        std::size_t compareUsage = 300u;
        std::size_t preview2dUsage = 40u;

        std::size_t cpuReclaims = 0u;
        std::size_t gpuReclaims = 0u;
        std::size_t thumbReclaims = 0u;
        std::size_t pdfReclaims = 0u;
        std::size_t compareReclaims = 0u;
        std::size_t preview2dReclaims = 0u;

        auto idCpu = multiCoordinator.RegisterOwner({
            "viewer.cpu-frame-cache", 400u, [&]() { return cpuUsage; },
            [&](const ResourcePressure& p) { ++cpuReclaims; cpuUsage = p.softQuotaBytes; }});
        auto idGpu = multiCoordinator.RegisterOwner({
            "viewer.gpu-frame-cache", 250u, [&]() { return gpuUsage; },
            [&](const ResourcePressure& p) { ++gpuReclaims; gpuUsage = p.softQuotaBytes; }});
        auto idThumb = multiCoordinator.RegisterOwner({
            "viewer.thumbnail-cache", 100u, [&]() { return thumbUsage; },
            [&](const ResourcePressure& p) { ++thumbReclaims; thumbUsage = p.softQuotaBytes; }});
        auto idPdf = multiCoordinator.RegisterOwner({
            "viewer.pdf-cache", 100u, [&]() { return pdfUsage; },
            [&](const ResourcePressure& p) { ++pdfReclaims; pdfUsage = p.softQuotaBytes; }});
        auto idCompare = multiCoordinator.RegisterOwner({
            "viewer.compare-cache", 200u, [&]() { return compareUsage; },
            [&](const ResourcePressure& p) { ++compareReclaims; compareUsage = p.softQuotaBytes; }});
        auto id2D = multiCoordinator.RegisterOwner({
            "advanced-preview.retained-2d", 50u, [&]() { return preview2dUsage; },
            [&](const ResourcePressure& p) { ++preview2dReclaims; preview2dUsage = p.softQuotaBytes; }});

        auto initialSnap = multiCoordinator.RefreshUsage();
        CHECK(initialSnap.size() == 6u);
        // cpu (500 > 400), thumb (150 > 100), compare (300 > 200) are over quota.
        // gpu (200 <= 250), pdf (80 <= 100), preview2d (40 <= 50) are within quota.
        CHECK(multiCoordinator.RequestSoftReclaim() == 3u);
        CHECK(cpuReclaims == 1u);
        CHECK(gpuReclaims == 0u);
        CHECK(thumbReclaims == 1u);
        CHECK(pdfReclaims == 0u);
        CHECK(compareReclaims == 1u);
        CHECK(preview2dReclaims == 0u);

        // After reclaim simulated usage drops to soft quota
        CHECK(cpuUsage == 400u);
        CHECK(thumbUsage == 100u);
        CHECK(compareUsage == 200u);

        // Subsequent reclaim with no overage calls nothing
        CHECK(multiCoordinator.RequestSoftReclaim() == 0u);

        // Dynamic quota update: raising thumbnail quota from 100 to 200
        thumbUsage = 180u;
        CHECK(multiCoordinator.UpdateSoftQuota(idThumb, 200u));
        CHECK(multiCoordinator.RequestSoftReclaim() == 0u);

        // Lowering GPU quota from 250 to 150 triggers GPU reclaim
        CHECK(multiCoordinator.UpdateSoftQuota(idGpu, 150u));
        CHECK(multiCoordinator.RequestSoftReclaim() == 1u);
        CHECK(gpuReclaims == 1u);
        CHECK(gpuUsage == 150u);

        // Clean unregistration
        CHECK(multiCoordinator.UnregisterOwner(idCpu));
        CHECK(multiCoordinator.UnregisterOwner(idGpu));
        CHECK(multiCoordinator.UnregisterOwner(idThumb));
        CHECK(multiCoordinator.UnregisterOwner(idPdf));
        CHECK(multiCoordinator.UnregisterOwner(idCompare));
        CHECK(multiCoordinator.UnregisterOwner(id2D));
        CHECK(!multiCoordinator.UnregisterOwner(idCpu));
        CHECK(multiCoordinator.Snapshot().empty());
    }

    // Recording remains opt-in at the actual owner.
    PerformanceMetrics::Global().RecordMilliseconds(PerformanceStage::RawPreviewDecode, 1.0);
    PerformanceMetrics::Global().RecordMilliseconds(PerformanceStage::PsdPreviewDecode, 2.0);
    PerformanceMetrics::Global().RecordMilliseconds(PerformanceStage::AiPreviewDecode, 3.0);
    PerformanceMetrics::Global().RecordMilliseconds(PerformanceStage::RegionDecode, 4.0);
    PerformanceMetrics::Global().RecordMilliseconds(PerformanceStage::IpcRoundTrip, 5.0);
    PerformanceMetrics::Global().RecordMilliseconds(PerformanceStage::LargeRasterFirstVisible, 6.0);
    PerformanceMetrics::Global().RecordMilliseconds(PerformanceStage::LargeRasterViewportReady, 7.0);
    PerformanceMetrics::Global().RecordMilliseconds(PerformanceStage::LargeRasterFullUpgrade, 8.0);
    PerformanceMetrics::Global().SetEventSink(ObserveStructuredPhase);
    {
        ScopedPerformanceStage phase(PerformanceStage::PsdTextInput,
            L"session=3 request=7 layer=2 revision=11");
    }
    CHECK(!phaseObserverFailed && phaseEvents.size() == 2u);
    if (phaseEvents.size() == 2u) {
        CHECK(phaseEvents.front().find(L"event=begin") != std::wstring::npos);
        CHECK(phaseEvents.back().find(L"event=end") != std::wstring::npos);
        for (const auto& event : phaseEvents) {
            CHECK(event.find(L"session=3 request=7 layer=2 revision=11") != std::wstring::npos);
            CHECK(event.find(L"pid=") != std::wstring::npos && event.find(L"tid=") != std::wstring::npos);
        }
    }
    PerformanceMetrics::Global().SetEventSink(nullptr);
    {
        ScopedPerformanceStage phase(PerformanceStage::AiOpen, L"session=4");
    }
    CHECK(phaseEvents.size() == 2u);
    const std::wstring metricsSummary = PerformanceMetrics::Global().FormatSummary();
    CHECK(metricsSummary.find(L"raw_preview_decode{") != std::wstring::npos);
    CHECK(metricsSummary.find(L"psd_preview_decode{") != std::wstring::npos);
    CHECK(metricsSummary.find(L"ai_preview_decode{") != std::wstring::npos);
    CHECK(metricsSummary.find(L"region_decode{") != std::wstring::npos);
    CHECK(metricsSummary.find(L"ipc_round_trip{") != std::wstring::npos);
    CHECK(metricsSummary.find(L"large_raster_first_visible{") != std::wstring::npos);
    CHECK(metricsSummary.find(L"large_raster_viewport_ready{") != std::wstring::npos);
    CHECK(metricsSummary.find(L"large_raster_full_upgrade{") != std::wstring::npos);

    // PR03: base pixel formats must describe legacy 8-bit layouts without
    // changing the production decoder path, while leaving room for 16/float.
    std::size_t bytesPerPixel = 0u;
    const PixelFormat rgb8{SampleType::UNorm8, ChannelLayout::RGB, AlphaMode::None};
    const PixelFormat bgr8{SampleType::UNorm8, ChannelLayout::BGR, AlphaMode::None};
    const PixelFormat bgra8{
        SampleType::UNorm8, ChannelLayout::BGRA, AlphaMode::Premultiplied};
    const PixelFormat bgra16{
        SampleType::UNorm16, ChannelLayout::BGRA, AlphaMode::Premultiplied};
    const PixelFormat rgbFloat{
        SampleType::Float32, ChannelLayout::RGB, AlphaMode::None};
    CHECK(rgb8.TryBytesPerPixel(bytesPerPixel) && bytesPerPixel == 3u);
    CHECK(bgr8.TryBytesPerPixel(bytesPerPixel) && bytesPerPixel == 3u);
    CHECK(bgra8.TryBytesPerPixel(bytesPerPixel) && bytesPerPixel == 4u);
    CHECK(bgra16.TryBytesPerPixel(bytesPerPixel) && bytesPerPixel == 8u);
    CHECK(rgbFloat.TryBytesPerPixel(bytesPerPixel) && bytesPerPixel == 12u);

    ColorDescriptor workingColor{};
    workingColor.state = ColorState::Working;
    workingColor.encoding = ColorEncoding::SRGB;
    workingColor.profile = {ColorProfileKind::StandardSRGB, "sRGB"};

    auto owned = ImageSurface::CreateOwned(
        {2u, 1u, 8u}, bgra8, workingColor,
        std::vector<std::uint8_t>{1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u});
    CHECK(owned && owned->BackingKind() == SurfaceBackingKind::CpuOwned);
    CHECK(owned && owned->ByteSize() == 8u && owned->Data()[4] == 5u);
    CHECK(!ImageSurface::CreateOwned({2u, 1u, 8u}, bgra8, workingColor, {}));
    CHECK(ImageSurface::CreateOwned({0u, 0u, 0u}, bgra8, workingColor, {}));

    std::size_t requiredBytes = 0u;
    CHECK(!TryComputeRequiredBytes(
        (std::numeric_limits<std::size_t>::max)() / 2u + 1u, 3u, requiredBytes));

    auto externalBytes = std::make_shared<std::vector<std::uint8_t>>(
        std::initializer_list<std::uint8_t>{9u, 10u, 11u, 12u});
    std::shared_ptr<const void> externalLifetime = externalBytes;
    auto external = ImageSurface::CreateExternalReadOnly(
        {1u, 1u, 4u}, bgra8, workingColor,
        externalBytes->data(), externalBytes->size(), externalLifetime);
    externalBytes.reset();
    externalLifetime.reset();
    CHECK(external && external->BackingKind() == SurfaceBackingKind::ExternalReadOnly);
    CHECK(external && external->Data()[2] == 11u);

    auto gpuDescriptor = ImageSurface::CreateResourceDescriptor(
        {64u, 64u, 0u}, bgra16, workingColor,
        {SurfaceBackingKind::GpuDescriptor, 42u});
    auto sharedDescriptor = ImageSurface::CreateResourceDescriptor(
        {64u, 64u, 0u}, rgbFloat, workingColor,
        {SurfaceBackingKind::SharedDescriptor, 84u});
    CHECK(gpuDescriptor && gpuDescriptor->Data() == nullptr &&
        gpuDescriptor->ResourceDescriptor().resourceToken == 42u);
    CHECK(sharedDescriptor && sharedDescriptor->BackingKind() == SurfaceBackingKind::SharedDescriptor);

    auto view = SurfaceView::Create(owned, {1u, 0u, 1u, 1u}, 2u);
    CHECK(view && view->Surface().get() == owned.get());
    CHECK(view && view->Rect().x == 1u && view->ResolutionLevel() == 2u);
    CHECK(!SurfaceView::Create(owned, {2u, 0u, 1u, 1u}, 0u));

    // Legacy adapter is intentionally off the production fast path. It copies
    // bytes into the new contract and the test verifies byte-for-byte parity.
    DecodedImage legacy;
    legacy.width = 2u;
    legacy.height = 1u;
    legacy.sourceWidth = 4000u;
    legacy.sourceHeight = 3000u;
    legacy.maximumDecodedEdge = 1000u;
    legacy.srgbPixels = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
    legacy.displayPixels = {8u, 7u, 6u, 5u, 4u, 3u, 2u, 1u};
    legacy.usedEmbeddedIcc = true;
    legacy.fromRawPreview = true;

    DecodedImageAdapterContext adapterContext;
    adapterContext.embeddedSourceProfile = {
        ColorProfileKind::Embedded, "sha256:fixture-profile"};
    adapterContext.displayProfile = {ColorProfileKind::Monitor, "monitor:fixture"};
    adapterContext.generation = GenerationTag(17u);
    const auto adapted = AdaptDecodedImageToRendition(legacy, adapterContext);
    CHECK(adapted.ok);
    CHECK(adapted.rendition.quality == ImageRenditionQuality::Preview);
    CHECK(adapted.rendition.generation.Value() == 17u);
    CHECK(adapted.rendition.sourceDimensions.width == 4000u &&
        adapted.rendition.decodedDimensions.width == 2u);
    CHECK(adapted.rendition.sourceProfile.identity == "sha256:fixture-profile");
    CHECK(adapted.rendition.workingSurface &&
        adapted.rendition.workingSurface->Color().state == ColorState::Working);
    CHECK(adapted.rendition.displayPreparedSurface &&
        adapted.rendition.displayPreparedSurface->Color().state == ColorState::DisplayPrepared);
    CHECK(adapted.rendition.workingSurface &&
        std::memcmp(adapted.rendition.workingSurface->Data(), legacy.srgbPixels.data(),
            legacy.srgbPixels.size()) == 0);
    CHECK(adapted.rendition.displayPreparedSurface &&
        std::memcmp(adapted.rendition.displayPreparedSurface->Data(), legacy.displayPixels.data(),
            legacy.displayPixels.size()) == 0);

    DecodedImage unknownEmbedded = legacy;
    unknownEmbedded.displayPixels.clear();
    DecodedImageAdapterContext legacyOnlyContext;
    const auto legacyOnly = AdaptDecodedImageToRendition(unknownEmbedded, legacyOnlyContext);
    CHECK(legacyOnly.ok);
    CHECK(legacyOnly.rendition.sourceProfile.kind == ColorProfileKind::Embedded);
    CHECK(!legacyOnly.rendition.sourceProfile.HasIdentity());

    DecodedImage brokenIcc = legacy;
    brokenIcc.usedEmbeddedIcc = false;
    brokenIcc.ignoredBrokenIcc = true;
    const auto brokenAdapted = AdaptDecodedImageToRendition(brokenIcc);
    CHECK(brokenAdapted.ok);
    CHECK(brokenAdapted.rendition.ignoredBrokenIcc);
    CHECK(brokenAdapted.rendition.sourceProfile.kind == ColorProfileKind::StandardSRGB);

    DecodedImage malformed = legacy;
    malformed.srgbPixels.resize(3u);
    CHECK(!AdaptDecodedImageToRendition(malformed, adapterContext).ok);

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
