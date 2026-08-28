from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def write(path: str, text: str) -> None:
    (ROOT / path).write_text(text, encoding="utf-8", newline="\n")


def replace_exact(text: str, old: str, new: str, expected: int, label: str) -> str:
    actual = text.count(old)
    if actual != expected:
        raise AssertionError(f"{label}: expected {expected} exact matches, found {actual}")
    return text.replace(old, new)


def replace_regex(text: str, pattern: str, repl, minimum: int, label: str, flags: int = 0) -> str:
    text, count = re.subn(pattern, repl, text, flags=flags)
    if count < minimum:
        raise AssertionError(f"{label}: expected at least {minimum} matches, found {count}")
    return text


def ensure_include(text: str, include: str) -> str:
    if include in text:
        return text
    matches = list(re.finditer(r"^#include .*?$", text, flags=re.MULTILINE))
    if not matches:
        raise AssertionError(f"cannot insert include {include}")
    pos = matches[-1].end()
    return text[:pos] + "\n" + include + text[pos:]


def seal_scalar(header: str, type_name: str, name: str, field: str, setter: str) -> str:
    old = f"    {type_name}& {name}() noexcept {{ return {field}; }}"
    if old not in header:
        raise AssertionError(f"missing mutable scalar accessor: {name}")
    const_line = f"    {type_name} {name}() const noexcept {{ return {field}; }}"
    setter_line = f"    void {setter}({type_name} value) noexcept {{ {field} = value; }}"
    replacement = setter_line if const_line in header else const_line + "\n" + setter_line
    return header.replace(old, replacement, 1)


def seal_generation(header: str, name: str, field: str, advance: str) -> str:
    old = f"    std::uint64_t& {name}() noexcept {{ return {field}; }}"
    if old not in header:
        raise AssertionError(f"missing mutable generation accessor: {name}")
    const_line = f"    std::uint64_t {name}() const noexcept {{ return {field}; }}"
    advance_line = f"    std::uint64_t {advance}() noexcept {{ return ++{field}; }}"
    replacement = advance_line if const_line in header else const_line + "\n" + advance_line
    return header.replace(old, replacement, 1)


# -----------------------------------------------------------------------------
# ImageLoadRuntime: keep thread ownership private; expose lifecycle behavior only.
# -----------------------------------------------------------------------------
image = read("src/image_load_runtime.h")
image = ensure_include(image, "#include <utility>")
image = replace_exact(
    image,
    "    std::vector<std::thread>& ForegroundWorkerThreads() noexcept { return foregroundThreads_; }\n"
    "    const std::vector<std::thread>& ForegroundWorkerThreads() const noexcept { return foregroundThreads_; }",
    "    std::size_t ForegroundWorkerCount() const noexcept { return foregroundThreads_.size(); }\n"
    "    bool ForegroundWorkerJoinable(std::size_t index) const noexcept {\n"
    "        return index < foregroundThreads_.size() && foregroundThreads_[index].joinable();\n"
    "    }\n"
    "    std::thread::native_handle_type ForegroundWorkerNativeHandle(std::size_t index) {\n"
    "        return foregroundThreads_.at(index).native_handle();\n"
    "    }\n"
    "    bool ForegroundWorkersReady(std::size_t count) const noexcept {\n"
    "        if (foregroundThreads_.size() < count) return false;\n"
    "        for (std::size_t index = 0; index < count; ++index) {\n"
    "            if (!foregroundThreads_[index].joinable()) return false;\n"
    "        }\n"
    "        return true;\n"
    "    }\n"
    "    template <typename Function>\n"
    "    void StartForegroundWorker(std::size_t index, Function&& function) {\n"
    "        if (foregroundThreads_.size() <= index) foregroundThreads_.resize(index + 1u);\n"
    "        if (foregroundThreads_[index].joinable()) return;\n"
    "        foregroundThreads_[index] = std::thread(std::forward<Function>(function));\n"
    "    }\n"
    "    void JoinForegroundWorker(std::size_t index) {\n"
    "        if (index < foregroundThreads_.size() && foregroundThreads_[index].joinable()) {\n"
    "            foregroundThreads_[index].join();\n"
    "        }\n"
    "    }\n"
    "    void JoinForegroundWorkers() {\n"
    "        for (auto& worker : foregroundThreads_) if (worker.joinable()) worker.join();\n"
    "        foregroundThreads_.clear();\n"
    "    }",
    1,
    "seal foreground worker ownership",
)
image = replace_exact(
    image,
    "    std::thread& UpgradeWorkerThread() noexcept { return upgradeThread_; }\n"
    "    const std::thread& UpgradeWorkerThread() const noexcept { return upgradeThread_; }",
    "    bool UpgradeWorkerJoinable() const noexcept { return upgradeThread_.joinable(); }\n"
    "    std::thread::native_handle_type UpgradeWorkerNativeHandle() { return upgradeThread_.native_handle(); }\n"
    "    template <typename Function>\n"
    "    void StartUpgradeWorker(Function&& function) {\n"
    "        if (upgradeThread_.joinable()) return;\n"
    "        upgradeThread_ = std::thread(std::forward<Function>(function));\n"
    "    }\n"
    "    void JoinUpgradeWorker() { if (upgradeThread_.joinable()) upgradeThread_.join(); }",
    1,
    "seal upgrade worker ownership",
)
write("src/image_load_runtime.h", image)


