import argparse
import ctypes
from ctypes import wintypes
import io
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time

from viewer_app_source import read_viewer_app_main_body


def _build_jpeg_bytes(width: int, height: int) -> bytes:
    from PIL import Image

    image = Image.new('RGB', (width, height))
    pixels = [
        ((x * 13 + y * 5) % 256, (x * 7 + y * 19) % 256, (x * 3 + y * 29) % 256)
        for y in range(height)
        for x in range(width)
    ]
    image.putdata(pixels)
    buf = io.BytesIO()
    image.save(buf, format='JPEG', quality=88)
    return buf.getvalue()


def _packbits_solid_row(width: int, value: int) -> bytes:
    assert width % 128 == 0
    return bytes([129, value]) * (width // 128)


def _write_synthetic_psd(path: Path, version: int, width: int, height: int, thumb_w: int, thumb_h: int) -> None:
    thumb_jpeg = _build_jpeg_bytes(thumb_w, thumb_h)
    width_bytes = ((thumb_w * 24 + 31) // 32) * 4
    total_thumb_bytes = width_bytes * thumb_h
    irb_payload = struct.pack(
        '>IIIIIIHH',
        1,
        thumb_w,
        thumb_h,
        width_bytes,
        total_thumb_bytes,
        len(thumb_jpeg),
        24,
        1,
    ) + thumb_jpeg
    irb_block = bytearray()
    irb_block += b'8BIM'
    irb_block += struct.pack('>H', 1036)
    irb_block += b'\x00\x00'
    irb_block += struct.pack('>I', len(irb_payload))
    irb_block += irb_payload
    if len(irb_payload) & 1:
        irb_block += b'\x00'

    header = struct.pack('>4sH6sHIIHH', b'8BPS', version, b'\x00' * 6, 3, height, width, 8, 3)
    color_mode = struct.pack('>I', 0)
    resources = struct.pack('>I', len(irb_block)) + bytes(irb_block)
    layer_and_mask = struct.pack('>Q' if version == 2 else '>I', 0)
    compression = struct.pack('>H', 1)

    encoded_rows = [_packbits_solid_row(width, val) for val in (0x28, 0x78, 0xC8)]
    row_len = len(encoded_rows[0])
    count_fmt = '>I' if version == 2 else '>H'
    row_counts = struct.pack(count_fmt, row_len) * (height * 3)
    with path.open('wb') as f:
        f.write(header)
        f.write(color_mode)
        f.write(resources)
        f.write(layer_and_mask)
        f.write(compression)
        f.write(row_counts)
        for row_bytes in encoded_rows:
            f.write(row_bytes * height)


def _wait_for_log(log_path: Path, start_idx: int, predicate, timeout: float = 8.0) -> tuple[int, str]:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if log_path.exists():
            lines = log_path.read_text(encoding='utf-8', errors='replace').splitlines()
            for idx in range(start_idx, len(lines)):
                if predicate(lines[idx]):
                    return idx, lines[idx]
        time.sleep(0.015)
    raise AssertionError(f'Timed out waiting for log predicate after line {start_idx} in {log_path}')


def _read_lines(log_path: Path) -> list[str]:
    if not log_path.exists():
        return []
    return log_path.read_text(encoding='utf-8', errors='replace').splitlines()


def _run_controlled_behavior_suite(exe_path: Path, run_root: Path) -> None:
    if not exe_path.is_file():
        raise FileNotFoundError(f'Behavior test executable missing: {exe_path}')

    user32 = ctypes.windll.user32
    user32.PostMessageW.argtypes = (wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)
    user32.PostMessageW.restype = wintypes.BOOL
    user32.SendMessageTimeoutW.argtypes = (
        wintypes.HWND,
        wintypes.UINT,
        wintypes.WPARAM,
        wintypes.LPARAM,
        wintypes.UINT,
        wintypes.UINT,
        ctypes.POINTER(ctypes.c_size_t),
    )
    user32.SendMessageTimeoutW.restype = ctypes.c_ssize_t

    WM_ACTIVATE = 0x0006
    WA_INACTIVE = 0
    WM_CLOSE = 0x0010
    WM_KEYDOWN = 0x0100
    WM_KEYUP = 0x0101
    # Use VK_NEXT (fixedNextAlias) so backgrounded test windows exercise the exact same
    # BeginBrowseKeyHold/EndBrowseKeyHold path without GetKeyState modifier interference.
    VK_NEXT = 0x22
    SMTO_ABORTIFHUNG = 0x0002

    def find_window(pid: int) -> int | None:
        hwnd_found = None

        def enum_cb(hwnd, _lparam):
            nonlocal hwnd_found
            proc_id = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(proc_id))
            if proc_id.value == pid and user32.IsWindowVisible(hwnd):
                buf = ctypes.create_unicode_buffer(256)
                user32.GetClassNameW(hwnd, buf, 256)
                if buf.value in ('QiewerWindow', 'QiewerApp'):
                    hwnd_found = hwnd
                    return False
            return True

        cb_type = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
        user32.EnumWindows(cb_type(enum_cb), 0)
        return hwnd_found

    def launch(name: str, seed_jpg: Path) -> tuple[subprocess.Popen, int, Path]:
        case_dir = run_root / name
        if case_dir.exists():
            shutil.rmtree(case_dir, ignore_errors=True)
        (case_dir / 'Logs').mkdir(parents=True, exist_ok=True)
        (case_dir / 'settings.ini').write_text(
            '[session]\nopenlastonstartup=0\n[viewing]\nautofit=1\nthumbnailsidebarexpanded=1\n',
            encoding='utf-8',
        )
        env = os.environ.copy()
        env['QIEWER_CONTROLLED_GUI_TEST_ROOT'] = str(case_dir)
        env['QIEWER_VERBOSE_DIAGNOSTICS'] = '1'
        env['QIEWER_ENABLE_UI_CALL_TRACE'] = '1'
        proc = subprocess.Popen([str(exe_path), str(seed_jpg)], env=env)
        hwnd = None
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            hwnd = find_window(proc.pid)
            if hwnd:
                break
            time.sleep(0.05)
        if not hwnd:
            proc.kill()
            raise AssertionError(f'{name}: Qiewer window did not appear')
        log_path = case_dir / 'Logs' / 'Qiewer.log'
        _wait_for_log(log_path, 0, lambda s: '[BROWSE_VIEW_PAINT]' in s and '00-seed.jpg' in s, timeout=8.0)
        _wait_for_log(log_path, 0, lambda s: '[STARTUP]' in s, timeout=8.0)
        time.sleep(0.05)
        return proc, hwnd, log_path

    def close(proc: subprocess.Popen, hwnd: int) -> None:
        user32.PostMessageW(hwnd, WM_CLOSE, 0, 0)
        try:
            proc.wait(timeout=5.0)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=3.0)

    def is_preview_paint(line: str, name: str) -> bool:
        if '[BROWSE_VIEW_PAINT]' not in line or name not in line or 'bitmap=' not in line:
            return False
        dims = line.split('bitmap=', 1)[1].split(' ', 1)[0]
        if 'x' not in dims:
            return False
        w_s, h_s = dims.split('x', 1)
        return w_s.isdigit() and h_s.isdigit() and int(w_s) < 11520

    def is_full_paint(line: str, name: str) -> bool:
        return '[BROWSE_VIEW_PAINT]' in line and name in line and 'bitmap=11520x3072' in line

    def tap_to_psd_and_wait_preview(hwnd: int, log_path: Path) -> tuple[int, int]:
        t_first = time.monotonic()
        assert user32.PostMessageW(hwnd, WM_KEYDOWN, VK_NEXT, 0)
        time.sleep(0.020)
        assert user32.PostMessageW(hwnd, WM_KEYUP, VK_NEXT, 0)
        remaining = 0.210 - (time.monotonic() - t_first)
        if remaining > 0:
            time.sleep(remaining)
        idx_nav2 = len(_read_lines(log_path))
        assert user32.PostMessageW(hwnd, WM_KEYDOWN, VK_NEXT, 0)
        idx_paint, _ = _wait_for_log(
            log_path, idx_nav2,
            lambda s: is_preview_paint(s, '02-burst-b.psd'),
            timeout=6.0,
        )
        idx_hk, _ = _wait_for_log(
            log_path, idx_paint,
            lambda s: 'stage=WndProc' in s and 'message=32848' in s and 'event=end' in s,
            timeout=3.0,
        )
        return idx_nav2, idx_hk

    fixtures_dir = run_root / 'fixtures'
    fixtures_dir.mkdir(parents=True, exist_ok=True)
    seed_jpg = fixtures_dir / '00-seed.jpg'
    seed_jpg.write_bytes(_build_jpeg_bytes(320, 180))
    (fixtures_dir / '999-neighbour.jpg').write_bytes(_build_jpeg_bytes(320, 180))
    _write_synthetic_psd(fixtures_dir / '01-burst-a.psb', 2, 11520, 3072, 160, 43)
    _write_synthetic_psd(fixtures_dir / '02-burst-b.psd', 1, 11520, 3072, 160, 43)

    # 1. Rapid discrete burst where 2nd WM_KEYUP is lost while window stays active.
    proc, hwnd, log_path = launch('burst_missing_keyup', seed_jpg)
    try:
        _, idx_hk = tap_to_psd_and_wait_preview(hwnd, log_path)
        idx_up, _ = _wait_for_log(
            log_path, idx_hk,
            lambda s: '[UPGRADE]' in s and 'atomic detail upgrade committed' in s and '02-burst-b.psd' in s,
            timeout=6.0,
        )
        _wait_for_log(log_path, idx_up, lambda s: is_full_paint(s, '02-burst-b.psd'), timeout=6.0)
        _wait_for_log(
            log_path, idx_hk,
            lambda s: '[PREFETCH_WINDOW]' in s and 'settled=1' in s,
            timeout=4.0,
        )
    finally:
        close(proc, hwnd)

    # 2. Rapid discrete burst WM_KEYUP immediately followed by WA_INACTIVE.
    proc, hwnd, log_path = launch('burst_keyup_then_inactive', seed_jpg)
    try:
        idx_nav2, idx_hk = tap_to_psd_and_wait_preview(hwnd, log_path)
        # Dispatch WM_KEYUP synchronously before WA_INACTIVE so Windows does not
        # process non-queued SendMessage(WM_ACTIVATE) ahead of queued PostMessage(WM_KEYUP).
        res = ctypes.c_size_t()
        assert user32.SendMessageTimeoutW(hwnd, WM_KEYUP, VK_NEXT, 0, SMTO_ABORTIFHUNG, 1000, ctypes.byref(res))
        assert user32.SendMessageTimeoutW(hwnd, WM_ACTIVATE, WA_INACTIVE, 0, SMTO_ABORTIFHUNG, 1000, ctypes.byref(res))
        idx_keyup, _ = _wait_for_log(
            log_path, idx_hk,
            lambda s: 'stage=WndProc' in s and 'message=257 ' in s and f'parameter={VK_NEXT}' in s and 'event=end' in s,
            timeout=2.0,
        )
        idx_inactive, _ = _wait_for_log(
            log_path, idx_keyup + 1,
            lambda s: 'stage=WndProc' in s and 'message=6 ' in s and 'parameter=0' in s and 'event=begin' in s,
            timeout=2.0,
        )
        nav2_to_inactive = _read_lines(log_path)[idx_nav2:idx_inactive]
        timer106_before_inactive = [
            l for l in nav2_to_inactive
            if 'message=275 ' in l and 'parameter=106' in l
        ]
        assert not timer106_before_inactive, (
            f'95 ms settle timer fired between 2nd WM_KEYDOWN and WA_INACTIVE: {timer106_before_inactive}'
        )
        idx_up, _ = _wait_for_log(
            log_path, idx_inactive,
            lambda s: '[UPGRADE]' in s and 'atomic detail upgrade committed' in s and '02-burst-b.psd' in s,
            timeout=6.0,
        )
        _wait_for_log(log_path, idx_up, lambda s: is_full_paint(s, '02-burst-b.psd'), timeout=6.0)
        after_lines = _read_lines(log_path)[idx_hk:]
        settled_inactive = [l for l in after_lines if '[PREFETCH_WINDOW]' in l and 'settled=1' in l]
        assert not settled_inactive, f'Unexpected settled=1 prefetch while inactive: {settled_inactive}'
    finally:
        close(proc, hwnd)

    # 3. Held key onto PSB then WM_KEYUP resumes upgrade + settled=1 prefetch.
    proc, hwnd, log_path = launch('held_keyup_expanded_prefetch', seed_jpg)
    try:
        idx0 = len(_read_lines(log_path))
        assert user32.PostMessageW(hwnd, WM_KEYDOWN, VK_NEXT, 0)
        idx_paint, _ = _wait_for_log(
            log_path, idx0,
            lambda s: is_preview_paint(s, '01-burst-a.psb'),
            timeout=6.0,
        )
        idx_hk, _ = _wait_for_log(
            log_path, idx_paint,
            lambda s: 'stage=WndProc' in s and 'message=32848' in s and 'event=end' in s,
            timeout=3.0,
        )
        assert user32.PostMessageW(hwnd, WM_KEYUP, VK_NEXT, 0)
        idx_up, _ = _wait_for_log(
            log_path, idx_hk,
            lambda s: '[UPGRADE]' in s and 'atomic detail upgrade committed' in s and '01-burst-a.psb' in s,
            timeout=6.0,
        )
        _wait_for_log(log_path, idx_up, lambda s: is_full_paint(s, '01-burst-a.psb'), timeout=6.0)
        _wait_for_log(
            log_path, idx_hk,
            lambda s: '[PREFETCH_WINDOW]' in s and 'settled=1' in s,
            timeout=4.0,
        )
    finally:
        close(proc, hwnd)

    # 4. Held key onto PSB then direct WA_INACTIVE resumes upgrade without WM_KEYUP.
    proc, hwnd, log_path = launch('held_direct_inactive', seed_jpg)
    try:
        idx0 = len(_read_lines(log_path))
        assert user32.PostMessageW(hwnd, WM_KEYDOWN, VK_NEXT, 0)
        idx_paint, _ = _wait_for_log(
            log_path, idx0,
            lambda s: is_preview_paint(s, '01-burst-a.psb'),
            timeout=6.0,
        )
        idx_hk, _ = _wait_for_log(
            log_path, idx_paint,
            lambda s: 'stage=WndProc' in s and 'message=32848' in s and 'event=end' in s,
            timeout=3.0,
        )
        res = ctypes.c_size_t()
        user32.SendMessageTimeoutW(hwnd, WM_ACTIVATE, WA_INACTIVE, 0, SMTO_ABORTIFHUNG, 1000, ctypes.byref(res))
        idx_up, _ = _wait_for_log(
            log_path, idx_hk,
            lambda s: '[UPGRADE]' in s and 'atomic detail upgrade committed' in s and '01-burst-a.psb' in s,
            timeout=6.0,
        )
        _wait_for_log(log_path, idx_up, lambda s: is_full_paint(s, '01-burst-a.psb'), timeout=6.0)
    finally:
        close(proc, hwnd)

    # 5. Large folder (>512 images) with rawJpegGroupBrowse=1 must become navigable
    # immediately after HandleFolderNavigationReady without blocking on full identity scan.
    large_dir = run_root / 'large_folder_600'
    if large_dir.exists():
        shutil.rmtree(large_dir, ignore_errors=True)
    large_dir.mkdir(parents=True, exist_ok=True)
    tiny_jpeg = _build_jpeg_bytes(32, 24)
    for idx in range(600):
        (large_dir / f'{idx:04d}.jpg').write_bytes(tiny_jpeg)
    large_case = run_root / 'large_folder_case'
    if large_case.exists():
        shutil.rmtree(large_case, ignore_errors=True)
    (large_case / 'Logs').mkdir(parents=True, exist_ok=True)
    (large_case / 'settings.ini').write_text(
        '[General]\nRawJpegGroupBrowse=1\n[Session]\nopenlastonstartup=0\n'
        '[viewing]\nautofit=1\nthumbnailsidebarexpanded=0\n',
        encoding='utf-8',
    )
    large_env = os.environ.copy()
    large_env['QIEWER_CONTROLLED_GUI_TEST_ROOT'] = str(large_case)
    large_env['QIEWER_VERBOSE_DIAGNOSTICS'] = '1'
    large_proc = subprocess.Popen([str(exe_path), str(large_dir / '0000.jpg')], env=large_env)
    large_hwnd = None
    large_deadline = time.monotonic() + 10.0
    while time.monotonic() < large_deadline:
        large_hwnd = find_window(large_proc.pid)
        if large_hwnd:
            break
        time.sleep(0.05)
    if not large_hwnd:
        large_proc.kill()
        raise AssertionError('large_folder_600: Qiewer window did not appear')
    large_log = large_case / 'Logs' / 'Qiewer.log'
    try:
        _wait_for_log(large_log, 0, lambda s: '[BROWSE_VIEW_PAINT]' in s and '0000.jpg' in s, timeout=8.0)
        _wait_for_log(large_log, 0, lambda s: '[STARTUP]' in s, timeout=8.0)
        idx_before_nav = len(_read_lines(large_log))
        assert user32.PostMessageW(large_hwnd, WM_KEYDOWN, VK_NEXT, 0)
        assert user32.PostMessageW(large_hwnd, WM_KEYUP, VK_NEXT, 0)
        _wait_for_log(
            large_log, idx_before_nav,
            lambda s: '[NAV_INPUT_ACK]' in s and '0001.jpg' in s,
            timeout=6.0,
        )
        _wait_for_log(
            large_log, idx_before_nav,
            lambda s: '[BROWSE_VIEW_PAINT]' in s and '0001.jpg' in s,
            timeout=6.0,
        )
    finally:
        close(large_proc, large_hwnd)
        shutil.rmtree(large_dir, ignore_errors=True)


