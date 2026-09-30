from pathlib import Path
import sys

root = Path(__file__).resolve().parents[1]
main = (root / "src" / "main.cpp").read_text(encoding="utf-8")
raw_header = (root / "src" / "raw_worker.h").read_text(encoding="utf-8")
raw_worker = (root / "src" / "raw_worker.cpp").read_text(encoding="utf-8")

failures = []

def require(condition, message):
    if not condition:
        failures.append(message)

require("DecodeRawColorDraftIsolated" in raw_header,
        "bounded color-draft worker API is absent")
require("--raw-worker-draft" in raw_worker and "params.half_size = 1" in raw_worker,
        "draft is not routed through LibRaw half-size processing")
require("api.versionNumber() != LIBRAW_VERSION" in raw_worker,
        "ABI-sensitive LibRaw draft parameter lacks exact runtime guard")
require("DecodeRawFullIsolated" in raw_worker and "DecodeRawLibRawIsolated" in raw_worker,
        "draft did not remain inside the existing isolated RAW worker protocol")
require("fastBrowseFeedbackAbortGeneration_" in main and
        "FAST_BOUNDED_CANCEL" in main and
        "FastBrowseFeedbackPhase::BoundedDecode" in main,
        "new FastView generation cannot preempt active bounded decode")
require("GIF_HANDOFF" in main and "defer-view-reset until bitmap swap" in main,
        "GIF navigation can still mutate Fit/zoom before replacement bitmap swap")
require("ReadRawContainerOrientation" in main and
        "embedded=missing fallback=container" in main,
        "RAW embedded-preview orientation does not fall back to container metadata")
require("RAW_PREVIEW_COLOR_AUTHORITY" in main and
        "IsConservativelyMonochromeBgra" in main and
        "HasMeaningfulBgraColor" in main,
        "grayscale embedded RAW preview lacks conservative color-draft authority")
require("PSD_CACHE_STORE" in main and "PSD_CACHE_HIT" in main and
        "StoreCachedImage(result->path, result->image, &result->identity)" in main,
        "settled PSD composite is not stored through ImageCacheRuntime")
require("ImageCacheRuntime imageCache_" in main and "GlobalDecodeScheduler" not in main and
        "GlobalCacheManager" not in main,
        "repair introduces a second cache or scheduler authority")

if failures:
    print("R10R PRODUCT FIX CONTRACT FAILED")
    for failure in failures:
        print("-", failure)
    sys.exit(1)

print("R10R PRODUCT FIX CONTRACT PASS")
