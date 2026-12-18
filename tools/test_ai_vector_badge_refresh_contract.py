#!/usr/bin/env python3
from pathlib import Path
from contract_effective_sources import read_effective_installer

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
THUMB_H = (ROOT / "src" / "thumbnail_registration.h").read_text(encoding="utf-8", errors="replace")
THUMB_CPP = (ROOT / "src" / "thumbnail_registration.cpp").read_text(encoding="utf-8", errors="replace")
BADGE = (ROOT / "src" / "thumbnail_badge.h").read_text(encoding="utf-8", errors="replace")
BADGE_POLICY = (ROOT / "src" / "thumbnail_badge_policy.h").read_text(encoding="utf-8", errors="replace")
INSTALLER = read_effective_installer(ROOT)
CMYK_SCRIPT = (ROOT / "installer" / "qiewer-cmyk-thumbnail.ps1").read_text(encoding="utf-8", errors="replace")
AI_RUNTIME_H = (ROOT / "external" / "AiElementEdit" / "src" / "ai_pdfium_runtime.h").read_text(encoding="utf-8", errors="replace")
AI_RUNTIME_CPP = (ROOT / "external" / "AiElementEdit" / "src" / "ai_pdfium_runtime.cpp").read_text(encoding="utf-8", errors="replace")
AI_DOC_H = (ROOT / "external" / "AiElementEdit" / "src" / "ai_element_document.h").read_text(encoding="utf-8", errors="replace")
AI_DOC = (ROOT / "external" / "AiElementEdit" / "src" / "ai_element_document.cpp").read_text(encoding="utf-8", errors="replace")
AI_WORKER = (ROOT / "external" / "AiElementEdit" / "src" / "ai_element_worker.cpp").read_text(encoding="utf-8", errors="replace")
AI_UI = (ROOT / "external" / "AiElementEdit" / "src" / "ai_element_edit_window.cpp").read_text(encoding="utf-8", errors="replace")


def need(condition: bool, message: str) -> None:
    if not condition:
        raise SystemExit("FAIL: " + message)


def function_body(source: str, signature: str, next_signature: str) -> str:
    start = source.find(signature)
    need(start >= 0, f"missing function: {signature}")
    end = source.find(next_signature, start + len(signature))
    need(end > start, f"cannot bound function: {signature}")
    return source[start:end]

# AI editor source ownership: only Illustrator's PDF-compatible vector payload is
# accepted; no browser/shell/XMP bitmap may become the editing surface.
ai_entry = function_body(MAIN, "void EnterAiElementEdit()", "void HandleAiPhotoshopSend")
need("InspectAiDocument(path)" in ai_entry and "HasEmbeddedPdf()" in ai_entry,
     "AI edit entry no longer requires the PDF-compatible Illustrator payload")
need("CaptureEmbeddedEditorPreview" not in ai_entry and "hostPreviewBgra" not in ai_entry,
     "AI edit entry regressed to feeding the browse bitmap into the editor")
need("hostPreviewBgra" not in (ROOT / "external" / "AiElementEdit" / "src" / "ai_element_edit.h").read_text(encoding="utf-8", errors="replace") and
     "hostEntryPreview" not in AI_UI,
     "AiElementEdit still contains a raster host-preview fallback")
need("document_->RenderViewport(pageIndex, workspaceBounds" in AI_WORKER,
     "interactive AI preview is not re-rendered from the vector/PDF document")

# Nested Illustrator Forms: PDFium child object bounds are relative to their
# containing Form, so ancestor matrices must be accumulated before UI/hit/export.
need("struct FS_MATRIX" in AI_RUNTIME_H and "PageObjGetMatrixFn" in AI_RUNTIME_H and
     'LoadOptional(api->module, "FPDFPageObj_GetMatrix", api->pageObjGetMatrix);' in AI_RUNTIME_CPP,
     "FPDFPageObj_GetMatrix support is missing")
need("AffineMatrix containerToPage{};" in AI_DOC_H,
     "element records do not retain their containing coordinate system")
need("childContainerToPage = Compose(containerToPage, formToContainer);" in AI_DOC,
     "ancestor Form transforms are not accumulated")
