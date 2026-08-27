from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ocr_controller = (ROOT / "src/ocr/ocr_controller.cpp").read_text(encoding="utf-8")
ocr_client_h = (ROOT / "src/ocr/tencent_ocr_client.h").read_text(encoding="utf-8")
ocr_client_cpp = (ROOT / "src/ocr/tencent_ocr_client.cpp").read_text(encoding="utf-8")
provider = (ROOT / "tools/cmyk_thumbnail_fix/QiewerCmykThumbnail.cpp").read_text(encoding="utf-8")
cleanup = (ROOT / "installer/qiewer-shell-user-cleanup.ps1").read_text(encoding="utf-8")
main = (ROOT / "src/main.cpp").read_text(encoding="utf-8")

# OCR destruction and cancel/restart state must be generation-safe.
assert "cancelAllAndJoin" in ocr_client_h and "cancelAllAndJoin" in ocr_client_cpp
assert "requestEpoch_.fetch_add" in ocr_controller
assert "requestEpoch_.load(std::memory_order_acquire) == epoch" in ocr_controller
assert "client_.cancelAllAndJoin();" in ocr_controller

# Ordinary JPEG/TIFF must be delegated from the original IStream before whole-file buffering.
get_thumb = provider[provider.index("HRESULT STDMETHODCALLTYPE GetThumbnail"):provider.index("private:\n    ~Provider")]
assert get_thumb.index("ReadStreamPrefix") < get_thumb.index("ReadWholeStream")
assert "RenderWindowsPhotoThumbnail(stream_, cx, bitmap, alphaType)" in get_thumb
assert "if (kind == RasterKind::Tiff)" in get_thumb
assert "InitializeFromIStream(sourceStream)" in provider
assert "SampleCmykPixels" in provider

# Old per-user raster registrations must be removed without touching unrelated handlers.
for clsid in (
    "9B6A81F4-1A4F-4A74-9EF9-53D9149B82C1",
    "32EE21D9-8A61-4EE6-B5C4-A93CA1CB682F",
    "0FE8F3A3-87CF-4EAA-8DFD-14B868FEA605",
):
    assert clsid in cleanup
assert "Test-QiewerRasterClsid" in cleanup
assert "$ext\\ShellEx\\$thumbGuid" in cleanup
assert "SystemFileAssociations\\" in cleanup

# Alpha, EPS-CMYK and SVG viewport/upscale fixes.
assert "TGA/PXR/IFF decoders produce straight BGRA" in provider
assert "premultiplied[offset + 0u]" in provider
assert "if (IsTiffCmyk(preview)) return RenderCmykTiffThumbnail" in provider
svg_size = provider[provider.index("void ParseSvgIntrinsicSize"):provider.index("HRESULT RenderSvgThumbnail")]
assert svg_size.index("haveWidth && haveHeight") < svg_size.index("if (viewWidth > 0.0 && viewHeight > 0.0)")
assert "No intermediate raster" in provider and "Matrix3x2F::Scale(fitScale, fitScale)" in provider

# Temporary-group export must cancel an in-flight large copy during shutdown.
assert "CopyFileExW(" in main
assert "TemporaryGroupCopyProgress" in main
assert "PROGRESS_CANCEL" in main
assert "CopyTemporaryGroupFileCancelable" in main

print("V4.5.75 cumulative audit contract: OK")
