"""
Qiewer Source Packaging Tool
Generates a clean, minimal source code archive for code sharing and review.
Excludes build artifacts, test runtimes, intermediate objects, and dependency caches.
"""

import os
import sys
import time
import zipfile
import argparse
from datetime import datetime
from pathlib import Path

# Directories to skip completely (pruned during traversal for maximum speed)
DEFAULT_EXCLUDE_DIRS = {
    "build",
    "dist",
    "tmp",
    "temp",
    "test_artifacts",
    "test_runtime",
    "test_results_3d",
    "settings_persistence_store_test",
    "_deps",
    "_package_stage",
    "_pr00_worktree",
    "out",
    ".git",
    ".vs",
    ".codex",
    ".idea",
    "__pycache__",
    ".pytest_cache",
}

# File extensions to exclude
DEFAULT_EXCLUDE_EXTENSIONS = {
    ".zip",
    ".7z",
    ".tar",
    ".gz",
    ".rar",
    ".log",
    ".tmp",
    ".pyc",
    ".pyo",
    ".obj",
    ".pdb",
    ".ilk",
    ".exp",
    ".lib",
    ".dll",
    ".exe",
    ".user",
    ".suo",
    ".ncb",
    ".sdf",
    ".ipch",
}

# Files to always exclude by exact filename (case-insensitive)
DEFAULT_EXCLUDE_FILENAMES = {
    ".ds_store",
    "thumbs.db",
    "validate_after_capture.log",
    "inno-install.log",
}


def read_version(root_path: Path) -> str:
    version_file = root_path / "CMakeLists.txt"
    if version_file.exists():
        try:
            content = version_file.read_text(encoding="utf-8", errors="ignore")
            for line in content.splitlines():
                if "set(QIEWER_VERSION" in line:
                    parts = line.split('"')
                    if len(parts) >= 2:
                        return parts[1]
        except Exception:
            pass
    return "clean"


def collect_source_files(root_path: Path, include_deps: bool = False):
    root_path = root_path.resolve()
    exclude_dirs = set(DEFAULT_EXCLUDE_DIRS)
    if include_deps:
        exclude_dirs.remove("_deps")

    collected = []
    for dirpath, dirnames, filenames in os.walk(root_path):
        # Prune excluded directories in-place so os.walk doesn't even traverse them
        dirnames[:] = [
            d for d in dirnames
            if d.lower() not in exclude_dirs and not d.startswith(".bootstrap-")
        ]

        # Check if current directory path contains any forbidden segments
        rel_dir = os.path.relpath(dirpath, root_path)
        if rel_dir != ".":
            parts = [p.lower() for p in Path(rel_dir).parts]
            if any(p in exclude_dirs for p in parts):
                continue
            if "_package_stage" in parts:
                continue

        for f in filenames:
            fname_lower = f.lower()
            ext = os.path.splitext(fname_lower)[1]

            if fname_lower in DEFAULT_EXCLUDE_FILENAMES:
                continue
            if ext in DEFAULT_EXCLUDE_EXTENSIONS:
                continue

            full_file = Path(dirpath) / f
            rel_file = full_file.relative_to(root_path)

            # A few inherited documentation filenames can be represented by the
            # Linux filesystem only through surrogateescape bytes.  Python's ZIP
            # format writer cannot encode those names as UTF-8, so skip them
            # explicitly instead of aborting the entire clean-source package.
            try:
                str(rel_file).encode("utf-8")
            except UnicodeEncodeError:
                print(f"[WARN] Skipping non-UTF8 filename: {rel_file!r}")
                continue

            try:
                size = full_file.stat().st_size
                collected.append((full_file, rel_file, size))
            except OSError:
                continue

    return collected


