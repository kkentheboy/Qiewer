from pathlib import Path
from contract_effective_sources import read_effective_installer

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
REG = (ROOT / "src" / "thumbnail_registration.cpp").read_text(encoding="utf-8")
MAIN = read_viewer_app_main_body(ROOT)
ISS = read_effective_installer(ROOT)

required = (
    "CLSID_LocalThumbnailCache",
    "CLSID_ShellWindows",
    "WTS_FORCEEXTRACTION | WTS_SCALETOREQUESTEDSIZE",
    "kManagedExtensions",
    "SHCNE_UPDATEITEM",
    "visited < 4096u",
)
for token in required:
    assert token in REG, token
assert "--thumbnail-cache-refresh-open-folders" in MAIN
assert "--thumbnail-cache-refresh-open-folders" not in ISS
assert "RunQiewerThumbnailCommand('--thumbnail-takeover-all --no-shell-refresh'," in ISS
assert "Stop-Process" not in REG
assert "thumbcache_*.db" not in REG
print("PASS: open Explorer managed-thumbnail refresh stays explicit and does not block Setup")