need("record.state.bounds = TransformRect(AiRectF{left, bottom, right, top}, containerToPage);" in AI_DOC,
     "nested object bounds are not normalized to page coordinates")
need("AiRectF out = record.state.bounds;" in AI_DOC and
     "for (const auto child : record.children) out = UnionRect(out, self(self, child));" in AI_DOC,
     "document bounds can discard the Form page-space fallback")
need("AiRectF out = element->bounds;" in AI_UI and
     "out = UnionRect(out, VisibleSubtreeBounds(s, child));" in AI_UI,
     "UI Fit Artwork can discard the Form page-space fallback")
need("Compose(pageToContainer," in AI_DOC and
     "Compose(pageTransform, element->containerToPage)" in AI_DOC,
     "nested object editing is not converted from page-space to container-space")

# Baked badges now use a shared, testable layout that is bounded by both actual
# bitmap dimensions.
need("struct BadgeLayout" in BADGE and "CalculateBadgeLayout" in BADGE,
     "shared badge layout authority is missing")
need("CalculateBadgeFontHeight" in BADGE,
     "shared badge font calculation is missing")
need("ExplorerIconSize" in THUMB_CPP and "GetViewModeAndIconSize" in THUMB_CPP,
     "thumbnail refresh does not query Explorer's actual current icon size")
need("static_cast<UINT>(folderView.iconSize)" in THUMB_CPP and
     "WTS_FORCEEXTRACTION | WTS_SCALETOREQUESTEDSIZE" in THUMB_CPP,
     "current-view refresh does not force the exact Explorer cache bucket")
need('#include "thumbnail_badge_policy.h"' in THUMB_CPP and
     "thumbnail_badge_policy::ParticipatesInBadgeRefresh" in THUMB_CPP,
     "provider/cache refresh is not using the shared BadgePolicy authority")
need("IsBadgeRefreshExtension" not in THUMB_CPP,
     "duplicate badge-refresh extension whitelist is still present")
for extension in ('.pdf', '.hdr', '.png'):
    need(extension in BADGE_POLICY.lower(), f"BadgePolicy omitted {extension}")
badge_refresh = function_body(BADGE_POLICY, "inline bool ParticipatesInBadgeRefresh", "}  // namespace")
baked_labels = function_body(BADGE_POLICY, "inline std::wstring BakedBadgeLabelForExtension", "inline std::wstring BakedBadgeLabelForFormatLabel")
need('L".psd", L".psb", L".ai"' in badge_refresh,
     "AI must participate in legacy Explorer badge cache refresh")
need('L".ai"' not in baked_labels,
     "AI must not regain a baked thumbnail label while refreshing legacy cache entries")
ai_thumbnail = function_body(MAIN, "HRESULT DecodePdfCompatibleAiThumbnail(", "HRESULT DecodeNativeAiVectorThumbnail(")
need('L"Qiewer_ai_native_"' in ai_thumbnail and 'nativeTempPath' in ai_thumbnail,
     "native Illustrator PDF does not use a dedicated temporary path")
native_stream = ai_thumbnail.index("std::ofstream nativeTemp")
native_render = ai_thumbnail.index("rendered = RenderAiPdfViewportPreview(", native_stream)
need(native_stream < native_render and 'if (!nativeTempPath.empty()) DeleteFileW(nativeTempPath.c_str());' in ai_thumbnail and
     'DeleteFileW(tempPath.c_str());' in ai_thumbnail,
     "native/original AI PDF temporary files are not separately closed and cleaned")
need("--thumbnail-cache-refresh-badges-current-view" in MAIN and
     "RefreshOpenExplorerBadgeThumbnails" in THUMB_H and
     "QueueCurrentViewBadgeThumbnailRefresh" in INSTALLER,
     "size-aware badge refresh is not connected from installer to Qiewer")
need('L"--thumbnail-cache-refresh-badges"' not in MAIN and
     "GetThumbnail(shellItem, 512" not in THUMB_CPP,
     "obsolete guessed-size badge refresh path is still present")
post = INSTALLER[INSTALLER.index("if CurStep = ssPostInstall"):]
need("QueueCurrentViewBadgeThumbnailRefresh" in post and
     "--thumbnail-cache-refresh-badges-current-view" in INSTALLER,
     "post-install path does not queue the size-aware badge refresh")
