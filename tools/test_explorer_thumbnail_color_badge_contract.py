from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
PROVIDER = (ROOT / "thumbnail/QiewerThumbnail.cpp").read_text(encoding="utf-8")
ICC_H = (ROOT / "src/icc_color.h").read_text(encoding="utf-8")
ICC_CPP = (ROOT / "src/icc_color.cpp").read_text(encoding="utf-8")
ICC_CORE = (ROOT / "src/icc_color_core.h").read_text(encoding="utf-8")
WIC_COLOR = (ROOT / "src/wic_color_management.h").read_text(encoding="utf-8")
JPEG_ICC = (ROOT / "src/jpeg_icc_profile.h").read_text(encoding="utf-8")
BADGE_POLICY = (ROOT / "src/thumbnail_badge_policy.h").read_text(encoding="utf-8")
STREAM_FORMAT = (ROOT / "src/thumbnail_stream_format.h").read_text(encoding="utf-8")

# Qiewer.exe compatibility wrappers and the shell provider compile the same
# ICC runtime core. WIC transforms have one shared implementation.
for token in ("ValidateProfileBytes", "IsRgbProfile", "IsCmykProfile",
              "ConvertCmykToSrgbFallback", "ApplyAlphaPlaneToPbgra"):
    assert token in ICC_CORE, token
assert "icc_core::" in ICC_CPP
assert "IWICColorTransform" in WIC_COLOR
assert "GetColorContexts" in WIC_COLOR
assert "CreateFrameColorManagedPbgraSource" in WIC_COLOR
assert "CreateIccColorManagedPbgraSource" in WIC_COLOR
assert "icc_core::ValidateProfileBytes" in WIC_COLOR
assert "1039" in ICC_CPP or "0x040F" in ICC_CPP
assert "ExtractPsdDocumentIccProfile" in ICC_H + ICC_CPP
assert "ICC_PROFILE" in JPEG_ICC and "ExtractJpegIccProfileBytes" in JPEG_ICC

for include in ("wic_color_management.h", "icc_color_core.h", "jpeg_icc_profile.h",
                "thumbnail_badge_policy.h", "thumbnail_stream_format.h"):
    assert include in PROVIDER, include

# Real provider ordering: embedded JPEG remains the preferred PSD/PSB path,
# then the full composite. Do not depend on invented helper names.
preview_pos = PROVIDER.find("ExtractPsdPreview(reader, preview)")
composite_pos = PROVIDER.find("DecodePsdComposite(reader")
assert preview_pos >= 0 and composite_pos >= 0 and preview_pos < composite_pos
jpeg_start = PROVIDER.index("bool DecodeJpegBytes(")
jpeg_end = PROVIDER.index("bool ExtractPsdPreview(", jpeg_start)
jpeg_body = PROVIDER[jpeg_start:jpeg_end]
assert "CreateFrameColorManagedPbgraSource" in jpeg_body
assert "CopyWicSourceToBitmap(factory, colorManaged" in jpeg_body

# Composite parses Resource 1039 in-stream, uses the shared transform, and the
# legacy C+K/M+K/Y+K arithmetic is no longer the normal CMYK path.
composite_start = PROVIDER.index("bool DecodePsdComposite(")
composite_end = PROVIDER.index("bool WriteStreamToTempFile(", composite_start)
composite_body = PROVIDER[composite_start:composite_end]
for token in ("ReadPsdDocumentIccResource", "1039u", "icc_core::ValidateProfileBytes"):
    assert token in PROVIDER, token
assert "TransformPixelsWithDocumentIcc" in composite_body
assert "CreateIccColorManagedPbgraSource" in PROVIDER
assert "icc_core::ConvertCmykToSrgbFallback" in composite_body
assert "std::min(255u, c + k)" not in composite_body

# Stable professional badges and anonymous-IStream format detection are
# independent of Windows UserChoice/default-program state. Check executable
# declarations/expressions only: explanatory comments may legitimately name
# the Windows concepts being decoupled.
badge_policy_code = re.sub(r"//.*?$|/\*.*?\*/", "", BADGE_POLICY, flags=re.M | re.S)
for ext, label in ((".pdf", "PDF"), (".exr", "EXR"), (".hdr", "HDR"), (".tif", "TIF")):
    assert ext in BADGE_POLICY.lower() and label in BADGE_POLICY
assert ".png" in BADGE_POLICY.lower()
assert 'extension == L".png"' not in BADGE_POLICY
assert "TypeOverlay" not in badge_policy_code and "ProgID" not in badge_policy_code
assert "BakedBadgeLabelForFormatLabel" in PROVIDER
assert "SniffThumbnailStreamFormat(stream)" in PROVIDER
assert "ThumbnailFormatLabel" in PROVIDER
assert "kMaximumThumbnailFormatSniffBytes = 64u * 1024u" in STREAM_FORMAT
assert "STREAM_SEEK_CUR" in STREAM_FORMAT and "STREAM_SEEK_SET" in STREAM_FORMAT

print("PASS: Explorer provider uses shared ICC/WIC authority, preview-first PSD flow, stable badges, and bounded anonymous-stream sniff")
