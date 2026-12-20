from pathlib import Path
import sys


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT.parents[1] / 'tools'))
from viewer_app_source import read_source_with_includes

DOC = (ROOT / "src" / "ai_element_document.cpp").read_text(encoding="utf-8", errors="replace")
DOC_H = (ROOT / "src" / "ai_element_document.h").read_text(encoding="utf-8", errors="replace")
WORKER_H = (ROOT / "src" / "ai_element_worker.h").read_text(encoding="utf-8", errors="replace")
WORKER = (ROOT / "src" / "ai_element_worker.cpp").read_text(encoding="utf-8", errors="replace")
UI = read_source_with_includes("src/ai_element_edit_window.cpp", ROOT)


def require(condition, message):
    if not condition:
        raise AssertionError(message)


save_png = DOC[DOC.index("bool AiElementDocument::SavePng") : DOC.index("bool AiElementDocument::SaveSelectionPng")]
require("DeleteFileW" not in save_png, "SavePng still deletes an output path after an encoder failure")
for token in (
    "CREATE_NEW",
    "FileHandleStream",
    "InitializeFromIStream(fileStream)",
    "QueryFileHandleIdentity(creator.value)",
    "FlushFileBuffers(creator.value)",
    "FileCommitTransaction::ReplaceSource",
    "FileCommitTransaction::PublishNew",
    "RetainOwnedStageIfPresent",
    "RetainUnknownStage",
):
    require(token in save_png, f"AI PNG publication token missing: {token}")
require("AiExportTarget" in DOC_H and "AiExportFileResult" in DOC_H,
        "AI document API does not carry an identity-bound export target/result")
require("SaveSelectionPng(pageIndex, ids, dpi, target" in WORKER,
        "AI worker does not pass the identity-bound target to the document")
require("AiExportTarget" in WORKER_H and "AiExportMailbox" in WORKER_H,
        "AI worker API does not expose the main export target/mailbox contracts")

for token in (
    "CaptureProtectedFileIdentity",
    "SourceIdentityStillCurrent",
    "FileIdentityQuerySite::Ui",
    "expectedIdentity",
    "导出目标与当前 AI 源文件是同一个文件，已拒绝覆盖",
):
    require(token in UI, f"AI PNG UI identity contract missing: {token}")
require("->Take(id)" in UI and "->TakeOldest()" in UI and
        "delete reinterpret_cast<detail::AiExportResult*" not in UI,
        "AI export completion still uses an owning raw-pointer message transport")

print("AI PNG export commit contract: OK")
