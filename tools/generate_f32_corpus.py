#!/usr/bin/env python3
"""Generate a repeatable PR59 F3.2 ordinary-raster corpus on the runner.

This is a fallback when the self-hosted service account cannot see the user's
real photo corpus. It measures the same production decode/ICC/presentation
paths on the real 4K machine; manual visual acceptance still uses real images.
"""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import random
import shutil

try:
    from PIL import Image, ImageCms
except Exception as exc:  # pragma: no cover - runner dependency check
    raise SystemExit(f"Pillow with ImageCms is required for F3.2 corpus generation: {exc}")


WIDTH = 6000
HEIGHT = 4000
SEED = 0x51324557


def link_or_copy(source: Path, target: Path) -> None:
    if target.exists():
        target.unlink()
    try:
        os.link(source, target)
    except OSError:
        shutil.copyfile(source, target)


def srgb_profile_bytes() -> bytes:
    profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB"))
    return profile.tobytes()


def build_rgb_noise() -> Image.Image:
    rng = random.Random(SEED)
    raw = rng.randbytes(WIDTH * HEIGHT * 3)
    return Image.frombytes("RGB", (WIDTH, HEIGHT), raw)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output-dir", required=True, type=Path)
    args = parser.parse_args()

    out = args.output_dir.expanduser().resolve()
    out.mkdir(parents=True, exist_ok=True)

    rgb = build_rgb_noise()

    jpeg = out / "00_start.jpg"
    png = out / "02_large.png"
    icc = out / "04_icc.tif"

    rgb.save(jpeg, format="JPEG", quality=91, subsampling="4:2:0", optimize=False)
    rgb.save(png, format="PNG", compress_level=1)

    icc_image = rgb.resize((4096, 3072), Image.Resampling.BILINEAR)
    icc_image.save(
        icc,
        format="TIFF",
        compression="raw",
        icc_profile=srgb_profile_bytes(),
    )

    # Navigation SLA needs enough distinct logical paths to move repeatedly
    # without depending on folder-wrap behavior. Hard links avoid multiplying
    # the large PNG/TIFF disk footprint on NTFS.
    layout = [
        ("01_photo.jpg", jpeg),
        ("03_photo.jpg", jpeg),
        ("05_photo.jpg", jpeg),
        ("06_large.png", png),
        ("07_photo.jpg", jpeg),
        ("08_icc.tif", icc),
        ("09_photo.jpg", jpeg),
        ("10_large.png", png),
        ("11_photo.jpg", jpeg),
        ("12_icc.tif", icc),
        ("13_photo.jpg", jpeg),
        ("14_large.png", png),
        ("15_photo.jpg", jpeg),
    ]
    for name, source in layout:
        link_or_copy(source, out / name)

    manifest = {
        "schema": 1,
        "source": "generated-representative",
        "seed": SEED,
        "rgb_dimensions": [WIDTH, HEIGHT],
        "jpeg": str(jpeg),
        "large_png": str(png),
        "large_png_bytes": png.stat().st_size,
        "icc_tiff": str(icc),
        "icc_tiff_dimensions": [4096, 3072],
        "icc_profile": "Pillow LittleCMS sRGB",
        "navigation_files": 16,
        "note": (
            "Runner-generated fallback for repeatable real-machine performance evidence. "
            "It does not replace manual visual acceptance on the user's real corpus."
        ),
    }
    (out / "manifest.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2),
        encoding="utf-8",
    )
    print(json.dumps(manifest, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
