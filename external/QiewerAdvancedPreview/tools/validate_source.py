#!/usr/bin/env python3
from __future__ import annotations
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def fail(msg: str) -> None:
    raise SystemExit(f"[FAIL] {msg}")


def main() -> None:
    version = (ROOT / "VERSION.txt").read_text(encoding="utf-8").strip()
    if version != "0.3.1":
        fail(f"unexpected VERSION.txt: {version!r}")

    # Validation is source-contract validation, not a packaging-cleanliness scan.
    # Local build trees can legitimately sit next to the source checkout; ignore them
    # rather than reporting a false source failure. Packaging cleanliness is checked
    # separately by Qiewer's release/package contract.
    ignored_dirs = {"build", "_deps", "generated", "__pycache__", ".vs"}

    def ignored(path: Path) -> bool:
        try:
            relative = path.relative_to(ROOT)
        except ValueError:
            return False
        return any(part in ignored_dirs for part in relative.parts)


    # Run the detailed architectural contract checker.
    checker = ROOT / "tests" / "test_preview_contract.py"
    proc = subprocess.run([sys.executable, str(checker)], cwd=ROOT, text=True)
    if proc.returncode:
        raise SystemExit(proc.returncode)

    # Public/integration core must remain scheduler/window-creation free.
    scan_roots = [ROOT / "preview", ROOT / "integration"]
    forbidden = ["CreateWindowW", "CreateWindowExW", "GetOpenFileNameW", "PostMessageW(", "std::thread", "std::jthread"]
    for scan_root in scan_roots:
        for path in scan_root.rglob("*"):
            if ignored(path) or not path.is_file() or path.suffix.lower() not in {".h", ".hpp", ".c", ".cpp"}:
                continue
            text = path.read_text(encoding="utf-8", errors="ignore")
            for token in forbidden:
                if token in text:
                    fail(f"host ownership regression: {token} in {path.relative_to(ROOT)}")

    print("Qiewer AdvancedPreview PR 0.3.1 source package: OK")


if __name__ == "__main__":
    main()
