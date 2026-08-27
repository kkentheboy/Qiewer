#!/usr/bin/env python3
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8")
SETTINGS = (ROOT / "src" / "settings.cpp").read_text(encoding="utf-8")
THUMBNAIL = (ROOT / "thumbnail" / "QiewerThumbnail.cpp").read_text(encoding="utf-8")
COMPARE_RUNTIME = (ROOT / "src" / "compare_session_runtime.h").read_text(encoding="utf-8")


def need(condition, message):
    if not condition:
        raise SystemExit("FAIL: " + message)

# The retired compare temporary pool must not survive in runtime/help text.
for dead in ("ComparePoolItem", "comparePoolItems_", "comparePoolSession_", "ComparePoolRect()", "DrawComparePool()", "对比临时区"):
    need(dead not in MAIN and dead not in SETTINGS, f"retired compare-pool token remains: {dead}")

# Version display is a derived view of the active source family, not a session collection.
for token, source in (
    ("struct CompareVersionItem", COMPARE_RUNTIME),
    ("bool CompareVersionStripVisible() const noexcept", MAIN),
    ("void RebuildCompareVersionStrip(const std::wstring& sourcePath)", MAIN),
    ("compareSession_.PrefixRuleActive() && compareSession_.VersionStripActive()", MAIN),
    ("compareSession_.VersionItems().size() >= 2u", MAIN),
    ("fasticc::SameCompareFamily(sourceDescriptor, descriptor)", MAIN),
    ("QueueCompareVersionStripPrefetch()", MAIN),
    ("void ClearCompareVersionStrip()", MAIN),
):
    need(token in source, f"version-strip runtime missing: {token}")
# Documents/models are not members of the image-version strip.
need("if (fasticc::IsPdfDocumentPath(path)) return;" in MAIN, "PDF can leak into version strip")
need("qiewer::integration::BrowseRoute::ModelPlaceholder" in MAIN, "model filter missing from version strip")

# No-suffix item and pane label are both called 原图.
need('if (!descriptor.explicitVariant) return L"原图";' in MAIN, "no-suffix strip item is not 原图")
need('CompareVersionDisplayLabel(\n                            familyDescriptor' in MAIN and
     'role = paneLetter + L"_" + version;' in MAIN,
     "compare pane role does not use the detected version label")

# Replacement is drag/drop only. A click may select/highlight but must not mutate a pane.
interaction = re.search(r"bool EndCompareVersionStripInteraction\(int x, int y\) \{(.*?)\n    \}\n\n", MAIN, re.S)
need(interaction is not None, "version-strip interaction handler missing")
body = interaction.group(1)
need("if (!dragged)" in body and "ActivateCompareVersionItemInPane(index, dropped);" in body,
     "version strip does not separate click from drag replacement")
need(body.index("if (!dragged)") < body.index("ActivateCompareVersionItemInPane(index, dropped);"),
     "plain click can replace a pane")

# Loading/shell additions no longer append to a hidden candidate pool.
need("void RefreshCompareVersionStripAfterPaneLoad(const ImageLoadSource& source)" in MAIN,
     "pane-load version refresh missing")
refresh = re.search(r"void RefreshCompareVersionStripAfterPaneLoad\(.*?\n    \}", MAIN, re.S)
need(refresh is not None and "RebuildCompareVersionStrip(original);" in refresh.group(0),
     "pane load does not derive strip from current original family")
need("compareVersionStripItems_.push_back" not in refresh.group(0),
     "pane load still accumulates a hidden compare pool")

# Visible Compare is four panes maximum now. Explorer dispatch follows the same bound.
need("constexpr std::size_t kStartupCompareMaximumItems = 4u;" in MAIN,
     "startup compare is not limited to four visible panes")
need("paths.size() < 4u" in THUMBNAIL, "Explorer Compare still collects hidden >4 items")

# Help explains the new product model.
for text in (
    "版本展示区",
    "只有识别到同一原图的版本对比时才显示",
    "底部工具栏上方列出当前原图组的全部图片版本",
    "不保存临时会话素材",
    "无版本后缀的文件显示为“原图”",
    "拖到目标分栏并松开",
):
    need(text in SETTINGS, f"help missing version-strip rule: {text}")

# Rebuilding/removing the derived strip must terminate only strip-owned pointer capture.
for token in (
    "void CancelCompareVersionStripPointerInteraction(bool releaseCapture)",
    "const bool ownedCapture = compareVersionStripPressedIndex_.has_value() || compareVersionStripDragging_;",
    "if (releaseCapture && ownedCapture && GetCapture() == hwnd_) ReleaseCapture();",
    "CancelCompareVersionStripPointerInteraction(true);",
):
    need(token in MAIN, f"version-strip pointer cleanup missing: {token}")

# Clearing/swapping pane content must not leave an interaction proxy from the previous file.
clear_role = re.search(r"void ClearCompareRoleContent\(CompareRole role\) \{(.*?)\n    \}\n\n    void SwapCompareRoleContent", MAIN, re.S)
need(clear_role is not None, "compare role clear handler missing")
clear_body = clear_role.group(1)
need("SafeRelease(compareSession_.InteractiveProxyBitmap()[index]);" in clear_body and
     "compareSession_.ClearInteractiveProxyImage(index);" in clear_body,
     "clearing compare pane leaves stale interactive proxy")
need("compareSession_.InvalidateLoadAndUpgrade(index);" in clear_body,
     "clearing compare pane does not cancel stale async gates")

swap_role = re.search(r"void SwapCompareRoleContent\(CompareRole first, CompareRole second\) \{(.*?)\n    \}\n\n    void ActivateCompareVersionItemInPane", MAIN, re.S)
need(swap_role is not None, "compare role swap handler missing")
swap_body = swap_role.group(1)
need("compareSession_.SwapInteractiveProxyImages(a, b);" in swap_body and
     "std::swap(compareSession_.InteractiveProxyBitmap()[a], compareSession_.InteractiveProxyBitmap()[b]);" in swap_body,
     "version drag swap can cross-wire stale interactive proxies")
for dead_swap in (
    "std::swap(compareZoomFactor_[a], compareZoomFactor_[b]);",
    "std::swap(compareCenterU_[a], compareCenterU_[b]);",
    "std::swap(compareCenterV_[a], compareCenterV_[b]);",
):
    need(dead_swap not in swap_body, "version drag incorrectly swaps pane-local viewport transform")
need("compareSession_.InvalidateLoadAndUpgrade(a);" in swap_body and
     "compareSession_.InvalidateLoadAndUpgrade(b);" in swap_body,
     "version drag swap leaves old detail upgrades alive")

# Manual/dragged same-family comparisons must activate the display just like startup/shell paths.
ready = re.search(r"void HandleCompareImageReady\(CompareAsyncResult\* rawResult\) \{(.*?)\n    \}\n\n    void QueueComparePaneUpgrade", MAIN, re.S)
need(ready is not None, "compare ready handler missing")
ready_body = ready.group(1)
need("!compareSession_.PrefixRuleActive()" in ready_body and
     "fasticc::SameCompareFamily(" in ready_body and
     "ActivatePrefixCompareRule(originalPath);" in ready_body,
     "manual same-family pane load does not activate version display")

# Plain numeric suffix versions must remain distinguishable in the strip (photo_1/photo_2).
COMPARE_FAMILY = (ROOT / "src" / "compare_family.cpp").read_text(encoding="utf-8")
need("!previous.empty() && IsVersionNumberToken(Lower(previous))" in COMPARE_FAMILY,
     "numeric version labels can collapse to the same base filename")

print("PASS: compare version display strip contract")
