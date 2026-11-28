from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CENTER = (ROOT / "src" / "edit_control_centering.h").read_text(encoding="utf-8", errors="replace")
MAIN = (ROOT / "src" / "main.cpp").read_text(encoding="utf-8", errors="replace")


def require(text: str, token: str, label: str) -> None:
    if token not in text:
        raise AssertionError(f"missing {label}: {token}")


# 014 is a narrow paint repair for the same centered EDIT mechanism used by the
# search field and crop width/height fields. The vertical-centering geometry is
# retained; only the newly-created non-client padding gets an explicit fill.
require(CENTER, "case WM_NCPAINT: {", "centered edit non-client paint handler")
require(CENTER, "WS_BORDER", "native border preservation")
require(CENTER, "WS_EX_CLIENTEDGE", "native client-edge preservation")
require(CENTER, "GetWindowDC(hwnd)", "non-client DC paint")
require(CENTER, "WM_CTLCOLOREDIT", "same edit brush authority")
require(CENTER, "FillRect(dc, &strip, brush);", "non-client padding fill")

# Search/crop continue to use the same centering helper and their own color
# routing, so the padding automatically matches gray/orange search state and
# white crop edit state without duplicating color state inside the helper.
require(MAIN, "fasticc::MakeEditControlVerticallyCentered(thumbnailSearchEdit_);", "search centering helper")
transform_edit_helper = MAIN[MAIN.index("HWND CreateTransformEditControl("):MAIN.index("void EnsureCustomCropControls()")]
require(transform_edit_helper, "fasticc::MakeEditControlVerticallyCentered(edit);", "transform edit centering helper")
require(MAIN, "cropPixelWidthEdit_ = CreateTransformEditControl(", "crop width centering helper")
require(MAIN, "cropPixelHeightEdit_ = CreateTransformEditControl(", "crop height centering helper")
require(MAIN, "thumbnailSearchActiveBrush_", "applied-search orange brush")
require(MAIN, "editControlBrush_", "crop white brush")

print("PASS: Human Revision 014 contract")
