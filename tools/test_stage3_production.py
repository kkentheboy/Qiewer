"""Bounded real ViewerApp handlers; all fixtures/settings remain project-local."""
from __future__ import annotations

import ctypes
from ctypes import wintypes
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import sys
import time

from PIL import Image, ImageChops, ImageDraw, ImageFont

import test_gui_stress as gui
from test_progressive_draft_delivery import viewer, wait_for


if sys.platform == "win32":
    gui.kernel32.CreateEventW.argtypes = [
        ctypes.c_void_p, wintypes.BOOL, wintypes.BOOL, wintypes.LPCWSTR,
    ]
    gui.kernel32.CreateEventW.restype = wintypes.HANDLE



def record_raster_desktop_context(root: Path, phase: str, viewer_pid=None, hwnd=None) -> None:
    """Read-only evidence; never switch desktops or change the caller-suite result."""
    if sys.platform != "win32":
        return
    snapshot = {"phase": phase, "harness_pid": os.getpid(), "viewer_pid": viewer_pid}
    try:
        k = ctypes.WinDLL("kernel32", use_last_error=True)
        u = ctypes.WinDLL("user32", use_last_error=True)

        wts = ctypes.WinDLL("wtsapi32", use_last_error=True)

        def api(dll, name, result, *args):
            fn = getattr(dll, name)
            fn.restype = result
            fn.argtypes = list(args)
            return fn

        session_id = api(k, "ProcessIdToSessionId", wintypes.BOOL,
                         wintypes.DWORD, ctypes.POINTER(wintypes.DWORD))
        active_console = api(k, "WTSGetActiveConsoleSessionId", wintypes.DWORD)
        current_thread = api(k, "GetCurrentThreadId", wintypes.DWORD)
        window_station = api(u, "GetProcessWindowStation", wintypes.HANDLE)
        thread_desktop = api(u, "GetThreadDesktop", wintypes.HANDLE, wintypes.DWORD)
        input_desktop = api(u, "OpenInputDesktop", wintypes.HANDLE,
                            wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
        close_desktop = api(u, "CloseDesktop", wintypes.BOOL, wintypes.HANDLE)
        object_info = api(u, "GetUserObjectInformationW", wintypes.BOOL,
                          wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p,
                          wintypes.DWORD, ctypes.POINTER(wintypes.DWORD))
        window_thread = api(u, "GetWindowThreadProcessId", wintypes.DWORD,
                            wintypes.HWND, ctypes.POINTER(wintypes.DWORD))
        metrics = api(u, "GetSystemMetrics", ctypes.c_int, ctypes.c_int)

        query_session = api(wts, "WTSQuerySessionInformationW", wintypes.BOOL,
                            wintypes.HANDLE, wintypes.DWORD, ctypes.c_int,
                            ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(wintypes.DWORD))
        free_session = api(wts, "WTSFreeMemory", None, ctypes.c_void_p)

        def session(pid):
            value = wintypes.DWORD()
            if session_id(pid, ctypes.byref(value)):
                return value.value
            return {"winerror": ctypes.get_last_error()}

        def session_connect_state(session_number):
            if type(session_number) is not int:
                return {"error": "session id unavailable"}
            buffer = ctypes.c_void_p()
            size = wintypes.DWORD()
            # WTS_CURRENT_SERVER_HANDLE = NULL; WTSConnectState = 8.
            if not query_session(None, session_number, 8, ctypes.byref(buffer), ctypes.byref(size)):
                return {"winerror": ctypes.get_last_error()}
            try:
                if not buffer.value or size.value < ctypes.sizeof(ctypes.c_int):
                    return {"error": "invalid WTSConnectState buffer", "bytes": size.value}
                return ctypes.cast(buffer, ctypes.POINTER(ctypes.c_int)).contents.value
            finally:
                if buffer.value:
                    free_session(buffer)

        def object_name(handle):
            if not handle:
                return {"winerror": ctypes.get_last_error()}
            value = ctypes.create_unicode_buffer(512)
            needed = wintypes.DWORD()
            if object_info(handle, 2, value, ctypes.sizeof(value), ctypes.byref(needed)):
                return value.value
            return {"winerror": ctypes.get_last_error()}

        class UserObjectFlags(ctypes.Structure):
            _fields_ = [("inherit", wintypes.BOOL), ("reserved", wintypes.BOOL),
                        ("flags", wintypes.DWORD)]

        snapshot["harness_session"] = session(os.getpid())
        snapshot["harness_connect_state"] = session_connect_state(snapshot["harness_session"])
        console = active_console()
        snapshot["active_console_session"] = None if console == 0xffffffff else console
        snapshot["monitor_count"] = metrics(80)  # SM_CMONITORS
        snapshot["remote_session"] = bool(metrics(0x1000))  # SM_REMOTESESSION
        station = window_station()
        snapshot["window_station"] = object_name(station)
        if station:
            flags = UserObjectFlags()
            needed = wintypes.DWORD()
            if object_info(station, 1, ctypes.byref(flags), ctypes.sizeof(flags), ctypes.byref(needed)):
                snapshot["window_station_visible"] = bool(flags.flags & 1)  # WSF_VISIBLE
            else:
                snapshot["window_station_visible"] = {"winerror": ctypes.get_last_error()}
        snapshot["harness_thread_desktop"] = object_name(thread_desktop(current_thread()))
        desktop = input_desktop(0, False, 1)  # DESKTOP_READOBJECTS; no switch access
        try:
            snapshot["input_desktop"] = object_name(desktop)
        finally:
            if desktop:
                if not close_desktop(desktop):
                    snapshot["close_input_desktop_error"] = ctypes.get_last_error()
        if viewer_pid is not None:
            snapshot["viewer_session"] = session(viewer_pid)
        if hwnd:
            actual_pid = wintypes.DWORD()
            tid = window_thread(hwnd, ctypes.byref(actual_pid))
            snapshot["viewer_window_pid"] = actual_pid.value
            snapshot["viewer_window_thread"] = tid
            snapshot["viewer_thread_desktop"] = (
                object_name(thread_desktop(tid)) if tid else {"winerror": ctypes.get_last_error()})
    except (OSError, AttributeError, ctypes.ArgumentError) as error:
        snapshot["probe_error"] = repr(error)
    try:
        with (root / "desktop-context.jsonl").open("a", encoding="utf-8") as stream:
            stream.write(json.dumps(snapshot, ensure_ascii=False) + "\n")
    except OSError as error:
        print(f"desktop diagnostic artifact write failed: {error}", file=sys.stderr)
    print("[RASTER_DESKTOP_CONTEXT] " + json.dumps(snapshot, ensure_ascii=False))


def write_pdf_fixture(path: Path, page_count: int = 8) -> None:
    """Write a small real PDF so the ViewerApp opens the PDF production route."""
    objects: list[bytes] = [b"<< /Type /Catalog /Pages 2 0 R >>", b""]
    kids: list[str] = []
    font_object = 3 + 2 * page_count
    for page in range(page_count):
        page_object = 3 + 2 * page
        content_object = page_object + 1
        kids.append(f"{page_object} 0 R")
        objects.append((
            f"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 240 180] "
            f"/Resources << /Font << /F1 {font_object} 0 R >> >> "
            f"/Contents {content_object} 0 R >>"
        ).encode("ascii"))
        stream = f"BT /F1 16 Tf 32 100 Td (Stage3 PDF Page {page + 1}) Tj ET\n".encode("ascii")
        objects.append(
            b"<< /Length " + str(len(stream)).encode("ascii") +
            b" >>\nstream\n" + stream + b"endstream"
        )
    objects[1] = (b"<< /Type /Pages /Kids [" + " ".join(kids).encode("ascii") +
                  f"] /Count {page_count} >>".encode("ascii"))
    objects.append(b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>")
    pdf = bytearray(b"%PDF-1.4\n")
    offsets = [0] * (len(objects) + 1)
    for index, obj in enumerate(objects, start=1):
        offsets[index] = len(pdf)
        pdf.extend(f"{index} 0 obj\n".encode("ascii"))
        pdf.extend(obj)
        pdf.extend(b"\nendobj\n")
    xref = len(pdf)
    pdf.extend(f"xref\n0 {len(objects) + 1}\n".encode("ascii"))
    pdf.extend(b"0000000000 65535 f \n")
    for offset in offsets[1:]:
        pdf.extend(f"{offset:010d} 00000 n \n".encode("ascii"))
    pdf.extend(
        f"trailer\n<< /Size {len(objects) + 1} /Root 1 0 R >>\n"
        f"startxref\n{xref}\n%%EOF\n".encode("ascii")
    )
    path.write_bytes(pdf)


def check_inspector_parent_paint(process, hwnd: int, root: Path) -> None:
    """Observe natural parent paints after native child expansion; never force repaint."""
    import test_pr66_settings_gui as ui
    source_path = Path(__file__).resolve().parents[1] / "src" / "main.cpp"
    source = source_path.read_text(encoding="utf-8-sig")
    ids = {name: ui.resolve_const(source, name, source_path)[0]
           for name in ("kButtonAutoOptimize", "kEditorToolColor", "kEditorColorExposure", "kEditorExit")}
    ui.send_message_timeout(hwnd, ui.WM_COMMAND, ids["kButtonAutoOptimize"], 0, 1500)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        label = ui.user32.GetDlgItem(hwnd, ids["kEditorColorExposure"])
        if label:
            break
        time.sleep(0.05)
    else:
        raise AssertionError("Inspector natural-paint fixture did not enter Full Editor")
    # The harness may start after another controlled case left a non-color
    # editor tool active. Select Color Adjustment explicitly through its real
    # toolbar command before measuring the Inspector paint path.
    ui.send_message_timeout(hwnd, ui.WM_COMMAND, ids["kEditorToolColor"], 0, 1500)
    bars = []
    ui.user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    ui.user32.GetClassNameW.restype = ctypes.c_int
    for child in ui.enumerate_direct_children(hwnd):
        name = ctypes.create_unicode_buffer(64)
        ui.user32.GetClassNameW(child, name, len(name))
        if name.value.casefold() == "scrollbar":
            bars.append(child)
    if len(bars) != 2:
        raise AssertionError("Inspector does not own independent parameter/history scrollbar controls")
    inspector_bar = min(bars, key=lambda control: ui.window_rect_in_parent(control, hwnd)[1])
    # Each editor tool retains its own Inspector scroll offset. Start this
    # fixture at the top so the Exposure row is a visible, real target rather
    # than accidentally inheriting the previous tool's scroll position.
    ui.send_message_timeout(hwnd, ui.WM_VSCROLL, ui.SB_TOP, inspector_bar, 1500)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        label = ui.user32.GetDlgItem(hwnd, ids["kEditorColorExposure"])
        if label and ui.user32.IsWindowVisible(label):
            break
        time.sleep(0.05)
    else:
        raise AssertionError("Inspector natural-paint fixture did not activate Color Adjustment")
    foreground, _ = ui.request_owned_foreground(hwnd, process.pid)
    if not foreground:
        raise AssertionError("Inspector natural-paint fixture could not verify foreground")
    layout_header = source_path.with_name("toolbar_layout.h").read_text(encoding="utf-8-sig")
    parameter_enum = layout_header.split("enum class EditorParameterKind", 1)[1].split("};", 1)[0]
    parameter_ids = {name: int(index) for name, index in re.findall(r"(\w+)\s*=\s*(\d+)", parameter_enum)}
    value_base = ui.resolve_const(source.replace("static constexpr", "constexpr"),
                                 "kEditorParameterValueBase", source_path)[0]
    numeric = ui.user32.GetDlgItem(hwnd, value_base + parameter_ids["Exposure"])
    undo_id = ui.resolve_const(source, "kEditorUndo", source_path)[0]
    color_reset_id = ui.resolve_const(source, "kEditorColorReset", source_path)[0]
    header_reference = None
    header_box = None
    try:
        for cycle in range(4):
            ui.send_message_timeout(label, 0x0201, 1, (10 << 16) | 20, 1500)
            ui.send_message_timeout(label, 0x0202, 0, (10 << 16) | 20, 1500)
            # Disclosure waits for Windows to distinguish a double click.
            time.sleep(ui.user32.GetDoubleClickTime() / 1000.0 + 0.05)
            ui.send_message_timeout(numeric, 0x0201, 1, (8 << 16) | 10, 1500)
            ui.send_message_timeout(numeric, 0x0202, 0, (8 << 16) | 10, 1500)
            draft = ctypes.create_unicode_buffer(str((cycle + 1) * 0.25))
            ui.send_message_timeout(numeric, ui.WM_SETTEXT, 0, ctypes.addressof(draft), 1500)
            ui.send_message_timeout(numeric, 0x0100, 13, 0, 1500)
            time.sleep(0.3)
            foreground, _ = ui.request_owned_foreground(hwnd, process.pid)
            if not foreground:
                raise AssertionError("Inspector natural-paint capture could not regain verified foreground")
            image, error = ui.capture_owned_settings(hwnd, process.pid)
            if image is None:
                raise AssertionError(f"Inspector natural-paint capture unavailable: {error}")
            image.save(root / f"inspector-natural-paint-{cycle}.png")
            row = ui.window_rect_in_parent(label, hwnd)
            canvas = image.crop((row[0] // 4, image.height // 3,
                                 row[0] * 3 // 4, image.height * 2 // 3))
            header = image.crop((row[0], 0, row[2] - 20, max(24, row[1] // 3)))
            if all(min(channel) >= 245 for channel in canvas.getextrema()):
                raise AssertionError("Inspector child update blanked the accepted image canvas")
            if all(min(channel) >= 230 for channel in header.getextrema()):
                raise AssertionError("Inspector child update erased the parent-drawn header")
            if header_reference is None:
                dpi = int(ui.user32.GetDpiForWindow(hwnd)) or 96
                header_box = (row[0], 0, row[2] - 20, round(40 * dpi / 96))
                header_reference = image.crop(header_box)
        # Reproduce source-preview updates plus child relayout at the end of
        # the scroll range; a warm title-toggle alone can hide retained-paint bugs.
        for index in range(20):
            draft = ctypes.create_unicode_buffer(str((index + 1) / 10))
            ui.send_message_timeout(numeric, ui.WM_SETTEXT, 0, ctypes.addressof(draft), 1500)
            ui.send_message_timeout(numeric, 0x0100, 13, 0, 1500)
        bars = []
        ui.user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
        ui.user32.GetClassNameW.restype = ctypes.c_int
        for child in ui.enumerate_direct_children(hwnd):
            name = ctypes.create_unicode_buffer(64)
            ui.user32.GetClassNameW(child, name, len(name))
            if name.value.casefold() == "scrollbar":
                bars.append(child)
        if len(bars) != 2:
            raise AssertionError("Inspector does not own independent parameter/history scrollbar controls")
        inspector_bar = min(bars, key=lambda control: ui.window_rect_in_parent(control, hwnd)[1])
        ui.send_message_timeout(hwnd, ui.WM_VSCROLL, ui.SB_BOTTOM, inspector_bar, 1500)
        for name, kind, value in (("kEditorEffectsGrain", "Grain", "35"),
                                  ("kEditorEffectsGrainSize", "GrainSize", "70")):
            title_id = ui.resolve_const(source, name, source_path)[0]
            title = ui.user32.GetDlgItem(hwnd, title_id)
            ui.send_message_timeout(title, 0x0201, 1, (10 << 16) | 20, 1500)
            ui.send_message_timeout(title, 0x0202, 0, (10 << 16) | 20, 1500)
            field = ui.user32.GetDlgItem(hwnd, value_base + parameter_ids[kind])
            draft = ctypes.create_unicode_buffer(value)
            ui.send_message_timeout(field, ui.WM_SETTEXT, 0, ctypes.addressof(draft), 1500)
            ui.send_message_timeout(field, 0x0100, 13, 0, 1500)
        ui.send_message_timeout(hwnd, ui.WM_VSCROLL, ui.SB_BOTTOM, inspector_bar, 1500)
        time.sleep(0.3)
        last_action = ui.user32.GetDlgItem(hwnd, color_reset_id)
        if not last_action or not ui.user32.IsWindowVisible(last_action):
            raise AssertionError("Inspector last action is hidden at the bottom of its scroll range")
        left, top, right, bottom = ui.window_rect_in_parent(last_action, hwnd)
        hit = ui.user32.ChildWindowFromPointEx
        hit.argtypes = [wintypes.HWND, wintypes.POINT, wintypes.UINT]
        hit.restype = wintypes.HWND
        skip_invisible = 0x0001  # CWP_SKIPINVISIBLE
        if hit(hwnd, wintypes.POINT((left + right) // 2, (top + bottom) // 2), skip_invisible) != last_action:
            raise AssertionError("Inspector last action does not receive hits at its visible position")
        foreground, _ = ui.request_owned_foreground(hwnd, process.pid)
        if not foreground:
            raise AssertionError("Inspector scrolled-paint capture could not regain verified foreground")
        image, error = ui.capture_owned_settings(hwnd, process.pid)
        if image is None:
            raise AssertionError(f"Inspector scrolled-paint capture unavailable: {error}")
        image.save(root / "inspector-natural-paint-scrolled-grain.png")
        difference = ImageChops.difference(header_reference, image.crop(header_box)).convert("L")
        changed = sum(value > 16 for value in difference.getdata())
        if changed > difference.width * difference.height * 0.01:
            raise AssertionError("Inspector scroll/preview update displaced its fixed parent header")
    finally:
        for _ in range(32):
            ui.send_message_timeout(hwnd, ui.WM_COMMAND, undo_id, 0, 1500)
        ui.send_message_timeout(hwnd, ui.WM_COMMAND, ids["kEditorExit"], 0, 1500)
    print("PASS natural parent image/header remain painted across repeated Inspector child toggles")


def check_ocr_scroll_capture(exe: Path, root: Path) -> None:
    import test_pr66_settings_gui as ui

    source = root / "ocr-scroll.png"
    fixture = Image.new("RGB", (1050, 2220), "white")
    draw = ImageDraw.Draw(fixture)
    font = ImageFont.truetype("arial.ttf", 28)
    for index in range(60):
        draw.text((45, 30 + index * 36), f"Sample line {index + 1:02d} of the OCR test", "black", font)
    fixture.save(source)

    user = ui.user32
    user.EnumThreadWindows.argtypes = [wintypes.DWORD, gui.EnumWindowsProc, wintypes.LPARAM]
    user.EnumThreadWindows.restype = wintypes.BOOL
    send = ui.send_message_timeout
    source_code = Path(__file__).resolve().parents[1] / "src" / "main.cpp"
    command = ui.resolve_const(source_code.read_text(encoding="utf-8-sig"), "kOperationOcr", source_code)[0]
    with gui.input_protocol._input_desktop(gui.input_protocol.USER32), viewer(exe, source) as (process, owner):
        wait_for(process, root / "Logs" / "Qiewer.log", "[NAV_FIRST_PRESENT]", timeout=15)
        send(owner, ui.WM_COMMAND, command)
        thread = user.GetWindowThreadProcessId(owner, None)
        matches = []

        @gui.EnumWindowsProc
        def find_popup(hwnd, _):
            if user.IsWindowVisible(hwnd) and ui.class_name(hwnd) == "QiewerOcrOverlay":
                matches.append(hwnd)
            return True

        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            matches.clear()
            user.EnumThreadWindows(thread, find_popup, 0)
            if matches:
                popup = matches[0]
                edit = next((child for child in ui.enumerate_direct_children(popup)
                             if ui.class_name(child).lower() == "edit" and user.IsWindowVisible(child)
                             and send(child, 0x000E) > 500), None)  # WM_GETTEXTLENGTH
                if edit:
                    break
            time.sleep(0.05)
        else:
            raise AssertionError("Local OCR did not produce the long result")

        foreground, _ = ui.request_owned_foreground(popup, process.pid)
        if not foreground:
            raise AssertionError("Could not acquire the test OCR window")
        bounds = wintypes.RECT()
        if not user.GetWindowRect(edit, ctypes.byref(bounds)):
            raise ctypes.WinError()
        top = wintypes.POINT(bounds.right, bounds.top)
        bottom = wintypes.POINT(bounds.right, bounds.bottom)
        if not user.ScreenToClient(popup, ctypes.byref(top)) or not user.ScreenToClient(popup, ctypes.byref(bottom)):
            raise ctypes.WinError()
        dpi = user.GetDpiForWindow(owner)
        scale = lambda dip: gui.kernel32.MulDiv(dip, dpi, 96)
        # The track is in the reserved gutter to the right of the native Edit.
        x = top.x + scale(20) - scale(4) - max(scale(6), 4) // 2
        start = (x & 0xffff) | (((top.y + scale(5)) & 0xffff) << 16)
        end = (x & 0xffff) | (((bottom.y - scale(5)) & 0xffff) << 16)

        def first_line():
            return send(edit, 0x00CE)  # EM_GETFIRSTVISIBLELINE

        def capture():
            info = ui.GUITHREADINFO()
            info.cbSize = ctypes.sizeof(info)
            if not user.GetGUIThreadInfo(thread, ctypes.byref(info)):
                raise ctypes.WinError()
            return info.hwndCapture

        for label, release in (("mouse-up", 0x0202), ("cancel", 0x001F), ("redrag", 0x0202)):
            send(edit, 0x00B6, 0, -1000)  # EM_LINESCROLL
            initial = first_line()
            send(popup, 0x0201, 1, start)  # WM_LBUTTONDOWN
            if capture() != popup:
                raise AssertionError(f"{label}: scrollbar did not take mouse capture")
            send(popup, 0x0200, 1, end)  # WM_MOUSEMOVE with MK_LBUTTON
            dragged = first_line()
            if dragged <= initial:
                raise AssertionError(f"{label}: active drag did not scroll: {initial} -> {dragged}")
            send(popup, release, 0, end if release == 0x0202 else 0)  # WM_LBUTTONUP or WM_CANCELMODE
            if capture():
                raise AssertionError(f"{label}: mouse capture survived release")
            released = first_line()
            send(popup, 0x0200, 0, start)
            moved = first_line()
            if moved != released:
                raise AssertionError(f"{label}: unpressed mouse move scrolled {released} -> {moved}")
            print(f"PASS OCR scrollbar {label}: drag {initial} -> {dragged}, hover stayed at {moved}")


def check_pdf_open_queue_recovery(process, hwnd, log, render_event):
    def probe(mode, timeout):
        result = gui.ULONG_PTR()
        sent = gui.user32.SendMessageTimeoutW(
            hwnd, 0x8000 + 77, 7, mode, gui.SMTO_ABORTIFHUNG, timeout, ctypes.byref(result))
        return bool(sent), ctypes.c_ssize_t(result.value).value

    gui.kernel32.ResetEvent(render_event)
    with ThreadPoolExecutor(max_workers=1) as executor:
        opening = executor.submit(probe, 1, 22000)
        if gui.kernel32.WaitForSingleObject(render_event, 8000) != 0:
            raise AssertionError("PDF reopen did not reach the renderer")
        for queued in range(20_001):
            if not gui.user32.PostMessageW(hwnd, 0, 0, 0):
                queue_error = ctypes.get_last_error()
                break
        else:
            raise AssertionError("owned window message queue did not reach quota")
        if queued < 9000 or queue_error != 1816:
            raise AssertionError(f"unexpected queue pressure: messages={queued} error={queue_error}")
        if opening.result(timeout=22) != (True, 1):
            raise AssertionError("PDF open unexpectedly posted to the saturated queue")
    text = wait_for(process, log, "posted=0 pending=1", timeout=3)
    assert "[PDF_OPEN_CLOSE_TEST]" in text
    deadline = time.monotonic() + 4
    while time.monotonic() < deadline:
        if probe(0, 1500) == (True, 0):
            print(f"PASS PDF OpenDocument survived queue quota ({queued} messages, error {queue_error})")
            return
        time.sleep(0.15)
    raise AssertionError("PDF open did not reach the owner timer after the queue drained")


def main() -> int:
    raster_mode = len(sys.argv) == 5 and sys.argv[3] == "--raster-fixture"
    raster_source = Path(sys.argv[4]).resolve() if raster_mode else None
    if raster_source is not None and not raster_source.is_file():
        raise ValueError("raster fixture must be an existing real image")
    pdf_mode = len(sys.argv) in (5, 6) and not raster_mode
    queued_open_close = pdf_mode and len(sys.argv) == 6 and sys.argv[5] == "--queued-open-close"
    queued_result_close = pdf_mode and len(sys.argv) == 6 and sys.argv[5] == "--queued-result-close"
    shutdown_mode = pdf_mode and len(sys.argv) == 6 and sys.argv[5] in (
        "--shutdown", "--queued-open-close", "--queued-result-close")
    pdf_queue_recovery = len(sys.argv) == 4 and sys.argv[3] == "--pdf-open-queue-recovery"
    pdf_ocr_recovery = len(sys.argv) == 4 and sys.argv[3] == "--pdf-ocr-recovery"
    pdf_start = len(sys.argv) == 4 and (sys.argv[3] == "--pdf-start" or pdf_queue_recovery or pdf_ocr_recovery)
    ocr_scroll = len(sys.argv) == 4 and sys.argv[3] == "--ocr-scroll-capture"
    pdf_caller = pdf_start or pdf_mode
    if len(sys.argv) not in (3, 4, 5, 6) or (len(sys.argv) == 4 and not (pdf_start or ocr_scroll)) or (
            pdf_mode and (not Path(sys.argv[3]).is_file() or sys.argv[4] not in ("worker", "in-process") or
                          (len(sys.argv) == 6 and not shutdown_mode))):
        print("usage: test_stage3_production.py <Qiewer.exe> <project-artifact-directory> "
              "[--raster-fixture <image> | --ocr-scroll-capture | --pdf-start | --pdf-open-queue-recovery | "
              "--pdf-ocr-recovery | <PDF> <worker|in-process> "
              "[--shutdown|--queued-open-close|--queued-result-close]]")
        return 2
    exe = Path(sys.argv[1]).resolve()
    root = Path(sys.argv[2]).resolve()
    if not root.is_relative_to(Path(__file__).resolve().parents[1]):
        raise ValueError("artifacts must stay in this project")
    pdf_source = Path(sys.argv[3]).resolve() if pdf_mode else None
    root.mkdir(parents=True, exist_ok=False)
    (root / "settings.ini").write_text(
        "[Window]\nStartMaximized=0\n[Viewing]\nUiAnimations=0\n"
        "[Session]\nOpenLastOnStartup=0\n" + ("[OCR]\nEngine=0\n" if ocr_scroll else ""), encoding="utf-8"
    )
    os.environ["QIEWER_CONTROLLED_GUI_TEST"] = "1"
    os.environ["QIEWER_VERBOSE_DIAGNOSTICS"] = "1"
    os.environ["QIEWER_CONTROLLED_GUI_TEST_ROOT"] = str(root)
    os.environ["TEMP"] = os.environ["TMP"] = str(root)
    if ocr_scroll:
        check_ocr_scroll_capture(exe, root)
        return 0
    for name, color in (("A.png", "red"), ("B.png", "green"), ("C.png", "blue"), ("Original.png", "red")):
        fixture = Image.new("RGB", (240, 160), color)
        if raster_source is not None and name in ("A.png", "Original.png"):
            with Image.open(raster_source) as photo:
                fixture = photo.convert("RGB").resize((240, 160))
        if name in ("A.png", "Original.png"):
            # Asymmetric pixels make flip/rotation/render assertions meaningful.
            fixture.paste("white", (0, 0, 80, 53))
            fixture.paste("black", (160, 106, 240, 160))
        fixture.save(root / name)
    source = root / "A.png"
    if pdf_mode:
        source = pdf_source
    elif pdf_start:
        source = root / "stage3.pdf"
        write_pdf_fixture(source)
    if pdf_caller:
        # These bounded delays make cancellation happen after the production
        # caller has entered the backend. They are read only when controlled
        # GUI mode is enabled and are cleared with this test process.
        delay = "3000" if pdf_queue_recovery else ("200" if pdf_mode else "120")
        os.environ["QIEWER_PDF_TEST_RENDER_DELAY_MS"] = delay
        os.environ["QIEWER_PDF_TEST_INPROCESS_DELAY_MS"] = delay
    if pdf_mode:
        os.environ["QIEWER_PDF_WORKER"] = "0" if sys.argv[4] == "in-process" else "1"
    if pdf_queue_recovery:
        os.environ["QIEWER_PDF_WORKER"] = "0"
    render_event = None
    if pdf_caller:
        render_event_name = f"Local\\QiewerPdfRenderStarted-{os.getpid()}-{time.time_ns()}"
        render_event = gui.kernel32.CreateEventW(None, True, False, render_event_name)
        if not render_event:
            raise ctypes.WinError(ctypes.get_last_error())
        os.environ["QIEWER_PDF_TEST_OPEN_POSTED_EVENT" if queued_open_close else
                   "QIEWER_PDF_TEST_RENDER_STARTED_EVENT"] = render_event_name
    open_event = None
    if pdf_queue_recovery:
        open_event_name = render_event_name + "-OpenPosted"
        open_event = gui.kernel32.CreateEventW(None, True, False, open_event_name)
        if not open_event:
            gui.kernel32.CloseHandle(render_event)
            raise ctypes.WinError(ctypes.get_last_error())
        os.environ["QIEWER_PDF_TEST_OPEN_POSTED_EVENT"] = open_event_name
    log = root / "Logs" / "Qiewer.log"
    if not pdf_caller:
        record_raster_desktop_context(root, "before-launch")
    try:
        with viewer(exe, source) as (process, hwnd):
            time.sleep(2)
            if not pdf_caller:
                record_raster_desktop_context(root, "window-created", process.pid, hwnd)
            if pdf_caller:
                deadline = time.monotonic() + 45
                while time.monotonic() < deadline:
                    ready = gui.ULONG_PTR()
                    if gui.user32.SendMessageTimeoutW(
                            hwnd, 0x8000 + 77, 3, 0, gui.SMTO_ABORTIFHUNG,
                            5000, ctypes.byref(ready)) and not ready.value:
                        break
                    if process.poll() is not None:
                        raise AssertionError("PDF Viewer exited before presentation")
                    time.sleep(0.1)
                else:
                    raise AssertionError("PDF did not present within 45s")
            if pdf_queue_recovery:
                check_pdf_open_queue_recovery(process, hwnd, log, render_event)
                return 0
            if pdf_ocr_recovery:
                recovered = gui.ULONG_PTR()
                if not gui.user32.SendMessageTimeoutW(
                        hwnd, 0x8000 + 77, 44, 0, gui.SMTO_ABORTIFHUNG, 25000,
                        ctypes.byref(recovered)) or recovered.value:
                    raise AssertionError(f"whole-document OCR did not recover: {recovered.value}")
                text = wait_for(process, log, "PASS whole-document PDF OCR without a posted wake", timeout=4)
                assert "[RETAINED_COMPLETION_TEST]" in text
                print("PASS whole-document PDF OCR result retained until owner timer delivery")
                return 0
            result = gui.ULONG_PTR()
            started = time.monotonic()
            request = 7 if shutdown_mode else (6 if pdf_caller else 2)
            deadline = time.monotonic() + 30
            invalid_result = ctypes.c_size_t(-1).value
            while True:
                if not gui.user32.SendMessageTimeoutW(
                    hwnd, 0x8000 + 77, request,
                    1 if queued_open_close else (2 if queued_result_close else 0),
                    gui.SMTO_ABORTIFHUNG, 20000,
                    ctypes.byref(result)
                ):
                    raise AssertionError("stage3 production caller suite timed out")
                # Both production handlers use -1 exclusively for an inactive
                # controlled test/session. A responsive window may exist before
                # the first raster presentation is ready. Retry only that
                # sentinel; never retry or hide a nonzero regression result.
                if result.value != invalid_result:
                    break
                if process.poll() is not None:
                    raise AssertionError(f"Viewer exited before caller suite: {process.returncode}")
                if time.monotonic() >= deadline:
                    kind = "PDF" if pdf_caller else "raster"
                    if not pdf_caller:
                        record_raster_desktop_context(root, "raster-session-inactive", process.pid, hwnd)
                    raise AssertionError(f"{kind} session did not become active for caller suite (result=-1)")
                time.sleep(0.25)
            if shutdown_mode:
                if result.value:
                    raise AssertionError(f"PDF shutdown probe failed result={result.value}")
                if not render_event or gui.kernel32.WaitForSingleObject(render_event, 10000) != 0:
                    raise AssertionError("PDF shutdown probe never entered the backend")
                if not queued_open_close and not gui.user32.PostMessageW(hwnd, gui.WM_CLOSE, 0, 0):
                    raise AssertionError("WM_CLOSE failed for active PDF shutdown probe")
                process.wait(timeout=22)
                if process.returncode != 0:
                    raise AssertionError(f"Qiewer exit code after PDF shutdown: {process.returncode:#x}")
                text = log.read_text(encoding="utf-8", errors="replace")
                if queued_open_close:
                    lines = text.splitlines()
                    queued_index = next((index for index, line in enumerate(lines)
                                         if "[PDF_OPEN_CLOSE_TEST]" in line and
                                         "posted=1 pending=1" in line), None)
                    if queued_index is None:
                        raise AssertionError("queued OpenDocument result was not owned by the existing mailbox")
                    if sys.argv[4] == "in-process" and not any(
                            "[PDF_NATIVE_RETIRE]" in line and "moduleLoaded=0 otherOwners=0" in line
                            for line in lines[queued_index + 1:]):
                        raise AssertionError("queued PDF backend did not retire before process exit")
                    print("PASS queued OpenDocument result retained through WM_CLOSE; backend retired; Viewer exited")
                    return 0
                if not any("[PDF_SHUTDOWN_TEST]" in line and " queued=1" in line
                           for line in text.splitlines()):
                    raise AssertionError("PDF shutdown probe did not queue the production request")
                if "cancel-before-join gallery=1" not in text:
                    raise AssertionError("PDF shutdown did not cancel producer token before joining")
                if queued_result_close:
                    queued_line = next(line for line in text.splitlines()
                                       if "[PDF_SHUTDOWN_TEST]" in line and " queued=1" in line)
                    pending = int(queued_line.split(" pending=", 1)[1].split()[0])
                    if pending <= 0 or " phase=2" not in queued_line:
                        raise AssertionError("PDF queued-result close had no retained completion")
                    print("PASS undispatched PDF result retained through WM_CLOSE; Viewer exited")
                    return 0
                print("PASS active PDF request entered backend; token cancelled before join; Viewer exited")
                return 0
            text = log.read_text(encoding="utf-8", errors="replace")
            tag = "PDF_CALLER_TEST" if pdf_caller else "STAGE3_TEST"
            complete = next((line for line in text.splitlines()
                             if f"[{tag}]" in line and " COMPLETE checks=" in line), None)
            failure_tags = (("[PDF_CALLER_TEST]",) if pdf_caller else
                            ("[STAGE3_TEST]", "[EDIT_SESSION_TEST]",
                             "[CACHE_BUDGET_TEST]", "[PDF_CALLER_TEST]"))
            failures = [line for line in text.splitlines()
                        if "FAIL " in line and any(item in line for item in failure_tags)]
            if pdf_caller and "production_refs=QueuePdfThumbnailBatch,RequestOcrForRegion" not in text:
                raise AssertionError("PDF caller test did not report both production caller references")
            if result.value or failures:
                raise AssertionError(f"production failures result={result.value}:\n" + "\n".join(failures))
            # The handler's return value is the suite's authoritative failure
            # count. Diagnostics logging is intentionally best-effort and may
            # drop the final completion line while a worker owns the log
            # rotation mutex; absence of that line does not change the test
            # result, so keep every check/result assertion and report the
            # missing marker explicitly instead of failing on log contention.
            if complete is not None:
                print(complete)
            else:
                print(f"PASS {tag} handler result={result.value}; completion marker absent (best-effort diagnostics)")
            if not gui.responsive(hwnd):
                raise AssertionError("Viewer is unresponsive after production suite")
            if not pdf_caller:
                check_inspector_parent_paint(process, hwnd, root)
            print(f"PASS real handler suite, elapsed={time.monotonic() - started:.3f}s")
        if process.returncode != 0:
            raise AssertionError(f"Qiewer exit code after handler suite: {process.returncode:#x}")
        print(f"PASS test-created Viewer exited; artifacts={root}")
        return 0
    finally:
        if open_event:
            gui.kernel32.CloseHandle(open_event)
        if render_event:
            gui.kernel32.CloseHandle(render_event)
        os.environ.pop("QIEWER_PDF_TEST_RENDER_STARTED_EVENT", None)
        os.environ.pop("QIEWER_PDF_TEST_OPEN_POSTED_EVENT", None)


if __name__ == "__main__":
    raise SystemExit(main())