def _maybe_run_behavior_cli() -> None:
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument('--behavior-exe')
    parser.add_argument('--run-dir')
    args, unknown = parser.parse_known_args(sys.argv[1:])
    if not args.behavior_exe:
        return
    if unknown:
        print(f'Unknown arguments: {unknown}')
        sys.exit(2)
    run_root = Path(args.run_dir) if args.run_dir else Path(tempfile.mkdtemp(prefix='qiewer-nav-behavior-'))
    cleanup_tmp = args.run_dir is None
    try:
        _run_controlled_behavior_suite(Path(args.behavior_exe), run_root)
        print('ASYNC NAVIGATION BEHAVIOR PASS')
    finally:
        if cleanup_tmp:
            shutil.rmtree(run_root, ignore_errors=True)
    sys.exit(0)


_maybe_run_behavior_cli()

root = Path(__file__).resolve().parents[1]
main = read_viewer_app_main_body(root)
browse_runtime = (root / 'src' / 'browse_runtime.cpp').read_text(encoding='utf-8')
browse_runtime_header = (root / 'src' / 'browse_runtime.h').read_text(encoding='utf-8')
runtime_tuning = (root / 'src' / 'runtime_tuning.h').read_text(encoding='utf-8')
image_cache_runtime = (root / 'src' / 'image_cache_runtime.h').read_text(encoding='utf-8')
browse_order = (root / 'src' / 'viewer_app_browse_order.inc').read_text(encoding='utf-8')
diagnostics = (root / 'src' / 'diagnostics.cpp').read_text(encoding='utf-8')
advanced_preview_host = (root / 'src' / 'advanced_preview_host.cpp').read_text(encoding='utf-8')
advanced_preview_header = (root / 'src' / 'advanced_preview_host.h').read_text(encoding='utf-8')
preview_asset_loader = (root / 'external' / 'QiewerAdvancedPreview' / 'preview' / 'src' / 'asset_loaders.cpp').read_text(encoding='utf-8')
preview_asset_loader_header = (root / 'external' / 'QiewerAdvancedPreview' / 'preview' / 'include' / 'qiewer_preview' / 'asset_loaders.h').read_text(encoding='utf-8')
raw_worker = (root / 'src' / 'raw_worker.cpp').read_text(encoding='utf-8')
raw_worker_header = (root / 'src' / 'raw_worker.h').read_text(encoding='utf-8')
performance_metrics_h = (root / 'src' / 'performance_metrics.h').read_text(encoding='utf-8')
performance_metrics_cpp = (root / 'src' / 'performance_metrics.cpp').read_text(encoding='utf-8')
jpeg_fast_decoder = (root / 'src' / 'jpeg_fast_decoder.cpp').read_text(encoding='utf-8')
jpeg_fast_decoder_header = (root / 'src' / 'jpeg_fast_decoder.h').read_text(encoding='utf-8')
failures = []

def need(ok, msg):
    if not ok:
        failures.append(msg)

need('state.fast = persistentVisualBurst;' in browse_runtime,
     'discrete navigation can still enter FastView without a real held-key autorepeat')

# Discrete navigation has a separate first-frame fallback contract. Ordinary
# raster remains cheap cache/thumbnail-only. RAW keeps its bounded embedded
# preview in the fast-feedback worker. DeferredPreview2D is strictly single-
# owner: HDR/PIC bounded first-frame decode and EXR authoritative decode both
# stay inside AdvancedPreviewHost/PreviewCore, separate from held-key FastView.
need('bool firstFrameFallback = false;' in main and
     '(!navigationState_.fast && !firstFrameFallback)' in main and
     'const bool boundedFirstFrameSupported =' in main and
     'request.firstFrameFallback && rawFastTarget' in main and
     'const bool deferredPreview2D =' in main and
     'IsPsdExtension(request.path) ||' in main and
     'deferredPreview2D ||' in main and
     '(request.firstFrameFallback && !boundedFirstFrameSupported)' in main and
     'DEFERRED_2D_FIRST_FRAME' in advanced_preview_host and
     'DecodeBrowse2DBoundedFor' in advanced_preview_host,
     'special-format first-frame fallback is not separated from held-key FastView')
need('QueueFastBrowseFeedback(path, generation, true)' in main and
     'L"NAV_FIRSTFRAME_SELECT"' in main and
     'const bool firstFrameTarget =' in main and
     '(!navigationState_.fast && !firstFrameTarget)' in main,
     'discrete cache miss cannot present a cheap target frame before ViewportReady')

need('raw-bounded-first-frame' in main and
     'DEFERRED_2D_FIRST_FRAME' in advanced_preview_host and
     'IsRadianceFirstFramePath(request.path)' in advanced_preview_host and
     'kRadianceBrowseFirstFrameEdge = 720u' in advanced_preview_host and
     'DecodeBrowse2DBoundedFor' in advanced_preview_host,
     'cold RAW/Radiance HDR targets still have no bounded first-frame path')

need('maximumEdge <= kFastBrowsePreviewEdge' in main[
         main.find('bool ShouldUsePreviewCoreThumbnailFallback('):
         main.find('HRESULT DecodePath(', main.find('bool ShouldUsePreviewCoreThumbnailFallback('))] and
     'LoadHdrImageBounded(' in main and
     'LoadHdrImageBounded(' in preview_asset_loader_header and
     'LoadRadianceHdrBounded(' in preview_asset_loader and
     'outputRowForScanline' in preview_asset_loader,
     'Radiance HDR bounded first-frame decode still materializes the full float image')
need('ConfigureOpenExrThreads()' in preview_asset_loader and
     'setGlobalThreadCount' in preview_asset_loader,
     'OpenEXR decode still runs without the bounded worker thread pool')

need('UINT* containerOrientation = nullptr' in raw_worker_header and
     'tag == 0x0112u' in raw_worker and
     '*containerOrientation = static_cast<UINT>(value);' in raw_worker and
     'UINT rawContainerOrientation = 0u;' in main and
     '&embeddedPreviewEdge, &rawContainerOrientation' in main and
     'UINT ReadRawContainerOrientation(' not in main,
     'RAW first-frame orientation still reopens the container through WIC instead of the embedded-preview TIFF scan')

# A selected target already decoding in prefetch still needs an immediate visual
# fallback. If cheap sources are exhausted, retain the exact in-flight target
# handoff while it is still making progress; only a terminal/retired handoff
# may transfer ownership to the unique foreground fallback.
need('kMessageNavigationFirstFrameUnavailable = WM_APP + 81' in main and
     'request.firstFrameFallback &&' in main and
     'kMessageNavigationFirstFrameUnavailable' in main and
     'fallback reason=cheap-first-frame-unavailable' in main,
     'in-flight prefetch can still monopolize first-frame authority when no cheap target pixels exist')
need('owner=prefetch-handoff' in main and
     'QueueFastBrowseFeedback(path, generation, true)' in main[
         main.find('if (preserveTargetPrefetch && NavigationPrefetchHandoffCurrent())'):
         main.find('const bool quickPreview', main.find('if (preserveTargetPrefetch && NavigationPrefetchHandoffCurrent())'))],
     'selected in-flight prefetch does not probe cheap first-frame sources')

first_frame_unavailable_start = main.find('case kMessageNavigationFirstFrameUnavailable: {')
first_frame_unavailable_end = main.find('case kMessagePrefetchFailed:', first_frame_unavailable_start)
first_frame_unavailable = main[first_frame_unavailable_start:first_frame_unavailable_end] if (
    first_frame_unavailable_start >= 0 and first_frame_unavailable_end > first_frame_unavailable_start) else ''
need(first_frame_unavailable and
     'IsBrowsePrefetchPathInFlight(' in first_frame_unavailable and
     'cheap-first-frame-unavailable retain-in-flight' in first_frame_unavailable and
     'ClearNavigationPrefetchHandoff();' in first_frame_unavailable and
     'LoadCurrent(false, false);' in first_frame_unavailable and
     first_frame_unavailable.find('cheap-first-frame-unavailable retain-in-flight') <
         first_frame_unavailable.find('ClearNavigationPrefetchHandoff();'),
     'cheap first-frame miss must retain a still-current prefetch handoff and otherwise use the unique foreground fallback')

prefetch_failed_start = main.find('void HandlePrefetchFailed()')
prefetch_failed_end = main.find('void ToggleSequencePlayback()', prefetch_failed_start)
prefetch_failed = main[prefetch_failed_start:prefetch_failed_end] if (
    prefetch_failed_start >= 0 and prefetch_failed_end > prefetch_failed_start) else ''
need(prefetch_failed and
     'IsBrowsePrefetchPathInFlight(' in prefetch_failed and
     'LoadCurrent(false, false);' in prefetch_failed and
     'ClearNavigationPrefetchHandoff();' in prefetch_failed and
     'if (navigationTapSettlePending_) {' not in prefetch_failed and
     'prefetch-failed deferred-to-tap-settle' not in prefetch_failed,
     'prefetch failure must fall back immediately after the exact handoff retires')
need(main.count('TryCommitNavigationPrefetchHandoff()') >= 4 and
     'Failure/retirement notification can race a successful cache publish.' in main and
     'The worker may have completed and published the' in main,
     'prefetch retirement/failure can discard an already-published ViewportReady result')

# Progressive JPEG's first decoded scan is genuine target pixels. It must close
# first-frame ownership immediately so a later cheap thumbnail cannot replace it
# and the miss timer cannot keep reporting a target that is already visible.
progressive_start = main.find('bool CommitProgressiveDraftAtomic(')
progressive_end = main.find('void HandleProgressiveDraftReady(', progressive_start)
progressive_commit = main[progressive_start:progressive_end] if (
    progressive_start >= 0 and progressive_end > progressive_start) else ''
need(progressive_commit and
     'const bool firstTargetFrame = navigationAwaitingNewFrame_' in progressive_commit and
     'navigationAwaitingNewFrame_ = false;' in progressive_commit and
     'KillTimer(hwnd_, kNavigationFeedbackMissTimerId);' in progressive_commit and
     'PerformanceStage::NavigationFirstTarget' in progressive_commit and
     'source=progressive-draft' in progressive_commit,
     'progressive JPEG draft does not become authoritative first-frame presentation')

# DeferredPreview2D stale-while-revalidate must preserve the D3D child itself.
# Invalidating bridge source authority is not permission to reveal the old D2D
# raster underneath, and EnsureSurface must not ResizeBuffers an unchanged view.
need('preserveVisibleSurfaceUntilCommit_' in advanced_preview_header and
     'const bool retainPresentedPixels = preserveVisibleSurface && SurfaceVisible();' in advanced_preview_host and
     'preserveVisibleSurfaceUntilCommit_ = retainPresentedPixels;' in advanced_preview_host,
     'DeferredPreview2D navigation lacks an explicit retained-presentation owner')
