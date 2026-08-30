from __future__ import annotations

from pathlib import Path

from test_png_worker import make_rows, rgba_pixel, write_png


ROOT = Path(__file__).resolve().parents[1]


def main() -> int:
    target = ROOT / "test_artifacts" / "stress_corpus" / "png" / "root_photo_source.png"
    target.parent.mkdir(parents=True, exist_ok=True)
    write_png(
        target,
        width=1280,
        height=720,
        bit_depth=8,
        color_type=6,
        rows=make_rows(1280, 720, rgba_pixel),
        split_idat=True,
        compression_level=6,
        extra_chunks=[(b"tEXt", b"Software\x00QiewerAcceptanceFixture")],
    )
    if not target.is_file() or target.stat().st_size == 0:
        raise AssertionError("stress corpus PNG was not generated")
    print(f"[OK] Generated {target.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
