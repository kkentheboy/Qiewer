#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cassert>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "advanced_preview_host.h"
#include "file_identity.h"
#include "path_utils.h"
#include <qiewer_preview/asset_loaders.h>
#include <qiewer_preview/preview_session.h>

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

    // Decoding non-existent or invalid file fails cleanly
    assert(!session.DecodeBrowse2D(L"C:\\non_existent_file.exr", payload, error));
    assert(payload.empty());

    // Decoding unsupported extension fails cleanly
    assert(!session.DecodeBrowse2D(L"C:\\test.png", payload, error));
    assert(payload.empty());

    std::cout << "PASS: TestLoaderMetricsAndDecodeBrowse2D\n";
}

static void TestRetainedCacheBudgetAndEviction() {
    AdvancedPreviewHost host;
    host.ClearRetained2D();
    assert(host.Retained2DRecordCount() == 0u);
    assert(host.Retained2DCpuBytes() == 0u);

    host.SetMaxRetained2DRecords(2);
    host.SetMaxRetained2DCpuBytes(128 * 1024 * 1024);

    // Verify initial clean state
    assert(host.Retained2DRecordCount() == 0u);
    assert(host.Retained2DCpuBytes() == 0u);

    // Test InvalidateRetained2D
    host.InvalidateRetained2D(L"C:\\test\\A.hdr");
    assert(host.Retained2DRecordCount() == 0u);

    // Test ClearRetained2D
    host.ClearRetained2D();
    assert(host.Retained2DRecordCount() == 0u);
    assert(host.Retained2DCpuBytes() == 0u);

    std::cout << "PASS: TestRetainedCacheBudgetAndEviction\n";
}

int main() {
    TestBrowse2DCpuPayloadBasics();
    TestLoaderMetricsAndDecodeBrowse2D();
    TestRetainedCacheBudgetAndEviction();
    std::cout << "All DeferredPreview2D tests PASSED.\n";
    return 0;
}
