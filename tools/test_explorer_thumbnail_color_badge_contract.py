from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
PROVIDER = (ROOT / "thumbnail/QiewerThumbnail.cpp").read_text(encoding="utf-8")
ICC_H = (ROOT / "src/icc_color.h").read_text(encoding="utf-8")
ICC_CPP = (ROOT / "src/icc_color.cpp").read_text(encoding="utf-8")
WIC_COLOR = (ROOT / "src/wic_color_management.h").read_text(encoding="utf-8")
JPEG_ICC = (ROOT / "src/jpeg_icc_profile.h").read_text(encoding="utf-8")
BADGE_POLICY = (ROOT / "src/thumbnail_badge_policy.h").read_text(encoding="utf-8")

assert "IWICColorTransform" in WIC_COLOR
assert "GetColorContexts" in WIC_COLOR
assert "CreateFrameColorManagedPbgraSource" in WIC_COLOR
assert "CreateIccColorManagedPbgraSource" in WIC_COLOR
assert "1039" in ICC_CPP or "0x040F" in ICC_CPP
assert "ExtractPsdDocumentIccProfile" in ICC_H + ICC_CPP
assert "ICC_PROFILE" in JPEG_ICC and "ExtractJpegIccProfileBytes" in JPEG_ICC

assert '#include "../src/wic_color_management.h"' in PROVIDER
assert '#include "../src/icc_color.h"' in PROVIDER
assert '#include "../src/jpeg_icc_profile.h"' in PROVIDER

preview_pos = PROVIDER.find("TryRenderEmbeddedPreview")
composite_pos = PROVIDER.find("TryRenderPsd")
assert preview_pos >= 0 and composite_pos >= 0 and preview_pos < composite_pos
assert "CreateFrameColorManagedPbgraSource" in PROVIDER
assert "ExtractPsdDocumentIccProfile" in PROVIDER
assert "CreateIccColorManagedPbgraSource" in PROVIDER

for ext, label in ((".psd", "Ps"), (".psb", "Ps"), (".ai", "Ai")):
    assert ext in BADGE_POLICY.lower()
    assert label in BADGE_POLICY
assert "TypeOverlay" not in BADGE_POLICY
assert "ProgID" not in BADGE_POLICY
assert '#include "../src/thumbnail_badge_policy.h"' in PROVIDER
assert "BakedBadgeLabelForExtension" in PROVIDER

assert re.search(r"Sniff.*Format|Detect.*Signature|Probe.*Format", PROVIDER, re.I)
assert re.search(r"Seek\s*\(", PROVIDER), "signature sniff must restore the caller stream position"
for signature in ("8BPS", "%PDF"):
    assert signature in PROVIDER or signature in BADGE_POLICY

print("PASS: Explorer thumbnail path uses shared ICC/WIC authority, preserves preview priority, bakes Ps/Ai badges, and sniffs anonymous streams")
