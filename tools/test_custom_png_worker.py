from __future__ import annotations

import argparse
from pathlib import Path
import tempfile

from test_png_worker import make_rows, rgba_pixel, run_worker, write_png


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("exe")
    parser.add_argument("--stress", action="store_true")
    args = parser.parse_args()

    exe = Path(args.exe).resolve()
    if not exe.is_file():
        print(f"[ERROR] Qiewer executable not found: {exe}")
        return 2

    cycles = 64 if args.stress else 12
    with tempfile.TemporaryDirectory(prefix="qiewer_custom_png_worker_") as temp_dir:
        root = Path(temp_dir)
        source = root / "custom_worker_source.png"
        write_png(
            source,
            width=640,
            height=360,
            bit_depth=8,
            color_type=6,
            rows=make_rows(640, 360, rgba_pixel),
            compression_level=0,
            extra_chunks=[(b"tEXt", b"Comment\x00custom-worker-stress"), (b"vpAg", b"safe-private")],
        )
        for index in range(cycles):
            output = root / f"custom_worker_out_{index:03d}.png"
            run_worker(exe, source, output, expect_success=True, expect_smaller=True)
            output.unlink()

    print(f"[OK] Custom PNG worker lifecycle stress passed: {cycles} clean worker cycles")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
