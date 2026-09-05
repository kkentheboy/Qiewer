from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
PLAYBACK_H = (ROOT / "src/playback_ticker.h").read_text(encoding="utf-8")
PLAYBACK_CPP = (ROOT / "src/playback_ticker.cpp").read_text(encoding="utf-8")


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


needs = function_body(MAIN, "UiFeedbackNeedsTicks")
ensure = function_body(MAIN, "EnsureUiFeedbackTickerRunning")
stop_if_idle = function_body(MAIN, "StopUiFeedbackTickerIfIdle")
advance = function_body(MAIN, "AdvanceUiFeedbackFrame")

shared_clients = (
    "processingIndicatorActive_",
    "processingIndicatorFinishing_",
    "toolbarAnimator_",
    "rightLoopAnimationActive_",
    "edgeComparePreviewAnimating_",
    "edgeCompareCommitFadeActive_",
    "temporaryGroupAnimationActive_",
    "temporaryGroupGapAnimationActive_",
)
for token in shared_clients:
    assert token in needs, f"{token} must participate in the sole shared ticker demand authority"

assert "UiFeedbackNeedsTicks()" in ensure
assert "sharedHighResolutionUiTicker_" in ensure
assert "SetTimer(" in ensure, "Win32 timer must remain the bounded fallback wake source"
assert "UiFeedbackNeedsTicks()" in stop_if_idle
assert "sharedHighResolutionUiTicker_.Stop()" in stop_if_idle
assert "KillTimer(" in stop_if_idle

for token in (
    "processingIndicatorActive_",
    "processingIndicatorFinishing_",
    "toolbarAnimator_",
    "TickRightLoopAnimation",
    "TickEdgeCompareAnimations",
    "TickTemporaryGroupAnimation",
):
    assert token in advance, f"{token} must advance through the single frame dispatcher"
assert "StopUiFeedbackTickerIfIdle()" in advance or "EnsureUiFeedbackTickerRunning()" in advance

assert MAIN.count("AdvanceUiFeedbackFrame(") >= 3, "definition + high-res + Win32 fallback dispatch required"

processing = function_body(MAIN, "SetProcessingIndicatorActive")
assert "EnsureUiFeedbackTickerRunning()" in processing or "StopUiFeedbackTickerIfIdle()" in processing
assert "sharedHighResolutionUiTicker_.Stop()" not in processing
assert "KillTimer(" not in processing

assert "IsAsyncCommitCurrent(" in MAIN
assert "IsAsyncFailureCurrent(" in MAIN

playback = PLAYBACK_H + "\n" + PLAYBACK_CPP
assert "PlaybackTickerScheduler" in playback
assert "UiFeedback" not in playback
assert "PlaybackTickerScheduler" not in needs
assert "PlaybackTickerScheduler" not in ensure
assert "PlaybackTickerScheduler" not in stop_if_idle

print("PASS: shared UI feedback ticker has one demand authority, safe ownership/re-arm, unified dispatch, and playback isolation")
