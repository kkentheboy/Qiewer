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
refresh = function_body(MAIN, "RefreshUiFeedbackTicker")
advance = function_body(MAIN, "AdvanceUiFeedbackFrame")

# This existing predicate is the only client-demand authority. Keep the real
# current client names locked so a later refactor cannot silently lose one.
shared_clients = (
    "processingProgress_.active",
    "toolbarAutoHideAnimating_",
    "rightLoopSelectionVeilFading_",
    "temporaryGroupAnimationActive_",
    "temporaryGroupGapAnimationActive_",
    "edgeComparePreviewAnimating_",
    "edgeCompareCommitFadeActive_",
    "NavigationFeedbackNeedsTicks()",
)
for token in shared_clients:
    assert token in needs, f"{token} must participate in UiFeedbackNeedsTicks"

# Start/re-arm is centralized. Bind the contract to the actual existing ticker
# API/state names so a source transform cannot pass while being uncompilable.
for token in (
    "UiFeedbackNeedsTicks()",
    "WindowCanAnimateUiFeedback()",
    "UiFeedbackTickIntervalMs()",
    "uiFeedbackTicker_.Running()",
    "uiFeedbackTimerArmed_",
    "uiFeedbackLastAdvanceAt_",
    "kUiFeedbackTimerId",
    "SetTimer(",
):
    assert token in ensure, token
assert "StopUiFeedbackTickerIfIdle()" in ensure
assert "DesiredUiFeedbackIntervalMs" not in MAIN
assert "lastUiFeedbackAdvanceMs_" not in MAIN
assert "uiFeedbackTicker_.running()" not in MAIN

# A client finishing must not globally stop another active client. Stop is
# legal only after re-checking the complete shared demand authority. Both the
# high-resolution source and Win32 fallback must release their ownership state.
assert "UiFeedbackNeedsTicks()" in stop_if_idle
assert "WindowCanAnimateUiFeedback()" in stop_if_idle
assert "uiFeedbackTicker_.Stop()" in stop_if_idle
assert "uiFeedbackTimerArmed_" in stop_if_idle
assert "uiFeedbackLastAdvanceAt_" in stop_if_idle
assert "KillTimer(" in stop_if_idle
assert re.search(r"UiFeedbackNeedsTicks\(\).*?return", stop_if_idle, re.S), \
    "StopUiFeedbackTickerIfIdle must retain the wake source while any client still needs ticks"

# Compatibility call sites may keep RefreshUiFeedbackTicker, but it delegates
# ownership instead of directly killing a shared wake source.
assert "EnsureUiFeedbackTickerRunning()" in refresh
assert "StopUiFeedbackTickerIfIdle()" in refresh
assert "uiFeedbackTicker_.Stop()" not in refresh
assert "KillTimer(" not in refresh

# Both wake paths feed one frame dispatcher with an explicit timestamp.
assert re.search(r"AdvanceUiFeedbackFrame\s*\(\s*ULONGLONG\s+\w+\s*\)", MAIN)
assert MAIN.count("AdvanceUiFeedbackFrame(") >= 3, \
    "definition + high-resolution dispatch + Win32 fallback dispatch required"
assert MAIN.count("AdvanceUiFeedbackAnimation();") == 0
assert MAIN.count("AdvanceUiFeedbackFrame(GetTickCount64());") >= 2
for token in (
    "processingProgress_",
    "toolbarAutoHideAnimating_",
    "rightLoopSelectionVeilFading_",
    "temporaryGroupAnimationActive_",
    "edgeComparePreviewAnimating_",
):
    assert token in advance, f"{token} must advance through the shared frame dispatcher"
assert "RefreshUiFeedbackTicker()" in advance or "StopUiFeedbackTickerIfIdle()" in advance

# Processing completion is a finishing animation, not immediate loss of ticker
# ownership; cancelling may refresh demand but cannot directly kill the ticker.
end_processing = function_body(MAIN, "EndProcessingProgress")
cancel_processing = function_body(MAIN, "CancelProcessingProgress")
assert "processingProgress_.finishing = true" in end_processing
assert "RefreshUiFeedbackTicker()" in end_processing or "EnsureUiFeedbackTickerRunning()" in end_processing
for body in (end_processing, cancel_processing):
    assert "uiFeedbackTicker_.Stop()" not in body
    assert "KillTimer(" not in body

# GIF/APNG/sequence playback keeps its independent scheduler architecture.
playback = PLAYBACK_H + "\n" + PLAYBACK_CPP
assert "PlaybackTickerScheduler" in playback
assert "UiFeedback" not in playback
assert "PlaybackTickerScheduler" not in needs
assert "PlaybackTickerScheduler" not in ensure
assert "PlaybackTickerScheduler" not in stop_if_idle

print("PASS: shared UI feedback ticker has one demand authority, safe ownership/re-arm, unified dispatch, and playback isolation")
