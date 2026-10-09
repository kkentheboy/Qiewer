"""Run one controlled Viewer per project-local format-loading sample.

The script is intentionally independent from the existing case13 RAW/JPEG
probe.  It creates only project-local fixtures, launches the already-built
development executable, and asks the real ViewerApp WM_APP+77 case 15 seam to
run terminal first-frame feedback -> bounded Fit -> CPU/GPU cache ->
Native/animation upgrade observations.
Unsupported or timed-out codecs remain ``SKIP``/``UNAVAILABLE`` in the JSON;
the script never turns those states into a passing result.
"""
from __future__ import annotations

import ctypes
from contextlib import contextmanager
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import struct
import sys
import time

import cv2
import numpy as np
from PIL import Image, ImageOps

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import test_gui_stress as gui
from test_progressive_draft_delivery import viewer


EXE = ROOT / "build" / "Qiewer.exe"
OUT = ROOT / "out" / "all-format-loading-20261008"
ARTIFACT_ROOT = ROOT
WM_CONTROLLED_FORMAT_LOADING = 0x8000 + 77
CONTROLLED_CASE = 15


def find_photographic_source() -> Path:
    candidates = (
        ARTIFACT_ROOT / "_deps" / "opencv-4.13.0" / "opencv" / "sources" / "samples" / "data" / "aloeL.jpg",
        ARTIFACT_ROOT / "_deps" / "opencv-4.13.0" / "opencv" / "sources" / "samples" / "data" / "fruits.jpg",
        ARTIFACT_ROOT / "test_artifacts" / "phone-fit-alias-regression-20261008" / "0" / "alias.jpg",
        ARTIFACT_ROOT / "test_artifacts" / "repair-e5-final-13-20261008" / "0" / "fruits.jpg",
    )
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    raise FileNotFoundError("project-local OpenCV photographic sample is unavailable")


def write_settings(case: Path) -> None:
    (case / "settings.ini").write_text(
        "[Window]\nStartMaximized=0\n"
        "[Viewing]\nUiAnimations=0\n"
        "[Session]\nOpenLastOnStartup=0\n",
        encoding="utf-8",
    )


def photographic_image() -> np.ndarray:
    source = find_photographic_source()
    image = cv2.imread(str(source), cv2.IMREAD_COLOR)
    if image is None or image.size == 0:
        raise RuntimeError(f"OpenCV could not read project sample: {source}")
    return image


def write_cv_fixture(path: Path, image: np.ndarray, extension: str) -> None:
    params: list[int] = []
    if extension in {".jpg", ".jpeg", ".jpe", ".jfif"}:
        params = [cv2.IMWRITE_JPEG_QUALITY, 94]
    elif extension in {".webp"}:
        params = [cv2.IMWRITE_WEBP_QUALITY, 90]
    elif extension in {".png"}:
        params = [cv2.IMWRITE_PNG_COMPRESSION, 3]
    encoder_extension = {
        ".jpeg": ".jpg", ".jpe": ".jpg", ".jfif": ".jpg",
        ".dib": ".bmp", ".tif": ".tiff",
    }.get(extension, extension)
    ok, encoded = cv2.imencode(encoder_extension, image, params)
    if not ok or encoded.size == 0:
        raise RuntimeError(f"OpenCV encoder failed for {path} ({encoder_extension})")
    encoded.tofile(str(path))


def write_pillow_animation(path: Path, image: np.ndarray, kind: str) -> None:
    rgb = cv2.cvtColor(image, cv2.COLOR_BGR2RGB)
    base = Image.fromarray(rgb, mode="RGB")
    frames = [
        base,
        Image.fromarray(np.roll(rgb, 17, axis=1), mode="RGB"),
        Image.fromarray(np.roll(rgb, 29, axis=0), mode="RGB"),
    ]
    if kind == "gif":
        frames[0].save(
            path, format="GIF", save_all=True, append_images=frames[1:],
            duration=[120, 160, 200], loop=0, optimize=False,
        )
    elif kind == "apng":
        frames[0].save(
            path, format="PNG", save_all=True, append_images=frames[1:],
            duration=[120, 160, 200], loop=0, optimize=False,
        )
        if b"acTL" not in path.read_bytes():
            raise RuntimeError(f"Pillow did not emit an APNG acTL chunk: {path}")
    elif kind == "webp":
        frames[0].save(
            path, format="WEBP", save_all=True, append_images=frames[1:],
            duration=[120, 160, 200], loop=0, lossless=False, quality=88,
        )
    else:
        raise ValueError(kind)


def write_pillow_static_webp(path: Path, image: np.ndarray) -> None:
    rgb = cv2.cvtColor(image, cv2.COLOR_BGR2RGB)
    Image.fromarray(rgb, mode="RGB").save(
        path, format="WEBP", save_all=False, lossless=False, quality=90,
    )


def write_ico(path: Path, image: np.ndarray) -> None:
    rgb = cv2.cvtColor(image, cv2.COLOR_BGR2RGB)
    source = Image.fromarray(rgb, mode="RGB")
    # Pillow preserves a non-square source aspect ratio in each ICO directory
    # entry. Windows' WIC ICO decoder rejects those entries with
    # WINCODEC_ERR_BADIMAGE (0x88982F60), while the project resource uses
    # square PNG-backed entries. Center-crop the real photographic source only
    # for this derived ICO fixture; this does not claim the source itself is
    # square or alter any production decoder policy.
    side = min(source.width, source.height)
    square = ImageOps.fit(
        source, (side, side), method=Image.Resampling.LANCZOS,
        centering=(0.5, 0.5),
    )
    # WIC's ICO consumer accepts the PNG-backed entries when they carry an
    # explicit RGBA channel (the project resource is color type 6); RGB-only
    # Pillow entries are rejected as WINCODEC_ERR_BADIMAGE even when square.
    square.convert("RGBA").save(
        path, format="ICO", sizes=[(32, 32), (64, 64), (128, 128)])


def write_psd_fixture(path: Path, source: Path) -> None:
    data = source.read_bytes()
    if data[:4] != b"8BPS" or len(data) < 26:
        raise RuntimeError(f"unexpected PSD fixture header: {source}")
    path.write_bytes(data)