need('if (preserveVisibleSurfaceUntilCommit_ && SurfaceVisible()) return;' in advanced_preview_host and
     '(GetWindowLongPtrW(surface_, GWL_STYLE) & WS_VISIBLE) != 0' in advanced_preview_host and
     'preserveVisibleSurfaceUntilCommit_ = false;' in advanced_preview_host,
     'retained HDR/EXR swap-chain surface can still be hidden before target commit')
need('const bool gpuResize = allowGpuResize &&' in advanced_preview_host and
     '!bridge_.ViewportSizeMatches(' in advanced_preview_host and
     'if (gpuResize && bridge_.SurfaceShouldBeVisible())' in advanced_preview_host,
     'EnsureSurface can still discard the retained swap-chain via redundant ResizeBuffers')

# The host now retains a +/-2 non-current hot ring. A 4K HDR/EXR proxy is
# commonly 50-80 MiB, so the owner needs more than the old 160-256 MiB envelope.
need('const size_t cpuBudget = MaximumCpuCacheBytes();' in main and
     'cpuBudget / 3u' in main and
     '192u * 1024u * 1024u' in main and
     '384u * 1024u * 1024u' in main and
     'return std::min(cpuBudget, retainedBudget);' in main,
     'AdvancedPreview retained-2D byte budget still defeats its +/-2 hot-ring policy')

need('navigationVisualAckPending_' in main and
     'L"NAV_TARGET_ACCEPTED"' in main and
     'L"NAV_VISUAL_ACK"' in main and
     'navigationAwaitingNewFrame_ = true;' in main,
     'navigation first-frame authority/visual ACK diagnostics are missing')

need('navigationTargetVisualAckPending_' in main and
     'L"NAV_INPUT_ACK"' in main and
     'L"NAV_TARGET_VISUAL_ACK"' in main,
     'input acceptance and exact-target visual ACK are not independently observable')

need(all(token in performance_metrics_h for token in (
         'NavigationVisualAck', 'NavigationFirstTarget', 'NavigationViewportReady')) and
     all(token in performance_metrics_cpp for token in (
         'navigation_visual_ack', 'navigation_first_target', 'navigation_viewport_ready')) and
     'PerformanceStage::NavigationVisualAck' in main and
     'PerformanceStage::NavigationFirstTarget' in main and
     'PerformanceStage::NavigationViewportReady' in main,
     'navigation SLA metrics are not split into visual ACK, first target, and viewport ready')

need('navigationSlaInputQpc_' in main and
     'navigationVisualAckMetricRecorded_' in main and
     'navigationFirstTargetMetricRecorded_' in main and
     'navigationViewportReadyMetricRecorded_' in main and
     'void RecordNavigationSlaMetric(' in main,
     'navigation SLA metrics still depend on the legacy first-paint timer or can double-count')
detail_start = main.find('bool CommitZoomDetailUpgradeAtomic(')
detail_end = main.find('bool CommitFastBrowseFeedbackAtomic(', detail_start)
detail_block = main[detail_start:detail_end] if detail_start >= 0 and detail_end > detail_start else ''
need(detail_block and
     'PerformanceStage::NavigationViewportReady' in detail_block and
     'navigationViewportReadyMetricRecorded_' in detail_block,
     'draft/thumbnail -> ViewportReady quality replacement is missing navigation viewport SLA telemetry')

preview_completion_start = main.find('void HandleAdvancedPreviewCompletion(')
preview_completion_end = main.find('ULONGLONG NavigationInputElapsedMs()', preview_completion_start)
preview_completion = main[preview_completion_start:preview_completion_end] if (
    preview_completion_start >= 0 and preview_completion_end > preview_completion_start) else ''
need(preview_completion and
     'source=previewcore2d' in preview_completion and
     'navigationAwaitingNewFrame_ = false;' in preview_completion and
     'PerformanceStage::NavigationDisplayLatency' in preview_completion and
     'KillTimer(hwnd_, kNavigationFeedbackMissTimerId);' in preview_completion,
     'DeferredPreview2D first-frame commit does not retire navigation authority/timing')
no_anim = main[main.index('if (!settings_.uiAnimations) {', main.index('void StartNavigationProcessFeedback')):]
no_anim = no_anim[:no_anim.index('// A new browsing target owns the canvas immediately.')]
need('navigationProcessFeedbackActive_ = false;' in no_anim and
     'navigationAwaitingNewFrame_ = true;' in no_anim and
     'navigationVisualAckPending_ = true;' in no_anim and
     'InvalidateImagePresentation();' in no_anim and
     'navigationAwaitingNewFrame_ = false;' not in no_anim,
     'disabling UI animations incorrectly enables navigation chrome or disables first-frame authority/visual ACK')

need('CalculateHardwareAdaptivePrefetchHorizon(' in browse_runtime and
     'if (!settled)' in browse_runtime and
     'horizon.ahead = 1u;' in browse_runtime and
     'horizon.behind = 1u;' in browse_runtime,
     'unsettled ordinary prefetch no longer contracts to adjacent 1/1')
need('CalculateHardwareAdaptivePrefetchHorizon(' in main and
     'BuildSettledWorkingSetOffsets(direction, horizon.ahead, horizon.behind)' in main,
     'production folder prefetch bypasses the adaptive settled working-set authority')

need('kBrowseExpandedPrefetchSettleMs = 180u' in main and
     'kBrowseExpandedPrefetchTimerId = 136' in main and
     'quietElapsed >= kBrowseExpandedPrefetchSettleMs' in main,
     'discrete navigation no longer holds the expanded working set behind the 180 ms quiet gate')
expanded_timer_start = main.find('if (wParam == kBrowseExpandedPrefetchTimerId)')
expanded_timer_end = main.find('if (wParam == kBrowseGpuHotRingWarmTimerId)', expanded_timer_start)
need(expanded_timer_start >= 0 and expanded_timer_end > expanded_timer_start and
     'QueueAdjacentPrefetch();' in main[expanded_timer_start:expanded_timer_end] and
     'ArmSettledBrowseGpuHotRingWarm();' in main[expanded_timer_start:expanded_timer_end],
     'expanded prefetch timer does not resume CPU/GPU warm work after quiet settle')
need('inline constexpr std::size_t kRawPrefetchAhead = 1;' in runtime_tuning,
     'RAW speculative prefetch expanded beyond one file ahead')
need('if (settled && std::abs(offset) > 2 &&' in main and
     'rawExtendedUsed++ >= rawAheadLimit' in main and
     'rawAheadUsed' not in main,
     'RAW rapid browsing no longer shares the same format-neutral 1/1 ViewportReady window')
need('if (std::abs(offset) <= 2) neighbourPaths.push_back(candidate);' in main and
     'imageCache_.SetPrefetchProtection(' in main,
     'ordinary raster hot-ring protection no longer covers existing N+/-1 and N+/-2 entries')
need('FindDirectionalCandidateIndexNoWrap(' in browse_runtime_header and
     'FindDirectionalCandidateIndexWithWrap(' in browse_runtime_header and
     'ResolveDirectionalImageCandidatePath(' in main and
     main.count('ResolveDirectionalImageCandidatePath(') >= 3,
     'local working-set/hot-ring offsets no longer resolve browsable Image2D/wraparound candidates through the shared authority')

need('std::size_t PruneQueuedViewportPrefetch(' in image_cache_runtime and
     'request.fitViewportWidth != 0u && request.fitViewportHeight != 0u' in image_cache_runtime and
     'keep.find(request.key) == keep.end()' in image_cache_runtime,
     'rapid prefetch cannot prune queued ViewportReady work outside the latest 1/1 window')
need('imageCache_.PruneQueuedViewportPrefetch(' in main and
     'L"PREFETCH_PRUNE"' in main,
     'production rapid browse path does not trim obsolete queued ViewportReady work')
need('L"NAV_GPU_HIT"' in main and 'L"NAV_GPU_MISS"' in main and
     'mode=sync-upload uploadMs=' in main,
     'navigation diagnostics do not distinguish reusable GPU hits from upload misses')

display_start = main.find('void DisplayLoadedImage(')
display_end = main.find('void QueueCurrentDecode(', display_start)
display = main[display_start:display_end] if display_start >= 0 and display_end > display_start else ''
need(display and
     'const bool acquiredNavigationGpuUploadFence =' in display and
     'navigationInputStartedAt_ != 0u && !usedNormalGpuCache' in display and
     '!imageLoad_.IsForegroundActive()' in display and
     'imageLoad_.SetForegroundActive(true);' in display and
     display.count('imageLoad_.SetForegroundActive(false);') >= 2 and
     display.count('imageCache_.NotifyPrefetchWorkers();') >= 2,
     'navigation CPU-hit/GPU-miss synchronous upload is not fenced above speculative prefetch')

# ViewportReady and Native may coexist in CPU cache. First-frame navigation,
# prefetch handoff and the GPU hot ring must prefer the retained ViewportReady
# proxy. A Native fallback is allowed only when the source itself already fits
# the viewport at 1:1, so small images remain cache hits without letting an
# oversized RAW/PSD full-detail payload become speculative GPU work.
need('std::shared_ptr<DecodedImage> GetCachedViewportImage(' in main and
     'LookupInteractiveDisplayProxy(cacheKey, currentIdentity)' in main and
     'RasterReadyForViewport(proxy.image)' in main and
     'LookupNativeCpuImage(cacheKey, currentIdentity)' in main and
     'sourceWidth <= viewportWidth && sourceHeight <= viewportHeight' in main,
     'viewport-first cache selector lost proxy priority or safe small-native fallback')
need('GetCachedViewportImage(path, &identity)' in main and
     'GetCachedViewportImage(requestedPath, &navigationCachedIdentity)' in main and
     'GetCachedViewportImage(candidate, &identity)' in main,
     'navigation handoff/cache probe/GPU hot ring do not share the viewport-only selector')

idle_neighbours_start = main.find('bool ImmediateRasterNeighboursReady()')
idle_neighbours_end = main.find('void MaybeScheduleIdleRasterNative()', idle_neighbours_start)
idle_neighbours = main[idle_neighbours_start:idle_neighbours_end] if (
    idle_neighbours_start >= 0 and idle_neighbours_end > idle_neighbours_start) else ''
need(idle_neighbours and
     'GetCachedViewportImage(path)' in idle_neighbours and
     'LookupCpuImage(' not in idle_neighbours,
     'idle Native can start from an oversized neighbour Native payload before ViewportReady exists')

enqueue_start = main.find('void EnqueuePrefetchCandidates(')
enqueue_end = main.find('void QueueProactiveFolderPrefetch()', enqueue_start)
enqueue = main[enqueue_start:enqueue_end] if enqueue_start >= 0 and enqueue_end > enqueue_start else ''
need(enqueue and
     '} else if (viewportRequest) {' in enqueue and
     'cachedSatisfies = GetCachedViewportImage(candidate) != nullptr ||' in enqueue and
     'GetCachedAnimationBrowseImage(candidate) != nullptr;' in enqueue,
     'viewport prefetch scheduling can still treat an oversized Native payload as ViewportReady')

worker_cache_probe = main.find('std::shared_ptr<DecodedImage> cachedRequest = viewportRequest')
need(worker_cache_probe >= 0 and
     'GetCachedViewportImage(' in main[worker_cache_probe:worker_cache_probe + 500] and
     'request.fitViewportWidth, request.fitViewportHeight' in main[worker_cache_probe:worker_cache_probe + 500],
     'prefetch worker can still let an oversized Native payload short-circuit a queued ViewportReady decode')
animation_cache_start = main.find('bool AnimationBrowseFrameReady(')
animation_cache_end = main.find('bool CurrentBrowseProxyNeedsSettledPromotion(', animation_cache_start)
animation_cache = main[animation_cache_start:animation_cache_end]
need(animation_cache_start >= 0 and animation_cache_end > animation_cache_start and
     'image->animationSource' in animation_cache and 'RasterViewportReady' in animation_cache and
     'LookupAnimationCpuImage' in animation_cache,
     'animation viewport reuse must validate animation provenance and raster coverage through its cache owner')

# Visible foreground loads own their own generation. An in-flight speculative
# prefetch must never be promoted into the foreground owner.
for forbidden in (
    'PromotePrefetchForForeground',
    'IsPromotedPrefetchTarget',
    'promotedPrefetchPath_',
    'promotedPrefetchGeneration_',
):
    need(forbidden not in main, f'obsolete prefetch-promotion state still present: {forbidden}')
need('void CancelSpeculativePrefetch()' in main, 'prefetch cancellation is not single-owner')
need('request.epoch == imageCache_.CurrentPrefetchEpoch()' in main,
     'prefetch commit is not bound to the current epoch')
need('const auto cancelled = [this, ticket = request.ticket, epoch = request.epoch' in main and
     'ticket.cancellation.IsCancelled()' in main and
     'IsPrefetchPathCurrent(' in main,
     'prefetch decoder cancellation is not bound to its gate ticket, epoch, and path revision')

# A foreground result must pass both generation and current-path identity before
# it can commit pixels. This prevents a late PSD/RAW/JPEG result from replacing a
# newer file selected by rapid navigation.
need('result->generation == currentGeneration' in main and
     'SamePath(result->path, files_[currentIndex_])' in main,
     'foreground result lacks generation+path commit guard')

# A previous frame may remain displayed while a cross-file A->B presentation is
# uploaded. Identity mismatch may reject only same-path replacement; applying it
# across different paths would falsely cancel the valid B presentation.
pending_start = main.find('bool IsCurrentPendingForeground() const')
pending_end = main.find('bool ShouldUseCooperativePresentation(', pending_start)
if pending_start < 0 or pending_end < 0:
    failures.append('IsCurrentPendingForeground missing')
else:
    pending = main[pending_start:pending_end]
    need('SamePath(pendingForeground_.path, displayedSourceIdentityPath_)' in pending,
         'pending presentation identity guard is not scoped to the displayed source path')
    need('!SameFileIdentity(pendingForeground_.identity, displayedSourceIdentity_)' in pending,
         'same-path pending presentation does not reject a changed stable identity')
    need(pending.find('SamePath(pendingForeground_.path, displayedSourceIdentityPath_)') <
         pending.find('!SameFileIdentity(pendingForeground_.identity, displayedSourceIdentity_)'),
         'identity mismatch guard is evaluated before its same-path scope')