# -----------------------------------------------------------------------------
# EditWorkspaceRuntime: recipe-preview thread vector remains private.
# -----------------------------------------------------------------------------
edit_h = read("src/edit_workspace_runtime.h")
edit_h = ensure_include(edit_h, "#include <utility>")
edit_h = replace_exact(
    edit_h,
    "    std::vector<std::thread>& RecipePreviewThreads() noexcept { return recipePreviewThreads_; }",
    "    template <typename Function>\n"
    "    void StartRecipePreviewWorker(Function&& function) {\n"
    "        recipePreviewThreads_.emplace_back(std::forward<Function>(function));\n"
    "    }\n"
    "    void ReapFinishedRecipePreviewWorkers();\n"
    "    void CancelRecipePreviewSynchronousIo();",
    1,
    "seal recipe preview thread ownership",
)
write("src/edit_workspace_runtime.h", edit_h)

edit_cpp = read("src/edit_workspace_runtime.cpp")
edit_cpp = ensure_include(edit_cpp, "#include <windows.h>")
insert_marker = "void EditWorkspaceRuntime::SetWindowAlive(bool alive) {"
if insert_marker not in edit_cpp:
    raise AssertionError("edit runtime insertion marker missing")
edit_impl = """void EditWorkspaceRuntime::ReapFinishedRecipePreviewWorkers() {
    auto iterator = recipePreviewThreads_.begin();
    while (iterator != recipePreviewThreads_.end()) {
        if (iterator->joinable() && WaitForSingleObject(iterator->native_handle(), 0) == WAIT_OBJECT_0) {
            iterator->join();
            iterator = recipePreviewThreads_.erase(iterator);
        } else {
            ++iterator;
        }
    }
}

void EditWorkspaceRuntime::CancelRecipePreviewSynchronousIo() {
    for (std::thread& worker : recipePreviewThreads_) {
        if (worker.joinable()) CancelSynchronousIo(worker.native_handle());
    }
    ReapFinishedRecipePreviewWorkers();
}

"""
edit_cpp = edit_cpp.replace(insert_marker, edit_impl + insert_marker, 1)
write("src/edit_workspace_runtime.cpp", edit_cpp)


# -----------------------------------------------------------------------------
# PdfSessionRuntime: replace mutable state/container/cancel refs with explicit API.
# Async() and TextTooltipText() are narrow behavior/UI-storage allowlisted surfaces.
# -----------------------------------------------------------------------------
pdf = read("src/pdf_session_runtime.h")
pdf = ensure_include(pdf, "#include <algorithm>")

for args in (
    ("bool", "PageSelectionActive", "pageSelectionActive_", "SetPageSelectionActive"),
    ("bool", "ThumbnailBatchBusy", "thumbnailBatchBusy_", "SetThumbnailBatchBusy"),
    ("bool", "PhotoshopBusy", "photoshopBusy_", "SetPhotoshopBusy"),
    ("bool", "SearchPanelActive", "searchPanelActive_", "SetSearchPanelActive"),
    ("bool", "ExportBusy", "exportBusy_", "SetExportBusy"),
    ("float", "Zoom", "zoom_", "SetZoom"),
    ("bool", "Fit", "fit_", "SetFit"),
    ("bool", "ZoomScrubbing", "zoomScrubbing_", "SetZoomScrubbing"),
    ("int", "ZoomScrubStartX", "zoomScrubStartX_", "SetZoomScrubStartX"),
    ("float", "ZoomScrubStartScale", "zoomScrubStartScale_", "SetZoomScrubStartScale"),
    ("int", "GalleryScrollRow", "galleryScrollRow_", "SetGalleryScrollRow"),
    ("int", "WheelRemainder", "wheelRemainder_", "SetWheelRemainder"),
    ("bool", "GalleryPrefetchPending", "galleryPrefetchPending_", "SetGalleryPrefetchPending"),
    ("std::size_t", "PhotoshopCompleted", "photoshopCompleted_", "SetPhotoshopCompleted"),
    ("std::size_t", "PhotoshopTotal", "photoshopTotal_", "SetPhotoshopTotal"),
    ("std::size_t", "ExportCompleted", "exportCompleted_", "SetExportCompleted"),
    ("std::size_t", "ExportTotal", "exportTotal_", "SetExportTotal"),
):
    pdf = seal_scalar(pdf, *args)

