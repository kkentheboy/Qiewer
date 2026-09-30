#!/usr/bin/env python3
"""Regression contract for AdvancedPreviewHost external-budget shutdown."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def fail(message: str) -> None:
    raise AssertionError(message)


def between(text: str, start: str, end: str) -> str:
    first = text.find(start)
    if first < 0:
        fail(f"missing start marker: {start}")
    last = text.find(end, first + len(start))
    if last < 0:
        fail(f"missing end marker: {end}")
    return text[first:last]


host_cpp = (ROOT / "src/advanced_preview_host.cpp").read_text(encoding="utf-8-sig")
host_h = (ROOT / "src/advanced_preview_host.h").read_text(encoding="utf-8-sig")
main = (ROOT / "src/main.cpp").read_text(encoding="utf-8-sig")
chrome = (ROOT / "src/viewer_app_chrome.inc").read_text(encoding="utf-8-sig")
bridge = (ROOT / "src/ipc/model_worker_preview_bridge.h").read_text(encoding="utf-8-sig")

shutdown = between(
    host_cpp,
    "void AdvancedPreviewHost::Shutdown() noexcept {",
    "void AdvancedPreviewHost::OnCurrentFileChanged",
)
detach = shutdown.find("bridge_.BindResourceBudget(nullptr);")
if detach < 0:
    fail("AdvancedPreviewHost::Shutdown must explicitly detach its external resource budget")
if detach < shutdown.find("if (worker_.joinable()) worker_.join()"):
    fail("external budget must remain bound until the preview worker has joined")
if detach > shutdown.find("if (owner_ && completionMessage_ != 0u)"):
    fail("external budget must detach before owner-window message cleanup")

if "~ModelWorkerPreviewBridge()" not in bridge or "BindResourceBudget(nullptr);" not in bridge:
    fail("bridge destruction fallback must retain its null-budget detach")

budget_member = main.find("fasticc::ResourceBudgetCoordinator resourceBudgetCoordinator_")
host_member = main.find("fasticc::AdvancedPreviewHost advancedPreviewHost_")
if budget_member < 0 or host_member < 0 or budget_member > host_member:
    fail("ViewerApp coordinator must precede AdvancedPreviewHost as a destruction-order backstop")
if "fasticc::ResourceBudgetCoordinator resourceBudgetCoordinator_" in chrome:
    fail("ViewerApp coordinator must not be physically declared after AdvancedPreviewHost")
if "advancedPreviewHost_.Shutdown();" not in main:
    fail("ViewerApp teardown must explicitly shut down AdvancedPreviewHost")

if host_h.find("ResourceBudgetCoordinator resourceBudgetCoordinator_") > host_h.find("ModelWorkerPreviewBridge bridge_"):
    fail("host-owned default coordinator must outlive its bridge")

print("Advanced preview external budget shutdown contract: PASS")
