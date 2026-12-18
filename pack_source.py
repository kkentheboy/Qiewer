#!/usr/bin/env python3
"""
Qiewer source packer.

Default:
    python pack_source.py

Portable:
    python pack_source.py --with-deps

Set version explicitly:
    python pack_source.py --set-version X.Y.Z

The packer:
- uses the current source tree as Source Authority;
- excludes build/dist/validation outputs;
- preserves source bytes;
- keeps active version mirrors synchronized from CMakeLists.txt;
- creates a lightweight manifest/fingerprint;
- only reopens the ZIP to confirm its entry set (no full extract/re-hash loop).
"""

from __future__ import annotations

import argparse
import fnmatch
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import time
import zipfile
from datetime import datetime, timezone
from pathlib import Path

CHUNK_SIZE = 1024 * 1024

ROOT_EXCLUDE_DIRS = {
    "build", "dist", "out", "tmp", "temp",
    "test_artifacts", "test_runtime", "test_results_3d",
    "settings_persistence_store_test", "_pr00_worktree",
    # Source archives generate this directory themselves. Repacking an extracted
    # archive must never ingest its stale manifest as source and then write a
    # second manifest at the same ZIP path.
    "_package_metadata",
}

ANYWHERE_EXCLUDE_DIRS = {
    ".git", ".vs", ".idea", ".codex",
    "__pycache__", ".pytest_cache", ".mypy_cache", ".ruff_cache", ".cache",
    "_package_stage",
}

ROOT_GENERATED_DIR_PATTERNS = (
    # CMake generators commonly use suffixed build roots.  They are just as
    # non-source as the literal "build" directory above.
    "build-*",
    "cmake-build-*",
    "Qiewer_*_ISOLATED_VALIDATION*",
    "Qiewer_*_VALIDATION_PYTHON*",
    "Qiewer_*_MERGE_NOW*",
    "TASK_HANDOFF*",
    "RETURN_TO_UPSTREAM*",
    "LocalCandidateValidator*",
)

ROOT_GENERATED_FILE_PATTERNS = (
    "Qiewer_Source_v*.zip",
    "Qiewer_UI_Screenshots*.zip",
    "Qiewer_*_ISOLATED_VALIDATION*.zip",
    "Qiewer_*_VALIDATION*.zip",
    "Qiewer_*_MERGE_NOW*.zip",
    "TASK_HANDOFF*.zip",
    "RETURN_TO_UPSTREAM*.zip",
    "LocalCandidateValidator*.zip",
    "PROJECT_STRUCTURE*.md",
    "SOURCE_MANIFEST.json",
    "PACKAGE_INFO.txt",
    "BASE_HEAD.txt",
    "GIT_STATUS.txt",
    "LOCAL_CHANGES.patch",
    "source-base*.bundle",
    "Qiewer_*SOURCE_BASE*.bundle",
    "*.candidate.bundle",
    "candidate.patch",
    "*_candidate.patch",
    "FINAL_REPORT.txt",
    "RUN_STATE.json",
)

PACKAGE_STAGE_FILE_PATTERNS = (
    ".*.stage-*.zip",
)

EXCLUDE_FILENAMES_ANYWHERE = {
    ".ds_store", "thumbs.db", "validate_after_capture.log",
    "inno-install.log", ".ninja_deps", ".ninja_log",
}

# Class-body .inc files are source inputs and follow normal package inclusion.
UNTRACKED_GENERATED_EXTENSIONS = {
    ".log", ".tmp", ".pyc", ".pyo", ".obj", ".pdb", ".ilk", ".exp",
    ".user", ".suo", ".ncb", ".sdf", ".ipch", ".tlog", ".lastbuildstate",
}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(CHUNK_SIZE)
            if not chunk:
                return h.hexdigest()
            h.update(chunk)


def read_version(root: Path) -> str:
    path = root / "CMakeLists.txt"
    if not path.is_file():
        raise RuntimeError("CMakeLists.txt not found.")
    m = re.search(
        rb'set\s*\(\s*QIEWER_VERSION\s+"(\d+\.\d+\.\d+)"',
        path.read_bytes(),
    )
    if not m:
        raise RuntimeError("QIEWER_VERSION not found in CMakeLists.txt.")
    return m.group(1).decode("ascii")


def replace_once(path: Path, pattern: bytes, repl) -> bool:
    if not path.is_file():
        raise RuntimeError(f"Required version file missing: {path}")
    old = path.read_bytes()
    new, count = re.subn(pattern, repl, old, count=1)
    if count != 1:
        raise RuntimeError(f"Version pattern not found exactly once: {path}")
    if new == old:
        return False
    tmp = path.with_name(path.name + ".pack-version.tmp")
    tmp.write_bytes(new)
    os.replace(tmp, path)
    return True