def create_archive(root_path: Path, output_zip: Path, include_deps: bool = False, root_folder: str = "Qiewer"):
    print("=" * 60)
    print("  Qiewer Source Packaging Tool")
    print("=" * 60)
    start_time = time.time()

    files = collect_source_files(root_path, include_deps=include_deps)
    if not files:
        print("[ERROR] No files found to package.")
        return 1

    total_uncompressed = sum(size for _, _, size in files)
    print(f"[INFO] Scanning complete: {len(files)} source files identified.")
    print(f"[INFO] Total uncompressed size: {total_uncompressed / (1024 * 1024):.2f} MB")
    print(f"[INFO] Creating archive: {output_zip.name}...")

    # Ensure target directory exists
    output_zip.parent.mkdir(parents=True, exist_ok=True)
    if output_zip.exists():
        try:
            output_zip.unlink()
        except OSError as e:
            print(f"[WARN] Could not remove existing zip: {e}")

    dir_stats = {}
    prefix = f"{root_folder.strip('/')}/" if root_folder and root_folder.strip('/') else ""
    with zipfile.ZipFile(output_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for full_path, rel_path, size in files:
            rel_str = str(rel_path).replace("\\", "/")
            arcname = f"{prefix}{rel_str}"
            if full_path.suffix.lower() in {".bat", ".cmd"}:
                # Windows cmd.exe batch parsing is CRLF-sensitive in some shell/launcher
                # combinations. Normalize source packages even if an editor rewrote LF.
                raw = full_path.read_bytes().replace(b"\r\n", b"\n").replace(b"\r", b"\n")
                zf.writestr(arcname, raw.replace(b"\n", b"\r\n"))
            else:
                zf.write(full_path, arcname)
            top_level = rel_path.parts[0] if len(rel_path.parts) > 1 else "(root)"
            dir_stats[top_level] = dir_stats.get(top_level, 0) + size

    elapsed = time.time() - start_time
    zip_size = output_zip.stat().st_size

    print("\n" + "=" * 60)
    print(f"  Package Summary:")
    print("=" * 60)
    print(f"  - Target file       : {output_zip.resolve()}")
    print(f"  - Root folder       : {root_folder if root_folder else '(none)'}")
    print(f"  - Compressed size   : {zip_size / (1024 * 1024):.2f} MB ({zip_size:,} bytes)")
    print(f"  - Uncompressed size : {total_uncompressed / (1024 * 1024):.2f} MB")
    print(f"  - Compression ratio : {((1 - zip_size / total_uncompressed) * 100):.1f}% reduction")
    print(f"  - Time elapsed      : {elapsed:.2f}s")
    print("-" * 60)
    print("  Directory Breakdown:")
    for d, s in sorted(dir_stats.items(), key=lambda x: x[1], reverse=True):
        print(f"    - {d:<25} : {s / (1024 * 1024):>6.2f} MB")
    print("=" * 60)
    print("[SUCCESS] Source package ready for distribution / code review!")
    return 0


def main():
    parser = argparse.ArgumentParser(description="Package clean Qiewer source code for code sharing.")
    parser.add_argument(
        "--output", "-o",
        type=str,
        default="",
        help="Custom output zip filename or path"
    )
    parser.add_argument(
        "--include-deps",
        action="store_true",
        help="Include vendored _deps archive (without build cache)"
    )
    parser.add_argument(
        "--root-folder",
        type=str,
        default="Qiewer",
        help="Root folder name inside archive (default: Qiewer, use '' for no root folder)"
    )

    args = parser.parse_args()
    script_dir = Path(__file__).resolve().parent
    root_dir = script_dir.parent if script_dir.name == "tools" else script_dir

    if args.output:
        out_path = Path(args.output)
        if not out_path.is_absolute():
            out_path = root_dir / out_path
    else:
        version = read_version(root_dir)
        timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
        zip_name = f"Qiewer_Source_v{version}_{timestamp}.zip"
        out_path = root_dir / zip_name

    return create_archive(root_dir, out_path, include_deps=args.include_deps, root_folder=args.root_folder)


if __name__ == "__main__":
    sys.exit(main())
