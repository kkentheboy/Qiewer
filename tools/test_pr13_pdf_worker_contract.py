#!/usr/bin/env python3
from pathlib import Path
from contract_effective_sources import read_effective_installer, read_effective_release
from test_release_validation_target_coverage import (
    check_vscode_tests_route, cmake_set_block, targets_in,
)

root = Path(__file__).resolve().parents[1]
cmake = (root / "external/AiElementEdit/CMakeLists.txt").read_text(encoding="utf-8")
protocol = (root / "src/ipc/pdf_worker_protocol.h").read_text(encoding="utf-8")
client = (root / "src/ipc/pdf_worker_client_win.cpp").read_text(encoding="utf-8")
worker = (root / "tools/pdf_backend_worker.cpp").read_text(encoding="utf-8")
proxy = (root / "src/pdf_document_worker_proxy.cpp").read_text(encoding="utf-8")
text_proxy = (root / "src/pdf_text_search_worker_proxy.cpp").read_text(encoding="utf-8")
runtime = (root / "src/pdf_session_runtime.h").read_text(encoding="utf-8")
vscode_build = (root / "tools/vscode_build.bat").read_text(encoding="utf-8")
release_build = read_effective_release(root)
installer = read_effective_installer(root)
for token in ("pageIndex_", "zoom_", "fit_", "pageRequestGeneration_"):
    assert token in runtime, f"PdfSessionRuntime authority token missing: {token}"
assert "PdfWorkerClient" not in runtime
assert "QiewerDocument" not in proxy + text_proxy + worker
assert "../../src/pdf_document.cpp" in cmake
assert "PdfDocumentSession=PdfDocumentSessionInProcess" in cmake
assert "QiewerPdfWorker" in cmake
assert "PdfDocumentSession::Open" in worker
assert "RenderPreview" in worker
assert "Windows.Data.Pdf" not in proxy
assert '#include "process_contract.h"' in protocol
assert "header.requestId = requestId" in client
assert "header.generation = fasticc::GenerationTag(generation)" in client
assert "++channel.requestId_" in client or "++requestId_" in client
assert "++generation" not in client
assert "GenerationTag generation_" not in client
assert "CpuSharedSurface::Create" in worker
assert "kPdfProtocolMinor" in protocol
assert "ReleaseResource" in protocol
assert "kPdfProtocolVersion" in client
assert "kPdfProtocolVersion" in worker
assert "DuplicateHandle" in client
assert "DuplicateHandle" not in worker
assert "parentProcess_" not in worker
assert "exportedResources_" in worker
assert "HandleType::Win32FileMapping" in worker
assert "CpuSharedSurface::OpenInherited" in client
assert "ReleaseResourceLocked" in client
assert "cacheQuota_" in worker
assert "SetCacheQuota" in protocol
assert "ResourceBudgetCoordinator" not in worker + client
assert "JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE" in client
assert "CrashProbeForTest" in client
assert "QIEWER_PDF_WORKER" in client
assert "PdfDocumentSessionInProcess::Open" in proxy
assert "add_dependencies(QiewerAiElementEdit QiewerPdfWorker)" in cmake
for script_name, script in (("tools/vscode_build.bat", vscode_build), ("build_release.bat", release_build)):
    assert "QiewerPdfWorker.exe" in script, f"{script_name} does not ship QiewerPdfWorker.exe"
    if script_name == "tools/vscode_build.bat":
        check_vscode_tests_route()
        root_cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
        validation_targets = targets_in(cmake_set_block(root_cmake, "QIEWER_RELEASE_VALIDATION_TARGET_CANDIDATES"))
        for target in ("QiewerPdfWorkerSmokeTests", "QiewerPdfWorkerFacadeTests"):
            assert target in validation_targets, f"unified validation omits {target}"
    else:
        assert "QiewerPdfWorkerSmokeTests" in script, f"{script_name} does not build PR13 smoke tests"
        assert "QiewerPdfWorkerFacadeTests" in script, f"{script_name} does not build PR13 facade tests"
assert 'Source: "{#PackageStageDir}\\QiewerPdfWorker.exe"' in installer
close_filter = next((line for line in installer.splitlines() if line.startswith("CloseApplicationsFilter=")), "")
assert "QiewerPdfWorker.exe" in close_filter
all_pr13 = cmake + protocol + client + worker + proxy + text_proxy
assert "Poppler" not in all_pr13
assert "materialize" not in all_pr13.lower()
print("PASS: PR13 PDF worker authority/IPC/SharedSurface/cache/fallback/shipping contract")