# If the UI message cannot be posted while the window is still alive, the current
# load must not leave the global loading state latched forever.
need((('if (!stopping && request.generation == imageLoad_.Generation().load())' in main and
      'imageLoad_.ForegroundActive().store(false);' in main) or
     ('kMessageAsyncLoadTerminal' in main and 'HandleAsyncLoadTerminal' in main and
      'SignalUiTerminalMessage' in main)),
     'foreground PostMessage failure can leave loading latched')

# Worker cancellation callbacks may read atomics only. UI-only workspace mode is
# verified by the message handler instead of being read cross-thread.
needle = 'const auto cancelled = [this, generation, index, ticket]() {'
pos = main.find(needle)
need(pos >= 0, 'compare detail cancellation callback missing')
if pos >= 0:
    block = main[pos:pos + 700]
    need('IsCompareVisualMode()' not in block,
         'compare detail worker reads non-atomic workspace mode cross-thread')
    need('compareSession_.IsUpgradeGenerationCurrent(index, generation)' in block,
         'compare detail worker is not generation-cancelled')
    need('ticket.cancellation.IsCancelled()' in block,
         'compare detail worker is not gate-cancelled')

# There is no separate RAW navigation debounce authority. Every accepted 2D
# navigation is generation/latest-wins; FastView is only a held-key autorepeat lane.
need('kRawNavigationDebounceTimerId' not in main and
     'DispatchPendingRawNavigation' not in main and
     'PendingRawNavigation' not in main,
     'obsolete RAW-only navigation debounce authority is still present')

# Discrete taps must never pay the held-key settle delay. A real autorepeat
# burst has an explicit WM_KEYUP edge, so it retires FastView immediately and
# requests/promotes the exact final target without another 340 ms hysteresis.
release_start = main.find('void EndBrowseKeyHold(WPARAM key)')
release_end = main.find('void HandleKeyUp(', release_start)
if release_start < 0 or release_end < 0:
    failures.append('EndBrowseKeyHold missing')
else:
    release = main[release_start:release_end]
    need('const bool wasFastNavigation = navigationState_.fast;' in release,
         'key release still treats manual cadence as held-key fast navigation')
    need('ArmBrowseSettleTimer(kBrowseSettleDelayMs);' not in release,
         'key release still adds the 340 ms held-key settle delay')
    need('ClearReleasedBrowseKeyHoldState(key)' in release and
         'fasticc::ResolveBrowseKeyHoldReleaseDisposition(' in release and
         'fasticc::BrowseKeyHoldReleaseDisposition::DeferToArmedTapSettleTimer' in release and
         release.find('fasticc::BrowseKeyHoldReleaseDisposition::DeferToArmedTapSettleTimer') <
             release.find('ResumeSettledBrowseAfterHeldKeyRelease(true);'),
         'manual key-up destroys the short discrete-tap settle timer')
    need('InvalidateFastBrowseFeedbackSession();' in release and
         'LoadCurrent(true);' in release and
         'PromoteSettledBrowsePreviewIfNeeded();' in release,
         'held-key release does not immediately retire FastView and resolve the final target')
    release_safe_prefetch = release.find(
        'if (!finalTargetNeedsForeground && !currentPresentationRunning) {')
    need(release_safe_prefetch >= 0 and
         'QueueAdjacentPrefetch();' not in release[:release_safe_prefetch] and
         'QueueAdjacentPrefetch();' in release[release_safe_prefetch:],
         'held-key release restarts neighbour prefetch before a requested final target first paint')


# PSD/PSB can commit a 160x43 embedded preview and complete first-paint
# housekeeping before the physical navigation key is released. The one-shot
# housekeeping is blocked by navigationHeldKey_; WM_KEYUP must then resume
# settled quality without reopening the navigation generation.
resume_start = main.find('void ResumeSettledBrowseAfterHeldKeyRelease(bool warmNeighbours)')
resume_end = main.find('void EndBrowseKeyHold(WPARAM key)', resume_start)
resume = main[resume_start:resume_end] if resume_start >= 0 and resume_end > resume_start else ''
need(resume and all(marker in resume for marker in (
         'navigationHeldKey_ != 0', 'navigationState_.fast',
         'navigationTapSettlePending_', 'workspaceMode_ != WorkspaceMode::Normal',
         'IsCurrentPendingForeground()', 'IsCurrentForegroundDecode()',
         'NavigationPrefetchHandoffCurrent()', 'firstDrawPending_',
         'postPaintBrowsePrefetchPending_', 'currentImageMatchesSource_',
         'SamePath(displayedSourceIdentityPath_, path)',
         'fullyPaintedPresentationSerial_ != presentationSerial_',
         'PromoteSettledBrowsePreviewIfNeeded();',
         'if (warmNeighbours)', 'QueueAdjacentPrefetch();',
         'ArmSettledBrowseGpuHotRingWarm();'
     )),
     'held-key release lacks current-target/first-paint-gated settled promotion')
need(resume and resume.find('currentTargetWorkRunning || firstDrawPending_') <
     resume.find('PromoteSettledBrowsePreviewIfNeeded();') and
     resume.find('fullyPaintedPresentationSerial_ != presentationSerial_') <
     resume.find('PromoteSettledBrowsePreviewIfNeeded();'),
     'release can promote a stale or not-yet-painted target')
need(release_start >= 0 and release_end > release_start and
     'ResumeSettledBrowseAfterHeldKeyRelease(true);' in release and
     release.find('ResumeSettledBrowseAfterHeldKeyRelease(true);') <
         release.find('if (fastBrowseFeedbackSessionActive_)'),
     'ordinary WM_KEYUP still loses settled promotion after housekeeping was blocked')
deactivate_start = main.find('case WM_ACTIVATE:')
deactivate_end = main.find('case WM_ACTIVATEAPP:', deactivate_start)
if deactivate_end <= deactivate_start:
    deactivate_end = main.find('case WM_', deactivate_start + len('case WM_ACTIVATE:'))
deactivate = main[deactivate_start:deactivate_end] if deactivate_start >= 0 else ''
need('const bool wasBrowseKeyHeldOnDeactivate = navigationHeldKey_ != 0;' in deactivate and
     'wasBrowseSettlePendingOnDeactivate =' in deactivate and
     'navigationTapSettlePending_' in deactivate and
     'if (wasBrowseSettlePendingOnDeactivate)' in deactivate and
     'ResumeSettledBrowseAfterHeldKeyRelease(false);' in deactivate and
     deactivate.find('navigationTapSettlePending_ = false;') <
         deactivate.find('ResumeSettledBrowseAfterHeldKeyRelease(false);'),
     'focus loss that consumes WM_KEYUP or cancels discrete-tap settle does not resume settled current-target quality')
expanded_timer_start = main.find('if (wParam == kBrowseExpandedPrefetchTimerId)')
expanded_timer_end = main.find('if (wParam == kBrowseGpuHotRingWarmTimerId)', expanded_timer_start)
expanded_timer = main[expanded_timer_start:expanded_timer_end] if expanded_timer_start >= 0 and expanded_timer_end > expanded_timer_start else ''
resume_expanded_start = main.find('void ResumeDeferredExpandedBrowsePrefetchIfReady()')
resume_expanded_end = main.find('void ResumeSettledBrowseAfterHeldKeyRelease(', resume_expanded_start)
resume_expanded = main[resume_expanded_start:resume_expanded_end] if resume_expanded_start >= 0 and resume_expanded_end > resume_expanded_start else ''
need(expanded_timer and
     'CanScheduleExpandedBrowsePrefetch()' in expanded_timer and
     'ForegroundWorkBlockingExpandedBrowsePrefetch()' in expanded_timer and
     'browseExpandedPrefetchDeferredByForeground_ = true;' in expanded_timer and
     resume_expanded and
     'if (!browseExpandedPrefetchDeferredByForeground_) return;' in resume_expanded and
     'ForegroundWorkBlockingExpandedBrowsePrefetch()' in resume_expanded and
     'QueueAdjacentPrefetch();' in resume_expanded and
     'ArmSettledBrowseGpuHotRingWarm();' in resume_expanded and
     main.count('ResumeDeferredExpandedBrowsePrefetchIfReady();') >= 6,
     'expanded browse prefetch timer is dropped permanently when foreground work is still active')
need('browseExpandedPrefetchDeferredByForeground_ = false;' in main[main.find('void LoadCurrent('):main.find('void LoadCurrent(') + 2500] and
     'browseExpandedPrefetchDeferredByForeground_ = false;' in main[main.find('void QueueProactiveFolderPrefetch('):main.find('void QueueProactiveFolderPrefetch(') + 2000],
     'stale expanded browse prefetch deferral flag is not cleared on navigation or timer re-arm')
postpaint_start = main.find('case kMessagePostPaintBrowseHousekeeping:')
postpaint_end = main.find('case kMessageCmykProofReady:', postpaint_start)
postpaint = main[postpaint_start:postpaint_end] if postpaint_start >= 0 and postpaint_end > postpaint_start else ''
need('postPaintBrowsePrefetchPending_ = false;' in postpaint and
     'PromoteSettledBrowsePreviewIfNeeded();' in postpaint and
     'fasticc::BrowseKeyHoldReleaseDisposition::DeferToArmedTapSettleTimer' in release and
     'if (!editWorkspaceRuntime_.Active()) PromoteSettledBrowsePreviewIfNeeded();' in resume,
     'key-up-before-paint must leave continuation with post-paint housekeeping and preserve rapid tap settle')

settle_timer_start = main.find('if (wParam == kBrowseSettleTimerId)')
settle_timer_end = main.find('if (wParam == kInitialPathFeedbackTimerId)', settle_timer_start)
if settle_timer_start < 0 or settle_timer_end < 0:
    failures.append('browse settle timer handler missing')
else:
    settle_timer = main[settle_timer_start:settle_timer_end]
    need('fasticc::ResolveBrowseKeyHoldReleaseDisposition(' in settle_timer and
         'ClearReleasedBrowseKeyHoldState(releasedKey)' in settle_timer and
         settle_timer.find('ClearReleasedBrowseKeyHoldState(releasedKey)') <
             settle_timer.find('PromoteSettledBrowsePreviewIfNeeded();'),
         'browse settle timer fails to retire orphaned released-key discrete tap state')
    settle_safe_prefetch = settle_timer.find(
        'if (!finalTargetNeedsForeground && !currentTargetWorkRunning) {')
    need(settle_safe_prefetch >= 0 and
         'QueueAdjacentPrefetch();' not in settle_timer[:settle_safe_prefetch] and
         'QueueAdjacentPrefetch();' in settle_timer[settle_safe_prefetch:],
         'browse settle timer restarts neighbour prefetch before a requested final target first paint')

feedback_start = main.find('bool CommitFastBrowseFeedbackAtomic(')
feedback_end = main.find('void HandleAsyncImageReady(', feedback_start)
if feedback_start < 0 or feedback_end < 0:
    failures.append('CommitFastBrowseFeedbackAtomic missing')
else:
    feedback = main[feedback_start:feedback_end]
    need('boundedRecentSample' in feedback and
         'now - result.fastBrowseRequestedAt <= kFastBrowseTransientSampleMaxAgeMs' in feedback and
         '(!matchesLogicalTarget && !boundedRecentSample)' in feedback and
         'result.fastBrowseDirection == fastBrowseFeedbackDirection_' in feedback,
         'rapid feedback lacks a bounded same-direction transient handoff')
    need('result.mayContainBakedBadge || explorerBadgeRisk' in feedback and
         'ExplorerCachedThumbnailMayAlreadyContainBadge(result.path)' in feedback,
         'rapid feedback final commit lacks the baked-badge provenance guard')

feedback_worker_start = main.find('void StartFastBrowseFeedbackWorker()')
feedback_worker_end = main.find('bool EnsureFastBrowseFeedbackWorkerStarted()', feedback_worker_start)
if feedback_worker_start < 0 or feedback_worker_end < 0:
    failures.append('fast browse feedback worker missing')
else:
    feedback_worker = main[feedback_worker_start:feedback_worker_end]
    need('DecodeExplorerCachedThumbnail(' in feedback_worker and
         'result->decodeSource = L"explorer-cache-only"' in feedback_worker,
         'rapid feedback does not reuse the cache-only Explorer thumbnail lane')
    need('!ExplorerCachedThumbnailMayAlreadyContainBadge(request.path)' in feedback_worker,
         'rapid feedback accepts Explorer cache pixels whose badge policy is unsafe')
    need('result->pixelProvenance = ThumbnailPixelProvenance::ExplorerCache;' in feedback_worker and
         'result->mayContainBakedBadge = false;' in feedback_worker,
         'safe Explorer rapid feedback does not carry explicit pixel provenance')
    need('const bool boundedFirstFrameSupported =' in feedback_worker and
         'request.firstFrameFallback && rawFastTarget' in feedback_worker and
         'const bool deferredPreview2D =' in feedback_worker and
         'IsPsdExtension(request.path)' in feedback_worker and
         'deferredPreview2D ||' in feedback_worker and
         '(request.firstFrameFallback && !boundedFirstFrameSupported)' in feedback_worker and
         'if (!result->image && !transientHeavy && !cancelled())' in feedback_worker and
         'previewcore2d-bounded-first-frame' not in feedback_worker,
         'fast feedback no longer keeps ordinary/PSD/HDR/EXR work single-owner while allowing bounded RAW first frames')
    need('result->fastBrowseDirection = request.direction;' in feedback_worker and
         'result->fastBrowseRequestedAt = request.requestedAt;' in feedback_worker and
         'session != fastBrowseFeedbackSession_.load' in feedback_worker and
         'generation != imageLoad_.CurrentGeneration()' not in feedback_worker,
         'active rapid feedback sample is not retained only within its session')
    need('fastBrowseFeedbackActiveGeneration_' in feedback_worker,
         'rapid feedback worker does not publish its active generation for safe IO interruption')
    need('fastBrowseFeedbackAbortGeneration_' in feedback_worker and
         'FastBrowseFeedbackPhase::BoundedDecode' in feedback_worker,
         'rapid feedback worker cannot cooperatively retire an obsolete bounded decode')

queue_feedback_start = main.find('bool QueueFastBrowseFeedback(')
queue_feedback_end = main.find('bool ArmBrowseSettleTimer(', queue_feedback_start)
if queue_feedback_start < 0 or queue_feedback_end < 0:
    failures.append('QueueFastBrowseFeedback missing')
