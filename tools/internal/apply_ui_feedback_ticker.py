from pathlib import Path
import re

PATH = Path("src/main.cpp")
raw = PATH.read_bytes()
text = raw.decode("utf-8")
newline = "\r\n" if raw.count(b"\r\n") > raw.count(b"\n") // 2 else "\n"


def function_span(source: str, signature_pattern: str) -> tuple[int, int, str]:
    match = re.search(signature_pattern, source, re.S)
    if not match:
        raise RuntimeError(f"missing signature pattern: {signature_pattern}")
    start = match.start()
    brace = source.find("{", match.end())
    if brace < 0:
        raise RuntimeError(f"missing opening brace: {signature_pattern}")
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return start, index + 1, source[start:index + 1]
    raise RuntimeError(f"unterminated function: {signature_pattern}")


refresh_start, refresh_end, old_refresh = function_span(
    text, r"\bvoid\s+RefreshUiFeedbackTicker\s*\(\s*\)")
for token in (
    "FinalizeExpiredNavigationFeedback();",
    "UiFeedbackNeedsTicks() && WindowCanAnimateUiFeedback()",
    "uiFeedbackTicker_.Stop();",
    "KillTimer(hwnd_, kUiFeedbackTimerId);",
    "uiFeedbackTicker_.Start(hwnd_, kMessageUiFeedbackTick, interval)",
    "SetTimer(",
    "kUiFeedbackTimerId",
):
    if token not in old_refresh:
        raise RuntimeError(f"unexpected RefreshUiFeedbackTicker base; missing {token}")

replacement_lines = [
    "void StopUiFeedbackTickerIfIdle() {",
    "    if (!hwnd_) return;",
    "    if (!shuttingDown_ && UiFeedbackNeedsTicks() && WindowCanAnimateUiFeedback()) return;",
    "    uiFeedbackTicker_.Stop();",
    "    KillTimer(hwnd_, kUiFeedbackTimerId);",
    "    uiFeedbackTickerIntervalMs_ = 0u;",
    "    lastUiFeedbackAdvanceMs_ = 0ull;",
    "}",
    "",
    "void EnsureUiFeedbackTickerRunning() {",
    "    if (!hwnd_) return;",
    "    if (shuttingDown_) {",
    "        StopUiFeedbackTickerIfIdle();",
    "        return;",
    "    }",
    "    FinalizeExpiredNavigationFeedback();",
    "    if (!UiFeedbackNeedsTicks() || !WindowCanAnimateUiFeedback()) {",
    "        StopUiFeedbackTickerIfIdle();",
    "        return;",
    "    }",
    "    const UINT interval = DesiredUiFeedbackIntervalMs();",
    "    if (interval != uiFeedbackTickerIntervalMs_) {",
    "        uiFeedbackTicker_.Stop();",
    "        KillTimer(hwnd_, kUiFeedbackTimerId);",
    "        uiFeedbackTickerIntervalMs_ = interval;",
    "    }",
    "    if (uiFeedbackTicker_.running()) {",
    "        KillTimer(hwnd_, kUiFeedbackTimerId);",
    "        return;",
    "    }",
    "    if (uiFeedbackTicker_.Start(hwnd_, kMessageUiFeedbackTick, interval)) {",
    "        KillTimer(hwnd_, kUiFeedbackTimerId);",
    "    } else {",
    "        SetTimer(hwnd_, kUiFeedbackTimerId, interval, nullptr);",
    "    }",
    "}",
    "",
    "void RefreshUiFeedbackTicker() {",
    "    if (!hwnd_) return;",
    "    if (!shuttingDown_ && UiFeedbackNeedsTicks() && WindowCanAnimateUiFeedback()) {",
    "        EnsureUiFeedbackTickerRunning();",
    "    } else {",
    "        StopUiFeedbackTickerIfIdle();",
    "    }",
    "}",
]
text = text[:refresh_start] + newline.join(replacement_lines) + text[refresh_end:]

advance_start, advance_end, old_advance = function_span(
    text, r"\bvoid\s+AdvanceUiFeedbackAnimation\s*\(\s*\)")
new_advance, header_count = re.subn(
    r"\bAdvanceUiFeedbackAnimation\s*\(\s*\)",
    "AdvanceUiFeedbackFrame(ULONGLONG now)",
    old_advance,
    count=1,
)
if header_count != 1:
    raise RuntimeError(f"expected one AdvanceUiFeedbackAnimation definition header, got {header_count}")
new_advance, clock_count = re.subn(
    r"\bconst\s+ULONGLONG\s+now\s*=\s*GetTickCount64\s*\(\s*\)\s*;",
    "",
    new_advance,
    count=1,
)
if clock_count != 1:
    raise RuntimeError(f"expected one frame-local GetTickCount64 initializer, got {clock_count}")
text = text[:advance_start] + new_advance + text[advance_end:]

old_call = "AdvanceUiFeedbackAnimation();"
call_count = text.count(old_call)
if call_count != 2:
    raise RuntimeError(f"expected exactly two UI feedback wake dispatch calls, got {call_count}")
text = text.replace(old_call, "AdvanceUiFeedbackFrame(GetTickCount64());")

if "AdvanceUiFeedbackAnimation" in text:
    raise RuntimeError("old UI feedback frame dispatcher reference remains")
for required in (
    "void EnsureUiFeedbackTickerRunning()",
    "void StopUiFeedbackTickerIfIdle()",
    "AdvanceUiFeedbackFrame(ULONGLONG now)",
    "processingProgress_.active",
    "toolbarAutoHideAnimating_",
    "rightLoopSelectionVeilFading_",
    "temporaryGroupAnimationActive_",
    "edgeComparePreviewAnimating_",
    "NavigationFeedbackNeedsTicks()",
):
    if required not in text:
        raise RuntimeError(f"post-transform invariant missing: {required}")

PATH.write_bytes(text.encode("utf-8"))
print("PASS: transformed shared UI feedback ticker ownership and unified frame dispatch")