for args in (
    ("GalleryGeneration", "galleryGeneration_", "AdvanceGalleryGeneration"),
    ("PhotoshopGeneration", "photoshopGeneration_", "AdvancePhotoshopGeneration"),
    ("ExportGeneration", "exportGeneration_", "AdvanceExportGeneration"),
):
    pdf = seal_generation(pdf, *args)

pdf = replace_exact(
    pdf,
    "    std::vector<bool>& PageSelection() noexcept { return pageSelection_; }",
    "    void ResetPageSelection(std::size_t count) { pageSelection_.assign(count, false); }\n"
    "    void SetAllPagesSelected(bool selected) { std::fill(pageSelection_.begin(), pageSelection_.end(), selected); }\n"
    "    void InvertPageSelection() { for (std::size_t i = 0; i < pageSelection_.size(); ++i) pageSelection_[i] = !pageSelection_[i]; }\n"
    "    void SetPageSelected(std::uint32_t pageIndex, bool selected) {\n"
    "        if (pageIndex < pageSelection_.size()) pageSelection_[pageIndex] = selected;\n"
    "    }",
    1,
    "seal page selection container",
)
pdf = replace_exact(
    pdf,
    "    std::optional<std::uint32_t>& SelectionAnchor() noexcept { return selectionAnchor_; }",
    "    const std::optional<std::uint32_t>& SelectionAnchor() const noexcept { return selectionAnchor_; }\n"
    "    void SetSelectionAnchor(std::uint32_t pageIndex) noexcept { selectionAnchor_ = pageIndex; }\n"
    "    void ClearSelectionAnchor() noexcept { selectionAnchor_.reset(); }",
    1,
    "seal selection anchor",
)
pdf = replace_exact(
    pdf,
    "    std::unordered_map<std::uint32_t,std::shared_ptr<DecodedImage>>& ThumbnailImages() noexcept { return thumbnailImages_; }",
    "    void ClearThumbnailImages() { thumbnailImages_.clear(); }\n"
    "    void StoreThumbnailImage(std::uint32_t pageIndex, std::shared_ptr<DecodedImage> image) {\n"
    "        thumbnailImages_[pageIndex] = std::move(image);\n"
    "    }\n"
    "    template <typename KeepSet>\n"
    "    void PruneThumbnailImages(const KeepSet& keep) {\n"
    "        for (auto it = thumbnailImages_.begin(); it != thumbnailImages_.end();) {\n"
    "            if (keep.find(it->first) == keep.end()) it = thumbnailImages_.erase(it);\n"
    "            else ++it;\n"
    "        }\n"
    "    }",
    1,
    "seal thumbnail image map",
)
pdf = replace_exact(
    pdf,
    "    std::unordered_map<std::uint32_t,ID2D1Bitmap*>& ThumbnailBitmaps() noexcept { return thumbnailBitmaps_; }",
    "    std::vector<ID2D1Bitmap*> TakeThumbnailBitmaps() {\n"
    "        std::vector<ID2D1Bitmap*> bitmaps;\n"
    "        bitmaps.reserve(thumbnailBitmaps_.size());\n"
    "        for (auto& entry : thumbnailBitmaps_) if (entry.second) bitmaps.push_back(entry.second);\n"
    "        thumbnailBitmaps_.clear();\n"
    "        return bitmaps;\n"
    "    }\n"
    "    template <typename KeepSet>\n"
    "    std::vector<ID2D1Bitmap*> TakeThumbnailBitmapsNotIn(const KeepSet& keep) {\n"
    "        std::vector<ID2D1Bitmap*> bitmaps;\n"
    "        for (auto it = thumbnailBitmaps_.begin(); it != thumbnailBitmaps_.end();) {\n"
    "            if (keep.find(it->first) == keep.end()) {\n"
    "                if (it->second) bitmaps.push_back(it->second);\n"
    "                it = thumbnailBitmaps_.erase(it);\n"
    "            } else {\n"
    "                ++it;\n"
    "            }\n"
    "        }\n"
    "        return bitmaps;\n"
    "    }\n"
    "    void StoreThumbnailBitmap(std::uint32_t pageIndex, ID2D1Bitmap* bitmap) { thumbnailBitmaps_[pageIndex] = bitmap; }",
    1,
    "seal thumbnail bitmap map",
)
pdf = replace_exact(
    pdf,
    "    std::deque<std::uint32_t>& ThumbnailGpuPromotionQueue() noexcept { return thumbnailGpuPromotionQueue_; }",
    "    void ClearThumbnailGpuPromotionQueue() { thumbnailGpuPromotionQueue_.clear(); }\n"
    "    void QueueThumbnailGpuPromotion(std::uint32_t pageIndex) { thumbnailGpuPromotionQueue_.push_back(pageIndex); }\n"
    "    void PopThumbnailGpuPromotion() { if (!thumbnailGpuPromotionQueue_.empty()) thumbnailGpuPromotionQueue_.pop_front(); }",
    1,
    "seal thumbnail promotion queue",
)

