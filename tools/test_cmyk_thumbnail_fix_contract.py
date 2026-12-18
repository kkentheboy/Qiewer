from pathlib import Path
from contract_effective_sources import read_effective_installer, read_effective_release

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
build = (ROOT / "tools" / "vscode_build.bat").read_text(encoding="utf-8")
release = read_effective_release(ROOT)
bootstrap = (ROOT / "tools" / "bootstrap_deps.ps1").read_text(encoding="utf-8")
provider = (ROOT / "tools" / "cmyk_thumbnail_fix" / "QiewerCmykThumbnail.cpp").read_text(encoding="utf-8")
manual_install = (ROOT / "tools" / "cmyk_thumbnail_fix" / "install.ps1").read_text(encoding="utf-8")
manual_uninstall = (ROOT / "tools" / "cmyk_thumbnail_fix" / "uninstall.ps1").read_text(encoding="utf-8")
installer = read_effective_installer(ROOT)
integrated = (ROOT / "installer" / "qiewer-cmyk-thumbnail.ps1").read_text(encoding="utf-8")
shell_cleanup = (ROOT / "installer" / "qiewer-shell-user-cleanup.ps1").read_text(encoding="utf-8")
main = read_viewer_app_main_body(ROOT)

assert 'set(QIEWER_TINYEXR_VERSION "1.0.13")' in cmake
assert 'tinyexr/archive/refs/tags/v1.0.13.zip' in bootstrap
assert "add_library(QiewerCmykThumbnail SHARED" in cmake
assert "qiewer_tinyexr_miniz" in cmake
# Keep /WX globally; only the TinyEXR implementation TU may suppress MSVC C4702.
assert 'PROPERTIES COMPILE_OPTIONS "/wd4702"' in cmake
assert 'tools/cmyk_thumbnail_fix/QiewerCmykThumbnail.cpp' in cmake
assert 'target_compile_options(QiewerCmykThumbnail PRIVATE\n                /W4 /WX' in cmake
assert "src/jpeg_fast_decoder.cpp" in cmake
assert "FASTICC_HAVE_LIBJPEG=1" in cmake
assert 'if /I "%ACTION%"=="cmykthumb" goto :do_cmykthumb' in build
assert "QiewerCmykThumbnail" in release
assert "IThumbnailProvider" in provider and "IInitializeWithStream" in provider
assert "GUID_WICPixelFormat32bppCMYK" in provider
assert "CreateDecoderFromStream" in provider
assert "CreateColorTransformer" in provider
assert "IccProfileIsCmyk" in provider and "IccProfileIsRgb" in provider
assert "ConvertIccCmykToSrgb" in provider
assert "ConvertCmykFallback" in provider
assert "ValidateIccProfileBytes" in provider
assert "SafeDefaultCmykProfile" in provider
assert "RenderTiffThumbnail" in provider
assert "GetColorContexts" in provider and "IWICColorTransform" in provider
assert "RenderExrThumbnail" in provider and "LoadEXRFromMemory" in provider
assert "TryRenderExrEmbeddedPreview" in provider and 'name == "preview" && type == "preview"' in provider
assert "ParseEXRHeaderFromMemory" in provider and "kMaximumExrPixels" in provider
assert "LinearToSrgb" in provider and "WTSAT_ARGB" in provider

# The standalone maintenance path remains usable, but new users no longer need it.
for ext in (".gif", ".jpg", ".jpeg", ".jpe", ".jfif", ".tif", ".tiff", ".exr", ".hdr", ".pic", ".tga", ".pxr", ".iff", ".eps", ".svg"):
    assert ext in manual_install
assert "Previous${Prefix}Clsid" in manual_install and "Had${Prefix}Override" in manual_install
assert "Previous${Prefix}Clsid" in manual_uninstall and "Had${Prefix}Override" in manual_uninstall
assert "Previous${Prefix}Kind" in manual_install and "Previous${Prefix}Raw" in manual_install
assert "Previous${Prefix}Kind" in manual_uninstall and "Previous${Prefix}Raw" in manual_uninstall
assert "Stop-Process -Name explorer" not in manual_install and "Stop-Process -Name explorer" not in manual_uninstall

# The provider is part of the normal installer, independent of default-open tasks.
assert '#define CmykThumbnailProviderVersion "1.27.0"' in installer
assert '#define CmykThumbnailCacheRevision "27"' in installer
assert 'Source: "{#PackageStageDir}\\QiewerCmykThumbnail.dll"' in installer
assert 'Source: "qiewer-cmyk-thumbnail.ps1"' in installer
assert "InstallCmykThumbnailProvider" in installer
assert "UninstallCmykThumbnailProvider" in installer
assert "if not InstallCmykThumbnailProvider then Abort;" in installer
assert "if not UninstallCmykThumbnailProvider then begin" in installer
assert "RunModelThumbnailAction('ModelBind'" in installer
assert "RunModelThumbnailAction('ModelRestore'" in installer
assert "associate_jpg" not in installer[installer.index("function InstallCmykThumbnailProvider"):installer.index("function InstallThumbnailProvider")]