def write_psb_raw_fixture(path: Path) -> None:
    # PSB changes the layer/mask length field to 64-bit and keeps the image
    # plane uncompressed here.  This is a valid version-2 document, rather
    # than a PSD RLE payload with only its version bytes changed.
    width, height = 20, 20
    header = struct.pack(
        ">4sH6sHIIHH", b"8BPS", 2, b"\0" * 6, 3, height, width, 8, 3
    )
    color_mode = struct.pack(">I", 0)
    resources = struct.pack(">I", 0)
    layer_mask = struct.pack(">Q", 0)
    planes = []
    for channel in range(3):
        plane = bytes(
            ((x * 11 + y * 7 + channel * 61) & 0xFF)
            for y in range(height)
            for x in range(width)
        )
        planes.append(plane)
    image_data = struct.pack(">H", 0) + b"".join(planes)
    path.write_bytes(header + color_mode + resources + layer_mask + image_data)


def build_cases(root: Path) -> list[tuple[str, Path, str]]:
    root.mkdir(parents=False, exist_ok=False)
    photographic_source = find_photographic_source()
    image = photographic_image()
    source_label = str(photographic_source.relative_to(ARTIFACT_ROOT))
    psd_source = ARTIFACT_ROOT / "out" / "temp" / "psd_image_core_rle_in.psd"
    if not psd_source.is_file():
        raise FileNotFoundError(psd_source)
    raw_arw = ARTIFACT_ROOT / "test_artifacts" / "repair-e5-final-13-20261008" / "0" / "alias.ARW"
    raw_cr3 = ARTIFACT_ROOT / "out" / "pr59-scratch-archive" / "pr59-feedback-replay" / "mixed" / "images" / "01.cr3"
    cases: list[tuple[str, Path, str]] = []

    def case(name: str, suffix: str, writer, provenance: str) -> None:
        directory = root / name
        directory.mkdir()
        write_settings(directory)
        sample = directory / f"sample{suffix}"
        writer(sample)
        (directory / "provenance.txt").write_text(provenance + "\n", encoding="utf-8")
        cases.append((name, sample, provenance))

    jpeg_provenance = f"project-local OpenCV photographic {source_label} -> JPEG encoder"
    for name, suffix in (("jpeg", ".jpg"), ("jpeg-jpeg", ".jpeg"),
                         ("jpeg-jpe", ".jpe"), ("jpeg-jfif", ".jfif")):
        case(name, suffix, lambda p, ext=suffix: write_cv_fixture(p, image, ext),
             jpeg_provenance + ("; family extension alias" if suffix != ".jpg" else ""))
    bmp_provenance = f"project-local OpenCV photographic {source_label} -> BMP encoder"
    for name, suffix in (("bmp", ".bmp"), ("bmp-dib", ".dib")):
        case(name, suffix, lambda p, ext=suffix: write_cv_fixture(p, image, ".bmp"),
             bmp_provenance + ("; family extension alias" if suffix != ".bmp" else ""))
    tiff_provenance = f"project-local OpenCV photographic {source_label} -> TIFF encoder"
    for name, suffix in (("tiff", ".tiff"), ("tiff-tif", ".tif")):
        case(name, suffix, lambda p, ext=suffix: write_cv_fixture(p, image, ".tiff"),
             tiff_provenance + ("; family extension alias" if suffix != ".tiff" else ""))
    case("png", ".png", lambda p: write_cv_fixture(p, image, ".png"),
         f"project-local OpenCV photographic {source_label} -> PNG encoder")
    case("gif", ".gif", lambda p: write_pillow_animation(p, image, "gif"),
         f"project-local photographic {source_label} -> Pillow GIF animation encoder")
    case("png-animation", ".png", lambda p: write_pillow_animation(p, image, "apng"),
         f"project-local photographic {source_label} -> Pillow APNG encoder, valid .png with acTL")
    case("webp-static", ".webp", lambda p: write_pillow_static_webp(p, image),
         f"project-local Pillow photographic {source_label} -> static WebP encoder")
    case("webp", ".webp", lambda p: write_pillow_animation(p, image, "webp"),
         f"project-local photographic {source_label} -> Pillow WebP animation encoder")
    case("ico", ".ico", lambda p: write_ico(p, image),
         f"project-local photographic {source_label} -> Pillow ICO encoder")
    case("psd", ".psd", lambda p: write_psd_fixture(p, psd_source),
         "project PSD RLE structure fixture copied without mutation")
    case("psb", ".psb", write_psb_raw_fixture,
         "project-local valid PSB version-2 raw compression=0 fixture; 64-bit layer/mask length")

    for name, source, provenance in (
        ("arw", raw_arw, "project-local real Sony ARW sample; existing artifact, no private H path"),
        ("cr3", raw_cr3, "project-local real Canon CR3 sample; verified ftypcrx magic and prior project log")
    ):
        if not source.is_file():
            raise FileNotFoundError(source)
        magic = source.read_bytes()[:16]
        if name == "arw" and magic[:4] != b"II*\x00":
            raise RuntimeError(f"ARW sample lacks TIFF II* magic: {source}")
        if name == "cr3" and not (magic[4:12] == b"ftypcrx "):
            raise RuntimeError(f"CR3 sample lacks ftypcrx magic: {source}")
        directory = root / name
        directory.mkdir()
        write_settings(directory)
        (directory / "provenance.txt").write_text(provenance + "\n", encoding="utf-8")
        # The controlled production seam requires an owned fixture beneath the
        # candidate root. Preserve original RAW bytes in this case as for the
        # other formats, including when the BuildDir is nested under out/.
        sample = directory / ("sample" + source.suffix)
        shutil.copyfile(source, sample)
        cases.append((name, sample, provenance))
    return cases


@contextmanager
def test_environment(case: Path, sample: Path, deadline_ms: int):
    old = os.environ.copy()
    os.environ.update(
        QIEWER_CONTROLLED_GUI_TEST="1",
        QIEWER_VERBOSE_DIAGNOSTICS="1",
        QIEWER_TEST_SKIP_STARTUP_PREDECODE="1",
        QIEWER_CONTROLLED_GUI_TEST_ROOT=str(case),
        QIEWER_FORMAT_LOADING_SAMPLE=str(sample),
        QIEWER_FORMAT_LOADING_DEADLINE_MS=str(deadline_ms),
        TEMP=str(case),
        TMP=str(case),
    )
    try:
        yield
    finally:
        os.environ.clear()
        os.environ.update(old)


class StartupDecodeUnavailable(RuntimeError):
    def __init__(self, sample: Path, log_path: Path, hr: int, evidence: str):
        super().__init__(f"startup decoder returned hr={hr} for {sample}")
        self.sample = sample
        self.log_path = log_path
        self.hr = hr
        self.evidence = evidence


