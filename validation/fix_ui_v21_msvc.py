#!/usr/bin/env python3
"""Apply reviewed MSVC compile fixes to the independently verified UI v2.1 tree."""
from pathlib import Path
import hashlib
import re
import subprocess
import sys

def change(path, edit):
    p = Path(path)
    data = p.read_bytes()
    new = edit(data)
    if new == data:
        raise RuntimeError("no fix applied: " + path)
    p.write_bytes(new)
    print("UI_V21_SOURCE_FIX=" + path, flush=True)

def replace(data, old, new, expected=1):
    count = data.count(old)
    if count != expected:
        raise RuntimeError(f"expected {expected} anchors, got {count}: {old[:100]!r}")
    return data.replace(old, new)

def settings(data):
    # The owner-draw subclass calls the existing switch classifier before its
    # later definition. Declare it alongside the existing state declaration.
    return replace(data, b"struct SettingsWindowState;",
        b"struct SettingsWindowState;" + (b"\r\n" if b"\r\n" in data else b"\n") +
        b"bool IsSettingsSwitch(const SettingsWindowState& state, HWND control);")

def panel_text(data):
    # Font size is immutable on IDWriteTextFormat. Use per-label layouts, with
    # the desired auxiliary size, clipping and alignment, and never mutate
    # the shared image-info format while painting either control.
    pattern = re.compile(
        rb"(?m)^([ ]+)const DWRITE_TEXT_ALIGNMENT oldAlignment = imageInfoTextFormat_->GetTextAlignment\(\);\r?\n"
        rb"[ ]+const DWRITE_PARAGRAPH_ALIGNMENT oldParagraph = imageInfoTextFormat_->GetParagraphAlignment\(\);\r?\n"
        rb"[ ]+const DWRITE_WORD_WRAPPING oldWrapping = imageInfoTextFormat_->GetWordWrapping\(\);\r?\n"
        rb"[ ]+const FLOAT oldFontSize = imageInfoTextFormat_->GetFontSize\(\);\r?\n"
        rb"[ ]+imageInfoTextFormat_->SetFontSize\(UiF\(fasticc::UiTypography::auxiliary\)\);\r?\n"
        rb"[ ]+imageInfoTextFormat_->SetTextAlignment\((DWRITE_TEXT_ALIGNMENT_(?:CENTER|LEADING))\);\r?\n"
        rb"[ ]+imageInfoTextFormat_->SetParagraphAlignment\(DWRITE_PARAGRAPH_ALIGNMENT_CENTER\);\r?\n"
        rb"[ ]+imageInfoTextFormat_->SetWordWrapping\(DWRITE_WORD_WRAPPING_NO_WRAP\);\r?\n"
        rb"([\s\S]*?)"
        rb"[ ]+renderTarget_->DrawTextW\(([^,\r\n]+), ([^,\r\n]+), imageInfoTextFormat_, labelRect,\r?\n"
        rb"[ ]+foreground, D2D1_DRAW_TEXT_OPTIONS_CLIP\);\r?\n"
        rb"[ ]+imageInfoTextFormat_->SetTextAlignment\(oldAlignment\);\r?\n"
        rb"[ ]+imageInfoTextFormat_->SetParagraphAlignment\(oldParagraph\);\r?\n"
        rb"[ ]+imageInfoTextFormat_->SetWordWrapping\(oldWrapping\);\r?\n"
        rb"[ ]+imageInfoTextFormat_->SetFontSize\(oldFontSize\);"
    )
    def make(m):
        indent, alignment, label_setup, label, length = m.groups()
        eol = b"\r\n" if b"\r\n" in m[0] else b"\n"
        lines = [
            b"Microsoft::WRL::ComPtr<IDWriteTextLayout> labelLayout;",
            b"if (dwriteFactory_ && labelRect.right > labelRect.left &&",
            b"    labelRect.bottom > labelRect.top &&",
            b"    SUCCEEDED(dwriteFactory_->CreateTextLayout(",
            b"        " + label + b", " + length + b", imageInfoTextFormat_,",
            b"        labelRect.right - labelRect.left, labelRect.bottom - labelRect.top,",
            b"        labelLayout.GetAddressOf()))) {",
            b"    labelLayout->SetFontSize(UiF(fasticc::UiTypography::auxiliary), {0u, " + length + b"});",
            b"    labelLayout->SetTextAlignment(" + alignment + b");",
            b"    labelLayout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);",
            b"    labelLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);",
            b"    renderTarget_->DrawTextLayout(D2D1::Point2F(labelRect.left, labelRect.top),",
            b"        labelLayout.Get(), foreground, D2D1_DRAW_TEXT_OPTIONS_CLIP);",
            b"}",
        ]
        return label_setup + eol.join(indent + line for line in lines)
    new, count = pattern.subn(make, data)
    if count != 2 or b"imageInfoTextFormat_->SetFontSize(" in new:
        raise RuntimeError(f"expected exactly two panel-label fixes, got {count}")
    return new


