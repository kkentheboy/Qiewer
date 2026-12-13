from pathlib import Path
from generate_installer_registry_cleanup import derive_provider_version_defines


def _read(path: Path) -> str:
    return path.read_text(encoding="utf-8-sig")


def _expand_single_reference(primary: str, marker: str, referenced: str, owner: str) -> str:
    if marker not in primary:
        return primary
    if primary.count(marker) != 1:
        raise AssertionError(f"{owner} must reference its core exactly once")
    return primary.replace(marker, referenced, 1)


def read_effective_installer(root: Path) -> str:
    primary_path = root / "installer" / "Qiewer.iss"
    primary = _read(primary_path)
    marker = '#include "Qiewer_core.iss"'
    if marker not in primary:
        return primary
    core_path = root / "installer" / "Qiewer_core.iss"
    if not core_path.is_file():
        raise AssertionError("Qiewer.iss wrapper references missing Qiewer_core.iss")
    core = _read(core_path)
    core = _expand_single_reference(core, '#include "_package_stage\\thumbnail_provider_versions.iss"',
        derive_provider_version_defines(_read(root / "src/thumbnail_provider_versions.h")), "Qiewer_core.iss")
    return _expand_single_reference(primary, marker, core, "Qiewer.iss")


def read_effective_release(root: Path) -> str:
    primary_path = root / "build_release.bat"
    primary = _read(primary_path)
    marker = "call build_release_core.bat"
    if marker not in primary:
        return primary
    core_path = root / "build_release_core.bat"
    if not core_path.is_file():
        raise AssertionError("build_release.bat wrapper references missing build_release_core.bat")
    return _expand_single_reference(primary, marker, _read(core_path), "build_release.bat")