def startup_decoder_evidence(log_path: Path, sample: Path) -> tuple[int, str] | None:
    if not log_path.exists():
        return None
    needle = str(sample).lower()
    found: list[tuple[int, str]] = []
    for line in log_path.read_text(encoding="utf-8", errors="replace").splitlines():
        if "[SOURCE_DECODE_DONE]" not in line or needle not in line.lower():
            continue
        match = re.search(r"\bhr=(-?\d+|0x[0-9a-fA-F]+)\b", line)
        if match:
            token = match.group(1)
            found.append((int(token, 0) if token.lower().startswith("0x") else int(token), line))
    return found[-1] if found else None


def wait_startup_settle(process, log_path: Path, sample: Path, timeout: float = 8.0) -> None:
    deadline = time.monotonic() + timeout
    needle = str(sample).lower()
    while time.monotonic() < deadline:
        if process.poll() is not None:
            evidence = startup_decoder_evidence(log_path, sample)
            if evidence and evidence[0] != 0:
                raise StartupDecodeUnavailable(sample, log_path, *evidence)
            raise AssertionError(f"Viewer exited {process.returncode} before startup settled: {sample}")
        text = log_path.read_text(encoding="utf-8", errors="replace") if log_path.exists() else ""
        if any(
            token in line and needle in line.lower()
            for line in text.splitlines()
            for token in ("[NAV_FIRST_PRESENT]", "[VIEWPORT_READY]", "[NAV_PRESENT]")
        ):
            # Allow the normal post-first-paint/prefetch fence to release before
            # the synchronous case15 seam starts its own bounded decode.
            time.sleep(0.4)
            return
        time.sleep(0.05)
    evidence = startup_decoder_evidence(log_path, sample)
    if evidence and evidence[0] != 0:
        raise StartupDecodeUnavailable(sample, log_path, *evidence)
    raise AssertionError(f"startup did not settle before format-loading case: {sample}")


ANIMATION_CASES = {"gif", "png-animation", "webp"}
WEBP_CASES = {"webp", "webp-static"}
LOSSLESS_STATIC_CASES = {
    "bmp", "bmp-dib", "png", "tiff", "tiff-tif", "ico", "psd",
}
LOSSLESS_ANIMATION_CASES = {"gif", "png-animation"}
JPEG_CASES = {"jpeg", "jpeg-jpeg", "jpeg-jpe", "jpeg-jfif"}
RAW_CASES = {
    "arw", "cr3", "3fr", "ari", "bay", "cr2", "crw", "dcr", "dng",
    "erf", "fff", "gpr", "iiq", "k25", "kdc", "mef", "mos", "mrw",
    "nef", "nrw", "orf", "pef", "raf", "raw", "rw2", "rwl", "sr2",
    "srf", "srw", "x3f",
}


def _rgba_to_bgra(rgba: np.ndarray) -> np.ndarray:
    if rgba.ndim != 3 or rgba.shape[2] != 4:
        raise ValueError(f"expected RGBA array, got {rgba.shape}")
    bgra = rgba[:, :, (2, 1, 0, 3)].copy()
    alpha = bgra[:, :, 3].astype(np.uint16)
    if np.any(alpha != 255):
        bgra[:, :, :3] = (
            (bgra[:, :, :3].astype(np.uint16) * alpha[:, :, None] + 127) // 255
        ).astype(np.uint8)
    return bgra


def _pillow_reference_frame(
    sample: Path,
    frame_index: int,
    target_size: tuple[int, int] | None,
    choose_ico_size: bool = False,
) -> tuple[np.ndarray, int, list[int]]:
    with Image.open(sample) as image:
        if choose_ico_size and target_size and sample.suffix.lower() == ".ico":
            ico = getattr(image, "ico", None)
            size_source = getattr(ico, "sizes", ()) if ico is not None else ()
            available_sizes = size_source() if callable(size_source) else size_source
            available = [
                (int(width), int(height))
                for width, height in available_sizes
                if int(width) > 0 and int(height) > 0
            ]
            if ico is not None and available:
                target_width, target_height = target_size
                selected_size = min(
                    available,
                    key=lambda size: (
                        abs(size[0] - target_width) + abs(size[1] - target_height),
                        abs(size[0] * size[1] - target_width * target_height),
                    ),
                )
                # IcoFile.getimage reads the exact embedded directory entry.
                # Do not use IcoImageFile's default largest frame and resize it
                # down, because that fabricates pixels absent from the entry.
                rgba = np.asarray(
                    ico.getimage(selected_size).convert("RGBA"), dtype=np.uint8)
                return _rgba_to_bgra(rgba), 1, []
        frame_count = int(getattr(image, "n_frames", 1) or 1)
        durations: list[int] = []
        if frame_count > 1:
            for index in range(frame_count):
                image.seek(index)
                value = image.info.get("duration", 0)
                durations.append(int(round(float(value or 0))))
        else:
            try:
                image.seek(0)
            except EOFError:
                # Pillow's PSD plugin exposes one composite without a seekable
                # frame sequence; its current image is still a valid reference.
                pass
            value = image.info.get("duration", 0)
            durations.append(int(round(float(value or 0))))
        selected = min(max(frame_index, 0), frame_count - 1)
        if choose_ico_size and target_size and sample.suffix.lower() == ".ico":
            target_width, target_height = target_size
            best_index = 0
            best_score: tuple[int, int] | None = None
            for index in range(frame_count):
                image.seek(index)
                width, height = image.size
                score = (
                    abs(width - target_width) + abs(height - target_height),
                    abs(width * height - target_width * target_height),
                )
                if best_score is None or score < best_score:
                    best_score = score
                    best_index = index
            selected = best_index
        if frame_count > 1 or selected != 0:
            image.seek(selected)
        rgba = np.asarray(image.convert("RGBA"), dtype=np.uint8)
        return _rgba_to_bgra(rgba), frame_count, durations


def _opencv_reference_frame(sample: Path) -> np.ndarray:
    decoded = cv2.imread(str(sample), cv2.IMREAD_UNCHANGED)
    if decoded is None or decoded.size == 0:
        raise RuntimeError(f"OpenCV could not decode reference fixture: {sample}")
    if decoded.ndim == 2:
        return cv2.cvtColor(decoded, cv2.COLOR_GRAY2BGRA)
    if decoded.ndim != 3:
        raise RuntimeError(f"unexpected OpenCV reference shape {decoded.shape}: {sample}")
    if decoded.shape[2] == 3:
        return cv2.cvtColor(decoded, cv2.COLOR_BGR2BGRA)
    if decoded.shape[2] == 4:
        bgra = decoded.copy()
        alpha = bgra[:, :, 3].astype(np.uint16)
        if np.any(alpha != 255):
            bgra[:, :, :3] = (
                (bgra[:, :, :3].astype(np.uint16) * alpha[:, :, None] + 127) // 255
            ).astype(np.uint8)
        return bgra
    raise RuntimeError(f"unexpected OpenCV channel count {decoded.shape[2]}: {sample}")


