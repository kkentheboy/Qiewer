from pathlib import Path
import re
import subprocess

path = Path("src/main.cpp")
source = path.read_text(encoding="utf-8")

expected_base = "eee63856df02dd59205689277421aa614f84820b"
actual_base = subprocess.check_output(["git", "hash-object", str(path)], text=True).strip()
if actual_base != expected_base:
    raise SystemExit(f"main.cpp base drift: expected {expected_base}, got {actual_base}")


def replace_void_function_body(text: str, name: str, body: str) -> str:
    pattern = re.compile(rf"\bvoid\s+{re.escape(name)}\s*\(\s*\)\s*\{{")
    matches = list(pattern.finditer(text))
    if len(matches) != 1:
        raise SystemExit(f"expected one {name} definition, found {len(matches)}")
    start = text.find("{", matches[0].start())
    depth = 0
    end = None
    for index in range(start, len(text)):
        if text[index] == "{":
            depth += 1
        elif text[index] == "}":
            depth -= 1
            if depth == 0:
                end = index
                break
    if end is None:
        raise SystemExit(f"unterminated {name}")
    return text[:start] + body + text[end + 1:]


source = replace_void_function_body(source, "StopUiFeedbackTickerIfIdle", """{
        if (!hwnd_) return;
        if (!shuttingDown_.load(std::memory_order_acquire) &&
            UiFeedbackNeedsTicks() && WindowCanAnimateUiFeedback()) {
            return;
        }
        uiFeedbackTicker_.Stop();
        if (uiFeedbackTimerArmed_) {
            KillTimer(hwnd_, kUiFeedbackTimerId);
            uiFeedbackTimerArmed_ = false;
        }
        uiFeedbackTickerIntervalMs_ = 0u;
        uiFeedbackLastAdvanceAt_ = 0u;
    }""")

source = replace_void_function_body(source, "EnsureUiFeedbackTickerRunning", """{
        if (!hwnd_) return;
        if (shuttingDown_.load(std::memory_order_acquire)) {
            StopUiFeedbackTickerIfIdle();
            return;
        }
        FinalizeExpiredNavigationFeedback();
        if (!UiFeedbackNeedsTicks() || !WindowCanAnimateUiFeedback()) {
            StopUiFeedbackTickerIfIdle();
            return;
        }
        const UINT interval = UiFeedbackTickIntervalMs();
        if ((uiFeedbackTicker_.Running() || uiFeedbackTimerArmed_) &&
            uiFeedbackTickerIntervalMs_ != interval) {
            uiFeedbackTicker_.Stop();
            if (uiFeedbackTimerArmed_) {
                KillTimer(hwnd_, kUiFeedbackTimerId);
                uiFeedbackTimerArmed_ = false;
            }
        }
        if (!uiFeedbackTicker_.Running() && !uiFeedbackTimerArmed_) {
            if (!uiFeedbackTicker_.Start(hwnd_, kMessageUiFeedbackTick, interval)) {
                uiFeedbackTimerArmed_ =
                    SetTimer(hwnd_, kUiFeedbackTimerId, interval, nullptr) != 0u;
            }
            uiFeedbackTickerIntervalMs_ = interval;
            uiFeedbackLastAdvanceAt_ = 0u;
        }
    }""")

source = replace_void_function_body(source, "RefreshUiFeedbackTicker", """{
        if (!hwnd_) return;
        if (!shuttingDown_.load(std::memory_order_acquire) &&
            UiFeedbackNeedsTicks() && WindowCanAnimateUiFeedback()) {
            EnsureUiFeedbackTickerRunning();
        } else {
            StopUiFeedbackTickerIfIdle();
        }
    }""")

for forbidden in ("DesiredUiFeedbackIntervalMs", "lastUiFeedbackAdvanceMs_", "uiFeedbackTicker_.running()"):
    if forbidden in source:
        raise SystemExit(f"stale UI ticker API token remains: {forbidden}")

path.write_text(source, encoding="utf-8", newline="\n")
print("UI_TICKER_TARGET_BLOB=" + subprocess.check_output(["git", "hash-object", str(path)], text=True).strip())