else:
    queue_feedback = main[queue_feedback_start:queue_feedback_end]
    need('fastBrowseFeedbackPending_ = FastBrowseFeedbackRequest{' in queue_feedback and
         'Pending work is latest-only' in queue_feedback and
         'fastBrowseFeedbackPhase_.load' in queue_feedback and
         'FastBrowseFeedbackPhase::BoundedDecode' in queue_feedback and
         'CancelSynchronousIo(fastBrowseFeedbackThread_.native_handle())' in queue_feedback,
         'a newer target does not preempt only the active bounded fast decode')

navigate_to_start = main.find('void NavigateTo(size_t index,')
navigate_to_end = main.find('void NavigateSingleComparePane', navigate_to_start)
if navigate_to_start < 0 or navigate_to_end < 0:
    failures.append('NavigateTo missing')
else:
    navigate_to = main[navigate_to_start:navigate_to_end]
    need('AdvanceBrowseNavigation(' in navigate_to and
         'KillTimer(hwnd_, kBrowseSettleTimerId);' in navigate_to and
         'ArmBrowseSettleTimer(kBrowseSettleDelayMs);' not in navigate_to,
         'direct thumbnail/Home/End navigation still enters the held-key settle path')
    need('navigationState_.lastTickMs = 0u;' not in navigate_to,
         'direct navigation still resets cadence history instead of sharing it')

deferred_start = main.find(
    'if (!allowSequenceProxy && previewRoute.route == qiewer::integration::BrowseRoute::DeferredPreview2D)')
deferred_end = main.find('FileIdentityRecord cachedIdentity = navigationCachedIdentity;', deferred_start)
if deferred_start < 0 or deferred_end < 0:
    failures.append('DeferredPreview2D browse path missing')
else:
    deferred = main[deferred_start:deferred_end]
    fast_pos = deferred.find('if (navigationState_.fast)')
    fast_dispatch_pos = deferred.find('DispatchDeferredAdvancedPreviewBrowse();', fast_pos)
    need('if (deferForegroundUntilTapSettle)' not in deferred and
         'navigationTapSettlePending_ = false;' in deferred and
         fast_dispatch_pos > fast_pos and
         'QueueFastBrowseFeedback(path, generation)' not in deferred,
         'DeferredPreview2D target frames must dispatch without tap-settle delay or duplicate decoding')
    need('const bool currentDeferredPreviewRunning = advancedPreviewBrowsePending_' in main and
         'const bool finalTargetNeedsForeground = !currentDeferredPreviewRunning' in main,
         'settle must retain the already-running PreviewCore target request')
    need('const bool currentDeferredPreviewRunning = advancedPreviewBrowsePending_' in release and
         'const bool finalTargetNeedsForeground = !currentDeferredPreviewRunning' in release,
         'key release must retain the already-running PreviewCore target request')

load_start = main.find('void LoadCurrent(')
load_end = main.find('void Navigate(int direction)', load_start)
if load_start < 0 or load_end < 0:
    failures.append('LoadCurrent fast-feedback branches missing')
else:
    load = main[load_start:load_end]
    ordinary_start = load.find('if (fastBrowsePreview && QueueFastBrowseFeedback(path, generation))')
    ordinary_end = load.find('const bool largeFile =', ordinary_start)
    if ordinary_start < 0 or ordinary_end < 0:
        failures.append('ordinary rapid-feedback branch missing')
    else:
        ordinary = load[ordinary_start:ordinary_end]
        need(ordinary.find('QueueFastBrowseFeedback(path, generation)') <
             ordinary.find('imageLoad_.SetForegroundActive(false);') <
             ordinary.find('return;'),
             'successful ordinary rapid feedback does not release foreground ownership before return')
        need('QueueCurrentDecode(' in load[ordinary_end:],
             'ordinary rapid-feedback miss no longer falls through to its foreground decoder')
    need('fastBrowseCachedQualityResult_.reset();' in load and
         'hasReusableGpuBitmap' in load and
         '!hasReusableGpuBitmap &&' in load and
         'CachedImageNeedsBoundedFastFeedback(image)' in load and
         'ScheduleCachedFastBrowseQualityUpgradeIfCurrent();' in main,
         'large native cache hits do not preserve GPU-cache first paint or retire stale quality state')
    # Host-raster cache-hit navigation must not synchronously reset/probe
    # PreviewCore/ModelWorker before the first frame. The host is retargeted only
    # for PreviewCore-routed content or to tear down an active preview.
    need('const bool previewHostWasActive =' in load and
         'const auto previewRoute =' in load and
         'previewRoute.route != qiewer::integration::BrowseRoute::QiewerRaster ||' in load and
         'previewHostWasActive' in load,
         'ordinary raster navigation no longer gates PreviewCore host retargeting')
    host_reset_pos = load.find('advancedPreviewHost_.OnCurrentFileChanged(')
    route_pos = load.find('const auto previewRoute =')
    model_route_pos = load.find('previewRoute.route == qiewer::integration::BrowseRoute::ModelPlaceholder')
    need(route_pos >= 0 and host_reset_pos > route_pos and model_route_pos > host_reset_pos and
         'deferredPreviewOwnsPresentation' in load[host_reset_pos:host_reset_pos + 220],
         'PreviewCore host retarget ordering drifted back onto the pre-route raster hot path')

    need('const bool preserveRasterPreviewSurface =' in load and
         'advancedPreviewHost_.SurfaceVisible()' in load and
         'previewSurfaceRasterHandoffPending_ = preserveRasterPreviewSurface;' in load and
         'deferredPreviewOwnsPresentation || preserveRasterPreviewSurface' in load,
         'HDR/EXR -> raster owner handoff can still hide PreviewCore before target raster first paint')
    paint_start = main.find('void Paint()')
    paint_end = main.find('void DrawSharedPanelChrome(', paint_start)
    paint = main[paint_start:paint_end] if paint_start >= 0 and paint_end > paint_start else ''
    need(paint and
         'retirePreviewSurfaceAfterRasterPaint_' in paint and
         'fullyPaintedPresentationSerial_ == presentationSerial_' in paint and
         'advancedPreviewHost_.HideSurface();' in paint and
         'action=retire-previewcore-after-enddraw' in paint,
         'stale PreviewCore surface is not retired strictly after the target raster EndDraw')
    need('void RetirePreviewSurfaceRasterHandoffOnTerminal(' in main and
         'RetirePreviewSurfaceRasterHandoffOnTerminal(L"decode-failed")' in main and
         'RetirePreviewSurfaceRasterHandoffOnTerminal(L"ui-terminal")' in main and
         'RetirePreviewSurfaceRasterHandoffOnTerminal(L"no-target")' in main and
         'action=retire-previewcore-on-terminal' in main,
         'retained PreviewCore surface can survive a terminal raster failure')
    probe_pos = load.find('advancedPreviewHost_.RequestProbe(requestedPath, generation);')
    need(probe_pos > host_reset_pos and
         'previewRoute.route != qiewer::integration::BrowseRoute::QiewerRaster' in load[max(0, probe_pos-260):probe_pos],
         'ordinary raster navigation still queues a PreviewCore probe')

    pbr_start = main.find('void EnterPbrFromCurrentBaseColor()')
    pbr_end = main.find('bool HandlePbrUiCommand(', pbr_start)
    if pbr_start < 0 or pbr_end < 0:
        failures.append('EnterPbrFromCurrentBaseColor missing')
    else:
        pbr = main[pbr_start:pbr_end]
        need('advancedPreviewHost_.OnCurrentFileChanged(path, imageLoad_.CurrentGeneration());' in pbr and
             pbr.find('OnCurrentFileChanged') < pbr.find('RequestAdvanced'),
             'explicit PBR entry does not synchronize a raster path skipped by navigation')

    viewport_cache_probe = load.find(
        'navigationCachedViewport =\n                GetCachedViewportImage(requestedPath, &navigationCachedIdentity);')
    prefetch_cancel = load.find('CancelSpeculativePrefetch();')
    need(viewport_cache_probe >= 0 and prefetch_cancel > viewport_cache_probe,
         'navigation still cancels the speculative working set before probing ViewportReady cache')
    need('const bool fitViewportOnlyCache =' in load and
         'fitMode_ && !benchmarkDirectNative && ViewportPrefetchPolicy(path)' in load and
         'if (!image && !fitViewportOnlyCache)' in load,
         'Fit navigation can still fall through from a ViewportReady miss to oversized Native cache')
    need('} else if (navigationCachedViewport) {' in load and
         'L"reason=viewport-cache-hit queued="' in load and
         'std::shared_ptr<DecodedImage> image = navigationCachedViewport;' in load,
         'ViewportReady cache-hit navigation does not preserve/reuse the existing prefetch working set')
    handoff_branch_start = load.find('if (preserveTargetPrefetch) {')
    handoff_branch_end = load.find('} else if (navigationCachedViewport) {', handoff_branch_start)
    handoff_branch = load[handoff_branch_start:handoff_branch_end] if (
        handoff_branch_start >= 0 and handoff_branch_end > handoff_branch_start) else ''
    need(handoff_branch and
         'imageLoad_.SetForegroundActive(true);' in handoff_branch and
         'imageLoad_.SetForegroundActive(false);' not in handoff_branch and
         'QueueAdjacentPrefetch();' not in handoff_branch,
         'in-flight ViewportReady handoff no longer fences speculative neighbours until first paint')
    handoff_wait_start = load.find('if (preserveTargetPrefetch && NavigationPrefetchHandoffCurrent())')
    handoff_wait_end = load.find('const bool quickPreview =', handoff_wait_start)
    handoff_wait = load[handoff_wait_start:handoff_wait_end] if (
        handoff_wait_start >= 0 and handoff_wait_end > handoff_wait_start) else ''
    need(handoff_wait and
         'imageLoad_.SetForegroundActive(true);' in handoff_wait and
         'imageLoad_.SetForegroundActive(false);' not in handoff_wait,
         'ViewportReady handoff releases the speculative scheduling fence before commit')
    handoff_commit_start = main.find('bool TryCommitNavigationPrefetchHandoff()')
    handoff_commit_end = main.find('void LoadCurrent(', handoff_commit_start)
    handoff_commit = main[handoff_commit_start:handoff_commit_end] if (
        handoff_commit_start >= 0 and handoff_commit_end > handoff_commit_start) else ''
    need(handoff_commit and
         'postPaintReleaseHandoffFencePending_ = true;' in handoff_commit and
         handoff_commit.find('imageLoad_.SetForegroundActive(true);') <
             handoff_commit.find('DisplayLoadedImage(image, &identity);') and
         'const bool presentationAccepted =' in handoff_commit and
         'imageLoad_.SetForegroundActive(false);' in handoff_commit,
         'ViewportReady handoff does not keep speculative workers fenced through accepted presentation')
    feedback_timer_start = main.find('if (wParam == kNavigationFeedbackMissTimerId)')
    feedback_timer_end = main.find('if (wParam == kBrowseGpuHotRingWarmTimerId)', feedback_timer_start)
    feedback_timer = main[feedback_timer_start:feedback_timer_end] if (
        feedback_timer_start >= 0 and feedback_timer_end > feedback_timer_start) else ''
    need(feedback_timer and
         'if (!targetStillInFlight)' in feedback_timer and
         'fallback reason=retired' in feedback_timer and
         'elapsed >= 600u' not in feedback_timer and
         '? L"timeout"' not in feedback_timer,
         'live ViewportReady handoff still restarts the same decoder on a wall-clock timeout')
    # The handoff adopts one exact ViewportReady request identity. Reusing the
    # same path in a newer prefetch epoch must not keep an older handoff alive.
    handoff_state_start = main.find('struct NavigationPrefetchHandoff {')
    handoff_state_end = main.find('void ClearNavigationPrefetchHandoff()', handoff_state_start)
    handoff_state = main[handoff_state_start:handoff_state_end] if (
        handoff_state_start >= 0 and handoff_state_end > handoff_state_start) else ''
    need(handoff_state and
         'std::uint64_t prefetchEpoch = 0u;' in handoff_state and
         'NavigationPrefetchHandoff navigationPrefetchHandoff_;' in main and
         'navigationPrefetchHandoffPath_' not in main and
         'navigationPrefetchHandoffGeneration_' not in main and
         'navigationPrefetchHandoffStartedAt_' not in main,
         'navigation prefetch handoff identity is still split across primitive fields')
    need('ArmNavigationPrefetchHandoff(requestedPath, generation, targetPrefetchEpoch);' in load,
         'navigation handoff does not save the exact prefetch epoch it adopted')
    need(feedback_timer and
         'LogicalCacheKey(navigationPrefetchHandoff_.path)' in feedback_timer and
         'navigationPrefetchHandoff_.prefetchEpoch' in feedback_timer and
         'imageCache_.CurrentPrefetchEpoch()' not in feedback_timer,
         'navigation miss watchdog can confuse a newer same-path epoch with the adopted handoff request')
    prefetch_failed_start = main.find('void HandlePrefetchFailed()')
    prefetch_failed_end = main.find('void ToggleSequencePlayback()', prefetch_failed_start)
    prefetch_failed = main[prefetch_failed_start:prefetch_failed_end] if (
        prefetch_failed_start >= 0 and prefetch_failed_end > prefetch_failed_start) else ''
    need(prefetch_failed and
         'LogicalCacheKey(navigationPrefetchHandoff_.path)' in prefetch_failed and
         'navigationPrefetchHandoff_.prefetchEpoch' in prefetch_failed and
         'imageCache_.CurrentPrefetchEpoch()' not in prefetch_failed,
         'prefetch failure fallback can confuse a newer same-path epoch with the adopted handoff request')
    need('imageCache_.CanReuseRawPreview(' in load[viewport_cache_probe:prefetch_cancel],
         'RAW cache reuse is not validated before a cache hit is allowed to retain the prefetch epoch')

    need('CancelPendingFullUpgrade();' in load,
         'LoadCurrent lost ownership of Native/detail cancellation')
    navigate_start = main.find('void Navigate(int direction)')
    navigate_end = main.find('void NavigateToBoundaryImage(bool last)', navigate_start)
    navigate_to_start = main.find('void NavigateTo(size_t index,')
    navigate_to_end = main.find('void NavigateSingleComparePane(int direction)', navigate_to_start)
    need(navigate_start >= 0 and navigate_end > navigate_start and
         'CancelPendingFullUpgrade();' not in main[navigate_start:navigate_end],
         'Navigate duplicates LoadCurrent Native/detail cancellation')
    need(navigate_to_start >= 0 and navigate_to_end > navigate_to_start and
         'CancelPendingFullUpgrade();' not in main[navigate_to_start:navigate_to_end],
         'NavigateTo duplicates LoadCurrent Native/detail cancellation')
    pending_intent_start = browse_order.find('void ProcessPendingNavigationIntent()')
    need(pending_intent_start >= 0 and
         'CancelPendingFullUpgrade();' not in browse_order[pending_intent_start:],
         'Explorer-order navigation replay duplicates LoadCurrent Native/detail cancellation')
    order_ready_start = browse_order.find('void HandleExplorerOrderReady(')
    order_ready_end = browse_order.find('std::optional<std::wstring> ExplorerNeighbourPath', order_ready_start)
    order_ready = browse_order[order_ready_start:order_ready_end] if (
        order_ready_start >= 0 and order_ready_end > order_ready_start) else ''
    first_order_mutation = order_ready.find('explorerOrderPending_ = false;')
    first_pending_replay = order_ready.find('ProcessPendingNavigationIntent();')
    need(order_ready and first_order_mutation > 0 and first_pending_replay > first_order_mutation and
         order_ready.find('result->work.serial != explorerOrderPendingSerial_') < first_order_mutation and
         order_ready.find('result->work.generation != folderBrowse_.CurrentScanGeneration()') < first_order_mutation and
         order_ready.find('result->work.generation != explorerOrderPendingGeneration_') < first_order_mutation and
         order_ready.find('!folderBrowse_.CanCommitScan(result->work.ticket)') < first_order_mutation,
         'late Explorer order result can mutate or replay a newer PendingNavigationIntent before authority rejection')

