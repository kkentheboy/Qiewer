from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
errors = []


def read(rel):
    path = ROOT / rel
    if not path.is_file():
        errors.append(f"required source missing: {rel}")
        return ""
    return path.read_text(encoding="utf-8", errors="replace")


def check(cond, msg):
    if not cond:
        errors.append(msg)


release = read("build_release.bat")
cmake = read("external/AiElementEdit/CMakeLists.txt")
ui = read("external/AiElementEdit/src/ai_element_edit_window.cpp")
worker_h = read("external/AiElementEdit/src/ai_element_worker.h")
document_h = read("external/AiElementEdit/src/ai_element_document.h")

# The release entry point must keep this cheap workspace contract ahead of the
# expensive clean build. Restoring the helper must not silently remove the gate.
check("tools\\test_v499_ai_element_workspace_contract.py" in release,
      "release validation no longer invokes the AI element workspace contract")

# The existing Win32 workspace remains the single editor/UI/history authority.
for token in [
    "struct WorkspaceState",
    "std::vector<HistoryEntry> history;",
    "std::size_t historyCursor = 0;",
    "std::unique_ptr<detail::AiElementWorker> worker;",
    "void PushHistory(WorkspaceState& s, HistoryEntry entry)",
    "void Undo(WorkspaceState& s)",
    "void Redo(WorkspaceState& s)",
]:
    check(token in ui, f"AI workspace/history authority missing: {token}")

check("s.historyCursor = s.history.size();" in ui and
      "--s.historyCursor; ApplyHistoryEntry" in ui and
      "ApplyHistoryEntry(s, s.history[s.historyCursor], true); ++s.historyCursor" in ui,
      "AI workspace undo/redo cursor semantics changed")

# Late async results must not commit into a different workspace/page/render.
check("result->sessionGeneration != s->generation" in ui,
      "AI workspace no longer rejects stale session results")
check("result->pageIndex != s->pageIndex" in ui and
      "result->renderGeneration != s->previewGeneration" in ui,
      "AI preview commit gate no longer rejects stale page/render results")

# Closing must detach the HWND before joining the worker, keep the UI thread
# non-blocking, drain posted results, and report closure with the same generation.
check("auto worker = std::move(s->worker);" in ui and
      "worker->DetachTarget();" in ui and
      "std::thread([worker = std::move(worker)]() mutable { worker->Stop(); }).detach();" in ui,
      "AI workspace close path no longer detaches/reaps the worker off the UI thread")
check("DrainPostedWorkerResults(hwnd);" in ui and
      "kMessageAiEditClosed, static_cast<WPARAM>(s->generation)" in ui,
      "AI workspace close path no longer drains late results/reports its generation")

# PR09/PR10 shadows and retained rendering may optimize content/rendering, but
# they must not become a second UI/session/history authority.
check("NeutralDocument()" not in ui and "NeutralQiewerDocuments()" not in ui,
      "neutral shadow leaked into AI workspace authority")
check("AiRetainedScene" not in ui,
      "retained scene leaked into AI workspace/UI authority")

# Worker owns execution/cancellation and carries both session and render
# generations; it does not own a second UI history.
for token in [
    "class AiElementWorker final",
    "std::uint64_t sessionGeneration_ = 0;",
    "std::atomic<std::uint64_t> renderGeneration_{0};",
    "void CancelPreview();",
    "void CancelQueuedPreviews();",
    "void DetachTarget() noexcept;",
    "void Stop();",
]:
    check(token in worker_h, f"AI worker lifecycle/generation contract missing: {token}")
check("HistoryEntry" not in worker_h and "historyCursor" not in worker_h,
      "AI worker introduced a second edit-history authority")

# Mutations/rendering stay behind the existing AiElementDocument seam. The
# neutral/QiewerDocument shadow remains read-only; retained rendering keeps the
# exact PDFium implementation as semantic fallback.
for token in [
    "bool SetVisibility(",
    "bool SetAdjustment(",
    "bool SetFillColor(",
    "bool SetFillColors(",
    "bool TransformElements(",
    "bool RenderViewport(",
    "bool RenderViewportPdfiumLegacy(",
    "void EnsureNeutralShadow() const noexcept;",
    "void EnsureRetainedScene() const noexcept;",
]:
    check(token in document_h, f"AI document production seam missing: {token}")

check("QIEWER_AI_ELEMENT_DOCUMENT_LEGACY_IMPL" in cmake and
      "QiewerAiNeutralImportContract" in cmake and
      "QiewerAiRetainedRenderContract" in cmake,
      "AI neutral/retained fallback contracts are no longer registered")

if errors:
    print("V499 AI element workspace contract: FAILED")
    for error in errors:
        print(" -", error)
    sys.exit(1)

print("V499 AI element workspace contract: PASS")
