import re
from pathlib import Path

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
read = lambda path: (ROOT / path).read_text(encoding="utf-8-sig")

cmake = read("CMakeLists.txt")
version_iss = read("version.iss")
adapter = read("src/auto_optimize_restore_adapter.cpp")
runtime = read("src/restore_engine.cpp")
runtime_h = read("src/restore_engine.h")
sdk = read("third_party/restore_sdk/include/restore_sdk.h")
stage = read("tools/stage_restore_sdk_runtime.ps1")
settings = read("src/settings_persistence.cpp")
settings_h = read("src/settings.h")
main = read_viewer_app_main_body(ROOT)
release = read("build_release.bat")
release_core = read("build_release_core.bat")
installer = read("installer/Qiewer.iss")
installer_core = read("installer/Qiewer_core.iss")

version_match = re.search(r'#define\s+QiewerVersion\s+"([0-9]+\.[0-9]+\.[0-9]+)"', version_iss)
assert version_match, "version.iss QiewerVersion missing"
product_version = version_match.group(1)
assert f'set(QIEWER_VERSION "{product_version}")' in cmake
assert '#define RESTORE_SDK_ABI_MAJOR 1u' in sdk
assert '#define RESTORE_SDK_ABI_MINOR 1u' in sdk
assert "restore_context_process" in sdk and "restore_context_cancel" in sdk

for forbidden in [
    "restore::processImage",
    "restore::processProductionImage",
    "applySkinV13",
    "applyV93Residual",
    "quality10ConditionalGamut",
    "applyExternalWb",
]:
    assert forbidden not in runtime, forbidden
    assert forbidden not in adapter, forbidden

for required in [
    "LoadLibraryW",
    "restore_sdk.dll",
    "restore_sdk_abi_major",
    "restore_context_create",
    "restore_context_process",
    "RESTORE_BACKEND_AUTO",
    "RESTORE_PIXEL_FORMAT_BGR8",
    "QIEWER_RESTORE_SDK_DLL",
    "QIEWER_RESTORE_CASCADE_ROOT",
]:
    assert required in runtime, required

assert "restore_skin_v13.cpp" not in cmake
assert not (ROOT / "src/restore_skin_v13.cpp").exists()
assert not (ROOT / "src/restore_skin_v13.h").exists()

for required in [
    "BuildLegacyAutoOptimizePlan(source, plan, shouldCancel)",
    "FindVisibleRegion",
    "alphaThreshold",
    "visible.bounds",
    "Qiewer owns transparency semantics",
    'plan.mode = "restore_sdk_1_1"',
]:
    assert required in adapter, required

assert "luminanceStrength >= 0.999999f && colorStrength >= 0.999999f" in adapter
assert "exact official Restore SDK result" in adapter
assert "Preview may fail open to the exact source" in adapter
assert "result can never become cache/artifact eligible" in adapter
assert "result.degraded = true" in adapter
assert "RestoreSdkRunStatus::Cancelled" in adapter
assert "autoOptimizeStrength" not in settings_h
defaults_revision = re.search(r'DefaultsRevision", L"(\d+)"', settings)
assert defaults_revision and int(defaults_revision.group(1)) >= 530, "required default migrations must be retained"
assert "autoState.intent = fasticc::AutoOptimizeIntent{true, 0.80f, 1.0f, 1.0f};" in main
assert "autoState.strength = 0.80f;" in main
assert "autoState.luminanceStrength = 1.0f;" in main
assert "autoState.colorStrength = 1.0f;" in main

assert "f890af16dae6cee008c23e730e57a4d709ec0b2b" in stage
assert "restore_sdk_shared" in stage
assert "restore_runtime_manifest.txt" in stage
assert "restore_sdk_abi=1.1" in stage
assert "resource_sha256.$name" in stage
assert "copy_restore_runtime.ps1" in release and "copy_restore_runtime.ps1" in release_core
assert "opencv_haarcascades" in installer_core
assert "Get-FileHash" in read("tools/copy_restore_runtime.ps1")
# Exact-authority staging must use only Qiewer's bundled vendor source.
for required in [
    'third_party\\restore_sdk',
    'third_party\\xtl-0.8.0',
    'third_party\\xtensor-0.26.0',
    'UPSTREAM_AUTHORITY.txt',
    'FETCHCONTENT_FULLY_DISCONNECTED=ON',
]:
    assert required in stage, required
for forbidden in [
    "& git clone",
    "git -C $sourceRepo archive --format=zip",
    "Expand-Archive -LiteralPath $authorityArchive",
    'rev-parse "$AuthoritySha^{commit}"',
    "QIEWER_RESTORECOLOR_SOURCE",
]:
    assert forbidden not in stage, forbidden
assert 'QIEWER_OPENCV_VERSION "4.13.0"' in cmake

# Formal shipping is mandatory: release and installer must fail closed if the
# exact SDK runtime is not staged, while the historical complete build/package
# flows remain intact behind thin wrappers.
for required in [
    "stage_restore_sdk_runtime.ps1",
    "restore_sdk.dll",
    "restore_runtime_manifest.txt",
    "QIEWER_RESTORE_SDK_DLL",
    "QIEWER_RESTORE_CASCADE_ROOT",
    "build_release_core.bat",
    "opencv_world4130.dll",
    "haarcascade_frontalface_alt2.xml",
    "haarcascade_eye.xml",
]:
    assert required in release, required

for required in [
    "restore_sdk.dll",
    "restore_runtime_manifest.txt",
    "_package_stage",
    "haarcascade_frontalface_alt2.xml",
    "haarcascade_eye.xml",
    'include "Qiewer_core.iss"',
]:
    assert required in installer, required

# The retained core flows still own the established full Qiewer release and
# installer semantics; the wrappers may only add Restore authority staging.
assert "ctest" in release_core.lower()
assert "installer\\Qiewer.iss" in release_core
assert "opencv_world4130.dll" in release_core
assert "haarcascade_frontalface_alt2.xml" in release_core
assert "[Setup]" in installer_core and "[Files]" in installer_core
assert "QiewerPdfWorker.exe" in installer_core

print("qiewer formal restore sdk auto optimize contract OK")

assert '$<TARGET_FILE_DIR:Qiewer>/haarcascades' not in cmake
assert '$<TARGET_FILE_DIR:Qiewer>/opencv_haarcascades' in cmake
assert 'QiewerStageRestoreForViewer' in cmake
assert 'QiewerStageRestoreForViewer' in read("tools/vscode_build.bat")
assert '-VerifyOnly' in read("tools/dev_run.ps1")