# RAW/JPEG group projection refreshes are still owned by FolderBrowseRuntime.
# Bind the exact requested path before starting the scan. Settings opened from
# Sequence records a derived refresh request there; the existing Sequence
# owner returns to Normal before this refresh is dispatched.
raw_group_refresh_start = main.find('void RefreshRawJpegGroupBrowseProjection()')
raw_group_refresh_end = main.find('void OpenSettings(', raw_group_refresh_start)
raw_group_refresh = main[raw_group_refresh_start:raw_group_refresh_end] if (
    raw_group_refresh_start >= 0 and raw_group_refresh_end > raw_group_refresh_start) else ''
need(raw_group_refresh and
     'folderBrowse_.RequestRawJpegGroupProjectionRefresh();' in raw_group_refresh and
     'workspaceMode_ == WorkspaceMode::Normal &&' in raw_group_refresh and
     'const std::wstring requestedPath = CurrentSourcePath();' in raw_group_refresh and
     'folderBrowse_.SetPendingFolderPath(requestedPath);' in raw_group_refresh and
     raw_group_refresh.find('SetPendingFolderPath(requestedPath)') <
         raw_group_refresh.find('QueueFolderScan(requestedPath,') and
     'folderBrowse_.FolderScanPending()' in raw_group_refresh and
     'folderBrowse_.ConsumeRawJpegGroupProjectionRefresh();' in raw_group_refresh,
     'RAW/JPEG settings refresh does not retain deferred state until the shared folder scan is accepted')

sequence_toggle_start = main.find('void SetSequencePreviewEnabled(bool enabled)')
sequence_toggle_end = main.find('void SyncCurrentIndexToPath(', sequence_toggle_start)
sequence_toggle = main[sequence_toggle_start:sequence_toggle_end] if (
    sequence_toggle_start >= 0 and sequence_toggle_end > sequence_toggle_start) else ''
need(sequence_toggle and
     'const bool wasSequenceWorkspace = IsSequenceWorkspace();' in sequence_toggle and
     'if (!enabled && wasSequenceWorkspace &&' in sequence_toggle and
     'folderBrowse_.RawJpegGroupProjectionRefreshPending()' in sequence_toggle and
     'RefreshRawJpegGroupBrowseProjection();' in sequence_toggle and
     sequence_toggle.find('SetWorkspaceMode(enabled ? WorkspaceMode::Sequence : WorkspaceMode::Normal);') <
         sequence_toggle.find('RefreshRawJpegGroupBrowseProjection();'),
     'Sequence exit does not hand RAW/JPEG projection refresh back to the Normal workspace owner')

# Explorer order may expose the other physical member of the current RAW/JPEG
# pair at a window edge. That path must fall through to the group-local step,
# otherwise replay consumes one step without leaving the current group.
pending_replay_start = browse_order.find('void ProcessPendingNavigationIntent()')
pending_replay_end = len(browse_order)
pending_replay = browse_order[pending_replay_start:pending_replay_end] if (
    pending_replay_start >= 0 and pending_replay_end > pending_replay_start) else ''
need(pending_replay and
     'const auto currentOther = groupNavigationActive' in pending_replay and
     'folderBrowse_.OtherMember(target)' in pending_replay and
     'const bool sameGroupTarget = currentOther && *currentOther == *index;' in pending_replay and
     'if (!sameGroupTarget &&' in pending_replay and
     pending_replay.find('sameGroupTarget') < pending_replay.find('IsRawJpegGroupRepresentative(*index)'),
     'Explorer order replay can still accept the current RAW/JPEG pair member as a new group')

need('if (!IsWindow(reinterpret_cast<HWND>(window.sourceWindowHandle)))' in browse_order and
     'return std::nullopt;' in browse_order[browse_order.find('if (!IsWindow(reinterpret_cast<HWND>(window.sourceWindowHandle)))'):],
     'RAW/JPEG Explorer projection can still trust a closed bounded source window')

pipeline_snapshot_start = main.find('void LogPipelineRuntimeSnapshot(')
pipeline_snapshot_end = main.find('void InvalidateCurrentImageInfoArea()', pipeline_snapshot_start)
if pipeline_snapshot_start < 0 or pipeline_snapshot_end < 0:
    failures.append('LogPipelineRuntimeSnapshot missing')
else:
    pipeline_snapshot = main[pipeline_snapshot_start:pipeline_snapshot_end]
    need('CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD' not in pipeline_snapshot and
         'THREADENTRY32' not in pipeline_snapshot and
         'processThreads=' not in pipeline_snapshot,
         'navigation diagnostics reintroduced a process-wide thread snapshot on the UI hot path')

for hot_snapshot in (
    'LogPipelineRuntimeSnapshot(L"browse-settle")',
    'LogPipelineRuntimeSnapshot(L"browse-keyup-settle")',
    'LogPipelineRuntimeSnapshot(L"presentation-commit")',
    'LogPipelineRuntimeSnapshot(L"navigation-input")',
    'LogPipelineRuntimeSnapshot(L"navigation-to-input")',
):
    need(hot_snapshot not in main,
         f'full pipeline snapshot re-entered navigation/presentation hot path: {hot_snapshot}')

need('LogPipelineRuntimeSnapshot(L"navigation-input-pending-intent")' not in browse_order,
     'Explorer-order replay reintroduced a full pipeline snapshot on the navigation hot path')
need('ULONGLONG NavigationInputElapsedMs() const noexcept' in main and
     'ULONGLONG navigationInputStartedAt_ = 0u;' in main and
     main.count('navigationInputStartedAt_ = navigationNow;') >= 2 and
     'navigationInputStartedAt_ = navigationNow;' in browse_order,
     'per-navigation lightweight elapsed timing is not armed on every normal browse entry path')

# First-frame browse work must yield the window procedure after WM_PAINT.
# Queueing prefetch/quality promotion inside the paint handler can keep the UI
# thread busy after EndPaint and postpone compositor-visible navigation feedback.
paint_start = main.find('case WM_PAINT:')
paint_end = main.find('case kMessagePostPaintBrowseHousekeeping:', paint_start)
need('kMessagePostPaintBrowseHousekeeping = WM_APP + 80' in main,
     'post-first-paint browse housekeeping message is missing')
if paint_start < 0 or paint_end < 0:
    failures.append('main WM_PAINT browse section missing')
else:
    paint_block = main[paint_start:paint_end]
    need('const std::uint64_t firstDrawHousekeepingToken =' in paint_block and
         'static_cast<WPARAM>(firstDrawHousekeepingToken)' in paint_block,
         'WM_PAINT post-first-paint housekeeping is not bound to the completed frame arm')
    need('QueueAdjacentPrefetch();' not in paint_block and
         'QueueTemporaryGroupPrefetch();' not in paint_block and
         'PromoteSettledBrowsePreviewIfNeeded();' not in paint_block,
         'browse housekeeping still runs inside WM_PAINT')

housekeeping_start = main.find('case kMessagePostPaintBrowseHousekeeping:')
housekeeping_end = main.find('case kMessageTemporaryGroupAvailabilityReady:', housekeeping_start)
if housekeeping_start < 0 or housekeeping_end < 0:
    failures.append('post-first-paint browse housekeeping handler missing')
else:
    housekeeping = main[housekeeping_start:housekeeping_end]
    need('static_cast<std::uint64_t>(wParam) != postPaintBrowseHousekeepingToken_' in housekeeping and
         'postPaintBrowsePrefetchPending_ = false;' in housekeeping and
         'postPaintReleaseHandoffFencePending_' in housekeeping and
         'imageLoad_.SetForegroundActive(false);' in housekeeping and
         'imageCache_.NotifyPrefetchWorkers();' in housekeeping and
         'QueueAdjacentPrefetch();' in housekeeping and
         'QueueTemporaryGroupPrefetch();' in housekeeping and
         'PromoteSettledBrowsePreviewIfNeeded();' in housekeeping,
         'post-first-paint browse housekeeping lost its generation-safe stale guard or handoff-fence release')

need('++postPaintBrowseHousekeepingToken_;' in main and
     'std::uint64_t postPaintBrowseHousekeepingToken_ = 0u;' in main and
     'bool postPaintReleaseHandoffFencePending_ = false;' in main,
     'post-first-paint browse housekeeping token/fence state is not armed per foreground presentation')

prefetch_ready_start = main.find('void HandlePrefetchReady()')
prefetch_ready_end = main.find('void HandlePrefetchFailed()', prefetch_ready_start)
if prefetch_ready_start < 0 or prefetch_ready_end < 0:
    failures.append('HandlePrefetchReady missing')
else:
    prefetch_ready = main[prefetch_ready_start:prefetch_ready_end]
    handoff_commit_pos = prefetch_ready.find('const bool navigationHandoffCommitted = TryCommitNavigationPrefetchHandoff();')
    handoff_yield_pos = prefetch_ready.find('if (navigationHandoffCommitted) {', handoff_commit_pos)
    hot_ring_pos = prefetch_ready.find('ArmSettledBrowseGpuHotRingWarm();', handoff_commit_pos)
    native_pos = prefetch_ready.find('MaybeScheduleIdleRasterNative();', handoff_commit_pos)
    need(handoff_commit_pos >= 0 and handoff_yield_pos > handoff_commit_pos and
         'return;' in prefetch_ready[handoff_yield_pos:hot_ring_pos] and
         hot_ring_pos > handoff_yield_pos and native_pos > hot_ring_pos,
         'prefetch-ready handoff still runs speculative/UI housekeeping before the committed first paint')

# Settled GPU hot-ring warming is speculative. It must never batch multiple
# ViewportReady uploads inline on the UI thread ahead of input/paint.
need('constexpr UINT_PTR kBrowseGpuHotRingWarmTimerId = 135;' in main,
     'browse GPU hot-ring low-priority timer is missing')
need('size_t WarmSettledBrowseGpuHotRing(size_t maximumUploads = 1u)' in main,
     'browse GPU hot-ring can batch more than one speculative upload per pump')
need('const bool quietSettled =' in main and
     'warmNow - navigationState_.lastTickMs >= kBrowseExpandedPrefetchSettleMs' in main and
     '? std::vector<int>{direction, -direction, direction * 2, -direction * 2}' in main and
     ': std::vector<int>{direction, -direction};' in main,
     'GPU hot-ring lost the 1/1 quiet-window scope or forward1/reverse1/forward2/reverse2 priority')
need('KillTimer(hwnd_, kBrowseGpuHotRingWarmTimerId);' in load,
     'accepted navigation does not retire a stale GPU hot-ring timer from the previous centre')
need('if (wParam == kBrowseGpuHotRingWarmTimerId)' in main and
     'if (shuttingDown_.load()) return 0;' in main and
     'const size_t uploaded = WarmSettledBrowseGpuHotRing(1u);' in main and
     'SetTimer(hwnd_, kBrowseGpuHotRingWarmTimerId, 1u, nullptr);' in main,
     'browse GPU hot-ring timer no longer yields between speculative uploads')
need(main.count('ArmSettledBrowseGpuHotRingWarm();') >= 4 and
     '(void)WarmSettledBrowseGpuHotRing();' not in main,
     'a direct multi-upload GPU hot-ring call re-entered a navigation/prefetch hot path')
hot_ring_start = main.find('size_t WarmSettledBrowseGpuHotRing(')
hot_ring_end = main.find('void HandlePrefetchReady()', hot_ring_start)
hot_ring = main[hot_ring_start:hot_ring_end] if (
    hot_ring_start >= 0 and hot_ring_end > hot_ring_start) else ''
need(hot_ring and 'if (!retained || evictedHigherPriority)' in hot_ring,
     'GPU hot-ring warmer can loop endlessly when byte pressure evicts an earlier neighbour')
open_resolved_start = main.find('void OpenResolvedPath(')
open_resolved_end = main.find('bool LaunchPathInNewQiewerWindow(', open_resolved_start)
open_resolved = main[open_resolved_start:open_resolved_end] if (
    open_resolved_start >= 0 and open_resolved_end > open_resolved_start) else ''
need(navigate_start >= 0 and navigate_end > navigate_start and
     'QueueStartupPendingNavigationStep(direction);' in main[navigate_start:navigate_end],
     'Navigate drops directional startup input received before OpenResolvedPath commits')
need(open_resolved and
     'pendingNavigationIntent_.PromoteStartupToScan(' in open_resolved and
     'QueueDeferredFolderScanMessage();' in open_resolved,
     'OpenResolvedPath does not promote startup navigation intent and kick the folder scan')
need('kExplorerOrderNavigationGraceTimerId' in main and
     'ArmExplorerOrderNavigationGraceTimer();' in main[navigate_start:navigate_end] and
     'void HandleExplorerOrderNavigationGraceTimeout()' in browse_order and
     'RetireExplorerOrderPending(true, false);' in browse_order,
     'pending Explorer order probe can stall accepted browse navigation indefinitely')
