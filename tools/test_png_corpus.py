from __future__ import annotations

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from PIL import Image, ImageChops


ROOT = Path(__file__).resolve().parents[1]


def verify_pixels(source: Path, output: Path) -> None:
    with Image.open(source) as original, Image.open(output) as encoded:
        original.load()
        encoded.load()
        if original.size != encoded.size or original.mode != encoded.mode:
            raise AssertionError(f"shape/mode changed: {original.size}/{original.mode} -> {encoded.size}/{encoded.mode}")
        difference = ImageChops.difference(original.convert("RGBA"), encoded.convert("RGBA"))
        if difference.getbbox() is not None:
            raise AssertionError("pixel or alpha mismatch")


def main() -> int:
    if len(sys.argv) < 3:
        print("usage: test_png_corpus.py <Qiewer.exe> <corpus/png>")
        return 2
    exe = Path(sys.argv[1]).resolve()
    corpus = Path(sys.argv[2]).resolve()
    output_dir = ROOT / "test_artifacts" / "telemetry"
    output_dir.mkdir(parents=True, exist_ok=True)
    results: list[dict[str, object]] = []
    skipped: list[dict[str, object]] = []
    expected_reject_tokens = ("crc_corrupt", "chunk_length_corrupt", "truncated", "zero_byte",
                              "unknown_unsafe", "unknown_critical", "animated", "dsig")
    with tempfile.TemporaryDirectory(prefix="qiewer_png_corpus_") as temp:
        temp_dir = Path(temp)
        for source in sorted(corpus.glob("*.png")):
            name = source.name
            expected_reject = any(token in name.lower() for token in expected_reject_tokens)
            try:
                with Image.open(source) as image:
                    pixels = image.width * image.height
            except Exception as error:
                pixels = None
                if not expected_reject:
                    results.append({"source": name, "status": "FAIL", "error": f"decode: {error}"})
                    continue
            if pixels is not None and pixels > 45_000_000:
                skipped.append({"source": name, "reason": "over 45MP corpus safety cap", "pixels": pixels})
                continue
            target = temp_dir / (source.stem + "_out.png")
            start = time.monotonic()
            completed = subprocess.run([str(exe), "--qiewer-png-worker", str(source), str(target)],
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                       timeout=180, check=False)
            result: dict[str, object] = {"source": name, "exit_code": completed.returncode,
                                         "elapsed_seconds": round(time.monotonic() - start, 3),
                                         "expected_reject": expected_reject,
                                         "output": target.is_file()}
            if expected_reject:
                result["status"] = "PASS" if completed.returncode != 0 and not target.exists() else "FAIL"
                if result["status"] == "FAIL":
                    result["error"] = "negative corpus input was accepted"
            elif completed.returncode != 0 or not target.is_file():
                result["status"] = "FAIL"
                result["error"] = "worker failed or produced no output"
            else:
                try:
                    verify_pixels(source, target)
                    result["status"] = "PASS"
                except Exception as error:
                    result["status"] = "FAIL"
                    result["error"] = str(error)
            results.append(result)
    summary = {"results": results, "skipped": skipped,
               "pass": sum(1 for item in results if item["status"] == "PASS"),
               "fail": sum(1 for item in results if item["status"] == "FAIL")}
    path = output_dir / f"png_corpus_{time.strftime('%Y%m%d_%H%M%S')}.json"
    path.write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps({"summary": str(path.relative_to(ROOT)), "pass": summary["pass"],
                      "fail": summary["fail"], "skipped": len(skipped)}, ensure_ascii=False))
    for item in results:
        if item["status"] == "FAIL":
            print(json.dumps(item, ensure_ascii=False))
    return 1 if summary["fail"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
