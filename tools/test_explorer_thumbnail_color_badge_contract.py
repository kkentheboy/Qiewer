from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
PROVIDER = (ROOT / "thumbnail/QiewerThumbnail.cpp").read_text(encoding="utf-8")
WIC = (ROOT / "src/wic_image_decode.cpp").read_text(encoding="utf-8")
ICC_H = (ROOT / "src/icc_color.h").read_text(encoding="utf-8")
ICC_CPP = (ROOT / "src/icc_color.cpp").read_text(encoding="utf-8")
PREVIEW = (ROOT / "src/embedded_preview_decode.cpp").read_text(encoding="utf-8")
POLICY_PATH = ROOT / "src/thumbnail_badge_policy.h"
assert POLICY_PATH.exists(), "missing shared BadgePolicy authority"
BADGE_POLICY = POLICY_PATH.read_text(encoding="utf-8")

shared_color = ICC_H + "\n" + ICC_CPP + "\n" + WIC
assert "IWICColorTransform" in shared_color, "shared decode authority must expose WIC color conversion"
assert "GetColorContexts" in shared_color, "source color context must be inspected before sRGB conversion"
assert "1039" in ICC_CPP or "0x040F" in ICC_CPP, "PSD image resource 1039 document ICC must be recognized"

assert '#include "../src/icc_color.h"' in PROVIDER or '#include "../src/wic_image_decode.h"' in PROVIDER
assert "GetColorContexts" not in PROVIDER or "IWICColorTransform" not in PROVIDER, \
    "provider should call the shared authority instead of duplicating both WIC context and transform logic"

preview_pos = PROVIDER.find("TryRenderEmbeddedPreview")
composite_pos = PROVIDER.find("TryRenderPsd")
assert preview_pos >= 0 and composite_pos >= 0 and preview_pos < composite_pos
assert "ICC_PROFILE" in PREVIEW or "ColorContext" in PREVIEW or "DecodeEmbeddedJpegToSrgb" in PREVIEW

for ext, label in ((".psd", "Ps"), (".psb", "Ps"), (".ai", "Ai")):
    assert ext in BADGE_POLICY.lower()
    assert label in BADGE_POLICY
assert "TypeOverlay" not in BADGE_POLICY
assert "ProgID" not in BADGE_POLICY

assert re.search(r"Sniff.*Format|Detect.*Signature|Probe.*Format", PROVIDER, re.I)
assert re.search(r"Seek\s*\(", PROVIDER), "signature sniff must restore the caller stream position"
for signature in ("8BPS", "%PDF"):
    assert signature in PROVIDER or signature in BADGE_POLICY

print("PASS: Explorer thumbnail path locks shared ICC/WIC color authority, preview priority, baked format badges, and anonymous stream sniff")