for name, field in (
    ("Gallery", "galleryCancel_"),
    ("Photoshop", "photoshopCancel_"),
    ("Export", "exportCancel_"),
):
    old = f"    std::shared_ptr<std::atomic<bool>>& {name}Cancel() noexcept {{ return {field}; }}"
    new = (
        f"    std::shared_ptr<std::atomic<bool>> {name}Cancel() const noexcept {{ return {field}; }}\n"
        f"    void Cancel{name}Operation() noexcept {{ if ({field}) {field}->store(true, std::memory_order_relaxed); }}\n"
        f"    std::shared_ptr<std::atomic<bool>> Reset{name}Cancel() {{\n"
        f"        Cancel{name}Operation();\n"
        f"        {field} = std::make_shared<std::atomic<bool>>(false);\n"
        f"        return {field};\n"
        f"    }}"
    )
    pdf = replace_exact(pdf, old, new, 1, f"seal {name.lower()} cancel token")

write("src/pdf_session_runtime.h", pdf)


# -----------------------------------------------------------------------------
# ViewerApp callsites: behavior-preserving rewrites against the sealed surfaces.
# -----------------------------------------------------------------------------
main = read("src/main.cpp")

# Edit workspace worker lifecycle.
main = replace_exact(
    main,
    "        for (std::thread& worker : editWorkspaceRuntime_.RecipePreviewThreads()) {\n"
    "            if (worker.joinable()) worker.join();\n"
    "        }\n"
    "        editWorkspaceRuntime_.RecipePreviewThreads().clear();",
    "        editWorkspaceRuntime_.JoinRecipePreviewWorkers();",
    1,
    "delegate recipe preview shutdown",
)
main = replace_exact(
    main,
    "        for (std::thread& worker : editWorkspaceRuntime_.RecipePreviewThreads()) {\n"
    "            if (worker.joinable()) CancelSynchronousIo(worker.native_handle());\n"
    "        }",
    "        editWorkspaceRuntime_.CancelRecipePreviewSynchronousIo();",
    1,
    "delegate recipe preview shutdown IO cancel",
)
main = replace_regex(
    main,
    r"    void ReapRecipePreviewThreads\(\) \{.*?\n    \}\n\n    void InterruptRecipePreviewIo\(\) \{.*?\n    \}",
    "    void ReapRecipePreviewThreads() {\n"
    "        editWorkspaceRuntime_.ReapFinishedRecipePreviewWorkers();\n"
    "    }\n\n"
    "    void InterruptRecipePreviewIo() {\n"
    "        editWorkspaceRuntime_.CancelRecipePreviewSynchronousIo();\n"
    "    }",
    1,
    "delegate recipe preview reap/cancel",
    flags=re.DOTALL,
)
main = replace_exact(
    main,
    "editWorkspaceRuntime_.RecipePreviewThreads().emplace_back(",
    "editWorkspaceRuntime_.StartRecipePreviewWorker(",
    1,
    "start recipe preview through runtime",
)

