"""Verify source-package provenance is generated and internally consistent."""

from __future__ import annotations

import importlib.util
import json
import os
import subprocess
import tempfile
import zipfile
from contextlib import contextmanager
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PACKER_PATH = ROOT / "pack_source.py"
FAILURES: list[str] = []


def require(condition: bool, message: str) -> None:
    if not condition:
        FAILURES.append(message)


def parse_kv(text: str) -> dict[str, str]:
    result: dict[str, str] = {}
    for line in text.splitlines():
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        result[key.strip()] = value.strip()
    return result


def run(*args: str, cwd: Path) -> None:
    result = subprocess.run(args, cwd=cwd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    if result.returncode:
        # Report incomplete inherited Git configuration without echoing values,
        # which may contain transport credentials supplied by the caller.
        count = int(os.environ.get("GIT_CONFIG_COUNT", "0"))
        missing = [i for i in range(count) if f"GIT_CONFIG_VALUE_{i}" not in os.environ]
        if missing:
            print(f"Git fixture has missing inherited configuration slots: {missing}")
        result.check_returncode()


@contextmanager
def fixture_git_context():
    # The archive Candidate's G0 check can use a task-local Git index. Its
    # environment must not make this synthetic fixture resolve that index.
    # CTest's environment restoration can remove an inherited empty
    # GIT_CONFIG_VALUE_n while keeping GIT_CONFIG_COUNT/key_n. The fixture is
    # an independent repository: neither runtime transport configuration nor
    # a user's global hooks/signing settings belong to its synthetic commits.
    names = {"GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE",
             "GIT_CONFIG_GLOBAL", "GIT_CONFIG_NOSYSTEM", "GIT_CONFIG_COUNT"}
    names.update(name for name in os.environ if name.startswith("GIT_CONFIG_KEY_") or
                 name.startswith("GIT_CONFIG_VALUE_"))
    saved = {name: os.environ.pop(name, None) for name in names}
    os.environ["GIT_CONFIG_NOSYSTEM"] = "1"
    os.environ["GIT_CONFIG_GLOBAL"] = os.devnull
    os.environ["GIT_CONFIG_COUNT"] = "0"
    try:
        yield
    finally:
        for name, value in saved.items():
            if value is not None:
                os.environ[name] = value
            else:
                os.environ.pop(name, None)


spec = importlib.util.spec_from_file_location("qiewer_pack_source", PACKER_PATH)
require(spec is not None and spec.loader is not None, "cannot load pack_source.py")
if spec is None or spec.loader is None:
    raise SystemExit(1)
packer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(packer)

version = packer.read_version(ROOT)
git_info, _ = packer.collect_git_info(ROOT)
require("dirty" in git_info, "manifest git provenance must record dirty state explicitly")
revision = parse_kv(packer.build_source_revision(version, git_info).decode("utf-8"))
require(revision.get("QIEWER_VERSION") == version, "generated SOURCE_REVISION version mismatch")
require(revision.get("QIEWER_GIT_HEAD") == (git_info.get("head") or "UNKNOWN"),
        "generated SOURCE_REVISION git head mismatch")
expected_dirty = "YES" if git_info.get("dirty") is True else "NO" if git_info.get("dirty") is False else "UNKNOWN"
require(revision.get("QIEWER_GIT_DIRTY") == expected_dirty,
        "generated SOURCE_REVISION dirty state mismatch")

packer_source = PACKER_PATH.read_text(encoding="utf-8")
require('output = root / f"Qiewer_Source_v' in packer_source,
        "default package output must live in the repository root")

# Exercise the real archive path on a tiny synthetic Git checkout. This avoids
# coupling the contract to locale-specific filenames elsewhere in the repository.
with fixture_git_context(), tempfile.TemporaryDirectory(prefix="qiewer-provenance-") as tmp:
    fixture = Path(tmp) / "fixture"
    fixture.mkdir()
    (fixture / "resources").mkdir()
    (fixture / "CMakeLists.txt").write_text('set(QIEWER_VERSION "4.5.200")\n', encoding="utf-8")
    (fixture / "resources" / "app.manifest").write_text(
        '<assemblyIdentity version="4.5.200.0"/>\n', encoding="utf-8")
    (fixture / "resources" / "app.rc").write_text(
        'FILEVERSION 4,5,200,0\n'
        'PRODUCTVERSION 4,5,200,0\n'
        'VALUE "FileVersion", "4.5.200\\0"\n'
        'VALUE "ProductVersion", "4.5.200\\0"\n', encoding="utf-8")
    (fixture / "version.iss").write_text('#define QiewerVersion "4.5.200"\n', encoding="utf-8")
    (fixture / "SOURCE_REVISION.txt").write_text('QIEWER_VERSION=4.5.200\n', encoding="utf-8")
    (fixture / "hello.txt").write_text('fixture\n', encoding="utf-8")
    run("git", "init", cwd=fixture)
    run("git", "config", "user.email", "qiewer-contract@example.invalid", cwd=fixture)
    run("git", "config", "user.name", "Qiewer Contract", cwd=fixture)
    run("git", "add", ".", cwd=fixture)
    run("git", "commit", "-m", "fixture", cwd=fixture)
    fixture_head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=fixture, text=True).strip()

    archive = Path(tmp) / "probe.zip"
    rc = packer.create_archive(fixture, archive)
    require(rc == 0 and archive.is_file(), "source packer probe failed")
    if archive.is_file():
        with zipfile.ZipFile(archive, "r") as zf:
            manifest = json.loads(zf.read("Qiewer/_PACKAGE_METADATA/SOURCE_MANIFEST.json"))
            packaged_revision = parse_kv(zf.read("Qiewer/SOURCE_REVISION.txt").decode("utf-8"))
        manifest_git = manifest.get("git", {})
        require(manifest_git.get("head") == fixture_head, "manifest git.head is not the packed Git HEAD")
        require(manifest_git.get("dirty") is False, "clean fixture must be recorded as git.dirty=false")
        require(packaged_revision.get("QIEWER_VERSION") == manifest.get("version"),
                "package SOURCE_REVISION version conflicts with manifest")
        require(packaged_revision.get("QIEWER_GIT_HEAD") == fixture_head,
                "package SOURCE_REVISION head conflicts with manifest")
        require(packaged_revision.get("QIEWER_GIT_DIRTY") == "NO",
                "package SOURCE_REVISION dirty state conflicts with manifest")
        for stale in ("QIEWER_CLEAN_RELEASE", "QIEWER_LONG_SOAK", "QIEWER_REAL_WINDOWS_ACCEPTANCE"):
            require(stale not in packaged_revision,
                    f"stale release-state token remains in packaged SOURCE_REVISION: {stale}")

if FAILURES:
    print("SOURCE PROVENANCE CONTRACT FAILED:", *FAILURES, sep="\n- ")
    raise SystemExit(1)

print("SOURCE PROVENANCE CONTRACT: PASS")
