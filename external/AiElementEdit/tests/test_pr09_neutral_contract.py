from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
PROJECT = ROOT.parents[1]
sys.path.insert(0, str(PROJECT / 'tools'))
from viewer_app_source import read_source_with_includes

errors = []

def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8", errors="replace")

def check(cond, msg):
    if not cond:
        errors.append(msg)

cmake = read("CMakeLists.txt")
model = read("src/ai_neutral_model.h")
normalizer = read("src/ai_neutral_normalizer.cpp")
adapter = read("src/ai_neutral_document_adapter.cpp")
shadow = read("src/ai_neutral_shadow.cpp")
doc_h = read("src/ai_element_document.h")
runtime_h = read("src/ai_pdfium_runtime.h")
runtime_cpp = read("src/ai_pdfium_runtime.cpp")
worker = read("src/ai_element_worker.cpp")
ui = read_source_with_includes("src/ai_element_edit_window.cpp", ROOT)

for source in [
    "src/ai_neutral_normalizer.cpp",
    "src/ai_neutral_document_adapter.cpp",
    "src/ai_neutral_shadow.cpp",
]:
    check(source in cmake, f"PR09 source missing from AiElementEdit target: {source}")

for token in [
    "AiNeutralPathGeometry",
    "AiNeutralTextRun",
    "AiNeutralPaintStyle",
    "AiNeutralClipMask",
    "AiNeutralImageResource",
    "AiNeutralProvenance",
    "AiNeutralDocument",
]:
    check(token in model, f"neutral content contract missing: {token}")

for token in [
    "FPDFPath_CountSegments",
    "FPDFPath_GetPathSegment",
    "FPDFPathSegment_GetPoint",
    "FPDFPageObj_GetStrokeColor",
    "FPDFPageObj_GetStrokeWidth",
    "FPDFPath_GetDrawMode",
    "FPDFTextObj_GetText",
]:
    check(f'LoadOptional(api->module, "{token}"' in runtime_cpp,
          f"neutral PDFium capability must stay optional: {token}")
    check(f'REQ("{token}"' not in runtime_cpp,
          f"PR09 must not make neutral PDFium capability a production-open requirement: {token}")

check("HasNeutralPathExtraction() const noexcept" in runtime_h,
      "neutral path capability guard missing")
check("HasNeutralTextExtraction() const noexcept" in runtime_h,
      "neutral text capability guard missing")

check("EnsureNeutralShadow();" in doc_h and
      "const AiNeutralDocument& NeutralDocument() const noexcept" in doc_h,
      "AiElementDocument does not expose the read-only neutral import seam")
check("mutable AiNeutralDocument neutralDocument_" in doc_h and
      "mutable std::vector<fasticc::QiewerDocument> neutralQiewerDocuments_" in doc_h,
      "neutral/QiewerDocument shadow storage missing")
check("if (!hasIndexedObjects) return;" in shadow,
      "first-frame unindexed document can incorrectly freeze an empty neutral tree")
check("sourcePage.elements" in shadow and "sourcePage.byId" in shadow,
      "neutral import is not reusing existing AiElementDocument object identity")
check("Compose(record.containerToPage" in shadow,
      "nested Form/container CTM is not preserved into the neutral import")
check("AiNeutralNormalizer::Normalize(page)" in shadow,
      "import normalizer is not applied to the shadow tree")
check("BuildQiewerDocumentShadow(" in shadow,
      "neutral tree is not adapted into the existing QiewerDocument")
check("local PDFium fallback" in shadow or "localRasterFallback" in shadow,
      "unsupported objects do not retain local fallback semantics")

check("IsEmptyGroup" in normalizer and "CanMergePathPair" in normalizer,
      "group/path normalization rules missing")
check("IsFillOnlyPath" in normalizer and "IsStrokeOnlyPath" in normalizer and
      "SameGeometry" in normalizer and "SameTransform" in normalizer,
      "fill/stroke duplicate merge is not guarded by conservative equivalence checks")
check("BeginStructured(" in adapter,
      "QiewerDocument adapter is not using the established structured import seam")
check("ai.source.object_id" in adapter and "ai.fallback.local_raster" in adapter,
      "QiewerDocument adapter drops provenance/fallback metadata")

# PR09 is shadow-only. Production render and worker authority must remain the existing path.
check("document_->RenderViewport(pageIndex, workspaceBounds" in worker,
      "existing AiElementDocument/PDFium viewport production path changed")
check("NeutralDocument()" not in worker and "NeutralQiewerDocuments()" not in worker,
      "PR09 must not switch worker/render authority to the neutral shadow")
check("NeutralDocument()" not in ui and "NeutralQiewerDocuments()" not in ui,
      "PR09 must not switch UI/render authority to the neutral shadow")

all_pr09 = "\n".join([model, normalizer, adapter, shadow, doc_h, runtime_h, runtime_cpp])
for forbidden in ["Poppler", "Skia", "lib2geom", "Vello"]:
    check(forbidden not in all_pr09, f"forbidden new vector stack introduced: {forbidden}")

if errors:
    print("PR09 neutral import contract: FAILED")
    for error in errors:
        print(" -", error)
    sys.exit(1)

print("PR09 neutral import contract: OK")
