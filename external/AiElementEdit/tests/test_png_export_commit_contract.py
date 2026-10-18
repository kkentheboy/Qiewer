from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
DOC = (ROOT / "src" / "ai_element_document.cpp").read_text(encoding="utf-8", errors="replace")
WORKER_H = (ROOT / "src" / "ai_element_worker.h").read_text(encoding="utf-8", errors="replace")
WORKER = (ROOT / "src" / "ai_element_worker.cpp").read_text(encoding="utf-8", errors="replace")
UI = (ROOT / "src" / "ai_element_edit_window.cpp").read_text(encoding="utf-8", errors="replace")


def require(condition, message):
    if not condition:
        raise AssertionError(message)


# SavePng is called with a request-owned sibling stage. It must not perform a
# path-based cleanup that could ever resolve to the user's final destination.
save_png = DOC[DOC.index("bool AiElementDocument::SavePng") : DOC.index("bool AiElementDocument::SaveSelectionPng")]
require("DeleteFileW" not in save_png, "SavePng still deletes an output path after an encoder failure")

# The worker creates an exclusive sibling, rechecks the authorization at its
# entry and before publication, and delegates final ownership to the shared
# object-bound transaction helper.
for token in (
    "CREATE_NEW",
    "CleanupOwnedPngStage",
    "QueryFileIdentity",
    "SameFileIdentity",
    "FileCommitTransaction::ReplaceSource",
    "FileCommitTransaction::PublishNew",
    "targetIdentity",
    "targetExists",
):
    require(token in WORKER, f"AI PNG export transaction token missing: {token}")
require("stage->path" in WORKER and "SaveSelectionPng(pageIndex, ids, dpi, stage->path" in WORKER,
        "PNG encoder is not directed to the request-owned stage")
require("if (!CleanupOwnedPngStage(*stage)) AppendStagePath(error, stage->path)" in WORKER,
        "retained stage diagnostics are missing after publication failure")

# UI captures the source and selected destination identities before enqueueing
# the worker, and rejects the source object or a physical alias.
for token in (
    "CaptureSourceExportAuthorization",
    "CaptureExportAuthorization",
    "FileIdentityQuerySite::Ui",
    "不能将 AI 元素导出到源文件或其物理别名",
    "std::move(authorization)",
):
    require(token in UI, f"AI PNG UI authorization token missing: {token}")
require("AiExportAuthorization" in WORKER_H and "sourceIdentity" in WORKER_H and
        "targetIdentity" in WORKER_H,
        "worker export request does not carry source/target physical identities")

print("AI PNG export commit contract: OK")