def _reference_frame(
    name: str,
    sample: Path,
    target_size: tuple[int, int],
    animation: bool,
) -> tuple[np.ndarray, int, list[int], str]:
    if name in RAW_CASES:
        raise RuntimeError("raw reference is intentionally unavailable")
    if sample.suffix.lower() == ".psb":
        raise RuntimeError("PSB fixture has no independent Pillow/OpenCV reference")
    if animation or name == "ico" or sample.suffix.lower() == ".psd":
        frame, count, durations = _pillow_reference_frame(
            sample, 0, target_size, choose_ico_size=name == "ico")
        return frame, count if animation else 1, durations if animation else [], "Pillow"
    try:
        return _opencv_reference_frame(sample), 1, [], "OpenCV"
    except RuntimeError:
        frame, count, durations = _pillow_reference_frame(sample, 0, target_size)
        return frame, 1, [], "Pillow-fallback"


def _webp_animation_metadata(sample: Path) -> tuple[int, list[int]]:
    data = sample.read_bytes()
    if len(data) < 12 or data[:4] != b"RIFF" or data[8:12] != b"WEBP":
        raise RuntimeError(f"not a RIFF WebP container: {sample}")
    position = 12
    delays: list[int] = []
    while position + 8 <= len(data):
        chunk = data[position:position + 4]
        size = int.from_bytes(data[position + 4:position + 8], "little")
        body_start = position + 8
        body_end = body_start + size
        if body_end > len(data):
            raise RuntimeError(f"truncated WebP chunk {chunk!r}: {sample}")
        if chunk == b"ANMF":
            if size < 16:
                raise RuntimeError(f"short WebP ANMF chunk: {sample}")
            # WebP ANMF stores duration as a little-endian 24-bit value at
            # bytes 12..14 of its 16-byte frame header.
            delays.append(int.from_bytes(data[body_start + 12:body_start + 15], "little"))
        position = body_end + (size & 1)
    if not delays:
        raise RuntimeError(f"WebP has no ANMF animation frames: {sample}")
    return len(delays), delays


def _resize_reference(reference: np.ndarray, width: int, height: int) -> np.ndarray:
    if reference.shape[1] == width and reference.shape[0] == height:
        return reference.copy()
    interpolation = cv2.INTER_AREA if width <= reference.shape[1] and height <= reference.shape[0] else cv2.INTER_LINEAR
    return cv2.resize(reference, (width, height), interpolation=interpolation)


def _read_exported_bgra(case: Path, block: dict, label: str) -> tuple[np.ndarray, dict]:
    raw_name = block.get("srgbRawFile")
    width = int(block.get("width", 0) or 0)
    height = int(block.get("height", 0) or 0)
    row_stride = int(block.get("rowStrideBytes", 0) or 0)
    if not raw_name or width <= 0 or height <= 0:
        raise RuntimeError(f"{label} has no exported sRGB/BGRA payload")
    if block.get("pixelFormat") != "BGRA8" or block.get("alphaMode") != "Premultiplied":
        raise RuntimeError(f"{label} payload metadata is not premultiplied BGRA8")
    raw_path = (case / str(raw_name)).resolve()
    case_root = case.resolve()
    if not raw_path.is_relative_to(case_root):
        raise RuntimeError(f"{label} raw payload escaped case root: {raw_path}")
    if row_stride != width * 4:
        raise RuntimeError(f"{label} rowStrideBytes={row_stride}, expected {width * 4}")
    payload = raw_path.read_bytes()
    expected_bytes = row_stride * height
    if len(payload) != expected_bytes:
        raise RuntimeError(f"{label} raw bytes={len(payload)}, expected {expected_bytes}")
    rows = np.frombuffer(payload, dtype=np.uint8).reshape(height, row_stride)
    image = rows[:, :width * 4].reshape(height, width, 4).copy()
    alpha = image[:, :, 3]
    alpha_stats = {
        "min": int(alpha.min()) if alpha.size else 0,
        "max": int(alpha.max()) if alpha.size else 0,
        "zeroPixels": int(np.count_nonzero(alpha == 0)),
        "opaquePixels": int(np.count_nonzero(alpha == 255)),
        "nonOpaquePixels": int(np.count_nonzero(alpha != 255)),
    }
    return image, {
        "available": True,
        "file": str(raw_path),
        "width": width,
        "height": height,
        "pixelFormat": block.get("pixelFormat"),
        "alphaMode": block.get("alphaMode"),
        "rowStrideBytes": row_stride,
        "bytes": len(payload),
        "frameCount": int(block.get("frameCount", 0) or 0),
        "frameDelaysMs": [int(value) for value in block.get("frameDelaysMs", [])],
        "alpha": alpha_stats,
    }


def _compare_export(
    exported: np.ndarray,
    export_info: dict,
    reference: np.ndarray,
    label: str,
) -> dict:
    expected = _resize_reference(reference, exported.shape[1], exported.shape[0])
    difference = np.abs(
        exported.astype(np.int16) - expected.astype(np.int16)
    )
    rgb_difference = difference[:, :, :3]
    alpha_difference = difference[:, :, 3]
    result = {
        **export_info,
        "label": label,
        "referenceWidth": int(reference.shape[1]),
        "referenceHeight": int(reference.shape[0]),
        "mae": float(difference.mean()),
        "maxdiff": int(difference.max()) if difference.size else 0,
        "rgbMae": float(rgb_difference.mean()),
        "rgbMaxdiff": int(rgb_difference.max()) if rgb_difference.size else 0,
        "alphaMae": float(alpha_difference.mean()),
        "alphaMaxdiff": int(alpha_difference.max()) if alpha_difference.size else 0,
    }
    return result


