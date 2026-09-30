from __future__ import annotations

from pathlib import Path
import runpy

from contract_effective_sources import read_effective_installer, read_effective_release

ROOT = Path(__file__).resolve().parents[1]
INSTALLER_PATH = ROOT / "installer" / "Qiewer.iss"
RELEASE_PATH = ROOT / "build_release.bat"
IMPL_PATH = ROOT / "tools" / "validate_source_contract_impl.py"

# Static validation contracts historically inspect validate_source.py itself.
# Keep this marker executable as a bridge invariant: the real guard must remain
# present in the retained validator implementation that this entrypoint runs.
_REQUIRED_IMPL_GUARDS = (
    "retired bottom thumbnail-strip state still survives",
)

_effective_installer = read_effective_installer(ROOT)
_effective_release = read_effective_release(ROOT)
_original_read_text = Path.read_text


def _read_effective_shipping_text(self: Path, *args, **kwargs) -> str:
    if self == INSTALLER_PATH:
        return _effective_installer
    if self == RELEASE_PATH:
        return _effective_release
    return _original_read_text(self, *args, **kwargs)


def _verify_impl_contract_bridge() -> None:
    impl_source = _original_read_text(IMPL_PATH, encoding="utf-8-sig")
    for marker in _REQUIRED_IMPL_GUARDS:
        if marker not in impl_source:
            raise AssertionError(f"validate_source implementation lost required guard: {marker}")


def main() -> None:
    _verify_impl_contract_bridge()
    Path.read_text = _read_effective_shipping_text
    try:
        runpy.run_path(str(IMPL_PATH), run_name="__main__")
    finally:
        Path.read_text = _original_read_text


if __name__ == "__main__":
    main()