need("PendingCacheRefresh" not in CMYK_SCRIPT,
     "dead PendingCacheRefresh state was reintroduced without a consumer")

# Program overlay behavior: when Qiewer is default, it suppresses TypeOverlay.
# When a third-party application is default, it restores and preserves the
# third-party program overlay.
need("SuppressShellTypeOverlay" in THUMB_CPP and "RestoreManagedTypeOverlay" in THUMB_CPP and
     'L"TypeOverlay", L""' in THUMB_CPP,
     "overlay ownership is not wired into registration")
need("MustPreserveWindowsProgramOverlay" not in THUMB_CPP,
     "PSD/PSB/AI still depend on the old default-program-overlay authority")
need("ActualDefaultProgIdForExtension(extension)" in THUMB_CPP,
     "unrelated existing format overlays lost their default-app-aware behavior")
need("RestoreLegacyTakeoverTypeOverlay" in THUMB_CPP and
     "MigrateLegacyTakeoverTypeOverlay" in THUMB_CPP and
     "DirectTypeOverlay" in THUMB_CPP and "SystemTypeOverlay" in THUMB_CPP,
     "legacy PDF/HDR TypeOverlay migration is missing")
need("kUserQiewerProgIdsWithLegacyTypeOverlay" in THUMB_CPP and
     "current.empty()" in THUMB_CPP,
     "legacy per-user Qiewer ProgID empty TypeOverlay cleanup is missing")
need("BackupAndSuppressModelTypeOverlay" not in INSTALLER and
     "RestoreLegacyModelTypeOverlay" in INSTALLER,
     "model thumbnail registration still owns TypeOverlay or lacks migration")
need('ValueName: "TypeOverlay"; ValueData: ""' not in INSTALLER and
     "'TypeOverlay', '');" not in INSTALLER,
     "installer still creates empty TypeOverlay suppression values")
need("--shell-overlay-refresh-current-view" in MAIN and
     "RefreshExplorerAssociationOverlays" in THUMB_H and
     "QueueAssociationOverlayRefresh" in INSTALLER,
     "default-app overlay refresh is not separated from thumbnail pixel refresh")

# Numeric regression for the exact PDF affine convention used by the C++ code.
def compose(outer, inner):
    oa, ob, oc, od, oe, of = outer
    ia, ib, ic, id_, ie, iff = inner
    return (
        oa * ia + oc * ib,
        ob * ia + od * ib,
        oa * ic + oc * id_,
        ob * ic + od * id_,
        oa * ie + oc * iff + oe,
        ob * ie + od * iff + of,
    )


def inverse(m):
    a, b, c, d, e, f = m
    det = a * d - b * c
    need(abs(det) > 1e-12, "test matrix unexpectedly singular")
    ia, ib, ic, id_ = d / det, -b / det, -c / det, a / det
    return ia, ib, ic, id_, -(ia * e + ic * f), -(ib * e + id_ * f)


def point(m, p):
    a, b, c, d, e, f = m
    x, y = p
    return a * x + c * y + e, b * x + d * y + f

container_to_page = (2.0, 0.0, 0.0, -1.0, 0.0, 300.0)
page_edit = (1.0, 0.0, 0.0, 1.0, 30.0, 40.0)
local_edit = compose(inverse(container_to_page), compose(page_edit, container_to_page))
for test_point in ((10.0, 100.0), (20.0, 120.0), (-3.0, 7.0)):
    lhs = point(container_to_page, point(local_edit, test_point))
    rhs = point(page_edit, point(container_to_page, test_point))
    need(max(abs(lhs[0] - rhs[0]), abs(lhs[1] - rhs[1])) < 1e-9,
         "nested Form page-space edit conjugation is mathematically wrong")

# Extreme aspect-ratio geometry is covered by the dedicated badge-layout test;
# this contract keeps the shared authority requirement without duplicating a
# second numeric sizing model.
need("CalculateBadgeLayout" in BADGE and "ParticipatesInBadgeRefresh" in BADGE_POLICY,
     "shared badge layout/refresh authorities are not present")

print("PASS: AI nested-Form matrix math + bounded shared badge/cache policy contract")
