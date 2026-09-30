"""Static release gate for the thumbnail takeover fixes.

This deliberately inspects source only. It is safe to run on a developer
machine: it neither loads a COM server nor asks the Windows shell for a
thumbnail. Runtime verification remains the responsibility of the existing
isolated probe host after a build is available.
"""

from pathlib import Path
import sys


ROOT = Path(__file__).resolve().parents[1]
BADGE = (ROOT / "src" / "thumbnail_badge.h").read_text(encoding="utf-8-sig")
SHELL = (ROOT / "thumbnail" / "QiewerThumbnail.cpp").read_text(encoding="utf-8-sig")
RASTER = (ROOT / "tools" / "cmyk_thumbnail_fix" / "QiewerCmykThumbnail.cpp").read_text(
    encoding="utf-8-sig"
)
PROBE = (ROOT / "tools" / "thumbnail_provider_probe.cpp").read_text(encoding="utf-8-sig")

failures: list[str] = []


def need(condition: bool, message: str) -> None:
    if not condition:
        failures.append(message)


def function_body(source: str, signature: str, next_signature: str) -> str:
    start = source.find(signature)
    end = source.find(next_signature, start + 1) if start >= 0 else -1
    return source[start:end] if start >= 0 and end >= 0 else ""


# One shared bounded layout implementation prevents different right-bottom
# label sizes and clipping on extreme portrait/landscape thumbnails.
need("namespace fasticc::thumbnail_badge" in BADGE, "shared thumbnail badge helper is missing")
need("struct BadgeLayout" in BADGE, "shared badge layout authority is missing")
need("inline BadgeLayout CalculateBadgeLayout(" in BADGE,
     "badge geometry is not owned by CalculateBadgeLayout")
need("inline bool Draw(HBITMAP bitmap, const std::wstring& label)" in BADGE,
     "badge helper does not own drawing")
for label in ("GIF", "EXR", "HDR"):
    need(f'L"{label}"' in BADGE, f"shared badge palette has no {label} label")
layout = function_body(BADGE, "inline BadgeLayout CalculateBadgeLayout(", "inline bool Draw(")
for token in (
    "const int availableSize = std::min(bitmapWidth, bitmapHeight)",
    "const int maxWidth = std::max(1, bitmapWidth - margin * 2)",
    "const int maxHeight = std::max(1, bitmapHeight - margin * 2)",
    "const int width = std::min(desiredWidth, maxWidth)",
    "const int height = std::min(desiredHeight, maxHeight)",
    "layout.left",
    "layout.top",
    "layout.right",
    "layout.bottom",
    "layout.cornerRadius",
):
    need(token in layout, f"bounded shared badge geometry regressed: {token}")
need("std::max(bitmapWidth, bitmapHeight)" not in layout,
     "badge layout must not scale from the longest edge")
draw = function_body(BADGE, "inline bool Draw(", "}  // namespace fasticc::thumbnail_badge")
need("CalculateBadgeLayout(" in draw, "badge drawing bypasses the tested layout authority")
need("ColorForLabel(label)" in draw, "shared badge palette is bypassed")
need("CreateRoundRectRgn" in draw and "FillRgn(dc, fillRegion, fill)" in draw,
     "shared rounded badge rendering regressed")
need("CreatePen" not in BADGE and "Rectangle(dc" not in BADGE,
     "shared badge unexpectedly draws a border")
need('#include "../src/thumbnail_badge.h"' in SHELL,
     "model/PDF shell provider does not consume the shared badge helper")
need("return bitmap && *bitmap && fasticc::thumbnail_badge::Draw(*bitmap, formatLabel);" in SHELL,
     "legacy model badge wrapper no longer delegates to the shared helper")

# GIF/EXR/Radiance HDR are handled locally before the Windows Photo delegation,
# and their successful bitmap path decorates through exactly the shared helper.
need('#include "../../src/thumbnail_badge.h"' in RASTER,
     "raster takeover provider does not consume the shared badge helper")
raster_dispatch = function_body(RASTER, "HRESULT STDMETHODCALLTYPE GetThumbnail(", "private:")
for token, description in (("RasterKind::Gif", "GIF"),
                           ("RasterKind::Exr", "EXR"),
                           ("RasterKind::RadianceHdr", "Radiance HDR")):
    need(token in RASTER, f"{description} is not classified by the raster provider")
    need(token in raster_dispatch, f"{description} is not routed by GetThumbnail")
need("RenderRadiance" in RASTER, "Radiance HDR renderer is missing")
need("fasticc::thumbnail_badge::Draw" in RASTER,
     "raster provider does not apply the shared badge helper")
need("RenderWindowsPhotoThumbnail(stream_, cx, bitmap, alphaType)" in raster_dispatch,
     "ordinary formats no longer preserve Windows Photo fallback")

# CMYK TIFF must calculate a requested-cx sized CMYK source before ICC/fallback
# conversion. This prevents a large TIFF from taking a separate (and inverted)
# high-resolution path. Both ICC and deterministic fallback must remain.
tiff = function_body(RASTER, "HRESULT RenderCmykTiffThumbnail(IStream* sourceStream",
                     "HRESULT RenderCmykTiffThumbnail(const std::vector<BYTE>&")
need(bool(tiff), "stream CMYK TIFF renderer is missing")
for token in ("ComputeOutputSize(width, height, requestedEdge, outputWidth, outputHeight)",
              "SampleCmykPixels(cmykSource, width, height",
              "ConvertIccCmykToSrgb(factory, outputWidth, outputHeight, cmyk, icc, srgb)",
              "ConvertCmykFallback(outputWidth, outputHeight, cmyk, srgb)"):
    need(token in tiff, f"CMYK TIFF requested-cx color path is incomplete: {token}")
need(tiff.find("SampleCmykPixels(") < tiff.find("ConvertIccCmykToSrgb("),
     "CMYK TIFF ICC conversion occurs before requested-cx scaling")

# FBX stream input is a separate Explorer-like path. Keep magic detection and
# temporary-file host rendering so texture-less files retain a neutral fallback
# instead of inheriting a black material background.
stream_detect = function_body(SHELL, "std::wstring DetectModelStreamFormat", "bool RunModelPreviewHost")
for token in ('"Kaydara FBX Binary"', '"FBXHeaderExtension"', 'return L"FBX"'):
    need(token in stream_detect, f"FBX stream identification regressed: {token}")
stream_render = function_body(SHELL, "HBITMAP CreateRenderedModelThumbnailFromStream", "bool IsQiewerModelThumbnailExtension")
for token in ("WriteStreamToTempFile", "CreateRenderedModelThumbnail(input, requestedEdge, formatLabel)",
              "DeleteFileW(input.c_str())"):
    need(token in stream_render, f"FBX stream render/fallback lifecycle regressed: {token}")
need("--model-stream-thumbnail" in PROBE and "SHCreateMemStream" in PROBE,
     "isolated FBX stream test host contract is missing")

if failures:
    print("THUMBNAIL TAKEOVER PREVIEW CONTRACT FAILED")
    for failure in failures:
        print("-", failure)
    sys.exit(1)
print("THUMBNAIL TAKEOVER PREVIEW CONTRACT PASS")
