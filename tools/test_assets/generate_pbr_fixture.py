#!/usr/bin/env python3
"""Generate deterministic Qiewer PBR acceptance fixtures without third-party modules."""
from __future__ import annotations

from pathlib import Path
import math
import struct
import zlib

ROOT = Path(__file__).resolve().parent / "pbr_fixture"
W = H = 256


def png_chunk(kind: bytes, payload: bytes) -> bytes:
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)


def write_rgba_png(path: Path, pixel_fn) -> None:
    rows = bytearray()
    for y in range(H):
        rows.append(0)  # PNG filter: None
        for x in range(W):
            r, g, b, a = pixel_fn(x, y)
            rows.extend((r & 255, g & 255, b & 255, a & 255))
    ihdr = struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0)
    data = b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", ihdr)
    data += png_chunk(b"IDAT", zlib.compress(bytes(rows), 9))
    data += png_chunk(b"IEND", b"")
    path.write_bytes(data)


def base_color(x: int, y: int):
    # Four unmistakable color quadrants plus black/white grid lines.
    qx, qy = x >= W // 2, y >= H // 2
    colors = {(False, False): (220, 45, 45), (True, False): (45, 190, 70),
              (False, True): (45, 95, 220), (True, True): (230, 190, 40)}
    r, g, b = colors[(qx, qy)]
    if x % 32 in (0, 1) or y % 32 in (0, 1):
        r = g = b = 245
    return r, g, b, 255


def normal(x: int, y: int):
    # Encoded tangent-space normals: left/right bend X, top/bottom bend Y.
    nx = (x / (W - 1) - 0.5) * 1.2
    ny = (0.5 - y / (H - 1)) * 1.2
    nz = math.sqrt(max(0.05, 1.0 - min(0.95, nx * nx + ny * ny)))
    length = math.sqrt(nx * nx + ny * ny + nz * nz)
    nx, ny, nz = nx / length, ny / length, nz / length
    return int((nx * 0.5 + 0.5) * 255), int((ny * 0.5 + 0.5) * 255), int((nz * 0.5 + 0.5) * 255), 255


def roughness(x: int, y: int):
    value = int(20 + 220 * x / (W - 1))
    if (y // 32) % 2:
        value = min(255, value + 18)
    return value, value, value, 255


def metallic(x: int, y: int):
    # Hard stripes make generated-vs-authored mistakes obvious.
    value = 245 if (x // 48) % 2 else 8
    return value, value, value, 255


def ao(x: int, y: int):
    dx, dy = x - W / 2, y - H / 2
    radius = math.sqrt(dx * dx + dy * dy) / (math.sqrt(2) * W / 2)
    value = int(max(35, 255 - radius * 210))
    if 100 < x < 156 and 100 < y < 156:
        value = 255
    return value, value, value, 255


def height(x: int, y: int):
    # Large sinusoidal relief + checker steps. Cube subdivision must make this visible.
    wave = 0.5 + 0.28 * math.sin(x * math.tau / 64.0) * math.cos(y * math.tau / 64.0)
    step = 0.16 if ((x // 32) + (y // 32)) % 2 else -0.16
    value = int(max(0.0, min(1.0, wave + step)) * 255)
    return value, value, value, 255


def float_to_rgbe(r: float, g: float, b: float) -> bytes:
    v = max(r, g, b)
    if v < 1.0e-32:
        return bytes((0, 0, 0, 0))
    mantissa, exponent = math.frexp(v)
    scale = mantissa * 256.0 / v
    return bytes((min(255, int(r * scale)), min(255, int(g * scale)), min(255, int(b * scale)), exponent + 128))


def write_environment(path: Path) -> None:
    width, height = 128, 64
    out = bytearray(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 64 +X 128\n")
    # Old RGBE stream is intentionally used; Qiewer's loader supports it and the first
    # pixel is chosen so it cannot be mistaken for the 2,2 scanline RLE marker.
    for y in range(height):
        v = y / (height - 1)
        for x in range(width):
            u = x / (width - 1)
            sun = math.exp(-((u - 0.72) ** 2 + (v - 0.32) ** 2) / 0.0025) * 8.0
            r = 0.18 + 1.2 * u + sun
            g = 0.28 + 0.9 * (1.0 - v) + sun * 0.8
            b = 0.65 + 1.5 * (1.0 - v) + sun * 0.45
            out.extend(float_to_rgbe(r, g, b))
    path.write_bytes(out)


def main() -> None:
    ROOT.mkdir(parents=True, exist_ok=True)
    outputs = {
        "Fixture_BaseColor.png": base_color,
        "Fixture_Normal.png": normal,
        "Fixture_Roughness.png": roughness,
        "Fixture_Metallic.png": metallic,
        "Fixture_AO.png": ao,
        "Fixture_Height.png": height,
    }
    for name, fn in outputs.items():
        write_rgba_png(ROOT / name, fn)
    write_environment(ROOT / "Fixture_Environment.hdr")
    (ROOT / "README.txt").write_text(
        "Qiewer deterministic PBR acceptance fixture\n"
        "BaseColor: four colored quadrants + white grid.\n"
        "Normal: continuous X/Y tangent-space tilt.\n"
        "Roughness: left-to-right ramp with horizontal bands.\n"
        "Metallic: alternating near-black/near-white vertical stripes.\n"
        "AO: bright center, darker corners.\n"
        "Height: sinusoidal relief plus 32 px checker steps.\n"
        "Environment: 2:1 HDR gradient with a bright hotspot.\n",
        encoding="utf-8",
    )
    print(ROOT)


if __name__ == "__main__":
    main()