commit_present_start = main.find('void CommitNormalForegroundImage(')
commit_present_end = main.find('void DisplayLoadedImage(', commit_present_start)
commit_present = main[commit_present_start:commit_present_end] if (
    commit_present_start >= 0 and commit_present_end > commit_present_start) else ''
need(commit_present and
     'L"NAV_PRESENT"' in commit_present and
     'L" elapsedMs=" + std::to_wstring(NavigationInputElapsedMs())' in commit_present and
     'L" gpuCache=" + std::to_wstring(usedNormalGpuCache ? 1 : 0)' in commit_present,
     'NAV_PRESENT is not emitted from the authoritative bitmap-commit point')
need('imageCache_.SetCurrentCachePath(LogicalCacheKey(displayedPath));' in commit_present,
     'bitmap commit does not bind the cache centre to the newly presented path')
cooperative_start = main.find('bool ShouldUseCooperativePresentation(')
cooperative_end = main.find('bool BeginCooperativeForegroundPresentation(', cooperative_start)
cooperative = main[cooperative_start:cooperative_end] if (
    cooperative_start >= 0 and cooperative_end > cooperative_start) else ''
need(cooperative and
     'if (image->displayProxy && RasterReadyForViewport(image)) return false;' in cooperative and
     'WM_TIMER turns a ~5-15 ms upload into 100-300+ ms' in cooperative,
     'ViewportReady first frames can still be stretched across cooperative WM_TIMER uploads')
need(main.count('L"NAV_PRESENT"') == 1,
     'NAV_PRESENT is duplicated outside the authoritative bitmap-commit point')
need('L"NAV_PAINT"' in main and
     'L" elapsedMs=" + std::to_wstring(NavigationInputElapsedMs())' in main and
     'navigationInputStartedAt_ = 0u;' in main,
     'NAV_PAINT no longer exposes cheap per-navigation input-to-paint latency')

append_log_start = diagnostics.find('void AppendDiagnosticLog(')
append_log_end = diagnostics.find('void PrepareCurrentThreadCrashDiagnostics()', append_log_start)
if append_log_start < 0 or append_log_end < 0:
    failures.append('AppendDiagnosticLog missing')
else:
    append_log = diagnostics[append_log_start:append_log_end]
    need('struct RotationGuard' in append_log and 'struct FileGuard' in append_log and
         'WaitForSingleObject(rotation.handle, 0u)' in append_log,
         'diagnostics must serialize rotation and writes without blocking')
    need('MoveFileExW(path.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING)' in append_log and
         'log.Close();' in append_log and 'WriteFile(log.handle,' in append_log,
         'diagnostics must close the current handle before rotation and reopen the current path')

prefetch_start = main.find('void QueueProactiveFolderPrefetch()')
prefetch_end = main.find('void QueueAdjacentPrefetch()', prefetch_start)
if prefetch_start < 0 or prefetch_end < 0:
    failures.append('proactive folder prefetch missing')
else:
    prefetch = main[prefetch_start:prefetch_end]
    need('if (navigationState_.fast && IsPsdExtension(candidate)) continue;' in prefetch,
         'rapid speculative PSD/PSB prefetch may enter generic DecodePath')

jpeg_decode_start = main.find('if (fasticc::IsJpegFamilyExtension(path) &&')
jpeg_decode_end = main.find('if (fastJpeg.cancelled ||', jpeg_decode_start)
jpeg_decode_block = main[jpeg_decode_start:jpeg_decode_end] if (
    jpeg_decode_start >= 0 and jpeg_decode_end > jpeg_decode_start) else ''
need(jpeg_decode_block and
     'ProbeJpegDecodeTraits(path, traits)' not in jpeg_decode_block and
     'fitViewportWidth, fitViewportHeight, backgroundPrefetch' in jpeg_decode_block and
     'fastJpeg.rejectedPathologicalPrefetch' in jpeg_decode_block and
     'L"JPEG_PREFETCH_DEFER"' in jpeg_decode_block,
     'JPEG background prefetch still double-reads the header or cannot reject the slow path in-decoder')
need('bool rejectedPathologicalPrefetch = false;' in jpeg_fast_decoder_header and
     'bool rejectPathologicalProgressiveCmyk' in jpeg_fast_decoder_header and
     'rejectPathologicalProgressiveCmyk && isProgressive && sourceIsCmyk' in jpeg_fast_decoder and
     'sourcePixels > 50000000ull' in jpeg_fast_decoder and
     'output.rejectedPathologicalPrefetch = true;' in jpeg_fast_decoder,
     'libjpeg pathological prefetch gate is not before the non-cancellable start_decompress path')


navigate_start = main.find('void Navigate(int direction)')
navigate_end = main.find('void NavigateToBoundaryImage', navigate_start)
navigate_block = main[navigate_start:navigate_end] if navigate_start >= 0 and navigate_end > navigate_start else ''
need(navigate_block and
     'const bool rapidDiscreteTap =' in navigate_block and
     'navigationState_.burstCount >= 2' in navigate_block and
     'kDiscreteTapBurstSettleMs' in navigate_block and
     'navigationTapSettlePending_ = rapidDiscreteTap;' in navigate_block and
     'PathologicalProgressiveCmykJpeg(files_[currentIndex_])' not in navigate_block and
     'LoadCurrent(false, true, false, true);' in navigate_block,
     'rapid manual taps must keep only the short settle policy and start the target foreground path immediately')

settle = main.find('if (wParam == kBrowseSettleTimerId)')
settle_end = main.find('if (wParam == kInitialPathFeedbackTimerId)', settle)
settle_block = main[settle:settle_end] if settle >= 0 and settle_end > settle else ''
settle_compact = ' '.join(settle_block.split())
if settle < 0 or 'LoadCurrent(true);' not in settle_block:
    failures.append('settle boundary does not request the exact latest target')
else:
    need('const bool currentForegroundDecodeRunning = IsCurrentForegroundDecode();' in settle_block and
         'const bool currentTargetWorkRunning = currentPresentationRunning || currentForegroundDecodeRunning || NavigationPrefetchHandoffCurrent();' in settle_compact and
         'fastBrowseFeedbackActiveGeneration_.load(std::memory_order_acquire) ==' in settle_block and
         'imageLoad_.CurrentGeneration()' in settle_block and
         'settleNow - navigationFeedbackMissStartedAt_ < 600u' in settle_block and
         'ArmBrowseSettleTimer(80u);' in settle_block and
         'LoadCurrent(true);' in settle_block,
         'settle boundary must preserve current foreground/decode/prefetch work before foreground fallback')
    need('const bool tapSettlePending = navigationTapSettlePending_;' in settle_block and
         'const bool tapFinalNeedsForeground = tapSettlePending && !currentTargetWorkRunning' in settle_block and
         'const bool heldFinalNeedsForeground = settledHeldFast && !currentTargetWorkRunning' in settle_block and
         'if (settledHeldFast) LoadCurrent(true);' in settle_block and
         'else LoadCurrent(false);' in settle_block,
         'discrete-tap settle does not restart a still-current target task')
    invalidate_feedback = settle_block.find('InvalidateFastBrowseFeedbackSession();')
    invalidate_guard = settle_block[max(0, invalidate_feedback - 700):invalidate_feedback] if invalidate_feedback >= 0 else ''
    need(invalidate_feedback >= 0 and
         'fastBrowseFeedbackActiveGeneration_' in invalidate_guard and
         'navigationAwaitingNewFrame_' in invalidate_guard and
         'if (!' in invalidate_guard,
         'settle invalidates the current first-frame feedback before its generation/path can commit')
    need('bool finalTargetFastFallback = false' in load and
         'bool allowPrefetchHandoff = true' in load and
         '(navigationState_.fast || finalTargetFastFallback) && !allowSequenceProxy' in load,
         'settled final target does not enter the existing foreground lane with a bounded first-frame fallback')
    need('bool deferForegroundUntilTapSettle = false' in load and
         'bool allowPathologicalJpegTapDeferral = false' in load and
         'allowPathologicalJpegTapDeferral &&' in load and
         'PathologicalProgressiveCmykJpeg(path)' in load and
         'ArmBrowseSettleTimer(kPathologicalJpegTapSettleMs);' in load and
         'L"NAV_TAP_SETTLE_DEFER"' in load,
         'pathological progressive-CMYK JPEG retains its explicit measured deferral')

# A decoded native/detail result remains data until the view has stayed unchanged
# for the complete 400 ms settle window. The retained result must still pass the
# existing generation/path/upgrade-ticket authority immediately before commit.
need('kFullResolutionStableCommitMs = 400u' in main and
     'SchedulePendingFullResolutionCommit(std::move(result))' in main,
     'native/detail result is not routed through the 400 ms stable commit gate')
need('TryCommitPendingFullResolutionIfStable' in main and
     'SameStableFullResolutionView' in main and
     'stableFullResolutionCommitDeadline_' in main,
     'stable native/detail commit does not verify the view snapshot and deadline')
need('StablePresentationQuality(*pendingFullResolutionResult_) >' in main and
     'StablePresentationQuality(*result)' in main,
     'a later lower-quality foreground proxy can evict an already-ready native result')
need('PendingFullResolutionHasNativeDetail() const noexcept' in main,
     'pending stable-presentation state cannot distinguish proxy quality from native detail')
interaction_start = main.find('bool FullResolutionCommitInteractionActive() const noexcept')
interaction_end = main.find('void CancelPendingFullResolutionCommit()', interaction_start)
if interaction_start < 0 or interaction_end < 0:
    failures.append('FullResolutionCommitInteractionActive missing')
else:
    interaction = main[interaction_start:interaction_end]
    need('imageCache_.IsViewportPrefetchPaused()' not in interaction,
         'prefetch scheduling pause incorrectly blocks full-resolution presentation stability')
need('if (restoring)' in main and 'RestartPendingFullResolutionStableCommit();' in main[main.find('if (restoring)'):main.find('if (restoring)') + 900],
     'restore from minimize can strand a ready full-resolution result')
need('pendingFullResolutionResult_->generation == imageLoad_.CurrentGeneration()' in main and
     '!pendingFullResolutionResult_->backgroundUpgrade ||' in main and
     'pendingFullResolutionResult_->upgradeEpoch == imageLoad_.CurrentUpgradeEpoch()' in main and
     'viewerPipeline_.CanCommit(pendingLane, pendingFullResolutionResult_->ticket)' in main,
     'pending quality replacement lacks lane-aware generation/epoch/ticket revalidation')
need('ShouldStableGateQualityReplacement(*result)' in main and
     'sameSourceQualityReplacement' in main,
     'foreground proxy/full promotion can bypass the shared stable-presentation gate')
need('deferredDetailUpgradeResult_' not in main and
     'CommitDeferredDetailUpgradeIfIdle' not in main,
     'legacy immediate-idle detail commit path still exists')

commit_detail_start = main.find('bool CommitZoomDetailUpgradeAtomic(')
commit_detail_end = main.find('bool CommitFastBrowseFeedbackAtomic(', commit_detail_start)
if commit_detail_start < 0 or commit_detail_end < 0:
    failures.append('CommitZoomDetailUpgradeAtomic missing')
else:
    commit_detail = main[commit_detail_start:commit_detail_end]
    need('replacingProxy && !fitMode_' in commit_detail and
         '!rawActualSizeRequest && !fitMode_' not in commit_detail,
         'RAW/native replacement bypasses the shared proxy-to-native view transform')
    need('result->backgroundUpgrade' in commit_detail and
         'ViewerPipelineLane::Foreground' in commit_detail and
         'ViewerPipelineLane::Upgrade' in commit_detail,
         'foreground quality replacement is not accepted by the shared atomic transform commit')
    raw_actual = commit_detail[commit_detail.find('if (rawActualSizeRequest) {'):]
    need('panX_ = 0.0f;' not in raw_actual and 'panY_ = 0.0f;' not in raw_actual and
         'actualZoom_ = 1.0f;' not in raw_actual and 'zoomTarget_ = 1.0f;' not in raw_actual,
         'RAW 100% completion still re-centers or overrides user zoom at full-resolution commit')

# High-resolution edit-recipe replay is another full-resolution render path. It
# must obey the same presentation-stability rule and keep the completed result
# alive while zoom/pan/resize changes only the view transform.
need('SchedulePendingRecipePreviewCommit(std::move(result))' in main and
     'pendingRecipePreviewResult_' in main and
     'PendingRecipePreviewMatchesCurrent()' in main,
     'high-resolution recipe replay is not retained behind the stable commit gate')
recipe_ready_start = main.find('void HandleRecipePreviewReady(RecipePreviewAsyncResult* rawResult)')
recipe_ready_end = main.find('void StartUpgradeWorker()', recipe_ready_start)
if recipe_ready_start < 0 or recipe_ready_end < 0:
    failures.append('HandleRecipePreviewReady missing')
else:
    recipe_ready = main[recipe_ready_start:recipe_ready_end]
    need('if (!result->stableCommitApproved)' in recipe_ready and
         'SchedulePendingRecipePreviewCommit(std::move(result));' in recipe_ready,
         'recipe result can still commit immediately on arrival')
    need('if (!currentRequest)' in recipe_ready and
         'CompleteOverlayLease(result->lease);' in recipe_ready,
         'late recipe quality result lacks an exact currentness discard path')
    need('if (editWorkspaceRuntime_.Session().Active())' in recipe_ready and
         'dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();' in recipe_ready,
         'late recipe quality callback can change dirty state independently of Session')
    need('windowMinimized_ || zoomAnimating_ || panning_' not in recipe_ready,
         'recipe result is still discarded merely because a view interaction is active')

# Rotation is now a Quick DocumentSession edit, not a direct disk write.
# Failed attached saves keep the live history; failed detached saves retain the
# complete immutable snapshot until a physical-identity-checked restore.
rotate_start = main.find('void RotateCurrent(bool clockwise)')
rotate_end = main.find('void FlipCurrent(', rotate_start)
if rotate_start < 0 or rotate_end < 0:
    failures.append('RotateCurrent missing')
else:
    rotate = main[rotate_start:rotate_end]
    need('EnsureQuickRasterEditSession()' in rotate and
         'crop.RotateQuarterTurn(clockwise);' in rotate and
         'editWorkspaceRuntime_.Session().Checkpoint(' in rotate and
         'dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();' in rotate and
         'RotateCurrentJpegLosslessly(' not in rotate and
         'SaveImageOverOriginal(' not in rotate,
         'toolbar rotation bypasses the single in-memory Session/history authority')

