from pathlib import Path
from contract_effective_sources import read_effective_installer

ROOT = Path(__file__).resolve().parents[1]
BADGE = (ROOT / "src/thumbnail_badge.h").read_text(encoding="utf-8")
RASTER = (ROOT / "tools/cmyk_thumbnail_fix/QiewerCmykThumbnail.cpp").read_text(encoding="utf-8")
SHELL = (ROOT / "thumbnail/QiewerThumbnail.cpp").read_text(encoding="utf-8")
VERSIONS = (ROOT / "src/thumbnail_provider_versions.h").read_text(encoding="utf-8")
INSTALLER = read_effective_installer(ROOT)

assert "const int size = std::max(bitmapWidth, bitmapHeight);" in BADGE
assert "std::min(bitmapWidth, bitmapHeight)" not in BADGE
assert "scaledFont" in BADGE
assert "size / 56" in BADGE and "size / 96" in BADGE
assert "BadgeCategory::DynamicImage" in BADGE
assert "BadgeCategory::Model3D" in BADGE
assert "CreateRoundRectRgn" in BADGE and "FillRgn" in BADGE
assert "CreatePen" not in BADGE and "Rectangle(dc" not in BADGE
assert '#include "../../src/thumbnail_badge.h"' in RASTER
assert '#include "../src/thumbnail_badge.h"' in SHELL
for label in ('L"GIF"', 'L"HDR"'):
    assert label in RASTER
assert 'kRasterProvider[] = L"1.23.0"' in VERSIONS
assert '#define CmykThumbnailProviderVersion "1.23.0"' in INSTALLER
assert '#define CmykThumbnailCacheRevision "23"' in INSTALLER

print("PASS: all format badges use longest-edge sizing, compact rounded shared styling, and category colors")
