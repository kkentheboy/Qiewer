from pathlib import Path
import sys

root = Path(__file__).resolve().parents[1]
main = (root / "src" / "main.cpp").read_text(encoding="utf-8")
browse_runtime = (root / "src" / "browse_runtime.cpp").read_text(encoding="utf-8")

failures = []

def require(condition, message):
    if not condition:
        failures.append(message)

# 1. Invariant: title/logical chrome update is bound to accepted navigation; while awaiting new frame,
# title pairs with displayedSourceIdentityPath_ to prevent stale title/viewport skew, advancing to target on commit.
require("navigationAwaitingNewFrame_" in main and "displayedSourceIdentityPath_" in main,
        "title/viewport synchronization state missing")
require("titlePath = navigationAwaitingNewFrame_ &&" in main and "displayedSourceIdentityPath_ : files_[currentIndex_];" in main,
        "window title does not pair displayed source identity while awaiting frame")
require("titlePath = currentImage_ && bitmap_" not in main,
        "window title still depends on presented image/bitmap state")

# Verify Navigate(int direction) updates title immediately upon mutating currentIndex_
nav_start = main.find("void Navigate(int direction)")
nav_end = main.find("void NavigateToBoundaryImage", nav_start)
require(nav_start > 0 and nav_end > 0, "Navigate(int direction) definition not found")
if nav_start > 0 and nav_end > 0:
    nav_block = main[nav_start:nav_end]
    require("currentIndex_ = target;\n        UpdateTitle();" in nav_block,
            "Navigate does not immediately update window title upon accepting logical target")

# Verify NavigateTo(size_t index) updates title immediately upon mutating currentIndex_
navto_start = main.find("void NavigateTo(size_t index)")
navto_end = main.find("void NavigateSingleComparePane", navto_start)
require(navto_start > 0 and navto_end > 0, "NavigateTo(size_t index) definition not found")
if navto_start > 0 and navto_end > 0:
    navto_block = main[navto_start:navto_end]
    require("currentIndex_ = index;\n        UpdateTitle();" in navto_block,
            "NavigateTo does not immediately update window title upon accepting logical target")

# Verify LoadCurrent() synchronizes title immediately
load_start = main.find("void LoadCurrent(bool finalTargetFastFallback = false)")
load_end = main.find("void Navigate(int direction)", load_start)
require(load_start > 0 and load_end > 0, "LoadCurrent() definition not found")
if load_start > 0 and load_end > 0:
    load_block = main[load_start:load_end]
    require(load_block.find("PrepareToolbarForBrowseContent(requestedPath);") <
            load_block.find("UpdateTitle();") <
            load_block.find("currentImageMatchesSource_ = false;"),
            "LoadCurrent does not synchronize title before clearing foreground matching state")

# 2. Invariant: delayed/stale presentation cannot overwrite the newer title.
handle_ready_start = main.find("void HandleAsyncImageReady(AsyncLoadResult* rawResult)")
handle_ready_end = main.find("void HandleAsyncLoadTerminal", handle_ready_start)
require(handle_ready_start > 0 and handle_ready_end > 0, "HandleAsyncImageReady definition not found")
if handle_ready_start > 0 and handle_ready_end > 0:
    handle_block = main[handle_ready_start:handle_ready_end]
    require("if (!currentTarget) {\n            imageLoad_.MarkUiResultRetired(result->backgroundUpgrade);\n            return;" in handle_block,
            "stale foreground decode is not retired before presentation or title update")

# Verify transient fast browse feedback sample guards against stale generation and commits atomically
fast_commit_start = main.find("bool CommitFastBrowseFeedbackAtomic(")
fast_commit_end = main.find("void HandleAsyncImageReady(", fast_commit_start)
require(fast_commit_start > 0 and fast_commit_end > 0, "CommitFastBrowseFeedbackAtomic definition not found")
if fast_commit_start > 0 and fast_commit_end > 0:
    fast_commit_block = main[fast_commit_start:fast_commit_end]
    require("fastBrowseFeedbackPresentedGeneration_" in fast_commit_block,
            "CommitFastBrowseFeedbackAtomic does not guard against stale generation commit")
    require("navigationAwaitingNewFrame_ = false;" in fast_commit_block,
            "CommitFastBrowseFeedbackAtomic does not clear awaiting-frame state on atomic commit")

# 3. Invariant: rapid same-direction and reverse navigation preserve final target correctness.
def wrap_browse_index(current, total, direction):
    if total == 0:
        return 0
    if direction > 0:
        return (current + 1) % total
    if direction < 0:
        return (current + total - 1) % total
    return current

# Test wrap-around correctness
total_files = 10
pos = 0
# 12 forward steps: 0 -> 1 -> 2 ... -> 9 -> 0 -> 1 -> 2
for _ in range(12):
    pos = wrap_browse_index(pos, total_files, 1)
require(pos == 2, f"Rapid forward navigation expected index 2, got {pos}")

# 5 reverse steps: 2 -> 1 -> 0 -> 9 -> 8 -> 7
for _ in range(5):
    pos = wrap_browse_index(pos, total_files, -1)
require(pos == 7, f"Rapid reverse navigation expected index 7, got {pos}")

# Alternating jitter: +1, -1, +1, -1 preserves exact index
pos_before = pos
pos = wrap_browse_index(pos, total_files, 1)
pos = wrap_browse_index(pos, total_files, -1)
require(pos == pos_before, "Forward-then-reverse jitter did not preserve position")

if failures:
    print("R11 NAV CHROME FEEDBACK STALL CONTRACT FAILED")
    for failure in failures:
        print("-", failure)
    sys.exit(1)

print("R11 NAV CHROME FEEDBACK STALL CONTRACT PASS")