need('std::optional<RecipeSaveSubmissionAuthority> TryPrepareRecipeSaveAdmission(' in main and
     'bool TryPublishRecipeSaveAdmission(' in main and
     'return recipeSave_.EnqueueLatest(' in main and
     'catch (...)' in main[main.find('bool TryPublishRecipeSaveAdmission('):
                           main.find('bool QueueRecipeSaveSnapshot(')] and
     main.count('TryPublishRecipeSaveAdmission(\n                std::move(result)') == 2,
     'normal save admission must catch allocation failures before replacing prior authority')
queue_start = main.find('bool QueueEditCommit(')
queue_end = main.find('bool QueueRecipeSave(', queue_start)
if queue_start < 0 or queue_end < 0:
    failures.append('QueueEditCommit missing for Session save contract')
else:
    edit_commit = main[queue_start:queue_end]
    need('editWorkspaceRuntime_.Session().CaptureSnapshot()' in edit_commit and
         'sessionSnapshot.IsValid()' in edit_commit and
         'result->editSessionSnapshot = sessionSnapshot;' in edit_commit and
         'const FileIdentityRecord identity = editWorkspaceRuntime_.SourceIdentity();' in edit_commit and
         'result->sourceToken = ticket.source;' in edit_commit,
         'queued rotation save fails to freeze Session history and source authority')

save_ready_start = main.find('void HandleRecipeSaveReadyResult(')
save_ready_end = main.find('bool CurrentSaveCanOverwrite(', save_ready_start)
if save_ready_start < 0 or save_ready_end < 0:
    failures.append('HandleRecipeSaveReadyResult missing for Session failure contract')
else:
    save_ready = main[save_ready_start:save_ready_end]
    need('if (result->editSessionSave && !saved)' in save_ready and
         'const bool commitMatches = matchesActiveSession();' in save_ready and
         'EditCommitMatches(*result)' in save_ready and
         'fasticc::MatchesStableFileIdentity(' in save_ready and
         'result->sourceFileIdentity, editWorkspaceRuntime_.SourceIdentity()' in save_ready and
         'editWorkspaceRuntime_.MarkSaveFailed();' in save_ready and
         'failedSnapshot.editSessionSnapshot = result->editSessionSnapshot;' in save_ready and
         'recipeSave_.StoreFailedSave(' in save_ready,
         'failed attached/detached Session save can discard the live history or failed snapshot')

restore_start = main.find('bool TryRestoreFailedDetachedEditSession(')
restore_end = main.find('void HandleRecipeSaveReadyResult(', restore_start)
if restore_start < 0 or restore_end < 0:
    failures.append('detached Session restore missing')
else:
    restore = main[restore_start:restore_end]
    need('snapshot.editSessionSnapshot.IsValid()' in restore and
         'fasticc::MatchesStableFileIdentity(' in restore and
         'editWorkspaceRuntime_.Session().RestoreSnapshot(snapshot.editSessionSnapshot)' in restore and
         'recipeSave_.EraseFailedSaveIfId(' in restore and
         'recipeSave_.EraseFailedSave(' not in restore,
         'failed detached Session restoration must validate identity/history and retire only its exact failure ID')

# Failed-save retries must translate admission exceptions into UI failure,
# leaving the exact retained snapshot in the save owner.
retry_begin = main.find('bool QueueFailedRecipeSaveSnapshot(')
retry_end = main.find('void RetryFailedRecipeSaves()', retry_begin)
if retry_begin < 0 or retry_end < 0:
    failures.append('missing retained failure retry UI entry point')
else:
    retry_body = main[retry_begin:retry_end]
    need('recipeSave_.EnqueueFailedSessionRetry(' in retry_body and
         'catch (...)' in retry_body and
         'ShowToast(' in retry_body,
         'retry allocation failure can escape the Win32 callback without recovery feedback')

# Successful save admission must return authority without a fallible copy.
for signature, end_marker in (
    ('bool QueueRecipeSaveSnapshot(', 'bool QueueEditCommit('),
    ('bool QueueEditCommit(', 'bool QueueRecipeSave('),
):
    first = main.find(signature)
    last = main.find(end_marker, first)
    if first < 0 or last < 0:
        failures.append('save UI submission path missing for exception-safety contract')
        continue
    submit = main[first:last]
    need('if (queuedAuthority) *queuedAuthority = std::move(authority);' in submit and
         'auto preparedAuthority = TryPrepareRecipeSaveAdmission(' in submit,
         'UI authority transfer after admission must be nothrow-movable')
edit_submit = main[main.find('bool QueueEditCommit('):main.find('bool QueueRecipeSave(')]
need('catch (...)' in edit_submit and 'editCommitCoordinator_.Prepare(' in edit_submit,
     'ticket preparation exceptions must not escape the Win32 save entry point')

# A success completion must not erase an unrelated newer failure snapshot.
# Superseding failure records is the admission owner's job, not a late UI callback.
success_handler_start = main.find('void HandleRecipeSaveReadyResult(')
success_handler_end = main.find('void ', success_handler_start + len('void HandleRecipeSaveReadyResult('))
if success_handler_start < 0:
    failures.append('missing recipe completion handler for failure ownership contract')
else:
    completion_handler = main[success_handler_start:success_handler_end] if success_handler_end > 0 else main[success_handler_start:]
    need('recipeSave_.EraseFailedSave(' not in completion_handler,
         'successful save completion may erase a newer unowned FailedSave by source path')

request_zoom_start = main.find('void RequestZoomDetailForTarget(float targetZoom)')
request_zoom_end = main.find('void CancelPendingFullUpgrade()', request_zoom_start)
if request_zoom_start < 0 or request_zoom_end < 0:
    failures.append('RequestZoomDetailForTarget missing')
else:
    request_zoom = main[request_zoom_start:request_zoom_end]
    need('PendingFullResolutionHasNativeDetail()' in request_zoom,
         'zoom demand treats a pending bounded proxy as if native detail were already ready')

arm_full_start = main.find('void ArmCurrentFullUpgrade(')
arm_full_end = main.find('bool QueueFullUpgrade(', arm_full_start)
if arm_full_start < 0 or arm_full_end < 0:
    failures.append('ArmCurrentFullUpgrade missing')
else:
    arm_full = main[arm_full_start:arm_full_end]
    need('PendingFullResolutionHasNativeDetail()' in arm_full,
         'idle/native promotion treats a pending bounded proxy as final native detail')

wm_size_start = main.find('case WM_SIZE: {')
wm_size_end = main.find('case WM_MOVE:', wm_size_start)
if wm_size_start < 0 or wm_size_end < 0:
    failures.append('WM_SIZE handler missing')
else:
    wm_size = main[wm_size_start:wm_size_end]
    need('CancelPendingFullUpgrade();' not in wm_size,
         'ordinary resize discards native decode instead of resetting view stability')
    need('NextRecipePreviewGeneration();' not in wm_size,
         'ordinary resize invalidates high-resolution recipe work even though only the view changed')

for fn_name in ('void StartSmoothZoom(', 'void SetFitMode()', 'void SetActualSize()',
                'void StartToggleFitActualZoom('):
    fn_start = main.find(fn_name)
    if fn_start < 0:
        failures.append(f'{fn_name} missing')
        continue
    fn_end = main.find('\n    void ', fn_start + 8)
    if fn_end < 0:
        fn_end = len(main)
    fn = main[fn_start:fn_end]
    need('NextRecipePreviewGeneration();' not in fn,
         f'{fn_name} invalidates high-resolution recipe work for a view-only transform')
    need('CancelPendingFullUpgrade();' not in fn,
         f'{fn_name} discards reusable native/RAW work for a view-only transform')
    need('DemoteCurrentDetailToInteractiveProxyForGesture();' not in fn,
         f'{fn_name} demotes a committed native/RAW frame for a view-only transform')

pan_start = main.find('if (route == fasticc::PointerDownRoute::Pan) {')
pan_end = main.find('void HandleMouseMove(', pan_start)
if pan_start < 0 or pan_end < 0:
    failures.append('ordinary pan route missing')
else:
    pan = main[pan_start:pan_end]
    need('CancelPendingFullUpgrade();' not in pan,
         'ordinary pan discards reusable native/RAW work instead of resetting view stability')
    need('DemoteCurrentDetailToInteractiveProxyForGesture();' not in pan,
         'ordinary pan demotes a committed native/RAW frame and forces avoidable re-decode')
    need('NextRecipePreviewGeneration();' not in pan,
         'ordinary pan invalidates high-resolution recipe work even though only the view changed')

# Resource owners must publish one computed quota to both their local runtime
# and ResourceBudgetCoordinator. Divergent local/coordinator ceilings recreate
# the Stage 6 double-authority bug even if each individual value is reasonable.
need('const std::size_t pdfCacheBudget = PdfCacheSoftQuotaBytes();' in main and
     'pdfRuntime_.SetCacheByteBudget(pdfCacheBudget);' in main and
     'UpdateSoftQuota(pdfResourceBudgetOwner_, pdfCacheBudget)' in main,
     'PDF cache local budget and coordinator soft quota no longer share one authority')
need('const std::size_t retained2dBudget = AdvancedPreviewRetained2DSoftQuotaBytes();' in main and
     'advancedPreviewHost_.SetMaxRetained2DCpuBytes(retained2dBudget);' in main and
     'advancedPreview2dResourceBudgetOwner_,' in main and
     'retained2dBudget);' in main,
     'AdvancedPreview retained-2D local budget and coordinator soft quota no longer share one authority')

need('L"NAV_INPUT_ACK"' in main and 'L"generation="' in main and 'L"direction="' in main,
     'navigation input acknowledgement lacks generation/direction evidence')
need('targetVisualSource' in main and 'L"raw-preview"' in main and 'L"NAV_TARGET_VISUAL_ACK"' in main,
     'target visual acknowledgement cannot distinguish RAW preview presentation')

load_current_start = main.find('void LoadCurrent(')
load_current_end = main.find('void Navigate(int direction)', load_current_start)
if load_current_start < 0 or load_current_end < 0:
    failures.append('LoadCurrent missing for RAW first-frame handoff contract')
else:
    load_current = main[load_current_start:load_current_end]
    need('GetCachedRawFirstFrame(requestedPath, &navigationCachedIdentity)' in load_current,
         'RAW retained preview is not promoted directly into navigation first-frame handoff')
    need('L"RAW_NAV_HANDOFF"' in load_current,
         'RAW first-frame cache promotion lacks production diagnostics')

need('std::shared_ptr<DecodedImage> GetCachedRawFirstFrame(' in main and
     'LookupInteractiveDisplayProxy(cacheKey, currentIdentity)' in main and
     'CanReuseRawPreview(' in main,
     'RAW first-frame cache helper must reuse only trusted retained preview authority')

benchmark_check = subprocess.run(
    [sys.executable, str(root / 'tools' / 'benchmark_navigation_sla.py'), '--self-test'],
    capture_output=True, text=True)
need(benchmark_check.returncode == 0,
     'navigation benchmark correlation self-test failed: ' + benchmark_check.stdout + benchmark_check.stderr)

gui_input_check = subprocess.run(
    [sys.executable, str(root / 'tools' / 'test_gui_stress.py'), '--self-test'],
    capture_output=True, text=True)
need(gui_input_check.returncode == 0,
     'GUI stress input protocol self-test failed: ' + gui_input_check.stdout + gui_input_check.stderr)

browse_nav_tests = (root / 'tools' / 'tests' / 'test_browse_navigation_state.cpp').read_text(encoding='utf-8')
need('ResolveBrowseKeyHoldReleaseDisposition(false, true, false)' in browse_nav_tests and
     'BrowseKeyHoldReleaseDisposition::SettleDiscreteNavigationNow' in browse_nav_tests,
     'browse navigation unit tests do not cover missed WM_KEYUP settle timer disposition')

nav_ready_start = main.find('void HandleFolderNavigationReady(')
nav_ready_end = main.find('void HandleFolderScanTerminal(', nav_ready_start)
if nav_ready_start < 0 or nav_ready_end < 0:
    failures.append('HandleFolderNavigationReady missing for large-folder navigation contract')
else:
    nav_ready = main[nav_ready_start:nav_ready_end]
    need('RebuildRawJpegGroupProjectionForNavigationEnumeration(' in nav_ready and
         'SetCompleteFolderProjection(' not in nav_ready and
         'ArmExplorerOrderNavigationGraceTimer()' in nav_ready and
         'FolderEnumerationState::MergeConflict' in nav_ready and
         'ShouldDeferGroupedNavigation()' in nav_ready,
         'large-folder navigation list must build browse-only group projection, distinguish MergeConflict from Truncated, and use ShouldDeferGroupedNavigation')

navigate_start = main.find('void Navigate(int direction)')
navigate_end = main.find('struct CmykProofRequest', navigate_start)
if navigate_start < 0 or navigate_end < 0:
    failures.append('Navigate missing for large-folder navigation contract')
else:
    navigate_body = main[navigate_start:navigate_end]
    defer_start = browse_order.find('bool ShouldDeferGroupedNavigation()')
    defer_end = browse_order.find('void FinalizePendingNavigationAfterScanFailure(', defer_start)
    defer_body = browse_order[defer_start:defer_end] if (defer_start >= 0 and defer_end > defer_start) else ''
    pending_head = pending_replay[:pending_replay.find('ClearPendingNavigationSteps();')] if (
        pending_replay and 'ClearPendingNavigationSteps();' in pending_replay) else ''
    need('ShouldDeferGroupedNavigation()' in navigate_body and
         '!folderBrowse_.OrderWindow().usable()' not in defer_body and
         'folderBrowse_.RawJpegGroupProjectionUsable()' in defer_body and
         'FolderEnumerationState::Truncated' in defer_body and
         'if (ShouldDeferGroupedNavigation())' in pending_head and
         'ShouldDeferGroupedNavigation()' in order_ready,
         'grouped navigation deferral must be centralized in ShouldDeferGroupedNavigation without bypassing wait on ExplorerOrderWindow usability')

if failures:
    print('ASYNC NAVIGATION CONTRACT FAILED')
    for failure in failures:
        print('-', failure)
    sys.exit(1)
print('ASYNC NAVIGATION CONTRACT PASS')