def _measure_first_frame_block(
    name: str,
    sample: Path,
    case: Path,
    block: dict,
    animation: bool,
    cache: object,
) -> tuple[dict, bool, bool]:
    """Measure the optional terminal first-frame observation.

    ``firstFrameOnly`` is a decoder capability result, not an extension-wide
    expectation.  WebP/TIFF payloads whose metadata or codec path cannot
    provide the terminal sample are reported as FALLBACK/UNAVAILABLE, while a
    decoder-advertised first frame gets the normal export and cache evidence.
    The two booleans returned are (structural failure, independent reference
    unavailable) so legacy bounded/native result handling remains unchanged.
    """
    status = str(block.get("status", "UNAVAILABLE"))
    contract_applicable = bool(block.get("contractApplicable", False))
    first_frame_only = bool(block.get("firstFrameOnly", False))
    display_proxy = bool(block.get("displayProxy", False))
    width = int(block.get("width", 0) or 0)
    height = int(block.get("height", 0) or 0)
    source_width = int(block.get("sourceWidth", 0) or 0)
    source_height = int(block.get("sourceHeight", 0) or 0)
    elapsed_ms = int(block.get("elapsedMs", 0) or 0)
    family = sample.suffix.lower() in {".webp", ".tif", ".tiff"}
    source_is_larger = source_width > width or source_height > height
    metadata_pass = (
        elapsed_ms >= 0 and width > 0 and height > 0 and
        source_width >= width and source_height >= height
    )
    if contract_applicable:
        metadata_pass = metadata_pass and family and first_frame_only and display_proxy and source_is_larger
    required = status == "SUPPORTED" or contract_applicable
    result: dict = {
        "status": "UNAVAILABLE",
        "observationStatus": status,
        "contractApplicable": contract_applicable,
        "formatFamily": family,
        "firstFrameOnly": first_frame_only,
        "displayProxy": display_proxy,
        "elapsedMs": elapsed_ms,
        "width": width,
        "height": height,
        "sourceWidth": source_width,
        "sourceHeight": source_height,
        "metadataPass": metadata_pass,
        "sourceCmyk": bool(block.get("sourceCmyk", False)),
        "usedEmbeddedIcc": bool(block.get("usedEmbeddedIcc", False)),
        "ignoredBrokenIcc": bool(block.get("ignoredBrokenIcc", False)),
    }
    if isinstance(cache, dict):
        result["cache"] = {
            "store": bool(cache.get("store", False)),
            "lookup": bool(cache.get("lookup", False)),
            "afterFitLookup": bool(cache.get("afterFitLookup", False)),
            "afterNativeLookup": bool(cache.get("afterNativeLookup", False)),
            "notDowngraded": bool(cache.get("notDowngraded", False)),
            "contractFailure": bool(cache.get("contractFailure", False)),
        }
    if status in {"NOT_APPLICABLE", "UNAVAILABLE"} and not block.get("srgbRawFile"):
        result["reason"] = "decoder_first_frame_unavailable"
        return result, required and not metadata_pass, False
    try:
        exported, export_info = _read_exported_bgra(case, block, "firstFrame")
    except Exception as exc:
        result["reason"] = f"export:{type(exc).__name__}:{exc}"
        return result, required, False
    try:
        reference, _, _, decoder = _reference_frame(
            name, sample, (exported.shape[1], exported.shape[0]), animation)
        result.update(_compare_export(exported, export_info, reference, "firstFrame"))
        result["reference"] = decoder
        result["status"] = "MEASURED"
        return result, required and not metadata_pass, False
    except Exception as exc:
        result["status"] = "NO_REFERENCE"
        result["reason"] = f"reference_or_export:{type(exc).__name__}:{exc}"
        return result, required and not metadata_pass, True