# ImageLoad worker lifecycle.
foreground_cancel_old = (
    "        for (std::thread& worker : imageLoad_.ForegroundWorkerThreads()) {\n"
    "            if (worker.joinable()) CancelSynchronousIo(worker.native_handle());\n"
    "        }"
)
foreground_cancel_new = (
    "        for (std::size_t workerIndex = 0; workerIndex < imageLoad_.ForegroundWorkerCount(); ++workerIndex) {\n"
    "            if (imageLoad_.ForegroundWorkerJoinable(workerIndex))\n"
    "                CancelSynchronousIo(imageLoad_.ForegroundWorkerNativeHandle(workerIndex));\n"
    "        }"
)
main = replace_exact(main, foreground_cancel_old, foreground_cancel_new, 3, "seal foreground IO cancellation")
main = replace_exact(
    main,
    "        ReapFinishedThread(imageLoad_.UpgradeWorkerThread());",
    "        if (imageLoad_.UpgradeWorkerJoinable() &&\n"
    "            WaitForSingleObject(imageLoad_.UpgradeWorkerNativeHandle(), 0) == WAIT_OBJECT_0) {\n"
    "            imageLoad_.JoinUpgradeWorker();\n"
    "        }",
    1,
    "reap upgrade worker through runtime",
)
main = main.replace("imageLoad_.UpgradeWorkerThread().joinable()", "imageLoad_.UpgradeWorkerJoinable()")
main = main.replace("imageLoad_.UpgradeWorkerThread().native_handle()", "imageLoad_.UpgradeWorkerNativeHandle()")
main = replace_exact(
    main,
    "        for (std::thread& worker : imageLoad_.ForegroundWorkerThreads()) ReapFinishedThread(worker);",
    "        for (std::size_t workerIndex = 0; workerIndex < imageLoad_.ForegroundWorkerCount(); ++workerIndex) {\n"
    "            if (imageLoad_.ForegroundWorkerJoinable(workerIndex) &&\n"
    "                WaitForSingleObject(imageLoad_.ForegroundWorkerNativeHandle(workerIndex), 0) == WAIT_OBJECT_0) {\n"
    "                imageLoad_.JoinForegroundWorker(workerIndex);\n"
    "            }\n"
    "        }",
    1,
    "reap foreground workers through runtime",
)
main = replace_regex(
    main,
    r"return imageLoad_\.ForegroundWorkerThreads\(\)\.size\(\) >= kLoadWorkerCount &&\s*"
    r"std::all_of\(imageLoad_\.ForegroundWorkerThreads\(\)\.begin\(\), imageLoad_\.ForegroundWorkerThreads\(\)\.begin\(\) \+ kLoadWorkerCount,\s*"
    r"\[\]\(const std::thread& worker\) \{ return worker\.joinable\(\); \}\);",
    "return imageLoad_.ForegroundWorkersReady(kLoadWorkerCount);",
    1,
    "foreground readiness query",
)
main = replace_exact(
    main,
    "imageLoad_.UpgradeWorkerThread() = std::thread([this]() {",
    "imageLoad_.StartUpgradeWorker([this]() {",
    1,
    "start upgrade worker through runtime",
)
main = replace_exact(
    main,
    "if (imageLoad_.ForegroundWorkerThreads()[workerIndex].joinable()) continue;",
    "if (imageLoad_.ForegroundWorkerJoinable(workerIndex)) continue;",
    1,
    "foreground start joinable query",
)
main = replace_exact(
    main,
    "imageLoad_.ForegroundWorkerThreads()[workerIndex] = std::thread([this, workerIndex]() {",
    "imageLoad_.StartForegroundWorker(workerIndex, [this, workerIndex]() {",
    1,
    "start foreground worker through runtime",
)
main = replace_exact(
    main,
    "        if (imageLoad_.UpgradeWorkerJoinable()) imageLoad_.UpgradeWorkerThread().join();",
    "        imageLoad_.JoinUpgradeWorker();",
    1,
    "join upgrade worker through runtime",
)
main = replace_exact(
    main,
    "        for (std::thread& worker : imageLoad_.ForegroundWorkerThreads()) {\n"
    "            if (worker.joinable()) worker.join();\n"
    "        }\n"
    "        imageLoad_.ForegroundWorkerThreads().clear();",
    "        imageLoad_.JoinForegroundWorkers();",
    1,
    "join foreground workers through runtime",
)

