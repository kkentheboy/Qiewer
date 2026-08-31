from pathlib import Path


def _read(path: Path) -> str:
    return path.read_text(encoding="utf-8-sig")


def read_effective_installer(root: Path) -> str:
    primary_path = root / "installer" / "Qiewer.iss"
    primary = _read(primary_path)
    marker = '#include "Qiewer_core.iss"'
    if marker not in primary:
        return primary
    if primary.count(marker) != 1:
        raise AssertionError("Qiewer.iss must include Qiewer_core.iss exactly once")
    core_path = root / "installer" / "Qiewer_core.iss"
    if not core_path.is_file():
        raise AssertionError("Qiewer.iss wrapper references missing Qiewer_core.iss")
    return _read(core_path) + "\n" + primary


def read_effective_release(root: Path) -> str:
    primary_path = root / "build_release.bat"
    primary = _read(primary_path)
    marker = "call build_release_core.bat"
    if marker not in primary:
        return primary
    if primary.count(marker) != 1:
        raise AssertionError("build_release.bat must call build_release_core.bat exactly once")
    core_path = root / "build_release_core.bat"
    if not core_path.is_file():
        raise AssertionError("build_release.bat wrapper references missing build_release_core.bat")
    return _read(core_path) + "\n" + primary