def sync_versions(root: Path, set_version: str | None) -> tuple[str, list[str]]:
    current = read_version(root)
    version = set_version or current
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        raise RuntimeError(f"Invalid version {version!r}; expected X.Y.Z.")

    changed: list[str] = []

    if set_version and set_version != current:
        if replace_once(
            root / "CMakeLists.txt",
            rb'(set\s*\(\s*QIEWER_VERSION\s+")[^"]+(")',
            lambda m: m.group(1) + version.encode("ascii") + m.group(2),
        ):
            changed.append("CMakeLists.txt")

    v4 = f"{version}.0".encode("ascii")
    if replace_once(
        root / "resources" / "app.manifest",
        rb'(<assemblyIdentity\s+version=")[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+(")',
        lambda m: m.group(1) + v4 + m.group(2),
    ):
        changed.append("resources/app.manifest")

    rc = root / "resources" / "app.rc"
    if not rc.is_file():
        raise RuntimeError(f"Required version file missing: {rc}")
    old = rc.read_bytes()
    new = old
    parts = version.split(".")
    rc_num = f"{parts[0]},{parts[1]},{parts[2]},0".encode("ascii")
    replacements = (
        (rb'(?m)^(\s*FILEVERSION\s+)[0-9]+,[0-9]+,[0-9]+,[0-9]+(\s*)$',
         lambda m: m.group(1) + rc_num + m.group(2)),
        (rb'(?m)^(\s*PRODUCTVERSION\s+)[0-9]+,[0-9]+,[0-9]+,[0-9]+(\s*)$',
         lambda m: m.group(1) + rc_num + m.group(2)),
        (rb'(VALUE\s+"FileVersion",\s+")[0-9]+\.[0-9]+\.[0-9]+(\\0")',
         lambda m: m.group(1) + version.encode("ascii") + m.group(2)),
        (rb'(VALUE\s+"ProductVersion",\s+")[0-9]+\.[0-9]+\.[0-9]+(\\0")',
         lambda m: m.group(1) + version.encode("ascii") + m.group(2)),
    )
    for pattern, repl in replacements:
        new, count = re.subn(pattern, repl, new, count=1)
        if count != 1:
            raise RuntimeError(f"Version pattern missing in {rc}")
    if new != old:
        tmp = rc.with_name(rc.name + ".pack-version.tmp")
        tmp.write_bytes(new)
        os.replace(tmp, rc)
        changed.append("resources/app.rc")

    if replace_once(
        root / "version.iss",
        rb'(?m)^(#define\s+QiewerVersion\s+")[^"]+(")',
        lambda m: m.group(1) + version.encode("ascii") + m.group(2),
    ):
        changed.append("version.iss")

    return version, changed


def collect_git_info(root: Path) -> tuple[dict, set[str]]:
    info = {"available": False, "head": None, "branch": None, "dirty": None}
    tracked: set[str] = set()
    try:
        check = subprocess.run(
            ["git", "rev-parse", "--is-inside-work-tree"],
            cwd=root, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=False,
        )
        if check.returncode != 0 or check.stdout.strip() != b"true":
            return info, tracked

        info["available"] = True

        p = subprocess.run(
            ["git", "rev-parse", "HEAD"],
            cwd=root, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=False,
        )
        if p.returncode == 0:
            info["head"] = p.stdout.decode("ascii", "replace").strip() or None

        p = subprocess.run(
            ["git", "branch", "--show-current"],
            cwd=root, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=False,
        )
        if p.returncode == 0:
            info["branch"] = p.stdout.decode("utf-8", "replace").strip() or None

        p = subprocess.run(
            ["git", "status", "--porcelain=v1", "--untracked-files=normal"],
            cwd=root, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=False,
        )
        if p.returncode == 0:
            info["dirty"] = bool(p.stdout.strip())

        p = subprocess.run(
            ["git", "ls-files", "-z"],
            cwd=root, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=False,
        )
        if p.returncode == 0:
            for raw in p.stdout.split(b"\0"):
                if raw:
                    tracked.add(raw.decode("utf-8", "strict").replace("\\", "/").casefold())
    except (OSError, UnicodeError):
        pass
    return info, tracked