def toolbar_scope(data):
    # The adaptive toolbar uses several block-local groupGap values. Keep the
    # outer default distinct and reference it from the helper so /W4 does not
    # report either C4456 shadowing or C4189 unused-local diagnostics.
    data = replace(data, b"const int groupGap = gap;", b"const int baseGroupGap = gap;")
    data = replace(data, b"return gap + (groupCount > 0 ?", b"return baseGroupGap + (groupCount > 0 ?")

    # The metadata card now owns shared trimming/ellipsis objects. Give the
    # shooting-text layout its own explicit names instead of shadowing them.
    pattern = re.compile(
        rb"(?m)^([ ]*)DWRITE_TRIMMING trimming\{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u\};\r?\n"
        rb"([ ]*)Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;\r?\n"
        rb"([ ]*)if \(SUCCEEDED\(dwriteFactory_->CreateEllipsisTrimmingSign\(imageInfoTextFormat_, &ellipsis\)\)\)\r?\n"
        rb"([ ]*)shootingLayout->SetTrimming\(&trimming, ellipsis.Get\(\)\);"
    )
    def rename_shooting_trimming(match):
        eol = b"\r\n" if b"\r\n" in match[0] else b"\n"
        indent1, indent2, indent3, indent4 = match.groups()
        lines = [
            indent1 + b"DWRITE_TRIMMING shootingTrimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};",
            indent2 + b"Microsoft::WRL::ComPtr<IDWriteInlineObject> shootingEllipsis;",
            indent3 + b"if (SUCCEEDED(dwriteFactory_->CreateEllipsisTrimmingSign(imageInfoTextFormat_, &shootingEllipsis)))",
            indent4 + b"shootingLayout->SetTrimming(&shootingTrimming, shootingEllipsis.Get());",
        ]
        return eol.join(lines)

    new, count = pattern.subn(rename_shooting_trimming, data)
    if count != 1:
        raise RuntimeError(f"expected exactly one shooting-layout trimming block, got {count}")
    if b"const int groupGap = gap;" in new or b"return gap + (groupCount > 0 ?" in new:
        raise RuntimeError("adaptive toolbar base-gap rename incomplete")
    if b"DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};" in new and b"shootingLayout->SetTrimming(&trimming, ellipsis.Get())" in new:
        raise RuntimeError("shooting-layout trimming shadow remains")
    return new

def main_source(data):
    return toolbar_scope(panel_text(data))

def compare_tests(data):
    # Pane zero is a valid result, so never test the new integer API as bool.
    data = replace(data, b"!IsPathDisplayedInOtherComparePane(0, a)", b"OtherComparePaneForDisplayedPath(0, a) == -1")
    data = replace(data, b"!IsPathDisplayedInOtherComparePane(1, a)", b"OtherComparePaneForDisplayedPath(1, a) == -1")
    data = replace(data, b"IsPathDisplayedInOtherComparePane(1, a)", b"OtherComparePaneForDisplayedPath(1, a) == 0")
    if b"IsPathDisplayedInOtherComparePane(" in data:
        raise RuntimeError("stale compare predicate remains")
    return data

def main():
    change("src/settings.cpp", settings)
    change("src/main.cpp", main_source)
    change("src/viewer_app_input_tests.inc", compare_tests)

if __name__ == "__main__":
    main()