# Pdf scalar setters. Handle compound wheel updates before plain assignment.
main = replace_regex(
    main,
    r"pdfRuntime_\.WheelRemainder\(\) \+= ([^;\n]+);",
    r"pdfRuntime_.SetWheelRemainder(pdfRuntime_.WheelRemainder() + \1);",
    1,
    "wheel remainder increment",
)
main = replace_regex(
    main,
    r"pdfRuntime_\.WheelRemainder\(\) -= ([^;\n]+);",
    r"pdfRuntime_.SetWheelRemainder(pdfRuntime_.WheelRemainder() - \1);",
    1,
    "wheel remainder decrement",
)

setter_names = {
    "PageSelectionActive": "SetPageSelectionActive",
    "ThumbnailBatchBusy": "SetThumbnailBatchBusy",
    "PhotoshopBusy": "SetPhotoshopBusy",
    "ExportBusy": "SetExportBusy",
    "Zoom": "SetZoom",
    "Fit": "SetFit",
    "ZoomScrubbing": "SetZoomScrubbing",
    "ZoomScrubStartX": "SetZoomScrubStartX",
    "ZoomScrubStartScale": "SetZoomScrubStartScale",
    "GalleryScrollRow": "SetGalleryScrollRow",
    "WheelRemainder": "SetWheelRemainder",
    "GalleryPrefetchPending": "SetGalleryPrefetchPending",
    "PhotoshopCompleted": "SetPhotoshopCompleted",
    "PhotoshopTotal": "SetPhotoshopTotal",
    "ExportCompleted": "SetExportCompleted",
    "ExportTotal": "SetExportTotal",
}
for getter, setter in setter_names.items():
    pattern = rf"pdfRuntime_\.{getter}\(\)\s*=\s*([^;\n]+);"
    main, count = re.subn(pattern, rf"pdfRuntime_.{setter}(\1);", main)
    if getter not in {"PhotoshopCompleted", "PhotoshopTotal", "ExportCompleted", "ExportTotal"} and count == 0:
        raise AssertionError(f"no assignments transformed for {getter}")

main = main.replace("++pdfRuntime_.GalleryGeneration()", "pdfRuntime_.AdvanceGalleryGeneration()")
main = main.replace("++pdfRuntime_.PhotoshopGeneration()", "pdfRuntime_.AdvancePhotoshopGeneration()")
main = main.replace("++pdfRuntime_.ExportGeneration()", "pdfRuntime_.AdvanceExportGeneration()")

# Pdf selection container mutations.
main = main.replace(
    "std::fill(pdfRuntime_.PageSelection().begin(), pdfRuntime_.PageSelection().end(), true);",
    "pdfRuntime_.SetAllPagesSelected(true);",
)
main = main.replace(
    "std::fill(pdfRuntime_.PageSelection().begin(), pdfRuntime_.PageSelection().end(), false);",
    "pdfRuntime_.SetAllPagesSelected(false);",
)
main = replace_exact(
    main,
    "for (std::size_t i = 0; i < pdfRuntime_.PageSelection().size(); ++i) pdfRuntime_.PageSelection()[i] = !pdfRuntime_.PageSelection()[i];",
    "pdfRuntime_.InvertPageSelection();",
    1,
    "invert page selection",
)
main = main.replace(
    "pdfRuntime_.PageSelection().assign(pdfRuntime_.Document().PageCount(), false);",
    "pdfRuntime_.ResetPageSelection(pdfRuntime_.Document().PageCount());",
)
main = replace_exact(
    main,
    "pdfRuntime_.PageSelection()[*page] = !pdfRuntime_.PageSelection()[*page];",
    "pdfRuntime_.SetPageSelected(*page, !pdfRuntime_.PageSelection()[*page]);",
    1,
    "toggle selected page",
)
main = replace_regex(
    main,
    r"pdfRuntime_\.PageSelection\(\)\[([^\]]+)\] = true;",
    r"pdfRuntime_.SetPageSelected(\1, true);",
    3,
    "page selection writes",
)
if "pdfRuntime_.PageSelection().assign(" in main:
    raise AssertionError("raw page selection assign remains")
if re.search(r"pdfRuntime_\.PageSelection\(\)\[[^\]]+\]\s*=", main):
    raise AssertionError("raw page selection element assignment remains")

