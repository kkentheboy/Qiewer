from pathlib import Path

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
LAYOUT = (ROOT / "src/tiled_presentation_layout.h").read_text(encoding="utf-8-sig", errors="replace")
CMAKE = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8-sig", errors="replace")
ARCH = (ROOT / "docs/QIEWER_ARCHITECTURE_STANDARD.md").read_text(encoding="utf-8-sig", errors="replace")
OWNERSHIP = (ROOT / "docs/QIEWER_OWNERSHIP_MATRIX.md").read_text(encoding="utf-8-sig", errors="replace")
RULES = (ROOT / "docs/QIEWER_RESOURCE_AND_ASYNC_RULES.md").read_text(encoding="utf-8-sig", errors="replace")


def need(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    need('#include "tiled_presentation_layout.h"' in MAIN, "ViewerApp must include tiled presentation layout")
    need("struct D2dTiledPresentation" in MAIN, "ViewerApp active tiled presentation resource missing")
    need("GetMaximumBitmapSize()" in MAIN, "D2D device maximum bitmap dimension is not consulted")
    need("CreateTiledD2dPresentation" in MAIN and "PrepareD2dPresentation" in MAIN,
         "tiled presentation preparation path missing")
    need("DrawTiledD2dPresentation" in MAIN, "tiled presentation draw path missing")
    need("normalTiledPresentation_" in MAIN and "compareTiledPresentation_" in MAIN,
         "normal and Compare must share the same tiled representation type")
    need("ReloadBitmapsAfterDeviceLoss" in MAIN and "PrepareD2dPresentation(" in MAIN,
         "device-loss rebuild must use presentation preparation")
    need("sourceOffsetX" in LAYOUT and "uploadWidth" in LAYOUT,
         "tile layout must preserve source gutters for linear filtering")
    need("QiewerTiledPresentationLayoutTests" in CMAKE,
         "tiled presentation layout test target missing")
    need("D2D max-texture presentation" in ARCH,
         "current architecture standard missing tiled presentation contract")
    need("max-texture tile sets" in OWNERSHIP,
         "ownership matrix missing ViewerApp tiled presentation ownership")
    need("presentation tiles" in RULES and "no new decode request" in RULES,
         "resource rules missing presentation-only tiled boundary")
    need("GlobalCacheManager" not in LAYOUT and "Scheduler" not in LAYOUT,
         "tile layout must not introduce cache/scheduler ownership")
    print("Qiewer tiled presentation contract: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
