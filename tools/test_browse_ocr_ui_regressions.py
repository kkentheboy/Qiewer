from pathlib import Path
import sys

root = Path(__file__).resolve().parents[1]
main = (root / 'src' / 'main.cpp').read_text(encoding='utf-8')
overlay = (root / 'src' / 'ocr' / 'ocr_overlay.cpp').read_text(encoding='utf-8')
failures = []

def need(ok, msg):
    if not ok: failures.append(msg)

# Context popup: no erase/fill flash and hover only dirties affected rows.
need('case WM_ERASEBKGND:\n                return 1;' in main, 'context popup does not suppress erase flicker')
need('CreateCompatibleBitmap(' in main and 'BitBlt(screenDc' in main, 'context popup is not double buffered')
need('InvalidateContextPopupItem(previousHover);' in main and 'InvalidateContextPopupItem(hover);' in main,
     'context popup hover still invalidates the whole popup')

# Retired strength-control slot remains inert geometry so cleanup cannot recenter the accepted toolbar.
need('Preserve the retired strength-control slot as inert spacing' in main and
     'optimizeStrengthGap + buttonSize' in main,
     'retired strength slot no longer preserves normal-toolbar geometry')
need('strengthToggleButton_' not in main and 'place(strengthToggleButton_' not in main,
     'retired strength control returned to the normal toolbar')

# OCR is a stable split workspace: image left, readable/copyable content right.
need('bool OcrOverlay::BeginWorkspace' in overlay and 'mask_' not in overlay and
     'kMessageCloseRequested' in overlay,
     'OCR result panel still depends on the old image veil')
need('RECT OcrWorkspaceImageRect() const' in main and 'RECT OcrWorkspacePanelRect() const' in main and
     'ocrOverlay_.BeginWorkspace(' in main and 'PresentOcrResult(content)' in main,
     'OCR split workspace geometry or result update is missing')

# Fast navigation prompt only belongs to key release and tiny previews are used.
need('快速切换中，正在加载最新图片…' not in main, 'old in-burst fast navigation prompt still exists')
end_hold_start = main.find('void EndBrowseKeyHold(')
end_hold_end = main.find('void HandleKeyUp(', end_hold_start)
end_hold = main[end_hold_start:end_hold_end] if end_hold_start >= 0 and end_hold_end > end_hold_start else ''
need('快速切换完成，正在加载当前图片…' not in main and
     'LoadCurrent(true);' in end_hold and
     'PromoteSettledBrowsePreviewIfNeeded();' in end_hold,
     'fast navigation release does not settle immediately through the shared final-target path')
need('kFastBrowsePreviewEdge = 720' in main and
     'request.fastBrowsePreview' in main, 'fast browse thumbnail/proxy path is missing')
need('result->generation == currentGeneration' in main and 'SamePath(result->path, files_[currentIndex_])' in main,
     'foreground stale-generation/current-path guard is missing')

# Loading/status bubbles must measure wrapped text instead of fixed one-line heights.
need('DWRITE_TEXT_METRICS metrics{};' in main and 'DrawTextLayout(origin, layout' in main,
     'current image info does not measure wrapped DirectWrite text')
need('const float boxHeight = std::max(' in main and 'measuredHeight + verticalPadding * 2.0f' in main,
     'bottom-right info background is still fixed-height')

if failures:
    print('BROWSE/OCR/UI REGRESSION CONTRACT FAILED')
    for failure in failures:
        print('-', failure)
    sys.exit(1)
print('BROWSE/OCR/UI REGRESSION CONTRACT PASS')
