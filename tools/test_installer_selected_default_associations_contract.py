from pathlib import Path
from contract_effective_sources import read_effective_installer


ROOT = Path(__file__).resolve().parents[1]
ISS = read_effective_installer(ROOT)
ASSOCIATIONS = (ROOT / "installer" / "qiewer-associations.ps1").read_text(
    encoding="utf-8-sig"
)


# Selecting a format is a real default-app choice, not only Open With discovery.
assert "勾选的格式将把 Qiewer 设为默认打开程序" in ISS
for source in (
    'Source: "qiewer-associations.ps1"',
    'Source: "..\\third_party\\PS-SFTA\\SFTA.ps1"',
    'Source: "..\\third_party\\PS-SFTA\\LICENSE"',
):
    assert source in ISS, source

assert "ApplySelectedUserChoiceAssociations" in ISS
assert "RestoreUserChoiceAssociations" in ISS
assert "ExrExtensions := '.exr'" in ISS
assert "RunUserChoiceAssociationAction('Apply', Parameters)" in ISS
assert "RunUserChoiceAssociationAction('Restore', '')" in ISS

post_install = ISS[ISS.index("procedure CurStepChanged"): ISS.index("function RestoreThumbnailHandlers")]
assert post_install.index("ConfigureSelectedCapabilities;") < post_install.index(
    "ApplySelectedUserChoiceAssociations"
)
assert post_install.index("ApplySelectedUserChoiceAssociations") < post_install.index(
    "InstallThumbnailProvider"
)

uninstall = ISS[ISS.index("procedure CurUninstallStepChanged"):]
assert uninstall.index("RestoreUserChoiceAssociations") < uninstall.index(
    "RegDeleteKeyIncludingSubkeys(HKLM, 'Software\\Qiewer')"
)

# The PowerShell action must prove the UserChoice write, roll back a partial
# apply, and preserve a newer third-party choice during upgrades/uninstall.
for token in (
    "Set-FTA -ProgId $ProgId -Extension $Extension -NoRefresh",
    "Association verification failed",
    "Association restore verification failed",
    "UserChoiceBackup",
    "Restore-SessionChoice",
    "Repair-LegacyBackup",
    "Test-QiewerProgId",
    "Upgrades must preserve that newer choice",
):
    assert token in ASSOCIATIONS, token

assert "catch {\n    # Non-fatal if protected" not in ASSOCIATIONS

print("PASS: selected installer formats become verified Windows UserChoice defaults")