main = main.replace("pdfRuntime_.SelectionAnchor().reset();", "pdfRuntime_.ClearSelectionAnchor();")
main = replace_regex(
    main,
    r"pdfRuntime_\.SelectionAnchor\(\)\s*=\s*([^;\n]+);",
    r"pdfRuntime_.SetSelectionAnchor(\1);",
    1,
    "selection anchor writes",
)

# Pdf thumbnail maps and promotion queue.
main = main.replace("pdfRuntime_.ThumbnailImages().clear();", "pdfRuntime_.ClearThumbnailImages();")
main = replace_regex(
    main,
    r"for \(auto it = pdfRuntime_\.ThumbnailImages\(\)\.begin\(\); it != pdfRuntime_\.ThumbnailImages\(\)\.end\(\);\) \{\s*"
    r"if \(keep\.find\(it->first\) == keep\.end\(\)\) it = pdfRuntime_\.ThumbnailImages\(\)\.erase\(it\);\s*"
    r"else \+\+it;\s*\}",
    "pdfRuntime_.PruneThumbnailImages(keep);",
    1,
    "prune thumbnail images",
    flags=re.DOTALL,
)
main = replace_regex(
    main,
    r"pdfRuntime_\.ThumbnailImages\(\)\[([^\]]+)\]\s*=\s*([^;\n]+);",
    r"pdfRuntime_.StoreThumbnailImage(\1, \2);",
    1,
    "store thumbnail image",
)

main = replace_regex(
    main,
    r"for \(auto& entry : pdfRuntime_\.ThumbnailBitmaps\(\)\) SafeRelease\(entry\.second\);\s*"
    r"pdfRuntime_\.ThumbnailBitmaps\(\)\.clear\(\);",
    "for (ID2D1Bitmap* thumbnailBitmap : pdfRuntime_.TakeThumbnailBitmaps()) SafeRelease(thumbnailBitmap);",
    2,
    "clear thumbnail bitmaps",
)
main = replace_regex(
    main,
    r"for \(auto it = pdfRuntime_\.ThumbnailBitmaps\(\)\.begin\(\); it != pdfRuntime_\.ThumbnailBitmaps\(\)\.end\(\);\) \{\s*"
    r"if \(keep\.find\(it->first\) == keep\.end\(\)\) \{ SafeRelease\(it->second\); it = pdfRuntime_\.ThumbnailBitmaps\(\)\.erase\(it\); \}\s*"
    r"else \+\+it;\s*\}",
    "for (ID2D1Bitmap* thumbnailBitmap : pdfRuntime_.TakeThumbnailBitmapsNotIn(keep)) SafeRelease(thumbnailBitmap);",
    1,
    "prune thumbnail bitmaps",
    flags=re.DOTALL,
)
main = replace_regex(
    main,
    r"pdfRuntime_\.ThumbnailBitmaps\(\)\[([^\]]+)\]\s*=\s*([^;\n]+);",
    r"pdfRuntime_.StoreThumbnailBitmap(\1, \2);",
    1,
    "store thumbnail bitmap",
)
main = main.replace("pdfRuntime_.ThumbnailGpuPromotionQueue().clear();", "pdfRuntime_.ClearThumbnailGpuPromotionQueue();")
main = main.replace("pdfRuntime_.ThumbnailGpuPromotionQueue().push_back(pageIndex);", "pdfRuntime_.QueueThumbnailGpuPromotion(pageIndex);")
main = main.replace("pdfRuntime_.ThumbnailGpuPromotionQueue().pop_front();", "pdfRuntime_.PopThumbnailGpuPromotion();")

# Pdf cancel token mutation.
for name in ("Gallery", "Photoshop", "Export"):
    main = main.replace(
        f"if (pdfRuntime_.{name}Cancel()) pdfRuntime_.{name}Cancel()->store(true, std::memory_order_relaxed);",
        f"pdfRuntime_.Cancel{name}Operation();",
    )
    main = main.replace(
        f"pdfRuntime_.{name}Cancel() = std::make_shared<std::atomic<bool>>(false);",
        f"pdfRuntime_.Reset{name}Cancel();",
    )

# Final raw-write checks for PdfSessionRuntime.
for getter in setter_names:
    if re.search(rf"pdfRuntime_\.{getter}\(\)\s*(?:=|\+=|-=)", main):
        raise AssertionError(f"raw PdfSession scalar mutation remains: {getter}")
