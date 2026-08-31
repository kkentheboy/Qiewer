from __future__ import annotations

from pathlib import Path
import runpy

from contract_effective_sources import read_effective_installer, read_effective_release

ROOT = Path(__file__).resolve().parents[1]
INSTALLER_PATH = ROOT / "installer" / "Qiewer.iss"
RELEASE_PATH = ROOT / "build_release.bat"
IMPL_PATH = ROOT / "tools" / "validate_source_contract_impl.py"

_effective_installer = read_effective_installer(ROOT)
_effective_release = read_effective_release(ROOT)
_original_read_text = Path.read_text


def _read_effective_shipping_text(self: Path, *args, **kwargs) -> str:
    if self == INSTALLER_PATH:
        return _effective_installer
    if self == RELEASE_PATH:
        return _effective_release
    return _original_read_text(self, *args, **kwargs)


def main() -> None:
    Path.read_text = _read_effective_shipping_text
    try:
        runpy.run_path(str(IMPL_PATH), run_name="__main__")
    finally:
        Path.read_text = _original_read_text


if __name__ == "__main__":
    main()