def measure_decode_quality(name: str, sample: Path, case: Path, payload: dict) -> dict:
    """Measure exported sRGB/BGRA payloads against the independently decoded fixture.

    The result is deliberately separate from the cache-contract status.  RAW and
    PSB inputs have no independent reference in this project, so they report
    NO_REFERENCE rather than being converted into a quality PASS.  Lossy JPEG
    and WebP measurements remain MEASURED until a project policy threshold is
    chosen from observed evidence; lossless formats use exact native pixels.
    """
    quality: dict = {
        "status": "NO_REFERENCE",
        "reference": None,
        "reason": None,
        "animationExpected": name in ANIMATION_CASES,
        "blocks": {},
    }
    if payload.get("status") in {"FAIL", "UNAVAILABLE", "SKIP"}:
        quality["reason"] = f"decode_status:{payload.get('status')}"
        return quality
    if name in RAW_CASES:
        quality["reason"] = "raw_no_independent_reference"
        return quality
    if name == "psb":
        quality["reason"] = "psb_no_independent_reference"
        return quality

    animation = name in ANIMATION_CASES
    block_results: dict[str, dict] = {}
    reference_count: int | None = None
    reference_durations: list[int] = []
    reference_decoder: str | None = None
    structural_ok = True
    reference_available = True
    for label in ("bounded", "native"):
        block = payload.get(label)
        if not isinstance(block, dict):
            block_results[label] = {"status": "UNAVAILABLE", "reason": "missing_block"}
            structural_ok = False
            continue
        try:
            exported, export_info = _read_exported_bgra(case, block, label)
        except Exception as exc:
            block_results[label] = {
                "status": "FAIL",
                "reason": f"export:{type(exc).__name__}:{exc}",
            }
            structural_ok = False
            continue
        try:
            reference, count, durations, decoder = _reference_frame(
                name, sample, (exported.shape[1], exported.shape[0]), animation)
            reference_count = count if reference_count is None else reference_count
            if animation and not reference_durations:
                reference_durations = durations
            reference_decoder = decoder
            block_results[label] = _compare_export(exported, export_info, reference, label)
            block_results[label]["status"] = "MEASURED"
        except Exception as exc:
            block_results[label] = {
                "status": "UNAVAILABLE",
                "reason": f"reference_or_export:{type(exc).__name__}:{exc}",
            }
            reference_available = False

    quality["blocks"] = block_results
    quality["reference"] = reference_decoder
    if reference_count is not None:
        quality["expectedFrameCount"] = reference_count
    if reference_durations:
        quality["expectedFrameDelaysMs"] = reference_durations

    if animation:
        expected_count = reference_count or 3
        expected_durations = reference_durations or [120, 160, 200]
        if name == "webp":
            try:
                expected_count, expected_durations = _webp_animation_metadata(sample)
                quality["animationReference"] = "WebP RIFF ANMF"
            except Exception as exc:
                quality["animationReferenceError"] = f"{type(exc).__name__}:{exc}"
                reference_available = False
        quality["expectedFrameCount"] = expected_count
        quality["expectedFrameDelaysMs"] = expected_durations
        # Animation timing is part of the native payload contract for every
        # format whose independent container exposes frame durations. WebP
        # remains lossy for pixel comparison, but its RIFF ANMF delays are
        # exact metadata and a mismatch must fail the quality contract.
        exact_delay_contract = name in {"gif", "png-animation", "webp"}
        animation_contract_ok = True
        animation_hard_failure = False
        for label, block in ((key, payload.get(key)) for key in ("bounded", "native")):
            if not isinstance(block, dict):
                structural_ok = False
                continue
            actual_count = int(block.get("frameCount", 0) or 0)
            actual_delays = [int(value) for value in block.get("frameDelaysMs", [])]
            animated = bool(block.get("animated", False))
            explicit_complete = bool(block.get("animationComplete", False))
            inferred_complete = actual_count == expected_count and len(actual_delays) == expected_count
            complete = explicit_complete or inferred_complete
            frame_count_pass = actual_count == expected_count
            frame_delays_pass = actual_delays == expected_durations
            if label == "bounded" and animated and actual_count == 1 and not actual_delays and not complete:
                # backgroundPrefetch intentionally keeps frame zero only.  It
                # must not invent delays or claim a complete animation.
                contract = "firstFrameOnly"
                contract_pass = True
                complete = False
                frame_count_pass = True
                frame_delays_pass = True
            elif complete:
                contract = "complete"
                # Always compare the native delay payload to the independent
                # container metadata. Lossy WebP remains MEASURED below, but
                # the mismatch is still explicit in contractPass.
                contract_pass = frame_count_pass and frame_delays_pass
            else:
                contract = "invalid"
                contract_pass = False
            quality.setdefault("animation", {})[label] = {
                "animated": animated,
                "complete": complete,
                "contract": contract,
                "frameCount": actual_count,
                "frameDelaysMs": actual_delays,
                "frameCountPass": frame_count_pass,
                "frameDelaysPass": frame_delays_pass,
                "frameDelaysComparison": "EXACT" if exact_delay_contract else "MEASURED",
                "contractPass": contract_pass,
            }
            if not contract_pass:
                animation_contract_ok = False
                if exact_delay_contract or not frame_count_pass:
                    animation_hard_failure = True
        quality["animationContractPass"] = animation_contract_ok
        if animation_hard_failure:
            structural_ok = False
    else:
        for label in ("bounded", "native"):
            block = payload.get(label)
            if isinstance(block, dict) and int(block.get("frameCount", 0) or 0) != 1:
                structural_ok = False

    # Newer case15 payloads add a separate terminal first-frame export. Keep
    # it optional for existing result.json fixtures and never require the flag
    # on formats/codecs that report an ordinary fallback.
    first_frame_block = payload.get("firstFrame")
    if isinstance(first_frame_block, dict):
        first_frame_result, first_frame_structural_failure, first_frame_reference_missing = (
            _measure_first_frame_block(
                name, sample, case, first_frame_block, animation,
                payload.get("firstFrameCache"))
        )
        block_results["firstFrame"] = first_frame_result
        structural_ok = structural_ok and not first_frame_structural_failure
        reference_available = reference_available and not first_frame_reference_missing

    if not structural_ok:
        quality["status"] = "FAIL"
        quality["reason"] = "export_or_animation_structure"
        return quality
    if not reference_available:
        quality["status"] = "NO_REFERENCE"
        quality["reason"] = "independent_reference_decode_unavailable"
        return quality
    if name in LOSSLESS_STATIC_CASES or name in LOSSLESS_ANIMATION_CASES:
        native_result = block_results.get("native", {})
        exact = native_result.get("maxdiff") == 0 and native_result.get("mae") == 0.0
        quality["nativePixelExact"] = exact
        quality["status"] = "PASS" if exact else "FAIL"
        if not exact:
            quality["reason"] = "lossless_native_pixel_mismatch"
    elif name in JPEG_CASES or name in WEBP_CASES:
        quality["status"] = "MEASURED"
        quality["reason"] = (
            "lossy_animation_delay_observation"
            if name == "webp" and quality.get("animationContractPass") is False
            else "lossy_metrics_recorded_without_new_threshold"
        )
    else:
        quality["status"] = "MEASURED"
        quality["reason"] = "metrics_recorded"
    return quality


def summarize_quality_status(results: list[dict]) -> str:
    statuses = [
        item.get("quality", {}).get("status", "NO_REFERENCE")
        for item in results
    ]
    if any(value == "FAIL" for value in statuses):
        return "FAIL"
    if any(value in {"NO_REFERENCE", "MEASURED"} for value in statuses):
        return "INCOMPLETE"
    return "PASS"


def recheck_quality_directory(input_root: Path, output_path: Path) -> dict:
    source_path = input_root / "result.json"
    if not source_path.is_file():
        raise FileNotFoundError(source_path)
    if output_path.resolve() == source_path.resolve():
        raise FileExistsError(
            f"refusing to overwrite source result: {output_path}")
    source = json.loads(source_path.read_text(encoding="utf-8"))
    results: list[dict] = []
    for item in source.get("cases", []):
        name = str(item.get("case", ""))
        sample = Path(str(item.get("sample", "")))
        case_root = input_root / name
        quality = measure_decode_quality(name, sample, case_root, item)
        results.append({
            "case": name,
            "sample": str(sample),
            "provenance": item.get("provenance"),
            "cacheStatus": item.get("status"),
            "quality": quality,
        })
    output = {
        "schema": "format-loading-quality-recheck-v1",
        "sourceResult": str(source_path),
        "sourceStatus": source.get("status"),
        "qualityStatus": summarize_quality_status(results),
        "harnessCorrection": (
            "Animation bounded FirstFrameOnly is accepted as a partial contract; "
            "native animation requires complete frame count and exact container "
            "delays for GIF/APNG/WebP; lossy pixel metrics remain MEASURED. "
            "This is a measurement-harness correction only."
        ),
        "cases": results,
        "output": str(output_path),
    }
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(json.dumps(output, ensure_ascii=False, indent=2), encoding="utf-8")
    return output


def enforce_animation_gpu_isolation(payload: dict) -> dict:
    """Keep the cache alias contract visible in the harness result.

    The C++ seam owns the real DisplayLoadedImage -> PresentCurrentAnimationFrame
    sequence and reports the D2D CopyFromMemory HRESULT.  This small assertion
    only turns a missing/failed observation into a case failure; it does not
    infer visual output or replace the production cache checks.
    """
    native = payload.get("native")
    if not isinstance(native, dict) or native.get("animationComplete") is not True:
        return payload
    cache = payload.get("nativeCache")
    if not isinstance(cache, dict):
        payload["status"] = "FAIL"
        payload["reason"] = "missing_animation_gpu_isolation_observation"
        return payload
    if cache.get("animationGpuIsolationApplicable") is True and (
        cache.get("animationGpuIsolation") is not True
        or cache.get("mutationResult") is not True
    ):
        payload["status"] = "FAIL"
        payload["reason"] = "animation_gpu_alias_contract"
    return payload


