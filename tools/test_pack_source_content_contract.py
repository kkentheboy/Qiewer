#!/usr/bin/env python3
"""Lightweight regression contract for source-package build-root exclusion."""

from __future__ import annotations

import importlib.util
import json
from pathlib import Path
import tempfile
import zipfile


ROOT = Path(__file__).resolve().parents[1]
TEST_ARTIFACTS = ROOT / "test_artifacts"


def write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")


def load_packer():
    spec = importlib.util.spec_from_file_location("qiewer_pack_source", ROOT / "pack_source.py")
    if spec is None or spec.loader is None:
        raise AssertionError("cannot load pack_source.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def create_minimal_source_tree(root: Path) -> None:
    write_text(root / "CMakeLists.txt", 'set(QIEWER_VERSION "4.5.200")\n')
    write_text(root / "source.cpp", "int source_package_contract() { return 0; }\n")
    write_text(root / "src" / "main.cpp", '#include "viewer_app_workspace_ui.inc"\n')
    write_text(root / "src" / "viewer_app_workspace_ui.inc", "void WorkspaceAction() {}\n")
    write_text(root / "SOURCE_REVISION.txt", "stale template replaced by pack_source.py\n")
    write_text(root / "resources" / "app.manifest", '<assemblyIdentity version="4.5.200.0"/>\n')
    write_text(
        root / "resources" / "app.rc",
        "FILEVERSION 4,5,200,0\n"
        "PRODUCTVERSION 4,5,200,0\n"
        'VALUE "FileVersion", "4.5.200\\0"\n'
        'VALUE "ProductVersion", "4.5.200\\0"\n',
    )
    write_text(root / "version.iss", '#define QiewerVersion "4.5.200"\n')
    write_text(root / "build-a-test" / "CMakeCache.txt", "generated build cache\n")
    write_text(root / "build-a-test" / "CMakeFiles" / "test", "generated build file\n")
    write_text(root / "cmake-build-debug" / "CMakeCache.txt", "generated build cache\n")
    write_text(root / "cmake-build-debug" / "CMakeFiles" / "test", "generated build file\n")
    write_text(root / "installer" / "_package_stage" / "opencv_world.dll", "staged dll\n")
    write_text(root / ".stale.stage-123.zip", "stale package stage\n")


def assert_no_stage_files(directory: Path, archive: Path) -> None:
    stages = list(directory.glob(f".{archive.name}.stage-*.zip"))
    assert not stages, f"packer left owned stage files behind: {stages}"


def test_successful_repack_replaces_existing_output(packer, root: Path, archive: Path) -> None:
    archive.write_bytes(b"old package must be replaced only after validation")
    result = packer.create_archive(root, archive, root_folder="Qiewer")
    assert result == 0, "pack_source.py failed to publish a valid archive"
    assert archive.read_bytes() != b"old package must be replaced only after validation"
    assert_no_stage_files(archive.parent, archive)

    with zipfile.ZipFile(archive, "r") as zf:
        assert zf.testzip() is None, "published package CRC check failed"
        assert zf.read("Qiewer/src/viewer_app_workspace_ui.inc") == b"void WorkspaceAction() {}\n"
        manifest = json.loads(zf.read("Qiewer/_PACKAGE_METADATA/SOURCE_MANIFEST.json"))
        assert manifest["version"] == "4.5.200", "published manifest version mismatch"


def test_failed_version_read_preserves_existing_output(
    packer, root: Path, archive: Path
) -> None:
    sentinel = b"existing package must survive version failure"
    archive.write_bytes(sentinel)
    broken_root = root / "version-failure"
    broken_root.mkdir()
    write_text(broken_root / "CMakeLists.txt", 'set(QIEWER_VERSION "invalid")\n')

    result = packer.create_archive(broken_root, archive, root_folder="Qiewer")

    assert result == 1, "invalid version unexpectedly produced an archive"
    assert archive.read_bytes() == sentinel, "version failure changed the existing output"
    assert_no_stage_files(archive.parent, archive)


def test_failed_zip_write_preserves_existing_output_and_cleans_stage(
    packer, root: Path, archive: Path
) -> None:
    sentinel = b"existing package must survive ZIP write failure"
    archive.write_bytes(sentinel)
    original_zip_file = packer.zipfile.ZipFile

    def fail_zip_write(path, mode="r", *args, **kwargs):
        if mode == "w":
            raise OSError("injected ZIP write failure")
        return original_zip_file(path, mode, *args, **kwargs)

    packer.zipfile.ZipFile = fail_zip_write
    try:
        result = packer.create_archive(root, archive, root_folder="Qiewer")
    finally:
        packer.zipfile.ZipFile = original_zip_file

    assert result == 1, "injected ZIP write failure unexpectedly succeeded"
    assert archive.read_bytes() == sentinel, "ZIP write failure changed the existing output"
    assert_no_stage_files(archive.parent, archive)


def test_failed_entry_validation_preserves_existing_output_and_cleans_stage(
    packer, root: Path, archive: Path
) -> None:
    sentinel = b"existing package must survive entry validation failure"
    archive.write_bytes(sentinel)
    original_verify = packer._verify_archive_entries
    verified_stages = []

    def fail_verify(stage: Path, expected) -> None:
        verified_stages.append(stage)
        raise RuntimeError("injected entry validation failure")

    packer._verify_archive_entries = fail_verify
    try:
        result = packer.create_archive(root, archive, root_folder="Qiewer")
    finally:
        packer._verify_archive_entries = original_verify

    assert result == 1, "injected entry validation failure unexpectedly succeeded"
    assert archive.read_bytes() == sentinel, (
        "entry validation failure changed the existing output"
    )
    assert verified_stages, "entry validation was not reached after ZIP write"
    assert not verified_stages[0].exists(), "entry validation failure left its stage behind"
    assert_no_stage_files(archive.parent, archive)


def test_failed_publish_preserves_existing_output_and_cleans_stage(
    packer, root: Path, archive: Path
) -> None:
    sentinel = b"existing package must survive a failed publish"
    archive.write_bytes(sentinel)
    original_publish = packer._publish_archive
    published_stages = []

    def fail_publish(stage: Path, output: Path) -> None:
        published_stages.append(stage)
        raise OSError("injected publish failure")

    packer._publish_archive = fail_publish
    try:
        result = packer.create_archive(root, archive, root_folder="Qiewer")
    finally:
        packer._publish_archive = original_publish

    assert result == 1, "injected publish failure unexpectedly succeeded"
    assert archive.read_bytes() == sentinel, "failed publish changed the existing output"
    assert published_stages, "publish failure was not reached after stage validation"
    assert not published_stages[0].exists(), "failed publish left its stage behind"
    assert_no_stage_files(archive.parent, archive)


def main() -> int:
    packer = load_packer()
    TEST_ARTIFACTS.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(
        prefix="qiewer_pack_source_contract_", dir=str(TEST_ARTIFACTS)
    ) as temporary:
        root = Path(temporary) / "source"
        create_minimal_source_tree(root)
        archive = Path(temporary) / "source-contract.zip"

        # These lifecycle tests intentionally exercise replacement and failure
        # cleanup against temporary sentinels.  The main agent runs this
        # destructive-fixture contract after reviewing the candidate.
        test_failed_version_read_preserves_existing_output(packer, root, archive)
        test_failed_zip_write_preserves_existing_output_and_cleans_stage(
            packer, root, archive
        )
        test_failed_entry_validation_preserves_existing_output_and_cleans_stage(
            packer, root, archive
        )
        test_successful_repack_replaces_existing_output(packer, root, archive)
        test_failed_publish_preserves_existing_output_and_cleans_stage(
            packer, root, archive
        )

        result = packer.create_archive(root, archive, root_folder="Qiewer")
        assert result == 0, "pack_source.py create_archive failed"

        with zipfile.ZipFile(archive, "r") as zf:
            assert zf.testzip() is None, "package CRC check failed"
            names = set(zf.namelist())
            assert "Qiewer/source.cpp" in names, "source.cpp missing from source package"
            forbidden = [
                name for name in names
                if name.startswith("Qiewer/build-a-test/")
                or name.startswith("Qiewer/cmake-build-debug/")
                or "installer/_package_stage" in name
                or name.endswith(".stale.stage-123.zip")
            ]
            assert not forbidden, f"generated build entries packaged: {forbidden}"
            manifest = json.loads(zf.read("Qiewer/_PACKAGE_METADATA/SOURCE_MANIFEST.json"))
            assert manifest["version"] == "4.5.200", "manifest version mismatch"
            manifest_paths = {entry["path"] for entry in manifest["files"]}
            assert "source.cpp" in manifest_paths, "manifest omitted source.cpp"
            assert not any(
                path.startswith("build-a-test/")
                or path.startswith("cmake-build-debug/")
                or "installer/_package_stage" in path
                or path == ".stale.stage-123.zip"
                for path in manifest_paths
            ), "manifest contains generated build roots"
            revision = zf.read("Qiewer/SOURCE_REVISION.txt").decode("utf-8")
            assert "QIEWER_VERSION=4.5.200" in revision, (
                "SOURCE_REVISION version is inconsistent"
            )
            assert "QIEWER_BUILD_ARTIFACTS_INCLUDED=NO" in revision, (
                "SOURCE_REVISION build-artifact declaration is inconsistent"
            )

    print("[PASS] pack_source content contract")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
