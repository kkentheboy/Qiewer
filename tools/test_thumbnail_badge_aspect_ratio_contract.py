from pathlib import Path
from contract_effective_sources import read_effective_installer
import re

ROOT = Path(__file__).resolve().parents[1]
BADGE = (ROOT / "src/thumbnail_badge.h").read_text(encoding="utf-8")
RASTER = (ROOT / "tools/cmyk_thumbnail_fix/QiewerCmykThumbnail.cpp").read_text(encoding="utf-8")
SHELL = (ROOT / "thumbnail/QiewerThumbnail.cpp").read_text(encoding="utf-8")
VERSIONS = (ROOT / "src/thumbnail_provider_versions.h").read_text(encoding="utf-8")
INSTALLER = read_effective_installer(ROOT)


def function_body(source: str, name: str) -> str:
    match = re.search(rf"\b{name}\s*\([^)]*\)[^{{;]*\{{", source, re.S)
    assert match, f"missing {name}"
    start = source.find("{", match.start())
    depth = 0
    for index in range(start, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError(f"unterminated {name}")


assert "struct BadgeLayout" in BADGE
layout = function_body(BADGE, "CalculateBadgeLayout")
assert "bitmapWidth" in layout and "bitmapHeight" in layout
font = function_body(BADGE, "CalculateBadgeFontHeight")
for required in ("longEdge", "shortEdge", "legacyFont", "shortEdgeCap",
                 "std::min(legacyFont, shortEdgeCap)"):
    assert required in font, f"badge font formula is missing {required}"
for edge in ("left", "top", "right", "bottom"):
    assert edge in layout, f"badge layout must bound {edge}"

draw = function_body(BADGE, "Draw")
assert "CalculateBadgeLayout(" in draw, "drawing must delegate geometry to the tested layout authority"
assert "BadgeCategory::DynamicImage" in BADGE
assert "BadgeCategory::Model3D" in BADGE
assert "CreateRoundRectRgn" in BADGE and "FillRgn" in BADGE
assert "CreatePen" not in BADGE and "Rectangle(dc" not in BADGE
assert '#include "../../src/thumbnail_badge.h"' in RASTER
assert '#include "../src/thumbnail_badge.h"' in SHELL
for label in ('L"GIF"', 'L"HDR"'):
    assert label in RASTER
assert 'kRasterProvider[] = L"1.26.0"' in VERSIONS
assert '#define CmykThumbnailProviderVersion "1.26.0"' in INSTALLER
assert '#define CmykThumbnailCacheRevision "26"' in INSTALLER

print("PASS: shared format badges use available-width/height bounded layout and preserve existing styling")