def invoke_case(case: Path, sample: Path, deadline_ms: int, wait_for_startup: bool = True) -> dict:
    result_path = case / "format-loading-result.json"
    log_path = case / "Logs" / "Qiewer.log"
    with test_environment(case, sample, deadline_ms):
        with viewer(EXE, sample) as (process, hwnd):
            if wait_for_startup:
                wait_startup_settle(process, log_path, sample)
            response = gui.ULONG_PTR()
            sent = gui.user32.SendMessageTimeoutW(
                hwnd,
                WM_CONTROLLED_FORMAT_LOADING,
                CONTROLLED_CASE,
                0,
                gui.SMTO_ABORTIFHUNG,
                max(30000, deadline_ms * 2 + 10000),
                ctypes.byref(response),
            )
            if not sent:
                raise RuntimeError(f"format-loading message timed out for {sample}")
            deadline = time.monotonic() + 5.0
            while time.monotonic() < deadline and not result_path.is_file():
                if process.poll() is not None:
                    raise RuntimeError(f"Viewer exited {process.returncode} before result for {sample}")
                time.sleep(0.05)
            if not result_path.is_file():
                raise RuntimeError(f"missing format-loading result for {sample}")
            payload = json.loads(result_path.read_text(encoding="utf-8"))
            payload["messageResult"] = int(response.value)
            if response.value != 0:
                payload["status"] = "FAIL"
                payload["reason"] = f"case15_nonzero_return:{int(response.value)}"
            payload = enforce_animation_gpu_isolation(payload)
            payload["case"] = case.name
            payload["log"] = str(log_path)
            return payload


def run_animation_view_regression(root: Path) -> int:
    """Observe production open/navigation/playback state through case 16.

    Fixtures derive from the existing photographic corpus. Each owned Viewer
    exits through the shared bounded context manager; no user process is closed.
    """
    root.mkdir(parents=True, exist_ok=False)
    photo = photographic_image()
    observations: list[dict] = []
    pattern = re.compile(
        r"fit=(\d+) zoom=([\d.]+) decodedWidth=(\d+) sourceWidth=(\d+) "
        r"animated=(\d+) animationSource=(\d+) frame=(\d+) path=(.*)$")

    def send(hwnd, message: int, key: int, parameter: int = 0) -> None:
        response = gui.ULONG_PTR()
        if not gui.user32.SendMessageTimeoutW(
                hwnd, message, key, parameter, gui.SMTO_ABORTIFHUNG, 3000,
                ctypes.byref(response)):
            raise AssertionError("owned Viewer did not process the test message")

    def key(hwnd, value: int) -> None:
        send(hwnd, 0x100, value)
        send(hwnd, 0x101, value)

    def observe(process, hwnd, log: Path, target: Path, animated: bool,
                stage: str, expected_fit: bool = False) -> dict:
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            if process.poll() is not None:
                raise AssertionError(f"Viewer exited while observing {stage}")
            response = gui.ULONG_PTR()
            sent = gui.user32.SendMessageTimeoutW(
                hwnd, WM_CONTROLLED_FORMAT_LOADING, 16, 0,
                gui.SMTO_ABORTIFHUNG, 3000, ctypes.byref(response))
            text = log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""
            lines = [line for line in text.splitlines() if "[VIEW_OBSERVATION]" in line]
            match = pattern.search(lines[-1]) if lines else None
            if sent and response.value == 0 and match and (
                    Path(match[8]).resolve() == target.resolve()) and (
                    not animated or match[5] == "1"):
                fit, zoom, decoded, source, playing, animation_source, frame, path = match.groups()
                snapshot = dict(stage=stage, path=path, fit=bool(int(fit)),
                    zoom=float(zoom), decodedWidth=int(decoded), sourceWidth=int(source),
                    animated=bool(int(playing)), animationSource=bool(int(animation_source)),
                    frame=int(frame))
                expected_zoom = int(source or 0) / int(decoded) if int(source) else 1.0
                if snapshot["fit"] != expected_fit or (
                        animated and not expected_fit and abs(float(zoom) - expected_zoom) > 0.00001):
                    raise AssertionError(f"unexpected {stage} view: {snapshot}; expectedFit={expected_fit}")
                return snapshot
            time.sleep(0.05)
        raise AssertionError(f"no current playback observation for {stage}: {target}; log={log}")

    for kind, suffix in (("gif", ".gif"), ("apng", ".png"), ("webp", ".webp")):
        for size in ("small", "large"):
            for preferences in ("auto-fit", "remember-actual"):
                case = root / f"{kind}-{size}-{preferences}"
                case.mkdir()
                (case / "settings.ini").write_text(
                    "[Window]\nStartMaximized=0\n[Viewing]\nUiAnimations=0\n"
                    f"AutoFit={int(preferences == 'auto-fit')}\n"
                    f"RememberZoomMode={int(preferences == 'remember-actual')}\n"
                    "[Session]\nOpenLastOnStartup=0\n", encoding="utf-8")
                pixels = cv2.resize(photo, (180, 120) if size == "small" else (1800, 1500))
                animation = case / f"01_animation{suffix}"
                anchor = case / "00_static.jpg"
                write_pillow_animation(animation, pixels, kind)
                write_cv_fixture(anchor, cv2.resize(photo, (1800, 1500)), ".jpg")
                (case / "provenance.txt").write_text(
                    f"{find_photographic_source()} -> resized photographic animation/static; {kind}\n",
                    encoding="utf-8")
                log = case / "Logs/Qiewer.log"
                with test_environment(case, animation, 12000):
                    with viewer(EXE, animation) as (process, hwnd):
                        records = [observe(process, hwnd, log, animation, True, "open")]
                        time.sleep(0.3)
                        records.append(observe(process, hwnd, log, animation, True, "playback"))
                        # Explicit Fit remains usable, but cannot be restored as
                        # the next animation navigation default.
                        key(hwnd, ord("0"))
                        records.append(observe(process, hwnd, log, animation, True,
                            "manual-fit", expected_fit=True))
                        key(hwnd, 0x25)
                        records.append(observe(process, hwnd, log, anchor, False,
                            "static-after-animation", expected_fit=True))
                        # Remembered static Actual is deliberately inherited by
                        # static browsing; animation must still start at 100%.
                        if preferences == "remember-actual":
                            key(hwnd, ord("1"))
                            time.sleep(0.15)
                        key(hwnd, 0x27)
                        records.append(observe(process, hwnd, log, animation, True, "cache-return"))
                        key(hwnd, 0x25)
                        observe(process, hwnd, log, anchor, False, "before-held-navigation",
                            expected_fit=preferences == "auto-fit")
                        # A held Right plus actual repeat packets exercises the
                        # fast-navigation path through the real WndProc.
                        send(hwnd, 0x100, 0x27)
                        for _ in range(3):
                            time.sleep(0.08)
                            send(hwnd, 0x100, 0x27, 1 << 30)
                        send(hwnd, 0x101, 0x27)
                        time.sleep(0.8)
                        # End-of-directory navigation can wrap or remain at the
                        # last entry under user policy. Resolve from the actual
                        # ACK before asserting the final target.
                        text = log.read_text(encoding="utf-8", errors="replace")
                        acks = [line for line in text.splitlines() if "[NAV_INPUT_ACK]" in line]
                        if not acks or str(animation).lower() not in acks[-1].lower():
                            key(hwnd, 0x27)
                        records.append(observe(process, hwnd, log, animation, True, "held-return"))
                        observations.append(dict(case=case.name, records=records))
                print(f"PASS animation original-pixel view: {case.name}", flush=True)
    (root / "animation-view-result.json").write_text(
        json.dumps(observations, ensure_ascii=False, indent=2), encoding="utf-8")
    return 0


