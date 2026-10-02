#!/usr/bin/env python3
"""Lightweight regression contract for source-package build-root exclusion."""

from __future__ import annotations

import importlib.util
import json
from pathlib import Path
import tempfile
import zipfile


ROOT = Path(__file__).resolve().parents[1]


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


def main() -> int:
    packer = load_packer()
    with tempfile.TemporaryDirectory(prefix="qiewer_pack_source_contract_") as temporary:
        root = Path(temporary) / "source"
        create_minimal_source_tree(root)
        archive = Path(temporary) / "source-contract.zip"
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
            ]
            assert not forbidden, f"generated build entries packaged: {forbidden}"
            manifest = json.loads(zf.read("Qiewer/_PACKAGE_METADATA/SOURCE_MANIFEST.json"))
            manifest_paths = {entry["path"] for entry in manifest["files"]}
            assert "source.cpp" in manifest_paths, "manifest omitted source.cpp"
            assert not any(
                path.startswith("build-a-test/")
                or path.startswith("cmake-build-debug/")
                or "installer/_package_stage" in path
                for path in manifest_paths
            ), "manifest contains generated build roots"
            revision = zf.read("Qiewer/SOURCE_REVISION.txt").decode("utf-8")
            assert "QIEWER_BUILD_ARTIFACTS_INCLUDED=NO" in revision, (
                "SOURCE_REVISION build-artifact declaration is inconsistent"
            )

    print("[PASS] pack_source content contract")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
