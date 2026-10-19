from pathlib import Path
from contract_effective_sources import read_effective_installer

ROOT = Path(__file__).resolve().parents[1]
REG = (ROOT / "src/thumbnail_registration.cpp").read_text(encoding="utf-8-sig")
SHELL = (ROOT / "thumbnail/QiewerThumbnail.cpp").read_text(encoding="utf-8-sig")
RASTER = (ROOT / "tools" / "cmyk_thumbnail_fix" / "QiewerCmykThumbnail.cpp").read_text(encoding="utf-8-sig")
ISS = read_effective_installer(ROOT)
RASTER_INSTALL = (ROOT / "installer" / "qiewer-cmyk-thumbnail.ps1").read_text(encoding="utf-8-sig")
USER_CLEANUP = (ROOT / "installer" / "qiewer-shell-user-cleanup.ps1").read_text(encoding="utf-8-sig")

SHELL_CURRENT = "ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61"
SHELL_PREVIOUS = "C412FD39-2F40-4A0D-B091-924BAAA99289"
RASTER_CURRENT = "754A66FE-D13E-445B-BA7E-579086FF282B"
RASTER_PREVIOUS = "D6F91A44-DE6E-4D70-B1D4-B4B80BF42711"

for text in (REG, SHELL, ISS):
    assert SHELL_CURRENT in text
for text in (REG, RASTER, ISS, RASTER_INSTALL):
    assert RASTER_CURRENT in text
assert "0x754a66fe, 0xd13e, 0x445b" in RASTER

# Upgrade cleanup must retain the immediately previous generations so an
# already-loaded Explorer/surrogate cannot remain the registered route.
for old in (SHELL_PREVIOUS, RASTER_PREVIOUS):
    assert old in USER_CLEANUP
assert "RemoveLegacyCompareVerbs" in ISS
assert "-IncludeMachineClasses" in ISS
assert "RegDeleteKeyIncludingSubkeys" not in ISS
assert RASTER_PREVIOUS in RASTER_INSTALL
assert SHELL_PREVIOUS in REG and RASTER_PREVIOUS in REG

# Effective Qiewer ProgIDs must use the new generation at both machine and
# current-user layers; this avoids a per-user class shadow restoring old routes.
for progid in ("Qiewer.EXR", "Qiewer.HDR", "Qiewer.PIC"):
    assert progid in REG
for name in ("HdrProgIdName", "ExrProgIdName", "PicProgIdName"):
    assert f"HKCU, 'Software\\Classes\\' + {name}" in ISS

print("PASS: thumbnail CLSID generation upgrade contract")
