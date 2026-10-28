from __future__ import annotations

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]

CURRENT_DOCS = [
    "docs/QIEWER_ARCHITECTURE_STANDARD.md",
    "docs/QIEWER_OWNERSHIP_MATRIX.md",
    "docs/QIEWER_DATA_AND_COLOR_CONTRACT.md",
    "docs/QIEWER_RESOURCE_AND_ASYNC_RULES.md",
    "docs/QIEWER_DOCUMENT_MODEL.md",
    "docs/QIEWER_PROCESS_BOUNDARY.md",
    "docs/QIEWER_DEVELOPMENT_RULES.md",
]


def read(path: str) -> str:
    target = ROOT / path
    if not target.is_file():
        raise AssertionError(f"required architecture document missing: {path}")
    return target.read_text(encoding="utf-8-sig")


def require(text: str, tokens: list[str], label: str) -> None:
    missing = [token for token in tokens if token not in text]
    if missing:
        raise AssertionError(f"{label} missing required contract text: {missing}")


def main() -> int:
    docs = {path: read(path) for path in CURRENT_DOCS}
    agents = read("AGENTS.md")
    docs_index = read("docs/README.md")

    require(
        agents,
        [
            "Architecture First",
            "docs/QIEWER_ARCHITECTURE_STANDARD.md",
            "docs/README.md",
            "docs/history/",
            "缩略图视觉契约",
            "Shell 集成规则",
            "[self-hosted, Windows, X64]",
        ],
        "AGENTS.md",
    )
    require(
        docs_index,
        [
            "Current Authority",
            "Historical evidence",
            "docs/history/",
            "QIEWER_ARCHITECTURE_STANDARD.md",
            "WINDOWS_REAL_ACCEPTANCE.md",
        ],
        "docs/README.md",
    )

    architecture = docs["docs/QIEWER_ARCHITECTURE_STANDARD.md"]
    require(
        architecture,
        [
            "Current / Final Architecture Standard",
            "ViewerApp",
            "ViewerPipelineRuntime",
            "ImageLoadRuntime",
            "ImageCacheRuntime",
            "DocumentSession",
            "AdvancedPreviewHost",
            "Global Decode Scheduler",
            "Global CacheManager",
            "ordinary JPG/PNG",
        ],
        "architecture standard",
    )

    ownership = docs["docs/QIEWER_OWNERSHIP_MATRIX.md"]
    require(
        ownership,
        [
            "Current owner",
            "Generation authority",
            "Cancel authority",
            "Cache authority",
            "Shutdown owner",
            "Process location",
            "PdfSessionRuntime",
            "QiewerDocument",
            "ResourceBudgetCoordinator",
        ],
        "ownership matrix",
    )

    data = docs["docs/QIEWER_DATA_AND_COLOR_CONTRACT.md"]
    require(
        data,
        [
            "ImageSurface",
            "ImageRendition",
            "SurfaceView",
            "RegionRequest",
            "GenerationTag",
            "CpuOwned",
            "GpuDescriptor",
            "SharedDescriptor",
            "Source",
            "Working",
            "DisplayPrepared",
            "no-double-transform",
        ],
        "data/color contract",
    )

    async_rules = docs["docs/QIEWER_RESOURCE_AND_ASYNC_RULES.md"]
    require(
        async_rules,
        [
            "ResourceBudgetCoordinator",
            "RequestId",
            "GenerationTag",
            "Begin",
            "Cancel",
            "CanCommit",
            "Complete",
            "Shutdown",
            "PriorityClass",
            "Global CacheManager",
        ],
        "resource/async rules",
    )

    document = docs["docs/QIEWER_DOCUMENT_MODEL.md"]
    require(
        document,
        [
            "QiewerDocument",
            "DocumentSession",
            "using EditSession = DocumentSession",
            "EditWorkspaceRuntime",
            "IPsdBackend",
            "AI Import Normalizer",
            "BuildQiewerDocumentShadow",
            "Save Authority",
        ],
        "document model",
    )

    process = docs["docs/QIEWER_PROCESS_BOUNDARY.md"]
    require(
        process,
        [
            "protocol version **1.0**",
            "ResourceLease",
            "QiewerModelWorker.exe",
            "PdfSessionRuntime",
            "Windows.Data.Pdf",
            "PDFium",
            "AI",
            "Crash / restart",
        ],
        "process boundary",
    )

    development = docs["docs/QIEWER_DEVELOPMENT_RULES.md"]
    require(
        development,
        [
            "No second writable authority",
            "No Global Decode Scheduler",
            "No Global CacheManager",
            "Worker != Session Owner",
            "Adapter -> Shadow -> Gate -> Switch -> Fallback -> Delete old",
        ],
        "development rules",
    )

    for historical in (
        "docs/history/PHASE0_10_FINAL_AUDIT.md",
        "docs/history/PHASE0_10_MIGRATION_LEDGER.md",
    ):
        # Historical evidence may be retired independently of Current Authority.
        # If retained, it must still be labelled so it cannot masquerade as current.
        if not (ROOT / historical).is_file():
            continue
        text = read(historical)
        require(text, ["Historical", "Superseded"], historical)

    advanced = "\n".join(
        read(path)
        for path in (
            "external/QiewerAdvancedPreview/docs/MAINLINE_HANDOFF.md",
            "external/QiewerAdvancedPreview/docs/MERGE_GUIDE.md",
            "external/QiewerAdvancedPreview/docs/QIEWER_HOOK_POINTS.md",
        )
    )
    forbidden_advanced = [
        "QiewerPreviewBridge::",
        "Qiewer 4.5.91 hook map",
        "Qiewer_4.5.91_last_normal_rect_fix",
    ]
    leftovers = [token for token in forbidden_advanced if token in advanced]
    if leftovers:
        raise AssertionError(f"AdvancedPreview current docs contain stale integration API: {leftovers}")
    require(advanced, ["AdvancedPreviewHost", "ModelWorkerPreviewBridge", "QiewerModelWorker"], "AdvancedPreview docs")

    # Current docs may discuss forbidden *patterns*, but must not resurrect these
    # known retired concrete controller filenames as current owners.
    current_text = "\n".join(docs.values())
    retired_concrete = [
        "viewer_cache_controller",
        "viewer_compare_controller",
        "viewer_edit_controller",
        "viewer_navigation_controller",
        "viewer_pdf_controller",
        "viewer_sequence_controller",
    ]
    resurrected = [token for token in retired_concrete if token in current_text]
    if resurrected:
        raise AssertionError(f"current architecture docs reference retired controller stems: {resurrected}")

    print("Qiewer architecture documentation contract: PASS")
    print(f"current_docs={len(CURRENT_DOCS)}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except AssertionError as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)