def build_source_revision(version: str, git_info: dict) -> bytes:
    available = bool(git_info.get("available"))
    head = git_info.get("head") or "UNKNOWN"
    branch = git_info.get("branch") or ("DETACHED" if available else "UNKNOWN")
    dirty = git_info.get("dirty")
    dirty_text = "YES" if dirty is True else "NO" if dirty is False else "UNKNOWN"
    status = (
        "GIT_WORKTREE_DIRTY" if dirty is True else
        "GIT_WORKTREE_CLEAN" if dirty is False else
        "GIT_UNAVAILABLE"
    )
    lines = [
        f"QIEWER_VERSION={version}",
        f"QIEWER_SOURCE_BASE={head}",
        f"QIEWER_SOURCE_STATUS={status}",
        f"QIEWER_GIT_AVAILABLE={'YES' if available else 'NO'}",
        f"QIEWER_GIT_HEAD={head}",
        f"QIEWER_GIT_BRANCH={branch}",
        f"QIEWER_GIT_DIRTY={dirty_text}",
        "QIEWER_BUILD_ARTIFACTS_INCLUDED=NO",
        "QIEWER_ARCHITECTURE_AUTHORITY=docs/QIEWER_ARCHITECTURE_STANDARD.md",
        "QIEWER_VALIDATION_AUTHORITY=tools/validation_policy.json",
        "QIEWER_VALIDATION_ENTRY=tools/run_validation.ps1",
        "QIEWER_PACKAGE_MANIFEST=_PACKAGE_METADATA/SOURCE_MANIFEST.json",
    ]
    return ("\n".join(lines) + "\n").encode("utf-8")


def matches(name: str, patterns) -> bool:
    low = name.casefold()
    return any(fnmatch.fnmatch(low, p.casefold()) for p in patterns)


def collect_files(root: Path, output: Path, with_deps: bool, tracked: set[str]):
    files = []
    excluded = []

    for dirpath, dirnames, filenames in os.walk(root):
        base = Path(dirpath)
        rel_dir = base.relative_to(root)
        is_root = rel_dir == Path(".")

        kept = []
        for name in dirnames:
            rel = Path(name) if is_root else rel_dir / name
            reason = None
            if name.casefold() in ANYWHERE_EXCLUDE_DIRS:
                reason = "cache/vcs"
            elif is_root and name.casefold() in ROOT_EXCLUDE_DIRS:
                reason = "generated-root"
            elif is_root and matches(name, ROOT_GENERATED_DIR_PATTERNS):
                reason = "workflow-output"
            elif name == "_deps" and not with_deps:
                reason = "deps-disabled"
            elif name.startswith(".bootstrap-"):
                reason = "bootstrap-temp"

            if reason:
                excluded.append({"path": rel.as_posix() + "/", "reason": reason})
            else:
                kept.append(name)
        dirnames[:] = kept

        for name in filenames:
            full = base / name
            if not full.is_file():
                continue
            rel = full.relative_to(root)
            rel_str = rel.as_posix()

            try:
                rel_str.encode("utf-8", "strict").decode("utf-8", "strict")
            except UnicodeError as exc:
                raise RuntimeError(
                    f"Non-UTF8 path cannot be packaged losslessly: {rel!r}"
                ) from exc

            reason = None
            if name.casefold() in EXCLUDE_FILENAMES_ANYWHERE:
                reason = "transient-file"
            elif matches(name, PACKAGE_STAGE_FILE_PATTERNS):
                reason = "package-stage"
            elif is_root and matches(name, ROOT_GENERATED_FILE_PATTERNS):
                reason = "workflow-output"
            elif full.resolve() == output.resolve():
                reason = "current-output"
            elif (
                rel_str.casefold() not in tracked
                and full.suffix.casefold() in UNTRACKED_GENERATED_EXTENSIONS
            ):
                reason = "untracked-generated"

            if reason:
                excluded.append({"path": rel_str, "reason": reason})
                continue

            size = full.stat().st_size
            digest = sha256_file(full)
            files.append((full, rel, size, digest))

    files.sort(key=lambda x: x[1].as_posix().casefold())
    return files, excluded


def source_fingerprint(files) -> str:
    h = hashlib.sha256()
    for _, rel, size, digest in files:
        h.update(f"{rel.as_posix()}\0{size}\0{digest}\n".encode("utf-8"))
    return h.hexdigest()


def _publish_archive(stage: Path, output: Path) -> None:
    """Publish a fully verified stage without exposing a partial ZIP."""
    os.replace(stage, output)


def _verify_archive_entries(archive: Path, expected: set[str]) -> None:
    """Verify the staged ZIP before it can replace the destination."""
    with zipfile.ZipFile(archive, "r") as zf:
        actual = {i.filename for i in zf.infolist() if not i.is_dir()}
        if actual != expected:
            raise RuntimeError("ZIP entry set mismatch after write.")


