from pathlib import Path
import re

PATH = Path("src/main.cpp")
raw = PATH.read_bytes()
text = raw.decode("utf-8")
newline = "\r\n" if raw.count(b"\r\n") > raw.count(b"\n") // 2 else "\n"


def function_span(source: str, signature: str) -> tuple[int, int, str]:
    start = source.find(signature)
    if start < 0:
        raise RuntimeError(f"missing signature: {signature}")
    brace = source.find("{", start + len(signature))
    if brace < 0:
        raise RuntimeError(f"missing opening brace: {signature}")
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return start, index + 1, source[start:index + 1]
    raise RuntimeError(f"unterminated function: {signature}")


refresh_signature = "void RefreshUiFeedbackTicker()"
refresh_start, refresh_end, old_refresh = function_span(text, refresh_signature)
for token in (
    "FinalizeExpiredNavigationFeedback();",
    "UiFeedbackNeedsTicks() && WindowCanAnimateUiFeedback()",
    "uiFeedbackTicker_.Stop();",
    "KillTimer(hwnd_, kUiFeedbackTimerId);",
    "uiFeedbackTicker_.Start(hwnd_, kMessageUiFeedbackTick, interval)",
    "SetTimer(hwnd_, kUiFeedbackTimerId, interval, nullptr);",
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
replacement = newline.join(replacement_lines)
text = text[:refresh_start] + replacement + text[refresh_end:]

advance_pattern = re.compile(
    r"void\s+AdvanceUiFeedbackAnimation\s*\(\s*\)\s*\{\s*"
    r"const\s+ULONGLONG\s+now\s*=\s*GetTickCount64\s*\(\s*\)\s*;",
    re.S,
)
text, definition_count = advance_pattern.subn(
    "void AdvanceUiFeedbackFrame(ULONGLONG now) {", text, count=1)
if definition_count != 1:
    raise RuntimeError(f"expected one AdvanceUiFeedbackAnimation definition, got {definition_count}")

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
    "void AdvanceUiFeedbackFrame(ULONGLONG now)",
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
