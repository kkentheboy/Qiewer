from __future__ import annotations

import binascii
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def chunk(kind: bytes, data: bytes, *, corrupt_crc: bool = False) -> bytes:
    crc = binascii.crc32(kind + data) & 0xFFFFFFFF
    if corrupt_crc:
        crc ^= 1
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", crc)


def rgba_pixel(x: int, y: int) -> bytes:
    return bytes(((x * 17 + y * 3) & 255, (x * 5 + y * 19) & 255,
                  (x * 11 + y * 7) & 255, 255 if (x + y) % 5 else 96))


def rgb_pixel(x: int, y: int) -> bytes:
    return rgba_pixel(x, y)[:3]


def make_rows(width: int, height: int, pixel) -> bytes:
    return b"".join(b"\x00" + b"".join(pixel(x, y) for x in range(width)) for y in range(height))


def make_adam7_rows(width: int, height: int) -> bytes:
    passes = (
        (0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4),
        (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2),
    )
    out = bytearray()
    for x0, y0, dx, dy in passes:
        ys = range(y0, height, dy)
        xs = list(range(x0, width, dx))
        if not xs:
            continue
        for y in ys:
            out.append(0)
            for x in xs:
                out.extend(rgba_pixel(x, y))
    return bytes(out)


def make_indexed4_rows(width: int, height: int) -> bytes:
    out = bytearray()
    for y in range(height):
        out.append(0)
        values = [((x // 2) + y) & 0x0F for x in range(width)]
        for x in range(0, width, 2):
            high = values[x] << 4
            low = values[x + 1] if x + 1 < width else 0
            out.append(high | low)
    return bytes(out)


def make_gray16_rows(width: int, height: int) -> bytes:
    out = bytearray()
    for y in range(height):
        out.append(0)
        for x in range(width):
            value = ((x * 257) + (y * 911)) & 0xFFFF
            out.extend(struct.pack(">H", value))
    return bytes(out)


def gray_alpha_pixel(x: int, y: int) -> bytes:
    return bytes(((x * 13 + y * 7) & 255, (x * 5 + y * 11) & 255))


def make_stress_rgba_rows(width: int, height: int) -> bytes:
    # Efficiently build a multi-megapixel, highly compressible RGBA corpus
    # without creating millions of temporary Python pixel objects.
    row_a = bytes((32, 96, 180, 255)) * width
    row_b = bytes((33, 96, 180, 255)) * width
    return b"".join(b"\x00" + (row_a if (y & 1) == 0 else row_b) for y in range(height))


def write_png(path: Path, *, width: int, height: int, bit_depth: int, color_type: int,
              rows: bytes, interlace: int = 0, palette: bytes | None = None,
              trns: bytes | None = None, extra_chunks: list[tuple[bytes, bytes]] | None = None,
              split_idat: bool = True, corrupt_idat_crc: bool = False,
              compression_level: int = 9) -> None:
    ihdr = struct.pack(">IIBBBBB", width, height, bit_depth, color_type, 0, 0, interlace)
    compressed = zlib.compress(rows, compression_level)
    parts: list[bytes]
    if split_idat and len(compressed) > 8:
        pivot = len(compressed) // 2
        parts = [compressed[:pivot], compressed[pivot:]]
    else:
        parts = [compressed]
    data = bytearray(PNG_SIGNATURE)
    data += chunk(b"IHDR", ihdr)
    if palette is not None:
        data += chunk(b"PLTE", palette)
    if trns is not None:
        data += chunk(b"tRNS", trns)
    for kind, payload in extra_chunks or []:
        data += chunk(kind, payload)
    for index, part in enumerate(parts):
        data += chunk(b"IDAT", part, corrupt_crc=corrupt_idat_crc and index == 0)
    data += chunk(b"IEND", b"")
    path.write_bytes(data)


def read_chunks(path: Path) -> tuple[bytes, list[tuple[bytes, bytes, bytes]]]:
    data = path.read_bytes()
    if not data.startswith(PNG_SIGNATURE):
        raise AssertionError(f"not PNG: {path}")
    pos = len(PNG_SIGNATURE)
    chunks: list[tuple[bytes, bytes, bytes]] = []
    while pos < len(data):
        if pos + 12 > len(data):
            raise AssertionError("truncated chunk")
        length = struct.unpack_from(">I", data, pos)[0]
        end = pos + 12 + length
        if end > len(data):
            raise AssertionError("truncated payload")
        raw = data[pos:end]
        kind = raw[4:8]
        payload = raw[8:8 + length]
        stored = struct.unpack_from(">I", raw, 8 + length)[0]
        actual = binascii.crc32(kind + payload) & 0xFFFFFFFF
        if stored != actual:
            raise AssertionError(f"CRC mismatch in {kind!r}")
        chunks.append((kind, payload, raw))
        pos = end
        if kind == b"IEND":
            break
    if pos != len(data):
        raise AssertionError("data after IEND")
    return data[:8], chunks


def assert_non_idat_preserved(source: Path, output: Path) -> None:
    _, source_chunks = read_chunks(source)
    _, output_chunks = read_chunks(output)
    source_non = [raw for kind, _, raw in source_chunks if kind != b"IDAT"]
    output_non = [raw for kind, _, raw in output_chunks if kind != b"IDAT"]
    if source_non != output_non:
        raise AssertionError(f"non-IDAT chunks changed for {source.name}")
    if not any(kind == b"IDAT" for kind, _, _ in output_chunks):
        raise AssertionError("output has no IDAT")


def run_worker(exe: Path, source: Path, output: Path, *, expect_success: bool,
               expect_smaller: bool = False, expect_identical: bool = False) -> None:
    if output.exists():
        output.unlink()
    stage = Path(str(output) + ".wicstage")
    if stage.exists():
        stage.unlink()
    completed = subprocess.run(
        [str(exe), "--qiewer-png-worker", str(source), str(output)],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        timeout=45,
        check=False,
    )
    if expect_success:
        if completed.returncode != 0:
            raise AssertionError(f"worker failed for {source.name}: exit={completed.returncode:#x}")
        if not output.is_file() or output.stat().st_size == 0:
            raise AssertionError(f"worker produced no output for {source.name}")
        assert_non_idat_preserved(source, output)
        if expect_identical and output.read_bytes() != source.read_bytes():
            raise AssertionError(f"lossless compatibility output changed {source.name}")
        if expect_smaller and output.stat().st_size >= source.stat().st_size:
            raise AssertionError(
                f"lossless worker did not shrink deliberately unoptimized PNG: "
                f"{source.stat().st_size} -> {output.stat().st_size}")
    else:
        if completed.returncode == 0:
            raise AssertionError(f"worker unexpectedly accepted {source.name}")
        if output.exists():
            raise AssertionError(f"failed worker left output behind for {source.name}")
    if stage.exists():
        raise AssertionError(f"worker leaked staging file for {source.name}")


def main() -> int:
    if len(sys.argv) not in (2, 3) or (len(sys.argv) == 3 and sys.argv[2] != "--stress"):
        print("usage: test_png_worker.py <Qiewer.exe> [--stress]")
        return 2
    stress = len(sys.argv) == 3
    exe = Path(sys.argv[1]).resolve()
    if not exe.is_file():
        print(f"[ERROR] Qiewer executable not found: {exe}")
        return 2

    with tempfile.TemporaryDirectory(prefix="qiewer_png_worker_") as temp_dir:
        root = Path(temp_dir)
        phys = struct.pack(">IIB", 11811, 11811, 1)
        extras = [(b"pHYs", phys), (b"tEXt", b"Software\x00QiewerTest"), (b"vpAg", b"safe-private")]

        cases: list[Path] = []
        rgba = root / "rgba8.png"
        write_png(rgba, width=32, height=24, bit_depth=8, color_type=6,
                  rows=make_rows(32, 24, rgba_pixel), extra_chunks=extras)
        cases.append(rgba)

        rgb = root / "rgb8.png"
        write_png(rgb, width=31, height=19, bit_depth=8, color_type=2,
                  rows=make_rows(31, 19, rgb_pixel), extra_chunks=[(b"tEXt", b"Comment\x00rgb")])
        cases.append(rgb)

        gray16 = root / "gray16.png"
        write_png(gray16, width=18, height=13, bit_depth=16, color_type=0,
                  rows=make_gray16_rows(18, 13), split_idat=False)
        cases.append(gray16)

        gray_alpha = root / "gray_alpha8.png"
        write_png(gray_alpha, width=27, height=21, bit_depth=8, color_type=4,
                  rows=make_rows(27, 21, gray_alpha_pixel), split_idat=False)

        indexed = root / "indexed4_trns.png"
        palette = b"".join(bytes((i * 17, 255 - i * 11, i * 7)) for i in range(16))
        trns = bytes(255 if i else 0 for i in range(16))
        write_png(indexed, width=20, height=17, bit_depth=4, color_type=3,
                  rows=make_indexed4_rows(20, 17), palette=palette, trns=trns)
        cases.append(indexed)

        adam7 = root / "rgba8_adam7.png"
        write_png(adam7, width=29, height=23, bit_depth=8, color_type=6,
                  rows=make_adam7_rows(29, 23), interlace=1, extra_chunks=[(b"tEXt", b"Comment\x00adam7")])
        cases.append(adam7)

        for source in cases:
            run_worker(exe, source, root / (source.stem + "_out.png"), expect_success=True)
        run_worker(
            exe, gray_alpha, root / "gray_alpha8_out.png",
            expect_success=True, expect_identical=True)

        # Existing final/staging objects are foreign to this invocation.
        for suffix in ("", ".wicstage"):
            collision = root / ("collision" + ("final" if not suffix else "stage") + ".png")
            sentinel = Path(str(collision) + suffix)
            sentinel.write_bytes(b"foreign PNG worker sentinel")
            completed = subprocess.run([str(exe), "--qiewer-png-worker", str(rgba), str(collision)],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=45, check=False)
            if completed.returncode == 0 or sentinel.read_bytes() != b"foreign PNG worker sentinel":
                raise AssertionError("PNG worker overwrote or removed existing output/staging object")
            if suffix and collision.exists():
                raise AssertionError("PNG staging collision unexpectedly published output")

        raw = root / "custom-input.bgra"
        raw.write_bytes(bytes((32, 96, 180, 255)) * (32 * 24))
        def custom_batch(output: Path):
            return subprocess.run([str(exe), "--qiewer-custom-png-batch-worker", str(raw), str(output),
                "32", "24", "16", "1048576", "96000"], stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL, timeout=45, check=False)
        custom_output = root / "custom-output.png"
        custom = custom_batch(custom_output)
        sidecar = Path(str(custom_output) + ".qresult")
        if custom.returncode or not custom_output.is_file() or not sidecar.is_file():
            raise AssertionError(f"custom batch failed to publish its own output/result: {custom.returncode:#x}")
        if sidecar.read_text().split()[:2] != ["1", "1"]:
            raise AssertionError("custom batch did not fit the actual encoded candidate")
        for suffix in ("", ".qresult"):
            output = root / ("custom-collision-final.png" if not suffix else "custom-collision-result.png")
            foreign = Path(str(output) + suffix)
            foreign.write_bytes(b"foreign custom batch sentinel")
            result = custom_batch(output)
            if result.returncode == 0 or foreign.read_bytes() != b"foreign custom batch sentinel":
                raise AssertionError("custom batch overwrote or removed an existing output/result")

        # Functional compression check, not just a safety smoke test. This file
        # deliberately uses zlib level 0 and repeated pixels; a working lossless
        # encoder must produce a meaningfully smaller IDAT stream.
        unoptimized = root / "unoptimized_rgba.png"
        def flat_pixel(x: int, y: int) -> bytes:
            return bytes((32 + ((x // 64) & 3), 96, 180, 255))
        write_png(
            unoptimized, width=1024, height=768, bit_depth=8, color_type=6,
            rows=make_rows(1024, 768, flat_pixel), compression_level=0,
            extra_chunks=[(b"tEXt", b"Comment\x00deliberately-unoptimized")])
        run_worker(
            exe, unoptimized, root / "unoptimized_out.png",
            expect_success=True, expect_smaller=True)

        if stress:
            stress_png = root / "stress_rgba_6mp.png"
            write_png(
                stress_png, width=3000, height=2000, bit_depth=8, color_type=6,
                rows=make_stress_rgba_rows(3000, 2000), compression_level=0,
                extra_chunks=[(b"tEXt", b"Comment\x00multi-megapixel-stress")])
            run_worker(
                exe, stress_png, root / "stress_rgba_6mp_out.png",
                expect_success=True, expect_smaller=True)

        unsafe = root / "unsafe_unknown.png"
        write_png(unsafe, width=16, height=16, bit_depth=8, color_type=6,
                  rows=make_rows(16, 16, rgba_pixel), extra_chunks=[(b"vpAT", b"unsafe")])
        run_worker(exe, unsafe, root / "unsafe_out.png", expect_success=False)

        unknown_critical = root / "unknown_critical.png"
        write_png(unknown_critical, width=16, height=16, bit_depth=8, color_type=6,
                  rows=make_rows(16, 16, rgba_pixel), extra_chunks=[(b"ABCD", b"critical")])
        run_worker(exe, unknown_critical, root / "unknown_critical_out.png", expect_success=False)

        animated = root / "animated.png"
        actl = struct.pack(">II", 2, 0)
        write_png(animated, width=16, height=16, bit_depth=8, color_type=6,
                  rows=make_rows(16, 16, rgba_pixel), extra_chunks=[(b"acTL", actl)])
        run_worker(exe, animated, root / "animated_out.png", expect_success=False)

        signed = root / "signed.png"
        write_png(signed, width=16, height=16, bit_depth=8, color_type=6,
                  rows=make_rows(16, 16, rgba_pixel), extra_chunks=[(b"dSIG", b"signature")])
        run_worker(exe, signed, root / "signed_out.png", expect_success=False)

        bad_crc = root / "bad_crc.png"
        write_png(bad_crc, width=16, height=16, bit_depth=8, color_type=6,
                  rows=make_rows(16, 16, rgba_pixel), corrupt_idat_crc=True)
        run_worker(exe, bad_crc, root / "bad_crc_out.png", expect_success=False)

    print("[OK] PNG worker tests passed: real lossless shrink + GrayAlpha/RGBA/RGB/16-bit/indexed+tRNS/Adam7 + CRC/chunk/APNG safety rejects")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