for token in (
    "pdfRuntime_.ThumbnailImages().clear()",
    "pdfRuntime_.ThumbnailImages().erase(",
    "pdfRuntime_.ThumbnailBitmaps().clear()",
    "pdfRuntime_.ThumbnailBitmaps().erase(",
    "pdfRuntime_.ThumbnailGpuPromotionQueue().clear()",
    "pdfRuntime_.ThumbnailGpuPromotionQueue().push_back(",
    "pdfRuntime_.ThumbnailGpuPromotionQueue().pop_front()",
):
    if token in main:
        raise AssertionError(f"raw PdfSession container mutation remains: {token}")

for token in ("ForegroundWorkerThreads()", "UpgradeWorkerThread()", "RecipePreviewThreads()"):
    if token in main:
        raise AssertionError(f"raw runtime thread accessor remains in main: {token}")

write("src/main.cpp", main)


# -----------------------------------------------------------------------------
# Architecture contract: make the sealed ownership boundary permanent.
# -----------------------------------------------------------------------------
contract = read("tools/test_architecture_ownership_contract.py")
if "import re\n" not in contract:
    contract = contract.replace("from pathlib import Path\n", "from pathlib import Path\nimport re\n", 1)
contract = contract.replace(
    "MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8')\n",
    "MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8')\n"
    "IMAGE_LOAD = (ROOT / 'src' / 'image_load_runtime.h').read_text(encoding='utf-8')\n"
    "EDIT_RUNTIME = (ROOT / 'src' / 'edit_workspace_runtime.h').read_text(encoding='utf-8')\n"
    "PDF_RUNTIME = (ROOT / 'src' / 'pdf_session_runtime.h').read_text(encoding='utf-8')\n",
    1,
)
append_marker = "print('PASS: Phase 0-10 architecture ownership and evidence contract')"
if append_marker not in contract:
    raise AssertionError("architecture contract append marker missing")
sealing_contract = r'''# PR02: runtime owners must not leak mutable worker/container/state ownership.
for raw in ('ForegroundWorkerThreads()', 'UpgradeWorkerThread()'):
    assert raw not in IMAGE_LOAD, f'ImageLoadRuntime raw worker ownership leaked again: {raw}'
assert 'RecipePreviewThreads()' not in EDIT_RUNTIME, 'EditWorkspaceRuntime raw preview thread ownership leaked again'
for behavior in (
    'StartForegroundWorker', 'JoinForegroundWorkers', 'StartUpgradeWorker', 'JoinUpgradeWorker',
    'StartRecipePreviewWorker', 'ReapFinishedRecipePreviewWorkers', 'CancelRecipePreviewSynchronousIo',
):
    assert behavior in IMAGE_LOAD + EDIT_RUNTIME, f'sealed runtime behavior API missing: {behavior}'

mutable_ref_accessor = re.compile(r'^\s*(?!const\s).*&\s+([A-Za-z_]\w*)\(\)\s+noexcept', re.MULTILINE)
pdf_mutable_refs = set(mutable_ref_accessor.findall(PDF_RUNTIME))
# Async is a nested behavior owner used by the shared lifecycle helper. TextTooltipText is
# stable Win32 tooltip backing storage; neither grants mutable session/container ownership.
assert pdf_mutable_refs <= {'Async', 'TextTooltipText'}, f'PdfSessionRuntime mutable refs leaked: {sorted(pdf_mutable_refs)}'
for behavior in (
    'SetPageSelectionActive', 'SetAllPagesSelected', 'SetPageSelected', 'SetSelectionAnchor',
    'AdvanceGalleryGeneration', 'AdvancePhotoshopGeneration', 'AdvanceExportGeneration',
    'SetZoom', 'SetFit', 'SetZoomScrubbing', 'SetGalleryScrollRow', 'SetWheelRemainder',
    'ClearThumbnailImages', 'PruneThumbnailImages', 'TakeThumbnailBitmaps',
    'ClearThumbnailGpuPromotionQueue', 'CancelGalleryOperation', 'CancelPhotoshopOperation',
    'CancelExportOperation',
):
    assert behavior in PDF_RUNTIME, f'PdfSessionRuntime behavior API missing: {behavior}'

for raw in ('ForegroundWorkerThreads()', 'UpgradeWorkerThread()', 'RecipePreviewThreads()'):
    assert raw not in MAIN, f'ViewerApp reclaimed runtime worker ownership: {raw}'

'''
contract = contract.replace(append_marker, sealing_contract + append_marker, 1)
write("tools/test_architecture_ownership_contract.py", contract)

print("PASS: PR02 runtime API sealing transform applied")