# 4.5.97 owns JPG aliases and TIFF; ordinary TIFF is still delegated by the provider.
# Normal installation never restarts Explorer.
assert "$Extensions = @('.gif', '.exr', '.hdr', '.pic', '.tga', '.svg', '.jpg', '.jpeg', '.jpe', '.jfif', '.tif', '.tiff')" in integrated
assert "$RetiredExtensions = @('.pxr', '.iff', '.eps')" in integrated
assert "Get-DirectHandlerPath" in integrated and "Get-SystemHandlerPath" in integrated
assert '"$Ext\\ShellEx\\$ThumbGuid"' in integrated
assert '"SystemFileAssociations\\$Ext\\ShellEx\\$ThumbGuid"' in integrated
assert "Test-RegistrationHealthy" in integrated
assert "$hadName = 'Had' + $Prefix + 'Override'" in integrated
assert "$previousName = 'Previous' + $Prefix + 'Clsid'" in integrated
assert "Previous' + $Prefix + 'Kind" in integrated and "Previous' + $Prefix + 'Raw" in integrated
assert "DoNotExpandEnvironmentNames" in integrated
assert "Save-HandlerBackup $backupKey 'Direct'" in integrated
assert "Save-HandlerBackup $backupKey 'System'" in integrated
assert "Restore-OneHandler" in integrated and "Restore-Handler" in integrated
assert "'ModelBind', 'ModelRestore'" in integrated
assert "function Invoke-ModelBind" in integrated and "function Invoke-ModelRestore" in integrated
assert "PreviousKind" in integrated and "PreviousRaw" in integrated
assert "Convert-ModelRegistryPath" in integrated
assert "Migrate-LegacyPerUserFix" in integrated and "QiewerCmykThumbnailFix" in integrated
for script in (integrated, manual_uninstall, shell_cleanup):
    assert "Remove-QiewerDefaultAndPruneEmptyHandler" in script
    assert "GetValueNames()" in script
    assert "DoNotExpandEnvironmentNames" in script
    assert "DeleteValue('', $false)" in script
assert "Remove-Item -LiteralPath $HandlerPath -Recurse" not in integrated
assert "Remove-Item -LiteralPath $Path -Recurse" not in manual_uninstall
assert "Remove-Item -LiteralPath $handlerPath -Recurse" not in shell_cleanup
assert "Remove-Item -LiteralPath $legacyGenericImageThumb -Recurse" not in shell_cleanup
assert "HKLM:\\Software\\Classes" in integrated
assert "CacheRevision" in integrated
assert "Stop-Process -Name explorer" not in integrated
assert "Start-Process explorer.exe" not in integrated
assert "without restarting Explorer" in integrated
assert "32EE21D9-8A61-4EE6-B5C4-A93CA1CB682F" in integrated
assert "754A66FE-D13E-445B-BA7E-579086FF282B" in provider
assert "1B35749A-E425-4093-A2B0-6105FA229688" in integrated
assert "941ABA94-C031-4E50-8A82-438105714A7A" in integrated
assert "D8E64B27-5C92-4B95-A4E7-31B4B7F8C6A2" in integrated

# Duplicate compare sources are visual-only state: both matching panes get the
# shared brand-light metadata HUD, without hashing or decoding again on the paint path.
assert "ComparePaneHasDuplicateSource" in main
assert "image.get() == otherImage.get()" in main
assert "SamePath(compareSession_.PanePath()[index], compareSession_.PanePath()[otherIndex])" in main
assert "PaletteColor(fasticc::UiPalette::kBrandLightFill, 0.98f)" in main
assert "fasticc::UiPalette::kBrandLightText : fasticc::UiPalette::kTextPrimary" in main

# Both package entry points must populate the private Inno input stage.
assert 'copy /y "%BUILD_DIR%\\%%F" "!PACKAGE_STAGE!\\%%F"' in build
assert 'copy /y "build\\QiewerCmykThumbnail.dll" "%PACKAGE_STAGE%\\QiewerCmykThumbnail.dll"' in release

# Native JPEG/TIFF behavior is preserved for non-CMYK files by delegating to
# Microsoft's Photo Thumbnail Provider; only CMYK/YCCK/Separated branches use
# Qiewer's color-managed decoder. Unsupported professional raster formats are
# handled locally from the exact Photoshop sample structures.
assert "RenderWindowsPhotoThumbnail" in provider and "kWindowsPhotoThumbnailClsid" in provider
assert "ReadStreamPrefix(stream_, 32768u, prefix)" in provider
assert "RenderWindowsPhotoThumbnail(stream_, cx, bitmap, alphaType)" in provider
assert "IsJpegCmykStream" in provider
assert "IsTiffCmykStream" in provider
assert "RenderCmykTiffThumbnail(IStream* sourceStream" in provider
assert "IsJpegCmyk" in provider and "IsTiffCmyk" in provider
assert "RenderTgaThumbnail" in provider and "RenderPxrThumbnail" in provider
assert "RenderIffThumbnail" in provider and "RenderEpsThumbnail" in provider
assert "ExtractTiffIccProfile" in provider and "34675u" in provider
assert "RenderSvgThumbnail" in provider and "CreateSvgDocument" in provider and "DrawSvgDocument" in provider
assert "D3D11CreateDevice" in provider and "D2D1_BITMAP_OPTIONS_CPU_READ" in provider
assert "d2d1" in cmake and "d3d11" in cmake and "dxgi" in cmake
assert "0xc5u && encoded[1] == 0xd0u" in provider
assert "ReadLe16(encoded.data() + 418u)" in provider
assert 'std::memcmp(encoded.data() + 8u, "ILBM", 4u)' in provider

print("Extended raster thumbnail installer contract: OK")
