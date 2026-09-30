"""Guard the explicit Direct-Native A/B launch seam.

The previous environment-only benchmark run produced normal UPGRADE events,
so the benchmark needs a process-local command-line entry and a source-level
guard that prevents bounded startup/cache pixels from contaminating its
Direct-Native leg.  This checks that narrow seam without becoming a benchmark
or a second scheduling authority.
"""

from pathlib import Path
import sys


ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8")
FAILURES: list[str] = []


def require(condition: bool, message: str) -> None:
    if not condition:
        FAILURES.append(message)


require("--benchmark-direct-native" in MAIN,
        "Direct-Native no longer has its explicit command-line entry")
require("gBenchmarkDirectNativeLaunch = true;" in MAIN,
        "Direct-Native command-line parsing no longer enables the process-local flag")
require("QIEWER_BENCHMARK_DIRECT_NATIVE" in MAIN and
        "QIEWER_BENCH_FORCE_DIRECT_NATIVE" in MAIN,
        "Direct-Native benchmark-harness environment compatibility was removed")

eligibility_start = MAIN.find("bool IsBenchmarkDirectNativeRasterPath")
eligibility_end = MAIN.find("bool IsRawExtension", eligibility_start)
eligibility = MAIN[eligibility_start:eligibility_end] if eligibility_start >= 0 else ""
require(bool(eligibility), "Direct-Native ordinary-raster eligibility function is missing")
for extension in (".jpg", ".png", ".webp", ".tif", ".heic", ".avif", ".bmp"):
    require(extension in eligibility, f"ordinary raster eligibility lost {extension}")
for extension in (".gif", ".psd", ".raw", ".exr", ".hdr", ".pic"):
    require(extension not in eligibility,
            f"special-path format {extension} leaked into ordinary Direct-Native eligibility")

require("action=discard-startup-predecode" in MAIN,
        "Direct-Native no longer discards a bounded startup predecode")
require("action=discard-proxy-cache" in MAIN,
        "Direct-Native no longer rejects a retained display-proxy cache entry")
require("action=foreground-full" in MAIN and
        "QueueCurrentDecode(path, generation, 0u, false, false, false);" in MAIN,
        "Direct-Native no longer reuses the existing foreground full-resolution lane")

if FAILURES:
    print("DIRECT-NATIVE BENCHMARK CONTRACT FAILED:", *FAILURES, sep="\n- ")
    raise SystemExit(1)

print("DIRECT-NATIVE BENCHMARK CONTRACT: PASS")
