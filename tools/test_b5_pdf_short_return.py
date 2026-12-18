#!/usr/bin/env python3
"""Regression contract for B5: PDF short-return reuse of page/view/CPU working set."""

from pathlib import Path

from viewer_app_source import read_viewer_app_main_body


ROOT = Path(__file__).resolve().parents[1]


def fail(message: str) -> None:
    raise AssertionError(message)


def must_contain(content: str, token: str, context: str) -> None:
    if token not in content:
        fail(f"Missing '{token}' in {context}")


def check_pdf_session_runtime() -> None:
    header_path = ROOT / "src/pdf_session_runtime.h"
    content = header_path.read_text(encoding="utf-8-sig")

    must_contain(content, "struct InactiveDocumentRecord", "pdf_session_runtime.h")
    must_contain(content, "LogicalPathKey pathKey;", "pdf_session_runtime.h")
    must_contain(content, "FileIdentityRecord identity{};", "pdf_session_runtime.h")
    must_contain(content, "std::uint32_t pageIndex=0u;", "pdf_session_runtime.h")
    must_contain(content, "float zoom=1.0f;", "pdf_session_runtime.h")
    must_contain(content, "bool fit=true;", "pdf_session_runtime.h")
    must_contain(content, "float panX=0.0f;", "pdf_session_runtime.h")
    must_contain(content, "float panY=0.0f;", "pdf_session_runtime.h")
    must_contain(content, "std::unordered_map<std::uint32_t, PageCacheEntry> pages;", "pdf_session_runtime.h")
    must_contain(content, "std::chrono::steady_clock::time_point lastReturnUse{};", "pdf_session_runtime.h")
    must_contain(content, "std::size_t totalBytes=0u;", "pdf_session_runtime.h")

    # Methods
    must_contain(content, "void ExitDocumentSession(bool preserveInactive = false,", "pdf_session_runtime.h")
    must_contain(content, "bool HasInactiveRecord(const std::wstring& path) const", "pdf_session_runtime.h")
    must_contain(content, "std::optional<InactiveDocumentRecord> PeekInactiveRecord", "pdf_session_runtime.h")
    must_contain(content, "bool RestoreInactiveDocument", "pdf_session_runtime.h")
    must_contain(content, "void InvalidateInactiveRecord(const std::wstring& path)", "pdf_session_runtime.h")
    must_contain(content, "void ClearAllInactiveRecords()", "pdf_session_runtime.h")
    must_contain(content, "std::size_t InactiveRecordCount() const", "pdf_session_runtime.h")
    must_contain(content, "void SetMaxInactiveDocuments(std::size_t count)", "pdf_session_runtime.h")
    must_contain(content, "void SetInactiveTtl(std::chrono::seconds ttl)", "pdf_session_runtime.h")
    must_contain(content, "std::size_t TotalActiveCacheBytes() const", "pdf_session_runtime.h")
    must_contain(content, "std::size_t TotalInactiveBytes() const", "pdf_session_runtime.h")
    must_contain(content, "std::size_t TotalCachedBytes() const", "pdf_session_runtime.h")
    must_contain(content, "void PruneInactiveRecordsLocked(std::chrono::steady_clock::time_point now)", "pdf_session_runtime.h")

    # Ensure worker session is truly released on exit (session_.reset())
    must_contain(content, "session_.reset();", "pdf_session_runtime.h")


def check_main_integration() -> None:
    content = read_viewer_app_main_body(ROOT)

    must_contain(content, "bool reusedFromInactive = false;", "main.cpp (PdfAsyncResult)")
    must_contain(content, "void ExitPdfDocument(bool preserveInactive = true)", "main.cpp")
    must_contain(content, "pdfRuntime_.PeekInactiveRecord(path, identityBefore);", "main.cpp worker open")
    must_contain(content, "SameFileIdentity(identityBefore, identityAfter)", "PDF pre/post-open identity")
    must_contain(content, "result->reusedFromInactive && !restored", "PDF rejected restore cannot display candidate")
    must_contain(content, "pdfRuntime_.MaintainCache();", "existing UI maintenance")
    must_contain(content, "pdfRuntime_.RestoreInactiveDocument(", "main.cpp")
    must_contain(content, "action=reuse_cached_page", "main.cpp")
    must_contain(content, "action=render_upgrade", "main.cpp")
    must_contain(content, "pdfRuntime_.ClearAllInactiveRecords();", "main.cpp")
    must_contain(content, "pdfRuntime_.InvalidateInactiveRecord(path);", "main.cpp")

    # Check that LoadCurrent calls ExitPdfDocument when navigating away from PDF
    nav_away_idx = content.find("if (pdfRuntime_.DocumentActive() && !fasticc::IsPdfDocumentPath(requestedPath))")
    if nav_away_idx < 0:
        fail("Missing navigation-away check in LoadCurrent")
    nav_slice = content[nav_away_idx : nav_away_idx + 150]
    must_contain(nav_slice, "ExitPdfDocument(true);", "LoadCurrent navigation-away")


def check_cmake_test_target() -> None:
    cmake_path = ROOT / "CMakeLists.txt"
    content = cmake_path.read_text(encoding="utf-8-sig")

    target_idx = content.find("add_executable(QiewerPdfSessionRuntimeTests")
    if target_idx < 0:
        fail("Missing QiewerPdfSessionRuntimeTests in CMakeLists.txt")
    target_slice = content[target_idx : target_idx + 350]
    must_contain(content, "add_library(QiewerFileIdentityObj OBJECT src/file_identity.cpp)", "QiewerFileIdentityObj")
    must_contain(content, "add_library(QiewerPathUtilsObj OBJECT src/path_utils.cpp)", "QiewerPathUtilsObj")
    must_contain(target_slice, "QiewerFileIdentityObj", "QiewerPdfSessionRuntimeTests link libraries")
    must_contain(target_slice, "QiewerPathUtilsObj", "QiewerPdfSessionRuntimeTests link libraries")


def main() -> None:
    check_pdf_session_runtime()
    check_main_integration()
    check_cmake_test_target()
    print("test_b5_pdf_short_return: ALL CONTRACT CHECKS PASSED")


if __name__ == "__main__":
    main()