def create_archive(
    root: Path,
    output: Path,
    *,
    with_deps: bool = False,
    root_folder: str = "Qiewer",
    set_version: str | None = None,
) -> int:
    start = time.perf_counter()
    root = root.resolve()
    output = output.resolve()
    stage_path: Path | None = None

    try:
        version, version_changed = sync_versions(root, set_version)
        git_info, tracked = collect_git_info(root)
        source_revision = build_source_revision(version, git_info)
        files, excluded = collect_files(root, output, with_deps, tracked)
        if not files:
            raise RuntimeError("No source files found.")

        revision_found = False
        adjusted_files = []
        for full, rel, size, digest in files:
            if rel.as_posix().casefold() == "source_revision.txt":
                revision_found = True
                adjusted_files.append((
                    full, rel, len(source_revision), hashlib.sha256(source_revision).hexdigest()))
            else:
                adjusted_files.append((full, rel, size, digest))
        if not revision_found:
            raise RuntimeError("SOURCE_REVISION.txt template not found.")
        files = adjusted_files

        fp = source_fingerprint(files)
        manifest = {
            "schema_version": 1,
            "project": "Qiewer",
            "version": version,
            "mode": "PORTABLE" if with_deps else "SOURCE",
            "created_at_utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
            "file_count": len(files),
            "total_size": sum(x[2] for x in files),
            "source_fingerprint_sha256": fp,
            "git": git_info,
            "version_sync_changed_files": version_changed,
            "files": [
                {"path": rel.as_posix(), "size": size, "sha256": digest}
                for _, rel, size, digest in files
            ],
            "excluded": excluded,
        }

        prefix = f"{root_folder.strip('/')}/" if root_folder.strip("/") else ""
        output.parent.mkdir(parents=True, exist_ok=True)

        # Keep the stage beside the destination so publication is an atomic
        # same-volume replacement.  mkstemp gives this invocation exclusive
        # ownership of the stage path; the existing destination is untouched
        # until the ZIP has been closed and verified below.
        stage_fd, stage_name = tempfile.mkstemp(
            prefix=f".{output.name}.stage-",
            suffix=".zip",
            dir=output.parent,
        )
        stage_path = Path(stage_name)
        os.close(stage_fd)

        with zipfile.ZipFile(
            stage_path, "w", compression=zipfile.ZIP_DEFLATED,
            compresslevel=6, allowZip64=True
        ) as zf:
            for full, rel, _, _ in files:
                if rel.as_posix().casefold() == "source_revision.txt":
                    zf.writestr(prefix + rel.as_posix(), source_revision)
                else:
                    zf.write(full, prefix + rel.as_posix())
            zf.writestr(
                prefix + "_PACKAGE_METADATA/SOURCE_MANIFEST.json",
                (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode("utf-8"),
            )

        # Lightweight post-write check only.
        expected = {prefix + rel.as_posix() for _, rel, _, _ in files}
        expected.add(prefix + "_PACKAGE_METADATA/SOURCE_MANIFEST.json")
        _verify_archive_entries(stage_path, expected)

        _publish_archive(stage_path, output)
        stage_path = None

    except Exception as exc:
        if stage_path is not None:
            try:
                stage_path.unlink(missing_ok=True)
            except OSError:
                pass
        print(f"[ERROR] {exc}")
        return 1

    print(f"[PASS] {output}")
    print(f"[PASS] version={version}")
    print(f"[PASS] files={len(files)}")
    print(f"[PASS] fingerprint={fp}")
    if version_changed:
        print("[INFO] version mirrors synchronized: " + ", ".join(version_changed))
    print(f"[PASS] elapsed={time.perf_counter() - start:.2f}s")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Package current Qiewer source.")
    parser.add_argument("-o", "--output", default="", help="Output ZIP path.")
    parser.add_argument("--with-deps", action="store_true", help="Include vendored _deps.")
    parser.add_argument("--set-version", default=None, help="Set X.Y.Z before packaging.")
    parser.add_argument("--root-folder", default="Qiewer", help="Root folder inside ZIP.")
    args = parser.parse_args()

    script_dir = Path(__file__).resolve().parent
    root = script_dir.parent if script_dir.name.casefold() == "tools" else script_dir

    version = args.set_version or read_version(root)
    if args.output:
        output = Path(args.output)
        if not output.is_absolute():
            output = root / output
    else:
        suffix = "_PORTABLE" if args.with_deps else ""
        stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
        output = root / f"Qiewer_Source_v{version}{suffix}_{stamp}.zip"

    return create_archive(
        root,
        output,
        with_deps=args.with_deps,
        root_folder=args.root_folder,
        set_version=args.set_version,
    )


if __name__ == "__main__":
    sys.exit(main())
