"""Guard the explicit Direct-Native A/B launch seam.

The previous environment-only benchmark run produced normal UPGRADE events,
so the benchmark needs a process-local command-line entry and a source-level
guard that prevents bounded startup/cache pixels from contaminating its
Direct-Native leg.  This checks that narrow seam without becoming a benchmark
or a second scheduling authority.
"""

from pathlib import Path
import sys

from viewer_app_source import read_viewer_app_main_body


ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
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
require("IsJpegFamilyExtension(path)" in eligibility, "ordinary raster eligibility lost the shared JPEG family query")
for extension in (".png", ".webp", ".tif", ".heic", ".avif", ".bmp"):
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


HARNESS_PATH = ROOT / "tools" / "benchmark_direct_ab.py"
require(HARNESS_PATH.is_file(),
        "tools/benchmark_direct_ab.py is missing; the Direct-Native seam has no executable A/B harness")
if HARNESS_PATH.is_file():
    HARNESS = HARNESS_PATH.read_text(encoding="utf-8")
    try:
        compile(HARNESS, str(HARNESS_PATH), "exec")
    except SyntaxError as error:
        require(False, f"A/B harness has invalid Python syntax: {error}")
    require("--benchmark-direct-native" in HARNESS,
            "A/B harness no longer launches the explicit Direct-Native leg")
    require('default=5' in HARNESS and 'args.repeat < 3' in HARNESS,
            "A/B harness no longer requires repeated samples for Stage 6 P50/P95 evidence")
    require('invalid:viewport-ready-timeout' in HARNESS,
            "A/B harness can accept runs that never reached Viewport Ready")
    require('proxy-native-start-not-observed' in HARNESS and
            'proxy-native-commit-not-observed' in HARNESS,
            "A/B harness no longer proves the Proxy->Native control leg actually completed Native upgrade")
    require('invalid:no-source-decode' in HARNESS,
            "A/B harness can accept runs without a measured source decode")
    require('DIRECT_NATIVE_SUFFIXES' in HARNESS and
            'Unsupported Direct-Native A/B sample' in HARNESS,
            "A/B harness no longer rejects formats outside the ordinary-raster Direct-Native seam")
    require('action=probe' in HARNESS and 'eligible=1' in HARNESS and
            'action=foreground-full' in HARNESS,
            "A/B harness can treat an ineligible benchmark probe as a Direct-Native execution")
    require("proxy_native" in HARNESS and "direct_native" in HARNESS,
            "A/B harness no longer labels both comparison legs")
    for stage in ("navigation_display_latency", "d2d_upload", "monitor_icc", "icc_thread_cpu"):
        require(stage in HARNESS, f"A/B harness no longer reports {stage}")
    require("PERF_SUMMARY" in HARNESS,
            "A/B harness no longer consumes process-local PERF_SUMMARY evidence")

GENERATOR_PATH = ROOT / "tools" / "generate_f32_corpus.py"
require(GENERATOR_PATH.is_file(),
        "runner-independent F3.2 fallback corpus generator is missing")
if GENERATOR_PATH.is_file():
    GENERATOR = GENERATOR_PATH.read_text(encoding="utf-8")
    try:
        compile(GENERATOR, str(GENERATOR_PATH), "exec")
    except SyntaxError as error:
        require(False, f"F3.2 corpus generator has invalid Python syntax: {error}")
    require('6000' in GENERATOR and '4000' in GENERATOR and
            '02_large.png' in GENERATOR and 'icc_profile' in GENERATOR,
            "F3.2 fallback corpus no longer covers large raster + embedded ICC")

INTERACTIVE_RUNNER_PATH = ROOT / "tools" / "run_f32_interactive.ps1"
require(INTERACTIVE_RUNNER_PATH.is_file(),
        "interactive F3.2 desktop runner is missing")
if INTERACTIVE_RUNNER_PATH.is_file():
    INTERACTIVE_RUNNER = INTERACTIVE_RUNNER_PATH.read_text(encoding="utf-8")
    require("Session-0 GitHub runner service" in INTERACTIVE_RUNNER,
            "interactive F3.2 runner no longer rejects Session-0 service execution")
    require("benchmark_direct_ab.py" in INTERACTIVE_RUNNER and
            "benchmark_navigation_sla.py" in INTERACTIVE_RUNNER,
            "interactive F3.2 runner no longer executes both required harnesses")

WORKFLOW = (ROOT / ".github" / "workflows" / "qiewer-windows-gate.yml").read_text(encoding="utf-8")
require("F3.2 real-machine Direct-Native A/B (temporary PR59 evidence)" not in WORKFLOW and
        "F3.2 navigation first-frame SLA (temporary PR59 evidence)" not in WORKFLOW,
        "interactive desktop F3.2 profiling leaked back into the Session-0 Windows Gate")

if FAILURES:
    print("DIRECT-NATIVE BENCHMARK CONTRACT FAILED:", *FAILURES, sep="\n- ")
    raise SystemExit(1)

print("DIRECT-NATIVE BENCHMARK CONTRACT: PASS")