def main() -> int:
    global EXE, OUT, ARTIFACT_ROOT
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=EXE)
    parser.add_argument("--output", type=Path, default=OUT)
    parser.add_argument("--artifact-root", type=Path, default=ARTIFACT_ROOT)
    parser.add_argument("--deadline-ms", type=int, default=12000)
    parser.add_argument("--animation-view-only", action="store_true",
        help="run GIF/APNG/WebP open, playback, cached and held-navigation 100% regression")
    parser.add_argument(
        "--include-apng-extension", action="store_true",
        help="also observe an APNG payload named .apng; route policy should SKIP it",
    )
    parser.add_argument(
        "--quality-recheck", type=Path,
        help="recompute quality from an existing result.json without starting Viewer",
    )
    parser.add_argument(
        "--quality-recheck-output", type=Path,
        help="independent JSON destination for --quality-recheck",
    )
    args = parser.parse_args()
    if args.quality_recheck:
        recheck_root = args.quality_recheck.resolve()
        if not recheck_root.is_relative_to(ROOT.resolve()):
            raise ValueError("quality recheck root must stay inside the project")
        recheck_output = (
            args.quality_recheck_output.resolve()
            if args.quality_recheck_output
            else recheck_root / "quality-recheck.json"
        )
        if not recheck_output.is_relative_to(ROOT.resolve()):
            raise ValueError("quality recheck output must stay inside the project")
        result = recheck_quality_directory(recheck_root, recheck_output)
        print(json.dumps(result, ensure_ascii=False, indent=2))
        # Recheck is a quality assertion over an existing cache result. Keep
        # cache status and quality status separate in JSON, but make a proven
        # quality FAIL actionable to callers. NO_REFERENCE and MEASURED remain
        # INCOMPLETE and do not become a false quality PASS.
        return 1 if result["qualityStatus"] == "FAIL" else 0
    EXE = args.exe.resolve()
    OUT = args.output.resolve()
    ARTIFACT_ROOT = args.artifact_root.resolve()
    if not 1000 <= args.deadline_ms <= 120000:
        raise ValueError("deadline must be between 1000 and 120000 ms")
    if not ARTIFACT_ROOT.is_relative_to(ROOT.resolve()) or not OUT.is_relative_to(ROOT.resolve()):
        raise ValueError("artifact and output roots must stay inside the project")
    if sys.platform != "win32":
        print("[SKIP] controlled format-loading probe requires Windows")
        return 2
    if not EXE.is_file():
        raise FileNotFoundError(EXE)
    OUT.parent.mkdir(parents=True, exist_ok=True)
    if args.animation_view_only:
        return run_animation_view_regression(OUT)
    cases = build_cases(OUT)
    if args.include_apng_extension:
        directory = OUT / "apng-extension"
        directory.mkdir()
        write_settings(directory)
        sample = directory / "sample.apng"
        write_pillow_animation(sample, photographic_image(), "apng")
        (directory / "provenance.txt").write_text(
            "Pillow APNG payload named .apng; this is a route-policy observation, not a supported browse extension\n",
            encoding="utf-8",
        )
        cases.append(("apng-extension", sample, "Pillow APNG payload named .apng; expected route-policy SKIP"))
    all_results: list[dict] = []
    for name, sample, provenance in cases:
        case = OUT / name
        try:
            payload = invoke_case(
                case, sample, deadline_ms=args.deadline_ms,
                wait_for_startup=name != "apng-extension",
            )
        except StartupDecodeUnavailable as exc:
            payload = {
                "schema": "format-loading-v1",
                "status": "UNAVAILABLE",
                "reason": "startup_decoder",
                "case": name,
                "sample": str(sample),
                "log": str(exc.log_path),
                "startupHr": exc.hr,
                "startupEvidence": exc.evidence,
            }
        except Exception as exc:  # preserve an explicit unavailable case and continue
            payload = {
                "schema": "format-loading-v1",
                "status": "FAIL",
                "reason": f"harness:{type(exc).__name__}:{exc}",
                "case": name,
                "sample": str(sample),
                "provenance": provenance,
            }
        payload["provenance"] = provenance
        payload["quality"] = measure_decode_quality(name, sample, case, payload)
        all_results.append(payload)
        print(json.dumps(payload, ensure_ascii=False, sort_keys=True))
    summary = {
        "schema": "format-loading-suite-v1",
        "status": "PASS" if all(item.get("status") == "PASS" for item in all_results) else "INCOMPLETE",
        "qualityStatus": summarize_quality_status(all_results),
        "cases": all_results,
        "output": str(OUT),
    }
    (OUT / "result.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    # Cache status and quality status are deliberately separate. An unavailable
    # codec or cache failure remains non-passing, and an independently proven
    # quality failure is also actionable. NO_REFERENCE/MEASURED quality keeps
    # the suite INCOMPLETE without being mislabeled as a quality PASS.
    return 0 if summary["status"] == "PASS" and summary["qualityStatus"] != "FAIL" else 1


if __name__ == "__main__":
    raise SystemExit(main())
