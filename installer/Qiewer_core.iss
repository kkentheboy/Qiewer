; Qiewer Windows installer
; Build from the project root with Inno Setup:
;   ISCC.exe installer\Qiewer.iss

#define MyAppId "{{9F7A3D93-5E7F-4B99-ABCE-2B7A4D7E2C36}}"
#define MyAppName "Qiewer"
#include "..\version.iss"
#define MyAppVersion QiewerVersion
#define MyAppPublisher "Qiewer"
#define MyAppExeName "Qiewer.exe"
#define ImageProgId "Qiewer.Image"
#define PsdProgId "Qiewer.PSD"
#define AiProgId "Qiewer.AI"
#define PdfProgId "Qiewer.PDF"
#define FbxProgId "Qiewer.FBX"
#define ObjProgId "Qiewer.OBJ"
#define StlProgId "Qiewer.STL"
#define GlbProgId "Qiewer.GLB"
#define GltfProgId "Qiewer.GLTF"
#define HdrProgId "Qiewer.HDR"
#define ExrProgId "Qiewer.EXR"
#define PicProgId "Qiewer.PIC"
#define IconHandlerClsid "{9D35BC11-E109-43B2-A212-DBB33846FE16}"
#define IconHandlerClsidInno "{{9D35BC11-E109-43B2-A212-DBB33846FE16}"
#define ModelThumbnailClsid "{6A6A0C84-D721-4A43-B3DA-412F7A549DB2}"
#define CompareDropClsid "{442C9D47-882F-4106-8CC1-8B0CA58D22F8}"
#define CompareDropClsidInno "{{442C9D47-882F-4106-8CC1-8B0CA58D22F8}"
#define FormatConversionDropClsid "{4B109C7B-E95F-4C82-9405-65EB6DBD64C1}"
#define FormatConversionDropClsidInno "{{4B109C7B-E95F-4C82-9405-65EB6DBD64C1}"
#define ExportImageDropClsid "{7E3B5D92-4C18-4A65-B3E1-9F42D8C105A3}"
#define ExportImageDropClsidInno "{{7E3B5D92-4C18-4A65-B3E1-9F42D8C105A3}"
#define PackageStageDir "_package_stage"
#define ShellProviderFileName "QiewerThumbnail_" + GetMD5OfFile(PackageStageDir + "\QiewerThumbnail.dll") + ".dll"
#define CmykThumbnailProviderVersion "1.26.0"
#define CmykThumbnailCacheRevision "26"
#define CmykThumbnailFileName "QiewerImageThumbnail_" + CmykThumbnailProviderVersion + ".dll"

[Setup]
AppId={#MyAppId}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\Qiewer
DisableProgramGroupPage=yes
DefaultGroupName={#MyAppName}
PrivilegesRequired=admin
UsePreviousTasks=no
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\dist
OutputBaseFilename=Qiewer_Setup_{#MyAppVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
SetupIconFile=..\resources\Qiewer.ico
UninstallDisplayIcon={app}\{#MyAppExeName},0
VersionInfoVersion={#MyAppVersion}.0
VersionInfoTextVersion={#MyAppVersion}
VersionInfoProductName={#MyAppName}
VersionInfoDescription=Qiewer 图片查看器
VersionInfoCopyright=Copyright (C) 2026 Qiewer
ChangesAssociations=yes
SetupLogging=yes
; Only Qiewer processes may be closed by Restart Manager.
; Explorer may keep old shell-extension DLLs loaded. The installer uses a content-hashed
; side-by-side DLL name, so upgrades never overwrite a mapped Explorer module.
CloseApplications=yes
CloseApplicationsFilter=Qiewer.exe,QiewerAiPreviewHost.exe,QiewerMediaWorker.exe,QiewerModelPreviewHost.exe,QiewerModelWorker.exe,QiewerPdfWorker.exe,QiewerRestoreWorker.exe,QiewerShellDropHost.exe
RestartApplications=no
RestartIfNeededByRun=no
DisableFinishedPage=no

[Files]
Source: "{#PackageStageDir}\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion
#ifexist "_package_stage\pdfium.dll"
Source: "{#PackageStageDir}\pdfium.dll"; DestDir: "{app}"; DestName: "pdfium.dll"; Flags: ignoreversion
#else
#error Qiewer AI element editing requires installer\_package_stage\pdfium.dll. Run the package/release task first.
#endif
#ifexist "_package_stage\libraw.dll"
Source: "{#PackageStageDir}\libraw.dll"; DestDir: "{app}"; DestName: "libraw.dll"; Flags: ignoreversion
#else
#error Qiewer requires installer\_package_stage\libraw.dll. Run the package/release task before compiling the installer.
#endif
#ifexist "_package_stage\libzstd.dll"
Source: "{#PackageStageDir}\libzstd.dll"; DestDir: "{app}"; DestName: "libzstd.dll"; Flags: ignoreversion
#else
#error Qiewer Illustrator private-vector recovery requires installer\_package_stage\libzstd.dll. Run the package/release task first.
#endif
#ifexist "_package_stage\opencv_world4130.dll"
Source: "{#PackageStageDir}\opencv_world4130.dll"; DestDir: "{app}"; DestName: "opencv_world4130.dll"; Flags: ignoreversion
#else
#error Qiewer Auto Optimize requires installer\_package_stage\opencv_world4130.dll. Run the package/release task first.
#endif
Source: "{#PackageStageDir}\haarcascades\haarcascade_frontalface_alt2.xml"; DestDir: "{app}\haarcascades"; Flags: ignoreversion
Source: "{#PackageStageDir}\haarcascades\haarcascade_eye.xml"; DestDir: "{app}\haarcascades"; Flags: ignoreversion
Source: "{#PackageStageDir}\QiewerThumbnail.dll"; DestDir: "{app}"; DestName: "{#ShellProviderFileName}"; Flags: onlyifdoesntexist uninsrestartdelete
Source: "{#PackageStageDir}\QiewerCmykThumbnail.dll"; DestDir: "{app}"; DestName: "{#CmykThumbnailFileName}"; Flags: onlyifdoesntexist uninsrestartdelete
Source: "{#PackageStageDir}\QiewerAiPreviewHost.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#PackageStageDir}\QiewerMediaWorker.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#PackageStageDir}\QiewerModelPreviewHost.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#PackageStageDir}\QiewerModelWorker.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#PackageStageDir}\QiewerPdfWorker.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#PackageStageDir}\QiewerRestoreWorker.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#PackageStageDir}\QiewerShellDropHost.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "qiewer-shell-user-cleanup.ps1"; DestDir: "{app}\association"; Flags: ignoreversion
Source: "qiewer-registry-key.ps1"; DestDir: "{app}\association"; Flags: ignoreversion
Source: "_package_stage\qiewer-owned-registry-values.json"; DestDir: "{app}\association"; Flags: ignoreversion
Source: "qiewer-cmyk-thumbnail.ps1"; DestDir: "{app}\association"; Flags: ignoreversion
Source: "qiewer-associations.ps1"; DestDir: "{app}\association"; Flags: ignoreversion
Source: "..\third_party\PS-SFTA\SFTA.ps1"; DestDir: "{app}\association"; Flags: ignoreversion
Source: "..\third_party\PS-SFTA\LICENSE"; DestDir: "{app}\association"; DestName: "PS-SFTA-LICENSE.txt"; Flags: ignoreversion

; No [Icons] section: the installer intentionally creates no desktop shortcut.

[Messages]
WizardSelectTasks=选择关联格式
SelectTasksDesc=勾选的格式将把 Qiewer 设为默认打开程序；未勾选格式保持不变。
SelectTasksLabel2=
FinishedHeadingLabel=安装完成
FinishedLabelNoIcons=Qiewer 已安装到你的电脑。
ClickFinish=点击“完成”关闭安装向导。
ButtonFinish=完成(&F)

[Tasks]
Name: "associate_jpg"; Description: "JPG / JPEG（含 JPE、JFIF）";
Name: "associate_png"; Description: "PNG";
Name: "associate_webp"; Description: "WEBP";
Name: "associate_bmp"; Description: "BMP（含 DIB、RLE）";
Name: "associate_gif"; Description: "GIF";
Name: "associate_tiff"; Description: "TIFF（含 TIF）";
Name: "associate_heic"; Description: "HEIC / HEIF";
Name: "associate_avif"; Description: "AVIF";
Name: "associate_jxr"; Description: "JXR / WDP / HDP";
Name: "associate_ico"; Description: "ICO";

[Registry]
; The ProgIDs are owned by this installer and are removed as a whole on uninstall.
; Microsoft's Icon Handler contract requires the owning ProgID DefaultIcon to be %1.
; This is not a global image-file icon override: Applications\Qiewer.exe keeps its
; Qiewer.exe icon, while the per-file IconHandler supplies the neutral system image glyph.
Root: HKLM; Subkey: "Software\Classes\{#ImageProgId}"; ValueType: string; ValueName: ""; ValueData: "Qiewer 图片"
Root: HKLM; Subkey: "Software\Classes\{#ImageProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"
Root: HKLM; Subkey: "Software\Classes\{#ImageProgId}\ShellEx\IconHandler"; ValueType: string; ValueName: ""; ValueData: "{#IconHandlerClsidInno}"
Root: HKLM; Subkey: "Software\Classes\{#ImageProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\{#PsdProgId}"; ValueType: string; ValueName: ""; ValueData: "Qiewer PSD 文件"
Root: HKLM; Subkey: "Software\Classes\{#PsdProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"
Root: HKLM; Subkey: "Software\Classes\{#PsdProgId}\ShellEx\IconHandler"; ValueType: string; ValueName: ""; ValueData: "{#IconHandlerClsidInno}"
Root: HKLM; Subkey: "Software\Classes\{#PsdProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\{#AiProgId}"; ValueType: string; ValueName: ""; ValueData: "Qiewer AI 文件"
Root: HKLM; Subkey: "Software\Classes\{#AiProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"
Root: HKLM; Subkey: "Software\Classes\{#AiProgId}\ShellEx\IconHandler"; ValueType: string; ValueName: ""; ValueData: "{#IconHandlerClsidInno}"
Root: HKLM; Subkey: "Software\Classes\{#AiProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\{#PdfProgId}"; ValueType: string; ValueName: ""; ValueData: "Qiewer PDF 文档"
Root: HKLM; Subkey: "Software\Classes\{#PdfProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"
Root: HKLM; Subkey: "Software\Classes\{#PdfProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""

; Advanced-preview formats deliberately use their own ProgIDs. Model ProgIDs get
; Qiewer's out-of-process actual-model Thumbnail Handler, while
; HDR/EXR/PIC keep their existing image thumbnail providers. None of these ProgIDs use
; Qiewer.Image's generic IconHandler, so file association does not turn them into the
; Qiewer application icon. DefaultIcon=%1 remains the icon fallback for small views.
Root: HKLM; Subkey: "Software\Classes\{#FbxProgId}"; ValueType: string; ValueName: ""; ValueData: "Qiewer FBX 模型"
Root: HKLM; Subkey: "Software\Classes\{#FbxProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"
Root: HKLM; Subkey: "Software\Classes\{#FbxProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\{#ObjProgId}"; ValueType: string; ValueName: ""; ValueData: "Qiewer OBJ 模型"
Root: HKLM; Subkey: "Software\Classes\{#ObjProgId}"; ValueType: string; ValueName: "TypeOverlay"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\{#ObjProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"
Root: HKLM; Subkey: "Software\Classes\{#ObjProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\{#StlProgId}"; ValueType: string; ValueName: ""; ValueData: "Qiewer STL 模型"
Root: HKLM; Subkey: "Software\Classes\{#StlProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"
Root: HKLM; Subkey: "Software\Classes\{#StlProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\{#GlbProgId}"; ValueType: string; ValueName: ""; ValueData: "Qiewer GLB 模型"
Root: HKLM; Subkey: "Software\Classes\{#GlbProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"
Root: HKLM; Subkey: "Software\Classes\{#GlbProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\{#GltfProgId}"; ValueType: string; ValueName: ""; ValueData: "Qiewer GLTF 模型"
Root: HKLM; Subkey: "Software\Classes\{#GltfProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"
Root: HKLM; Subkey: "Software\Classes\{#GltfProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\{#HdrProgId}"; ValueType: string; ValueName: ""; ValueData: "Qiewer HDR 图像"
Root: HKLM; Subkey: "Software\Classes\{#HdrProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"
Root: HKLM; Subkey: "Software\Classes\{#HdrProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\{#ExrProgId}"; ValueType: string; ValueName: ""; ValueData: "Qiewer EXR 图像"
Root: HKLM; Subkey: "Software\Classes\{#ExrProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"
Root: HKLM; Subkey: "Software\Classes\{#ExrProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\{#PicProgId}"; ValueType: string; ValueName: ""; ValueData: "Qiewer HDR PIC 图像"
Root: HKLM; Subkey: "Software\Classes\{#PicProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "%1"
Root: HKLM; Subkey: "Software\Classes\{#PicProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""

; Give Open with a stable short display name instead of relying on cached EXE metadata.
Root: HKLM; Subkey: "Software\Classes\Applications\{#MyAppExeName}"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "Qiewer"
Root: HKLM; Subkey: "Software\Classes\Applications\{#MyAppExeName}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\Applications\{#MyAppExeName}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Qiewer"; ValueType: string; ValueName: "ShellProviderPath"; ValueData: "{app}\{#ShellProviderFileName}"
Root: HKLM; Subkey: "Software\Qiewer"; ValueType: string; ValueName: "RasterThumbnailProviderPath"; ValueData: "{app}\{#CmykThumbnailFileName}"

; Explorer format conversion verb. Keep the historical QiewerQuickCompress key so upgrades and owned-value cleanup retain the same path.
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpg\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpg\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpg\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpg\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpg\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpeg\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpeg\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpeg\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpeg\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpeg\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpe\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpe\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpe\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpe\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpe\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jfif\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jfif\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jfif\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jfif\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jfif\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.png\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.png\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.png\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.png\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.png\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.webp\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.webp\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.webp\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.webp\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.webp\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bmp\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bmp\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bmp\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bmp\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bmp\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dib\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dib\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dib\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dib\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dib\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rle\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rle\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rle\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rle\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rle\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tif\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tif\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tif\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tif\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tif\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tiff\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tiff\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tiff\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tiff\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tiff\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heic\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heic\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heic\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heic\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heic\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heif\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heif\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heif\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heif\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heif\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.avif\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.avif\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.avif\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.avif\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.avif\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jxr\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jxr\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jxr\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jxr\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jxr\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.wdp\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.wdp\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.wdp\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.wdp\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.wdp\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdp\shell\QiewerQuickCompress"; ValueType: string; ValueName: ""; ValueData: "使用 Qiewer 格式转换"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdp\shell\QiewerQuickCompress"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdp\shell\QiewerQuickCompress\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#FormatConversionDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdp\shell\QiewerQuickCompress"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdp\shell\QiewerQuickCompress\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --quick-compress ""%1"""

; Keep the Qiewer pair adjacent in the normal static-verb group. Canonical open
; remains first; Position=Top would detach QiewerOpen from image export.
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psd\shell"; ValueType: string; ValueName: ""; ValueData: "open,edit,QiewerOpen,QiewerExportImage"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psb\shell"; ValueType: string; ValueName: ""; ValueData: "open,edit,QiewerOpen,QiewerExportImage"

; PSD/PSB/AI/RAW unified image export verb. Uses its explicit ExportImage
; DropTarget COM class and keeps the command available for multi-selection through the Player model.
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psd\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psd\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psd\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psd\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psd\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psb\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psb\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psb\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psb\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psb\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ai\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ai\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ai\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ai\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ai\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.3fr\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.3fr\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.3fr\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.3fr\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.3fr\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ari\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ari\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ari\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ari\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ari\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.arw\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.arw\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.arw\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.arw\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.arw\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bay\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bay\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bay\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bay\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bay\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr2\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr2\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr2\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr2\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr2\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr3\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr3\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr3\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr3\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr3\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.crw\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.crw\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.crw\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.crw\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.crw\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dcr\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dcr\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dcr\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dcr\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dcr\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dng\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dng\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dng\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dng\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dng\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.erf\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.erf\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.erf\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.erf\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.erf\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fff\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fff\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fff\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fff\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fff\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gpr\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gpr\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gpr\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gpr\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gpr\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.iiq\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.iiq\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.iiq\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.iiq\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.iiq\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.k25\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.k25\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.k25\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.k25\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.k25\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.kdc\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.kdc\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.kdc\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.kdc\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.kdc\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mef\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mef\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mef\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mef\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mef\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mos\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mos\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mos\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mos\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mos\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mrw\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mrw\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mrw\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mrw\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mrw\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nef\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nef\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nef\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nef\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nef\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nrw\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nrw\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nrw\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nrw\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nrw\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.orf\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.orf\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.orf\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.orf\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.orf\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pef\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pef\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pef\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pef\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pef\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raf\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raf\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raf\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raf\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raf\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raw\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raw\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raw\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raw\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raw\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rw2\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rw2\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rw2\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rw2\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rw2\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rwl\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rwl\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rwl\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rwl\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rwl\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.sr2\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.sr2\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.sr2\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.sr2\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.sr2\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srf\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srf\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srf\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srf\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srf\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srw\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srw\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srw\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srw\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srw\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.x3f\shell\QiewerExportImage"; ValueType: string; ValueName: ""; ValueData: "导出图片"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.x3f\shell\QiewerExportImage"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.x3f\shell\QiewerExportImage\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#ExportImageDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.x3f\shell\QiewerExportImage"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.x3f\shell\QiewerExportImage\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" --export-image ""%1"""

; Unified Open verb: a single selection browses normally; a multi-selection uses the existing Compare session.
; Keep the selection transport on the same static QiewerOpen verb so Explorer presents only one Qiewer action.
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpg\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpg\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpeg\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpeg\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpe\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpe\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jfif\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jfif\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.png\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.png\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.webp\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.webp\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bmp\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bmp\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dib\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dib\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rle\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rle\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tif\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tif\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tiff\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tiff\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heic\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heic\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heif\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heif\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.avif\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.avif\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jxr\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jxr\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.wdp\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.wdp\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdp\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdp\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ico\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ico\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psd\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psd\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psb\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psb\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.3fr\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.3fr\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ari\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ari\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.arw\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.arw\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bay\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bay\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr2\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr2\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr3\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr3\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.crw\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.crw\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dcr\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dcr\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dng\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dng\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.erf\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.erf\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fff\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fff\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gpr\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gpr\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.iiq\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.iiq\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.k25\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.k25\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.kdc\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.kdc\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mef\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mef\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mos\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mos\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mrw\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mrw\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nef\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nef\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nrw\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nrw\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.orf\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.orf\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pef\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pef\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raf\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raf\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raw\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raw\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rw2\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rw2\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rwl\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rwl\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.sr2\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.sr2\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srf\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srf\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srw\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srw\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.x3f\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.x3f\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ai\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ai\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dds\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dds\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.exr\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.exr\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fbx\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fbx\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gif\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gif\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.glb\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.glb\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gltf\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gltf\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdr\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdr\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.obj\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.obj\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pdf\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pdf\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pic\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pic\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.stl\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.stl\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.svg\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.svg\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tga\shell\QiewerOpen"; ValueType: string; ValueName: "MultiSelectModel"; ValueData: "Player"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tga\shell\QiewerOpen\DropTarget"; ValueType: string; ValueName: "Clsid"; ValueData: "{#CompareDropClsidInno}"
; These entries make Qiewer available in Open with without changing defaults.
Root: HKLM; Subkey: "Software\Classes\.bmp\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.dib\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.rle\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.jpg\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.jpeg\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.jpe\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.jfif\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.png\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.gif\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.tif\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.tiff\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.webp\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.heic\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.heif\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.avif\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.jxr\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.wdp\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.hdp\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.ico\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.svg\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.dds\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.tga\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.3fr\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.ari\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.arw\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.bay\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.cr2\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.cr3\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.crw\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.dcr\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.dng\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.erf\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.fff\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.gpr\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.iiq\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.k25\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.kdc\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.mef\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.mos\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.mrw\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.nef\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.nrw\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.orf\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.pef\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.raf\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.raw\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.rw2\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.rwl\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.sr2\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.srf\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.srw\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.x3f\OpenWithProgids"; ValueType: string; ValueName: "{#ImageProgId}"; ValueData: ""

; PSD and AI are available to Open with, but never become defaults here.
Root: HKLM; Subkey: "Software\Classes\.psd\OpenWithProgids"; ValueType: string; ValueName: "{#PsdProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.psb\OpenWithProgids"; ValueType: string; ValueName: "{#PsdProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.ai\OpenWithProgids"; ValueType: string; ValueName: "{#AiProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.fbx\OpenWithProgids"; ValueType: string; ValueName: "{#FbxProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.obj\OpenWithProgids"; ValueType: string; ValueName: "{#ObjProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.stl\OpenWithProgids"; ValueType: string; ValueName: "{#StlProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.glb\OpenWithProgids"; ValueType: string; ValueName: "{#GlbProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.gltf\OpenWithProgids"; ValueType: string; ValueName: "{#GltfProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.hdr\OpenWithProgids"; ValueType: string; ValueName: "{#HdrProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.exr\OpenWithProgids"; ValueType: string; ValueName: "{#ExrProgId}"; ValueData: ""
Root: HKLM; Subkey: "Software\Classes\.pic\OpenWithProgids"; ValueType: string; ValueName: "{#PicProgId}"; ValueData: ""

; Extension-level verbs remain visible even when another program is the default.
; Keep this list aligned with IsImageExtension + PreviewCore browse formats + PDF.
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.3fr\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.3fr\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.3fr\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ari\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ari\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ari\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.arw\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.arw\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.arw\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bay\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bay\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bay\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr2\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr2\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr2\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr3\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr3\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.cr3\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.crw\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.crw\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.crw\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dcr\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dcr\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dcr\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dng\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dng\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dng\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.erf\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.erf\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.erf\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fff\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fff\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fff\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gpr\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gpr\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gpr\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.iiq\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.iiq\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.iiq\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.k25\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.k25\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.k25\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.kdc\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.kdc\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.kdc\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mef\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mef\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mef\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mos\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mos\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mos\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mrw\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mrw\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.mrw\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nef\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nef\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nef\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nrw\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nrw\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.nrw\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.orf\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.orf\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.orf\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pef\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pef\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pef\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raf\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raf\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raf\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raw\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raw\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.raw\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rw2\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rw2\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rw2\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rwl\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rwl\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rwl\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.sr2\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.sr2\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.sr2\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srf\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srf\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srf\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srw\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srw\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.srw\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.x3f\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.x3f\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.x3f\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bmp\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bmp\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.bmp\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dib\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dib\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dib\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rle\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rle\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.rle\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpg\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpg\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpg\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpeg\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpeg\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpeg\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpe\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpe\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jpe\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jfif\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jfif\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jfif\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.png\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.png\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.png\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gif\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gif\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gif\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tif\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tif\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tif\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tiff\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tiff\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tiff\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.wdp\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.wdp\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.wdp\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jxr\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jxr\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.jxr\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdp\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdp\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdp\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ico\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ico\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ico\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.webp\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.webp\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.webp\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heic\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heic\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heic\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heif\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heif\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.heif\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.avif\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.avif\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.avif\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.svg\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.svg\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.svg\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psd\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psd\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psd\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psb\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psb\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.psb\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ai\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ai\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.ai\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fbx\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fbx\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.fbx\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.obj\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.obj\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.obj\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.stl\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.stl\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.stl\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.glb\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.glb\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.glb\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gltf\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gltf\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.gltf\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.exr\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.exr\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.exr\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdr\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdr\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.hdr\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pic\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pic\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pic\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tga\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tga\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.tga\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dds\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dds\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.dds\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pdf\shell\QiewerOpen"; ValueType: string; ValueName: ""; ValueData: "用 Qiewer 打开"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pdf\shell\QiewerOpen"; ValueType: string; ValueName: "Icon"; ValueData: "{app}\{#MyAppExeName},0"
Root: HKLM; Subkey: "Software\Classes\SystemFileAssociations\.pdf\shell\QiewerOpen\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""

; Register Qiewer in Default Apps without selecting any default extension.
Root: HKLM; Subkey: "Software\RegisteredApplications"; ValueType: string; ValueName: "Qiewer"; ValueData: "Software\Qiewer\Capabilities"
Root: HKLM; Subkey: "Software\Qiewer\Capabilities"; ValueType: string; ValueName: "ApplicationName"; ValueData: "Qiewer"
Root: HKLM; Subkey: "Software\Qiewer\Capabilities"; ValueType: string; ValueName: "ApplicationDescription"; ValueData: "Qiewer 图片查看器"
Root: HKLM; Subkey: "Software\Qiewer"
Root: HKLM; Subkey: "Software\Qiewer\InstallState"; ValueType: string; ValueName: "InstalledVersion"; ValueData: "{#MyAppVersion}"

[Code]
// Format selection advertises Qiewer and makes it the current Windows default.
// The original per-user choices are backed up once and restored on uninstall
// only while Qiewer still owns the corresponding UserChoice.

const
  ImageProgIdName = '{#ImageProgId}';
  PsdProgIdName = '{#PsdProgId}';
  AiProgIdName = '{#AiProgId}';
  PdfProgIdName = '{#PdfProgId}';
  FbxProgIdName = '{#FbxProgId}';
  ObjProgIdName = '{#ObjProgId}';
  StlProgIdName = '{#StlProgId}';
  GlbProgIdName = '{#GlbProgId}';
  GltfProgIdName = '{#GltfProgId}';
  HdrProgIdName = '{#HdrProgId}';
  ExrProgIdName = '{#ExrProgId}';
  PicProgIdName = '{#PicProgId}';
  ModelThumbnailClsidName = '{#ModelThumbnailClsid}';
  ShellThumbnailClsidName = '{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}';
  CmykThumbnailClsidName = '{754A66FE-D13E-445B-BA7E-579086FF282B}';
  ThumbnailHandlerGuid = '{E357FCCD-A995-4576-B01F-234630154E96}';

var
  DefaultFormatsFrame: TBevel;
  OptionalFormatsFrame: TBevel;
  ModelSeparator: TBevel;
  HdrSeparator: TBevel;
  DocumentSeparator: TBevel;
  DefaultFormatsLabel: TNewStaticText;
  OptionalFormatsLabel: TNewStaticText;
  CommonFormatsLabel: TNewStaticText;
  ModelFormatsLabel: TNewStaticText;
  ProfessionalFormatsLabel: TNewStaticText;
  HdrFormatsLabel: TNewStaticText;
  DocumentFormatsLabel: TNewStaticText;
  CommonTaskChecks: array[0..9] of TNewCheckBox;
  ModelTaskCheck: TNewCheckBox;
  ProfessionalTaskChecks: array[0..3] of TNewCheckBox;
  HdrTaskCheck: TNewCheckBox;
  DocumentTaskCheck: TNewCheckBox;

function InitializeSetup(): Boolean;
begin
  { Allow repair/reinstall with the same version number. }
  Result := True;
end;

function CreateFormatCheckBox(const Caption: String; Left: Integer;
  Top: Integer; Width: Integer; Checked: Boolean): TNewCheckBox;
begin
  Result := TNewCheckBox.Create(WizardForm);
  Result.Parent := WizardForm.SelectTasksPage;
  Result.Caption := Caption;
  Result.Checked := Checked;
  Result.SetBounds(Left, Top, Width, ScaleY(20));
end;

procedure InitializeWizard;
var
  ContentLeft: Integer;
  ContentTop: Integer;
  ContentWidth: Integer;
  ColumnGap: Integer;
  ColumnWidth: Integer;
  InnerPad: Integer;
  InnerWidth: Integer;
  SubColumnGap: Integer;
  SubColumnWidth: Integer;
  LeftInner: Integer;
  LeftColumn2: Integer;
  RightColumn: Integer;
  RightInner: Integer;
  CheckTop: Integer;
  CheckRowGap: Integer;
  ModelLabelTop: Integer;
  HdrLabelTop: Integer;
  DocumentLabelTop: Integer;
begin
  { Keep the built-in task page, but replace its roomy list with a compact grid. }
  WizardForm.SelectTasksLabel.Visible := False;
  WizardForm.TasksList.Visible := False;

  ContentLeft := WizardForm.TasksList.Left;
  ContentTop := WizardForm.SelectTasksLabel.Top;
  if ContentTop < ScaleY(4) then
    ContentTop := ScaleY(4);
  ContentWidth := WizardForm.TasksList.Width;
  ColumnGap := ScaleX(18);
  ColumnWidth := (ContentWidth - ColumnGap) div 2;
  RightColumn := ContentLeft + ColumnWidth + ColumnGap;
  InnerPad := ScaleX(10);
  InnerWidth := ColumnWidth - InnerPad * 2;
  LeftInner := ContentLeft + InnerPad;
  RightInner := RightColumn + InnerPad;
  SubColumnGap := ScaleX(10);
  SubColumnWidth := (InnerWidth - SubColumnGap) div 2;
  LeftColumn2 := LeftInner + SubColumnWidth + SubColumnGap;
  CheckRowGap := ScaleY(24);

  DefaultFormatsFrame := TBevel.Create(WizardForm);
  DefaultFormatsFrame.Parent := WizardForm.SelectTasksPage;
  DefaultFormatsFrame.Shape := bsFrame;
  DefaultFormatsFrame.SetBounds(ContentLeft, ContentTop + ScaleY(22),
    ColumnWidth, ScaleY(280));

  OptionalFormatsFrame := TBevel.Create(WizardForm);
  OptionalFormatsFrame.Parent := WizardForm.SelectTasksPage;
  OptionalFormatsFrame.Shape := bsFrame;
  OptionalFormatsFrame.SetBounds(RightColumn, ContentTop + ScaleY(22),
    ColumnWidth, ScaleY(280));

  DefaultFormatsLabel := TNewStaticText.Create(WizardForm);
  DefaultFormatsLabel.Parent := WizardForm.SelectTasksPage;
  DefaultFormatsLabel.Caption := '常用格式';
  DefaultFormatsLabel.Font.Style := [fsBold];
  DefaultFormatsLabel.SetBounds(ContentLeft, ContentTop, ColumnWidth, ScaleY(18));

  OptionalFormatsLabel := TNewStaticText.Create(WizardForm);
  OptionalFormatsLabel.Parent := WizardForm.SelectTasksPage;
  OptionalFormatsLabel.Caption := '其他格式';
  OptionalFormatsLabel.Font.Style := [fsBold];
  OptionalFormatsLabel.SetBounds(RightColumn, ContentTop, ColumnWidth, ScaleY(18));

  CommonFormatsLabel := TNewStaticText.Create(WizardForm);
  CommonFormatsLabel.Parent := WizardForm.SelectTasksPage;
  CommonFormatsLabel.Caption := '常用图片';
  CommonFormatsLabel.SetBounds(LeftInner, ContentTop + ScaleY(32),
    InnerWidth, ScaleY(18));

  CheckTop := ContentTop + ScaleY(52);
  CommonTaskChecks[0] := CreateFormatCheckBox('JPG / JPEG', LeftInner,
    CheckTop, SubColumnWidth, True);
  CommonTaskChecks[1] := CreateFormatCheckBox('PNG', LeftColumn2,
    CheckTop, SubColumnWidth, True);
  CommonTaskChecks[2] := CreateFormatCheckBox('WEBP', LeftInner,
    CheckTop + CheckRowGap, SubColumnWidth, True);
  CommonTaskChecks[3] := CreateFormatCheckBox('BMP', LeftColumn2,
    CheckTop + CheckRowGap, SubColumnWidth, True);
  CommonTaskChecks[4] := CreateFormatCheckBox('GIF', LeftInner,
    CheckTop + CheckRowGap * 2, SubColumnWidth, True);
  CommonTaskChecks[5] := CreateFormatCheckBox('TIFF', LeftColumn2,
    CheckTop + CheckRowGap * 2, SubColumnWidth, True);
  CommonTaskChecks[6] := CreateFormatCheckBox('HEIC / HEIF', LeftInner,
    CheckTop + CheckRowGap * 3, SubColumnWidth, True);
  CommonTaskChecks[7] := CreateFormatCheckBox('AVIF', LeftColumn2,
    CheckTop + CheckRowGap * 3, SubColumnWidth, True);
  CommonTaskChecks[8] := CreateFormatCheckBox('JXR / WDP / HDP', LeftInner,
    CheckTop + CheckRowGap * 4, SubColumnWidth, True);
  CommonTaskChecks[9] := CreateFormatCheckBox('ICO / SVG', LeftColumn2,
    CheckTop + CheckRowGap * 4, SubColumnWidth, True);

  ModelLabelTop := CheckTop + CheckRowGap * 5 + ScaleY(8);

  ModelSeparator := TBevel.Create(WizardForm);
  ModelSeparator.Parent := WizardForm.SelectTasksPage;
  ModelSeparator.Shape := bsTopLine;
  ModelSeparator.SetBounds(LeftInner, ModelLabelTop - ScaleY(8),
    InnerWidth, ScaleY(2));

  ModelFormatsLabel := TNewStaticText.Create(WizardForm);
  ModelFormatsLabel.Parent := WizardForm.SelectTasksPage;
  ModelFormatsLabel.Caption := '3D 模型';
  ModelFormatsLabel.SetBounds(LeftInner, ModelLabelTop,
    InnerWidth, ScaleY(18));

  ModelTaskCheck := CreateFormatCheckBox('FBX / OBJ / STL / GLB / GLTF',
    LeftInner, ModelLabelTop + ScaleY(24), InnerWidth, True);

  HdrLabelTop := ModelLabelTop + ScaleY(62);
  HdrSeparator := TBevel.Create(WizardForm);
  HdrSeparator.Parent := WizardForm.SelectTasksPage;
  HdrSeparator.Shape := bsTopLine;
  HdrSeparator.SetBounds(LeftInner, HdrLabelTop - ScaleY(8),
    InnerWidth, ScaleY(2));

  HdrFormatsLabel := TNewStaticText.Create(WizardForm);
  HdrFormatsLabel.Parent := WizardForm.SelectTasksPage;
  HdrFormatsLabel.Caption := '高动态图像';
  HdrFormatsLabel.SetBounds(LeftInner,
    HdrLabelTop, InnerWidth, ScaleY(18));

  HdrTaskCheck := CreateFormatCheckBox('HDR / PIC', LeftInner,
    HdrLabelTop + ScaleY(24), InnerWidth, True);

  ProfessionalFormatsLabel := TNewStaticText.Create(WizardForm);
  ProfessionalFormatsLabel.Parent := WizardForm.SelectTasksPage;
  ProfessionalFormatsLabel.Caption := '专业图像';
  ProfessionalFormatsLabel.SetBounds(RightInner,
    ContentTop + ScaleY(32), InnerWidth, ScaleY(18));

  ProfessionalTaskChecks[0] := CreateFormatCheckBox('PSD / PSB', RightInner,
    CheckTop, InnerWidth, False);
  ProfessionalTaskChecks[1] := CreateFormatCheckBox('AI', RightInner,
    CheckTop + CheckRowGap, InnerWidth, False);
  ProfessionalTaskChecks[2] := CreateFormatCheckBox('EXR', RightInner,
    CheckTop + CheckRowGap * 2, InnerWidth, False);
  ProfessionalTaskChecks[3] := CreateFormatCheckBox(
    'RAW（3FR、ARW、CR2、CR3、DNG、NEF…）', RightInner,
    CheckTop + CheckRowGap * 3, InnerWidth, False);
  DocumentLabelTop := CheckTop + CheckRowGap * 4 + ScaleY(10);
  DocumentSeparator := TBevel.Create(WizardForm);
  DocumentSeparator.Parent := WizardForm.SelectTasksPage;
  DocumentSeparator.Shape := bsTopLine;
  DocumentSeparator.SetBounds(RightInner, DocumentLabelTop - ScaleY(8),
    InnerWidth, ScaleY(2));

  DocumentFormatsLabel := TNewStaticText.Create(WizardForm);
  DocumentFormatsLabel.Parent := WizardForm.SelectTasksPage;
  DocumentFormatsLabel.Caption := '文档';
  DocumentFormatsLabel.SetBounds(RightInner,
    DocumentLabelTop, InnerWidth, ScaleY(18));

  DocumentTaskCheck := CreateFormatCheckBox(
    'PDF（浏览 / OCR / 发送 Photoshop）', RightInner,
    DocumentLabelTop + ScaleY(24), InnerWidth, False);
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo,
  MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
var
  S: String;
  FormatList: String;
begin
  FormatList := '';
  if CommonTaskChecks[0].Checked then FormatList := FormatList + Space + 'JPG / JPEG（含 JPE、JFIF）' + NewLine;
  if CommonTaskChecks[1].Checked then FormatList := FormatList + Space + 'PNG' + NewLine;
  if CommonTaskChecks[2].Checked then FormatList := FormatList + Space + 'WEBP' + NewLine;
  if CommonTaskChecks[3].Checked then FormatList := FormatList + Space + 'BMP（含 DIB、RLE）' + NewLine;
  if CommonTaskChecks[4].Checked then FormatList := FormatList + Space + 'GIF' + NewLine;
  if CommonTaskChecks[5].Checked then FormatList := FormatList + Space + 'TIFF（含 TIF）' + NewLine;
  if CommonTaskChecks[6].Checked then FormatList := FormatList + Space + 'HEIC / HEIF' + NewLine;
  if CommonTaskChecks[7].Checked then FormatList := FormatList + Space + 'AVIF' + NewLine;
  if CommonTaskChecks[8].Checked then FormatList := FormatList + Space + 'JXR / WDP / HDP' + NewLine;
  if CommonTaskChecks[9].Checked then FormatList := FormatList + Space + 'ICO / SVG' + NewLine;

  if ModelTaskCheck.Checked then
    FormatList := FormatList + Space + '3D 模型（FBX / OBJ / STL / GLB / GLTF）' + NewLine;

  if HdrTaskCheck.Checked then
    FormatList := FormatList + Space + '高动态图像（HDR / PIC）' + NewLine;

  if ProfessionalTaskChecks[0].Checked then
    FormatList := FormatList + Space + 'PSD / PSB' + NewLine;
  if ProfessionalTaskChecks[1].Checked then
    FormatList := FormatList + Space + 'AI' + NewLine;
  if ProfessionalTaskChecks[2].Checked then
    FormatList := FormatList + Space + 'EXR' + NewLine;
  if ProfessionalTaskChecks[3].Checked then
    FormatList := FormatList + Space + 'RAW 相机原始图像（3FR、ARW、CR2、CR3、DNG、NEF、RAF、RW2…）' + NewLine;

  if DocumentTaskCheck.Checked then
    FormatList := FormatList + Space + 'PDF' + NewLine;

  if FormatList = '' then
    FormatList := Space + '未选择关联任何文件格式' + NewLine;

  S := '';
  if MemoDirInfo <> '' then
    S := S + MemoDirInfo + NewLine + NewLine;
  if MemoGroupInfo <> '' then
    S := S + MemoGroupInfo + NewLine + NewLine;
  S := S + '关联默认打开格式：' + NewLine + FormatList;
  Result := S;
end;

procedure RegisterCapability(const Ext: String; const ProgId: String);
begin
  // Capability/OpenWith registration is discoverability only. Never write the
  // extension default value and never delete the user's OpenWithList/UserChoice.
  // Windows owns current-default selection; Qiewer only advertises itself.
  RegWriteStringValue(HKLM,
    'Software\Qiewer\Capabilities\FileAssociations', Ext, ProgId);
  RegWriteStringValue(HKLM, 'Software\Classes\' + Ext + '\OpenWithProgids', ProgId, '');
  RegWriteStringValue(HKCU, 'Software\Classes\' + Ext + '\OpenWithProgids', ProgId, '');
  RegWriteStringValue(HKLM,
    'Software\Classes\Applications\{#MyAppExeName}\SupportedTypes', Ext, '');
  RegWriteStringValue(HKCU,
    'Software\Classes\Applications\{#MyAppExeName}\SupportedTypes', Ext, '');
  RegWriteStringValue(HKCU,
    'Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\' + Ext + '\OpenWithProgids', ProgId, '');
end;

procedure RegisterProgIdThumbnailBindings;
begin
  // Thumbnail Handler registration is independent from the Windows default-app
  // overlay. Never write TypeOverlay here.
  RegWriteStringValue(HKLM, 'Software\Classes\' + PsdProgIdName + '\ShellEx\' + ThumbnailHandlerGuid, '', ShellThumbnailClsidName);
  RegWriteStringValue(HKLM, 'Software\Classes\' + AiProgIdName + '\ShellEx\' + ThumbnailHandlerGuid, '', ShellThumbnailClsidName);
  RegWriteStringValue(HKLM, 'Software\Classes\' + PdfProgIdName + '\ShellEx\' + ThumbnailHandlerGuid, '', ShellThumbnailClsidName);
  RegWriteStringValue(HKLM, 'Software\Classes\' + HdrProgIdName + '\ShellEx\' + ThumbnailHandlerGuid, '', CmykThumbnailClsidName);
  RegWriteStringValue(HKLM, 'Software\Classes\' + ExrProgIdName + '\ShellEx\' + ThumbnailHandlerGuid, '', CmykThumbnailClsidName);
  RegWriteStringValue(HKLM, 'Software\Classes\' + PicProgIdName + '\ShellEx\' + ThumbnailHandlerGuid, '', CmykThumbnailClsidName);
  RegWriteStringValue(HKCU, 'Software\Classes\' + PsdProgIdName + '\ShellEx\' + ThumbnailHandlerGuid, '', ShellThumbnailClsidName);
  RegWriteStringValue(HKCU, 'Software\Classes\' + AiProgIdName + '\ShellEx\' + ThumbnailHandlerGuid, '', ShellThumbnailClsidName);
  RegWriteStringValue(HKCU, 'Software\Classes\' + PdfProgIdName + '\ShellEx\' + ThumbnailHandlerGuid, '', ShellThumbnailClsidName);
  RegWriteStringValue(HKCU, 'Software\Classes\' + HdrProgIdName + '\ShellEx\' + ThumbnailHandlerGuid, '', CmykThumbnailClsidName);
  RegWriteStringValue(HKCU, 'Software\Classes\' + ExrProgIdName + '\ShellEx\' + ThumbnailHandlerGuid, '', CmykThumbnailClsidName);
  RegWriteStringValue(HKCU, 'Software\Classes\' + PicProgIdName + '\ShellEx\' + ThumbnailHandlerGuid, '', CmykThumbnailClsidName);
end;

function CleanupLegacyEmptyProgIdTypeOverlay(const ProgId: String): Boolean;
var
  Actual: String;
begin
  Result := True;
  // These ProgIDs are Qiewer-owned. Old builds wrote an empty TypeOverlay to
  // suppress Explorer's associated-app badge. Delete only that exact legacy
  // empty value; preserve a later non-empty policy.
  if RegQueryStringValue(HKLM, 'Software\Classes\' + ProgId, 'TypeOverlay', Actual) and
     (Actual = '') then
    Result := RegDeleteValue(HKLM, 'Software\Classes\' + ProgId, 'TypeOverlay') and Result;
  if RegQueryStringValue(HKCU, 'Software\Classes\' + ProgId, 'TypeOverlay', Actual) and
     (Actual = '') then
    Result := RegDeleteValue(HKCU, 'Software\Classes\' + ProgId, 'TypeOverlay') and Result;
end;

function MigrateLegacyProgIdTypeOverlays: Boolean;
begin
  Result :=
    CleanupLegacyEmptyProgIdTypeOverlay(AiProgIdName) and
    CleanupLegacyEmptyProgIdTypeOverlay(PdfProgIdName) and
    CleanupLegacyEmptyProgIdTypeOverlay(HdrProgIdName) and
    CleanupLegacyEmptyProgIdTypeOverlay(ExrProgIdName) and
    CleanupLegacyEmptyProgIdTypeOverlay(PicProgIdName);
  if not Result then
    Log('[ERROR] Legacy Qiewer ProgID TypeOverlay cleanup failed');
end;

function RunModelThumbnailAction(const Mode, BackupKey, HandlerKey,
  ExpectedClsid: String): Boolean;
var
  ResultCode: Integer;
  Executed: Boolean;
  ScriptPath: String;
  Parameters: String;
begin
  ScriptPath := ExpandConstant('{app}\association\qiewer-cmyk-thumbnail.ps1');
  Parameters := '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' +
    ScriptPath + '" -Mode ' + Mode +
    ' -BackupKey "HKLM:\' + BackupKey + '"' +
    ' -HandlerKey "HKLM:\' + HandlerKey + '"' +
    ' -ExpectedClsid "' + ExpectedClsid + '"';
  ResultCode := -1;
  Executed := False;
  try
    Executed := ExecAndLogOutput(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
      Parameters, ExpandConstant('{app}'), SW_SHOWNORMAL, ewWaitUntilTerminated, ResultCode, nil);
  except
    Log('[ERROR] Could not capture model thumbnail helper output: ' + GetExceptionMessage);
  end;
  Result := Executed and (ResultCode = 0);
  if not Result then
    Log('[ERROR] model thumbnail provider ' + Mode + ' failed; Exec=' +
      IntToStr(Ord(Executed)) + '; ResultCode=' + IntToStr(ResultCode) +
      '; HandlerKey=' + HandlerKey + '; BackupKey=' + BackupKey);
end;

procedure BackupAndBindModelThumbnailKey(const BackupKey: String; const HandlerKey: String);
begin
  if not RunModelThumbnailAction('ModelBind', BackupKey, HandlerKey,
      ModelThumbnailClsidName) then begin
    MsgBox('3D 模型缩略图绑定失败，安装已停止。' + #13#10 +
      HandlerKey + #13#10 + '安装日志：' + ExpandConstant('{log}'), mbError, MB_OK);
    Abort;
  end;
end;

procedure CleanupModelThumbnailBackupKey(const BackupKey: String);
begin
  // Keep backup state private to Qiewer, but remove only the schema fields
  // written by this installer. Unknown values/subkeys remain available to the
  // writer that owns them.
  RegDeleteValue(HKLM, BackupKey, 'Captured');
  RegDeleteValue(HKLM, BackupKey, 'HadPrevious');
  RegDeleteValue(HKLM, BackupKey, 'Previous');
  RegDeleteValue(HKLM, BackupKey, 'PreviousKind');
  RegDeleteValue(HKLM, BackupKey, 'PreviousRaw');
end;

procedure RestoreLegacyModelTypeOverlay(const BackupKey: String;
  const AssociationKey: String; const QiewerOwnedAssociation: Boolean);
var
  Current: String;
  Previous: String;
  Captured: Cardinal;
  HadPrevious: Cardinal;
begin
  Captured := 0;
  HadPrevious := 0;
  if RegQueryDWordValue(HKLM, BackupKey, 'Captured', Captured) and (Captured <> 0) then begin
    RegQueryDWordValue(HKLM, BackupKey, 'HadPrevious', HadPrevious);
    // Restore only the empty value written by old Qiewer builds. A non-empty
    // value means Windows/user/another application has since taken ownership.
    if RegQueryStringValue(HKLM, AssociationKey, 'TypeOverlay', Current) and
       (Current = '') then begin
      if (HadPrevious <> 0) and RegQueryStringValue(HKLM, BackupKey, 'Previous', Previous) then
        RegWriteStringValue(HKLM, AssociationKey, 'TypeOverlay', Previous)
      else
        RegDeleteValue(HKLM, AssociationKey, 'TypeOverlay');
    end;
  end else if QiewerOwnedAssociation then begin
    // The model ProgID itself is Qiewer-owned, so a legacy empty value can be
    // safely removed even if an interrupted old install lost its backup marker.
    if RegQueryStringValue(HKLM, AssociationKey, 'TypeOverlay', Current) and
       (Current = '') then
      RegDeleteValue(HKLM, AssociationKey, 'TypeOverlay');
  end;
  CleanupModelThumbnailBackupKey(BackupKey);
end;

procedure BackupAndBindModelThumbnail(const Ext: String; const ProgId: String);
var
  BackupRoot: String;
begin
  BackupRoot := 'Software\Qiewer\ModelThumbnailBackup\' + Ext;

  // First undo the old coupling between model thumbnail ownership and
  // TypeOverlay. Thumbnail registration below must never choose/suppress the
  // lower-right default-application badge.
  RestoreLegacyModelTypeOverlay(BackupRoot + '\TypeOverlayDirect',
    'Software\Classes\' + Ext, False);
  RestoreLegacyModelTypeOverlay(BackupRoot + '\TypeOverlaySystemFileAssociations',
    'Software\Classes\SystemFileAssociations\' + Ext, False);
  RestoreLegacyModelTypeOverlay(BackupRoot + '\TypeOverlayProgId',
    'Software\Classes\' + ProgId, True);

  // Explorer can resolve a thumbnail handler from the literal extension,
  // SystemFileAssociations, or the active ProgID. Bind all three routes only.
  BackupAndBindModelThumbnailKey(BackupRoot + '\Direct',
    'Software\Classes\' + Ext + '\ShellEx\' + ThumbnailHandlerGuid);
  BackupAndBindModelThumbnailKey(BackupRoot + '\SystemFileAssociations',
    'Software\Classes\SystemFileAssociations\' + Ext + '\ShellEx\' + ThumbnailHandlerGuid);
  BackupAndBindModelThumbnailKey(BackupRoot + '\ProgId',
    'Software\Classes\' + ProgId + '\ShellEx\' + ThumbnailHandlerGuid);
end;

procedure RegisterModelThumbnailBindings;
begin
  BackupAndBindModelThumbnail('.fbx', FbxProgIdName);
  BackupAndBindModelThumbnail('.obj', ObjProgIdName);
  BackupAndBindModelThumbnail('.stl', StlProgIdName);
  BackupAndBindModelThumbnail('.glb', GlbProgIdName);
  BackupAndBindModelThumbnail('.gltf', GltfProgIdName);
end;

procedure RestoreOneModelThumbnailKey(const BackupKey: String; const HandlerKey: String);
begin
  if not RunModelThumbnailAction('ModelRestore', BackupKey, HandlerKey,
      ModelThumbnailClsidName) then begin
    MsgBox('3D 模型缩略图恢复失败，卸载已停止。', mbError, MB_OK);
    Abort;
  end;
end;

procedure RestoreOneModelThumbnailBinding(const Ext: String; const ProgId: String);
var
  BackupRoot: String;
begin
  BackupRoot := 'Software\Qiewer\ModelThumbnailBackup\' + Ext;
  RestoreOneModelThumbnailKey(BackupRoot + '\Direct',
    'Software\Classes\' + Ext + '\ShellEx\' + ThumbnailHandlerGuid);
  RestoreOneModelThumbnailKey(BackupRoot + '\SystemFileAssociations',
    'Software\Classes\SystemFileAssociations\' + Ext + '\ShellEx\' + ThumbnailHandlerGuid);
  RestoreOneModelThumbnailKey(BackupRoot + '\ProgId',
    'Software\Classes\' + ProgId + '\ShellEx\' + ThumbnailHandlerGuid);
  RestoreLegacyModelTypeOverlay(BackupRoot + '\TypeOverlayDirect',
    'Software\Classes\' + Ext, False);
  RestoreLegacyModelTypeOverlay(BackupRoot + '\TypeOverlaySystemFileAssociations',
    'Software\Classes\SystemFileAssociations\' + Ext, False);
  RestoreLegacyModelTypeOverlay(BackupRoot + '\TypeOverlayProgId',
    'Software\Classes\' + ProgId, True);
end;

procedure RestoreModelThumbnailBindings;
begin
  RestoreOneModelThumbnailBinding('.fbx', FbxProgIdName);
  RestoreOneModelThumbnailBinding('.obj', ObjProgIdName);
  RestoreOneModelThumbnailBinding('.stl', StlProgIdName);
  RestoreOneModelThumbnailBinding('.glb', GlbProgIdName);
  RestoreOneModelThumbnailBinding('.gltf', GltfProgIdName);
end;

procedure ConfigureSelectedCapabilities;
begin
  // Add the selected format capabilities without removing earlier registrations.
  RegisterModelThumbnailBindings;

  if CommonTaskChecks[0].Checked then begin
    RegisterCapability('.jpg', ImageProgIdName);
    RegisterCapability('.jpeg', ImageProgIdName);
    RegisterCapability('.jpe', ImageProgIdName);
    RegisterCapability('.jfif', ImageProgIdName);
  end;
  if CommonTaskChecks[1].Checked then RegisterCapability('.png', ImageProgIdName);
  if CommonTaskChecks[2].Checked then RegisterCapability('.webp', ImageProgIdName);
  if CommonTaskChecks[3].Checked then begin
    RegisterCapability('.bmp', ImageProgIdName);
    RegisterCapability('.dib', ImageProgIdName);
    RegisterCapability('.rle', ImageProgIdName);
  end;
  if CommonTaskChecks[4].Checked then RegisterCapability('.gif', ImageProgIdName);
  if CommonTaskChecks[5].Checked then begin
    RegisterCapability('.tif', ImageProgIdName);
    RegisterCapability('.tiff', ImageProgIdName);
  end;
  if CommonTaskChecks[6].Checked then begin
    RegisterCapability('.heic', ImageProgIdName);
    RegisterCapability('.heif', ImageProgIdName);
  end;
  if CommonTaskChecks[7].Checked then RegisterCapability('.avif', ImageProgIdName);
  if CommonTaskChecks[8].Checked then begin
    RegisterCapability('.jxr', ImageProgIdName);
    RegisterCapability('.wdp', ImageProgIdName);
    RegisterCapability('.hdp', ImageProgIdName);
  end;
  if CommonTaskChecks[9].Checked then begin
    RegisterCapability('.ico', ImageProgIdName);
    RegisterCapability('.svg', ImageProgIdName);
  end;

  RegisterCapability('.dds', ImageProgIdName);
  RegisterCapability('.tga', ImageProgIdName);

  if ProfessionalTaskChecks[0].Checked then begin
    RegisterCapability('.psd', PsdProgIdName);
    RegisterCapability('.psb', PsdProgIdName);
  end;
  if ProfessionalTaskChecks[1].Checked then RegisterCapability('.ai', AiProgIdName);
  if ProfessionalTaskChecks[2].Checked then RegisterCapability('.exr', ExrProgIdName);
  if ProfessionalTaskChecks[3].Checked then begin
    RegisterCapability('.3fr', ImageProgIdName);
    RegisterCapability('.ari', ImageProgIdName);
    RegisterCapability('.arw', ImageProgIdName);
    RegisterCapability('.bay', ImageProgIdName);
    RegisterCapability('.cr2', ImageProgIdName);
    RegisterCapability('.cr3', ImageProgIdName);
    RegisterCapability('.crw', ImageProgIdName);
    RegisterCapability('.dcr', ImageProgIdName);
    RegisterCapability('.dng', ImageProgIdName);
    RegisterCapability('.erf', ImageProgIdName);
    RegisterCapability('.fff', ImageProgIdName);
    RegisterCapability('.gpr', ImageProgIdName);
    RegisterCapability('.iiq', ImageProgIdName);
    RegisterCapability('.k25', ImageProgIdName);
    RegisterCapability('.kdc', ImageProgIdName);
    RegisterCapability('.mef', ImageProgIdName);
    RegisterCapability('.mos', ImageProgIdName);
    RegisterCapability('.mrw', ImageProgIdName);
    RegisterCapability('.nef', ImageProgIdName);
    RegisterCapability('.nrw', ImageProgIdName);
    RegisterCapability('.orf', ImageProgIdName);
    RegisterCapability('.pef', ImageProgIdName);
    RegisterCapability('.raf', ImageProgIdName);
    RegisterCapability('.raw', ImageProgIdName);
    RegisterCapability('.rw2', ImageProgIdName);
    RegisterCapability('.rwl', ImageProgIdName);
    RegisterCapability('.sr2', ImageProgIdName);
    RegisterCapability('.srf', ImageProgIdName);
    RegisterCapability('.srw', ImageProgIdName);
    RegisterCapability('.x3f', ImageProgIdName);
  end;
  if ModelTaskCheck.Checked then begin
    RegisterCapability('.fbx', FbxProgIdName);
    RegisterCapability('.obj', ObjProgIdName);
    RegisterCapability('.stl', StlProgIdName);
    RegisterCapability('.glb', GlbProgIdName);
    RegisterCapability('.gltf', GltfProgIdName);
  end;
  if HdrTaskCheck.Checked then begin
    RegisterCapability('.hdr', HdrProgIdName);
    RegisterCapability('.pic', PicProgIdName);
  end;
  if DocumentTaskCheck.Checked then RegisterCapability('.pdf', PdfProgIdName);
end;


function VerifyThumbnailProviderClass: Boolean;
var
  Actual: String;
  Expected: String;
begin
  Expected := ExpandConstant('{app}\{#ShellProviderFileName}');
  Result := RegQueryStringValue(HKLM,
    'Software\Classes\CLSID\{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}\InprocServer32', '', Actual) and
    (CompareText(Actual, Expected) = 0);
  if not Result then begin
    Log('[ERROR] Thumbnail Provider COM registration verification failed; expected=' +
      Expected + '; actual=' + Actual);
  end;
end;


function VerifyModelThumbnailProviderClass: Boolean;
var
  Actual: String;
  Expected: String;
begin
  Expected := ExpandConstant('{app}\{#ShellProviderFileName}');
  Result := RegQueryStringValue(HKLM,
    'Software\Classes\CLSID\{#ModelThumbnailClsid}\InprocServer32', '', Actual) and
    (CompareText(Actual, Expected) = 0);
  if not Result then begin
    Log('[ERROR] 3D model Thumbnail Provider COM registration verification failed; expected=' +
      Expected + '; actual=' + Actual);
  end;
end;

function VerifyOneModelThumbnailBinding(const Ext: String; const ProgId: String): Boolean;
var
  Actual: String;
begin
  Result :=
    RegQueryStringValue(HKLM, 'Software\Classes\' + Ext + '\ShellEx\' + ThumbnailHandlerGuid, '', Actual) and
    (CompareText(Actual, ModelThumbnailClsidName) = 0) and
    RegQueryStringValue(HKLM, 'Software\Classes\SystemFileAssociations\' + Ext + '\ShellEx\' + ThumbnailHandlerGuid, '', Actual) and
    (CompareText(Actual, ModelThumbnailClsidName) = 0) and
    RegQueryStringValue(HKLM, 'Software\Classes\' + ProgId + '\ShellEx\' + ThumbnailHandlerGuid, '', Actual) and
    (CompareText(Actual, ModelThumbnailClsidName) = 0);
end;

function VerifyModelThumbnailBindings: Boolean;
begin
  Result :=
    VerifyOneModelThumbnailBinding('.fbx', FbxProgIdName) and
    VerifyOneModelThumbnailBinding('.obj', ObjProgIdName) and
    VerifyOneModelThumbnailBinding('.stl', StlProgIdName) and
    VerifyOneModelThumbnailBinding('.glb', GlbProgIdName) and
    VerifyOneModelThumbnailBinding('.gltf', GltfProgIdName);
  if not Result then
    Log('[ERROR] 3D model Thumbnail Handler binding verification failed (extension/SystemFileAssociations/ProgID only)');
end;

function VerifyIconHandlerClass: Boolean;
var
  Actual: String;
  Expected: String;
begin
  Expected := ExpandConstant('{app}\{#ShellProviderFileName}');
  Result := RegQueryStringValue(HKLM,
    'Software\Classes\CLSID\{#IconHandlerClsid}\InprocServer32', '', Actual) and
    (CompareText(Actual, Expected) = 0);
  if not Result then begin
    Log('[ERROR] Icon Handler COM registration verification failed; expected=' +
      Expected + '; actual=' + Actual);
  end;
end;

function VerifyShellOpenDropTargetClass: Boolean;
var
  Actual: String;
  Expected: String;
begin
  Expected := ExpandConstant('{app}\{#ShellProviderFileName}');
  Result := RegQueryStringValue(HKLM,
    'Software\Classes\CLSID\{#CompareDropClsid}\InprocServer32', '', Actual) and
    (CompareText(Actual, Expected) = 0);
  if not Result then begin
    Log('[ERROR] Qiewer Shell Open DropTarget class mismatch; expected=' +
      Expected + '; actual=' + Actual);
  end;
end;

function VerifyFormatConversionDropTargetClass: Boolean;
var
  Actual: String;
  ExportActual: String;
  Expected: String;
begin
  Expected := ExpandConstant('{app}\{#ShellProviderFileName}');
  Result := RegQueryStringValue(HKLM,
    'Software\Classes\CLSID\{#FormatConversionDropClsid}\InprocServer32', '', Actual) and
    (CompareText(Actual, Expected) = 0) and
    RegQueryStringValue(HKLM,
      'Software\Classes\CLSID\{#ExportImageDropClsid}\InprocServer32', '', ExportActual) and
    (CompareText(ExportActual, Expected) = 0);
  if not Result then begin
    Log('[ERROR] Qiewer Format Conversion / Export Image DropTarget class mismatch; expected=' +
      Expected + '; conversion=' + Actual + '; export=' + ExportActual);
  end;
end;

function VerifyOpenVerbBinding(const Ext: String): Boolean;
var
  Actual: String;
begin
  Actual := '';
  Result := RegQueryStringValue(HKLM,
    'Software\Classes\SystemFileAssociations\' + Ext +
    '\shell\QiewerOpen\DropTarget', 'Clsid', Actual) and
    (CompareText(Actual, '{#CompareDropClsid}') = 0);
  if not Result then begin
    Log('[ERROR] Qiewer Open verb binding mismatch for ' + Ext +
      '; expected Clsid={#CompareDropClsid}; actual=' + Actual);
  end;
  if Result and ((Ext = '.psd') or (Ext = '.psb')) then begin
    Actual := '';
    Result := RegQueryStringValue(HKLM,
      'Software\Classes\SystemFileAssociations\' + Ext +
      '\shell', '', Actual) and
      (CompareText(Actual, 'open,edit,QiewerOpen,QiewerExportImage') = 0);
    if not Result then
      Log('[ERROR] Qiewer Open and image export must be adjacent for ' + Ext +
        '; expected open,edit,QiewerOpen,QiewerExportImage; actual=' + Actual);
  end;
end;

function VerifyOpenVerbBindings: Boolean;
begin
  Result :=
    VerifyOpenVerbBinding('.jpg') and
    VerifyOpenVerbBinding('.jpeg') and
    VerifyOpenVerbBinding('.png') and
    VerifyOpenVerbBinding('.webp') and
    VerifyOpenVerbBinding('.psd') and
    VerifyOpenVerbBinding('.psb') and
    VerifyOpenVerbBinding('.dng') and
    VerifyOpenVerbBinding('.raw');
  if not Result then
    Log('[ERROR] Qiewer unified Open verb DropTarget/Clsid verification failed');
end;

function VerifyImageConversionVerbBinding(const Ext, Verb: String): Boolean;
var
  Actual: String;
  ExpectedClsid: String;
begin
  Actual := '';
  if CompareText(Verb, 'QiewerExportImage') = 0 then
    ExpectedClsid := '{#ExportImageDropClsid}'
  else
    ExpectedClsid := '{#FormatConversionDropClsid}';
  Result :=
    RegQueryStringValue(HKLM,
      'Software\Classes\SystemFileAssociations\' + Ext +
      '\shell\' + Verb, 'MultiSelectModel', Actual) and
    (CompareText(Actual, 'Player') = 0) and
    RegQueryStringValue(HKLM,
      'Software\Classes\SystemFileAssociations\' + Ext +
      '\shell\' + Verb + '\DropTarget', 'Clsid', Actual) and
    (CompareText(Actual, ExpectedClsid) = 0);
  if not Result then begin
    Log('[ERROR] Qiewer format conversion/export verb binding mismatch for ' + Ext +
      '; expected Player/Clsid=' + ExpectedClsid + '; actual=' + Actual);
  end;
end;

function VerifyFormatConversionVerbBinding(const Ext: String): Boolean;
begin
  Result := VerifyImageConversionVerbBinding(Ext, 'QiewerQuickCompress');
end;

function VerifyFormatConversionVerbBindings: Boolean;
begin
  Result :=
    VerifyImageConversionVerbBinding('.psd', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.psb', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.ai', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.3fr', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.ari', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.arw', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.bay', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.cr2', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.cr3', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.crw', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.dcr', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.dng', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.erf', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.fff', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.gpr', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.iiq', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.k25', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.kdc', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.mef', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.mos', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.mrw', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.nef', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.nrw', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.orf', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.pef', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.raf', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.raw', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.rw2', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.rwl', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.sr2', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.srf', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.srw', 'QiewerExportImage') and
    VerifyImageConversionVerbBinding('.x3f', 'QiewerExportImage') and
    VerifyFormatConversionVerbBinding('.jpg') and
    VerifyFormatConversionVerbBinding('.jpeg') and
    VerifyFormatConversionVerbBinding('.jpe') and
    VerifyFormatConversionVerbBinding('.jfif') and
    VerifyFormatConversionVerbBinding('.png') and
    VerifyFormatConversionVerbBinding('.webp') and
    VerifyFormatConversionVerbBinding('.bmp') and
    VerifyFormatConversionVerbBinding('.dib') and
    VerifyFormatConversionVerbBinding('.rle') and
    VerifyFormatConversionVerbBinding('.tif') and
    VerifyFormatConversionVerbBinding('.tiff') and
    VerifyFormatConversionVerbBinding('.heic') and
    VerifyFormatConversionVerbBinding('.heif') and
    VerifyFormatConversionVerbBinding('.avif') and
    VerifyFormatConversionVerbBinding('.jxr') and
    VerifyFormatConversionVerbBinding('.wdp') and
    VerifyFormatConversionVerbBinding('.hdp');
  if not Result then
    Log('[ERROR] Qiewer format conversion verb DropTarget/Clsid verification failed');
end;

function RepairMachineQiewerShellState: Boolean; forward;

function RemoveLegacyCompareVerbs: Boolean;
begin
  Result := RepairMachineQiewerShellState;
end;

function VerifyIconHandlerBinding(const ProgId: String): Boolean;
var
  Actual: String;
begin
  Result :=
    RegQueryStringValue(HKCR, ProgId + '\DefaultIcon', '', Actual) and
    (CompareText(Actual, '%1') = 0) and
    RegQueryStringValue(HKCR, ProgId + '\ShellEx\IconHandler', '', Actual) and
    (CompareText(Actual, '{#IconHandlerClsid}') = 0);
end;

function VerifyIconHandlerBindings: Boolean;
begin
  Result :=
    VerifyIconHandlerBinding('{#ImageProgId}') and
    VerifyIconHandlerBinding('{#PsdProgId}') and
    VerifyIconHandlerBinding('{#AiProgId}');
  if not Result then
    Log('[ERROR] Qiewer ProgID Icon Handler/DefaultIcon binding verification failed');
end;

function TryShellExecAsOriginalUser(const Verb, Filename, Params,
  WorkingDir: String; const ShowCmd: Integer; const Wait: TExecWait;
  var ErrorCode: Integer): Boolean;
begin
  // ShellExecAsOriginalUser normally forwards the request to Setup's
  // unelevated broker.  If Setup was launched through an elevation wrapper,
  // that broker may be unavailable; Inno then raises its QuerySpawnServer
  // internal exception instead of returning False.  Keep the original-user
  // path when it is available, but let callers fall back to Exec so the
  // post-install phase cannot abort with the generic runtime dialog.
  Result := False;
  try
    Result := ShellExecAsOriginalUser(Verb, Filename, Params, WorkingDir,
      ShowCmd, Wait, ErrorCode);
  except
    Log('[WARNING] ShellExecAsOriginalUser broker unavailable; using the current setup token.');
    Result := False;
  end;
end;

procedure AppendExtension(var Extensions: String; const Extension: String);
begin
  if Extensions <> '' then
    Extensions := Extensions + ',';
  Extensions := Extensions + Extension;
end;

procedure AppendAssociationParameter(var Parameters: String;
  const Name: String; const Extensions: String);
begin
  Parameters := Parameters + ' -' + Name + ' "' + Extensions + '"';
end;

function RunUserChoiceAssociationAction(const Mode: String;
  const AssociationParameters: String): Boolean;
var
  ResultCode: Integer;
  Executed: Boolean;
  ScriptPath: String;
  SftaPath: String;
  Parameters: String;
begin
  ScriptPath := ExpandConstant('{app}\association\qiewer-associations.ps1');
  SftaPath := ExpandConstant('{app}\association\SFTA.ps1');
  Parameters := '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' +
    ScriptPath + '" -Mode ' + Mode + ' -SftaPath "' + SftaPath + '"' +
    AssociationParameters;

  if IsUninstaller then begin
    // ShellExecAsOriginalUser is unavailable during uninstall. The normal
    // per-user install/uninstall path keeps HKCU on the same Windows account.
    Executed := Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
      Parameters, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
  end else begin
    Executed := TryShellExecAsOriginalUser('open',
      ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
      Parameters, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
    if not Executed then begin
      Log('[WARNING] Original-user association broker unavailable; retrying with the current setup token.');
      Executed := Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
        Parameters, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
    end;
  end;

  Result := Executed and (ResultCode = 0);
  if not Result then
    Log('[ERROR] UserChoice association ' + Mode + ' failed; Exec=' +
      IntToStr(Ord(Executed)) + '; ResultCode=' + IntToStr(ResultCode));
end;

function ApplySelectedUserChoiceAssociations: Boolean;
var
  ImageExtensions: String;
  PsdExtensions: String;
  AiExtensions: String;
  PdfExtensions: String;
  FbxExtensions: String;
  ObjExtensions: String;
  StlExtensions: String;
  GlbExtensions: String;
  GltfExtensions: String;
  HdrExtensions: String;
  ExrExtensions: String;
  PicExtensions: String;
  Parameters: String;
begin
  if CommonTaskChecks[0].Checked then begin
    AppendExtension(ImageExtensions, '.jpg');
    AppendExtension(ImageExtensions, '.jpeg');
    AppendExtension(ImageExtensions, '.jpe');
    AppendExtension(ImageExtensions, '.jfif');
  end;
  if CommonTaskChecks[1].Checked then AppendExtension(ImageExtensions, '.png');
  if CommonTaskChecks[2].Checked then AppendExtension(ImageExtensions, '.webp');
  if CommonTaskChecks[3].Checked then begin
    AppendExtension(ImageExtensions, '.bmp');
    AppendExtension(ImageExtensions, '.dib');
    AppendExtension(ImageExtensions, '.rle');
  end;
  if CommonTaskChecks[4].Checked then AppendExtension(ImageExtensions, '.gif');
  if CommonTaskChecks[5].Checked then begin
    AppendExtension(ImageExtensions, '.tif');
    AppendExtension(ImageExtensions, '.tiff');
  end;
  if CommonTaskChecks[6].Checked then begin
    AppendExtension(ImageExtensions, '.heic');
    AppendExtension(ImageExtensions, '.heif');
  end;
  if CommonTaskChecks[7].Checked then AppendExtension(ImageExtensions, '.avif');
  if CommonTaskChecks[8].Checked then begin
    AppendExtension(ImageExtensions, '.jxr');
    AppendExtension(ImageExtensions, '.wdp');
    AppendExtension(ImageExtensions, '.hdp');
  end;
  if CommonTaskChecks[9].Checked then begin
    AppendExtension(ImageExtensions, '.ico');
    AppendExtension(ImageExtensions, '.svg');
  end;

  if ProfessionalTaskChecks[0].Checked then PsdExtensions := '.psd,.psb';
  if ProfessionalTaskChecks[1].Checked then AiExtensions := '.ai';
  if ProfessionalTaskChecks[2].Checked then ExrExtensions := '.exr';
  if ProfessionalTaskChecks[3].Checked then begin
    if ImageExtensions <> '' then
      ImageExtensions := ImageExtensions + ',';
    ImageExtensions := ImageExtensions +
      '.3fr,.ari,.arw,.bay,.cr2,.cr3,.crw,.dcr,.dng,.erf,.fff,.gpr,.iiq,.k25,.kdc,.mef,.mos,.mrw,.nef,.nrw,.orf,.pef,.raf,.raw,.rw2,.rwl,.sr2,.srf,.srw,.x3f';
  end;
  // PDF is kernel-protected by Windows 10/11 UCPD (User Choice Protection Driver)
  // to safeguard Microsoft Edge. Programmatic UserChoice writes for .pdf fail
  // with Access Denied (error 5) from UCPD.sys. Qiewer registers PDF capabilities
  // in ConfigureSelectedCapabilities, but must not pass .pdf to Set-FTA.
  if DocumentTaskCheck.Checked then begin
    Log('[INFO] PDF capabilities registered; skipping Set-FTA UserChoice hack for .pdf due to Windows UCPD protection.');
  end;
  if ModelTaskCheck.Checked then begin
    FbxExtensions := '.fbx';
    ObjExtensions := '.obj';
    StlExtensions := '.stl';
    GlbExtensions := '.glb';
    GltfExtensions := '.gltf';
  end;
  if HdrTaskCheck.Checked then begin
    HdrExtensions := '.hdr';
    PicExtensions := '.pic';
  end;

  AppendAssociationParameter(Parameters, 'ImageExtensions', ImageExtensions);
  AppendAssociationParameter(Parameters, 'PsdExtensions', PsdExtensions);
  AppendAssociationParameter(Parameters, 'AiExtensions', AiExtensions);
  AppendAssociationParameter(Parameters, 'PdfExtensions', PdfExtensions);
  AppendAssociationParameter(Parameters, 'FbxExtensions', FbxExtensions);
  AppendAssociationParameter(Parameters, 'ObjExtensions', ObjExtensions);
  AppendAssociationParameter(Parameters, 'StlExtensions', StlExtensions);
  AppendAssociationParameter(Parameters, 'GlbExtensions', GlbExtensions);
  AppendAssociationParameter(Parameters, 'GltfExtensions', GltfExtensions);
  AppendAssociationParameter(Parameters, 'HdrExtensions', HdrExtensions);
  AppendAssociationParameter(Parameters, 'ExrExtensions', ExrExtensions);
  AppendAssociationParameter(Parameters, 'PicExtensions', PicExtensions);
  Parameters := Parameters + ' -Force';
  Result := RunUserChoiceAssociationAction('Apply', Parameters);
end;

function RestoreUserChoiceAssociations: Boolean;
begin
  Result := RunUserChoiceAssociationAction('Restore', '');
end;

function RunQiewerThumbnailCommand(const Parameters: String;
  const Description: String): Boolean;
var
  ResultCode: Integer;
  Executed: Boolean;
begin
  Executed := TryShellExecAsOriginalUser('open', ExpandConstant('{app}\Qiewer.exe'),
    Parameters, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
  if not Executed then begin
    Log('[WARNING] ' + Description + ' could not use the original-user broker; retrying elevated.');
    Executed := Exec(ExpandConstant('{app}\Qiewer.exe'), Parameters,
      ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
  end;
  Result := Executed and (ResultCode = 0);
  if not Result then
    Log('[ERROR] ' + Description + ' failed; Exec=' + IntToStr(Ord(Executed)) +
      '; ResultCode=' + IntToStr(ResultCode));
end;

procedure QueueCurrentViewBadgeThumbnailRefresh;
var
  ResultCode: Integer;
  Executed: Boolean;
begin
  // PDF/HDR badges are baked into the thumbnail pixels. Refresh only the
  // Explorer views that are currently visible and let Qiewer query each view's
  // real icon size; never seed a guessed 512px cache entry during install.
  Executed := TryShellExecAsOriginalUser('open', ExpandConstant('{app}\Qiewer.exe'),
    '--thumbnail-cache-refresh-badges-current-view', ExpandConstant('{app}'),
    SW_HIDE, ewNoWait, ResultCode);
  if not Executed then begin
    Log('[WARNING] Current-view PDF/HDR thumbnail refresh could not use the original-user broker; retrying elevated.');
    Executed := Exec(ExpandConstant('{app}\Qiewer.exe'),
      '--thumbnail-cache-refresh-badges-current-view', ExpandConstant('{app}'),
      SW_HIDE, ewNoWait, ResultCode);
  end;
  if not Executed then
    Log('[WARNING] Current-view PDF/HDR thumbnail refresh could not be queued; Explorer will refresh on its next cache miss.');
end;

procedure QueueAssociationOverlayRefresh;
var
  ResultCode: Integer;
  Executed: Boolean;
begin
  // Program badges are Shell association overlays. Refresh that layer separately
  // from provider pixels, then invalidate only currently visible managed items.
  Executed := TryShellExecAsOriginalUser('open', ExpandConstant('{app}\Qiewer.exe'),
    '--shell-overlay-refresh-current-view', ExpandConstant('{app}'),
    SW_HIDE, ewNoWait, ResultCode);
  if not Executed then begin
    Log('[WARNING] Association-overlay refresh could not use the original-user broker; retrying elevated.');
    Executed := Exec(ExpandConstant('{app}\Qiewer.exe'),
      '--shell-overlay-refresh-current-view', ExpandConstant('{app}'),
      SW_HIDE, ewNoWait, ResultCode);
  end;
  if not Executed then
    Log('[WARNING] Association-overlay refresh could not be queued; Explorer will refresh on its next association/item update.');
end;

function RunQiewerShellCleanup(const IncludeMachineClasses, OriginalUser: Boolean): Boolean;
var
  ResultCode: Integer;
  Executed: Boolean;
  ScriptPath: String;
  Parameters: String;
begin
  ScriptPath := ExpandConstant('{app}\association\qiewer-shell-user-cleanup.ps1');
  Parameters := '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' +
    ScriptPath + '"';
  if IncludeMachineClasses then
    Parameters := Parameters + ' -IncludeMachineClasses';
  if OriginalUser then begin
    Executed := TryShellExecAsOriginalUser('open',
      ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
      Parameters, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
  end else begin
    Executed := Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
      Parameters, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
  end;
  if OriginalUser and not Executed then begin
    Log('[WARNING] Original-user cleanup broker unavailable; retrying elevated.');
    Executed := Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
      Parameters, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
  end;
  Result := Executed and (ResultCode = 0);
  if not Result then
    Log('[ERROR] Qiewer Shell owned-value cleanup failed; Exec=' +
      IntToStr(Ord(Executed)) + '; ResultCode=' + IntToStr(ResultCode));
end;

function RepairOriginalUserQiewerComShadow: Boolean;
begin
  Result := RunQiewerShellCleanup(False, True);
end;

function RepairMachineQiewerShellState: Boolean;
begin
  // Legacy machine classes and Compare verbs use the same owned-value
  // PowerShell helpers as user-shadow cleanup. Unknown values/subkeys remain.
  Result := RunQiewerShellCleanup(True, False);
end;

function RegisterThumbnailProvider: Boolean;
var
  ResultCode: Integer;
  Executed: Boolean;
begin
  if not RepairOriginalUserQiewerComShadow then begin
    MsgBox('旧版用户级 Shell COM 注册清理失败。' + #13#10 +
      '安装已停止；无需重启，请查看安装日志。', mbError, MB_OK);
    Result := False;
    exit;
  end;
  Executed := Exec(ExpandConstant('{sys}\regsvr32.exe'),
    '/s "' + ExpandConstant('{app}\{#ShellProviderFileName}') + '"', '', SW_HIDE,
    ewWaitUntilTerminated, ResultCode);
  Result := Executed and (ResultCode = 0);
  if not Result then begin
    Log('[ERROR] Thumbnail Provider 注册失败; Exec=' + IntToStr(Ord(Executed)) +
      '; ResultCode=' + IntToStr(ResultCode));
    MsgBox('Thumbnail Provider 注册失败。' + #13#10 +
      '请查看安装日志，安装已停止。', mbError, MB_OK);
    exit;
  end;
  if not VerifyThumbnailProviderClass then begin
    MsgBox('Thumbnail Provider 注册失败。' + #13#10 +
      'COM 注册路径验证未通过，安装已停止。', mbError, MB_OK);
    Result := False;
    exit;
  end;
  RegisterProgIdThumbnailBindings;
  if not MigrateLegacyProgIdTypeOverlays then begin
    MsgBox('旧版 TypeOverlay 清理失败。' + #13#10 +
      '安装已停止，避免继续使用错误的程序小标策略。', mbError, MB_OK);
    Result := False;
    exit;
  end;
  if not VerifyModelThumbnailProviderClass or not VerifyModelThumbnailBindings then begin
    MsgBox('3D 模型缩略图组件注册失败。' + #13#10 +
      '安装已停止，未继续写入文件关联。', mbError, MB_OK);
    Result := False;
    exit;
  end;
  if not VerifyIconHandlerClass or not VerifyIconHandlerBindings then begin
    MsgBox('图片小图标 Handler 注册失败。' + #13#10 +
      '安装已停止，未继续写入文件关联。', mbError, MB_OK);
    Result := False;
    exit;
  end;
  if not VerifyShellOpenDropTargetClass then begin
    MsgBox('“用 Qiewer 打开”右键组件注册失败。' + #13#10 +
      '安装已停止。', mbError, MB_OK);
    Result := False;
    exit;
  end;
  if not VerifyFormatConversionDropTargetClass then begin
    MsgBox('“使用 Qiewer 格式转换”右键组件注册失败。' + #13#10 +
      '安装已停止。', mbError, MB_OK);
    Result := False;
    exit;
  end;
  if not RemoveLegacyCompareVerbs then begin
    MsgBox('旧版 Qiewer 对比右键项清理失败。' + #13#10 +
      '安装已停止，避免同时保留两个 Qiewer 菜单项。', mbError, MB_OK);
    Result := False;
    exit;
  end;
  if not VerifyOpenVerbBindings then begin
    MsgBox('“用 Qiewer 打开”右键关联写入失败。' + #13#10 +
      'DropTarget/Clsid 验证未通过，安装已停止。', mbError, MB_OK);
    Result := False;
    exit;
  end;
  if not VerifyFormatConversionVerbBindings then begin
    MsgBox('“使用 Qiewer 格式转换”右键关联写入失败。' + #13#10 +
      'DropTarget/Clsid 验证未通过，安装已停止。', mbError, MB_OK);
    Result := False;
  end;
  if Result then begin
    // Legacy Shell classes and Compare verbs were cleaned above by the shared
    // owned-value PowerShell helper. Shared containers remain when a third
    // party has added values or subkeys.
  end;
end;

function RunCmykThumbnailProviderAction(const Mode: String): Boolean;
var
  ResultCode: Integer;
  Executed: Boolean;
  ScriptPath: String;
  Parameters: String;
begin
  ScriptPath := ExpandConstant('{app}\association\qiewer-cmyk-thumbnail.ps1');
  Parameters := '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' +
    ScriptPath + '" -Mode ' + Mode + ' -DllPath "' +
    ExpandConstant('{app}\{#CmykThumbnailFileName}') + '" -ProviderVersion "{#CmykThumbnailProviderVersion}"' +
    ' -CacheRevision {#CmykThumbnailCacheRevision}';
  Executed := Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
    Parameters, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Result := Executed and (ResultCode = 0);
  if not Result then
    Log('[ERROR] color-managed raster thumbnail provider ' + Mode + ' failed; Exec=' +
      IntToStr(Ord(Executed)) + '; ResultCode=' + IntToStr(ResultCode));
end;

function InstallCmykThumbnailProvider: Boolean;
begin
  Result := RunCmykThumbnailProviderAction('Install');
  if not Result then
    MsgBox('扩展图片缩略图组件安装失败。' + #13#10 +
      '安装已停止；请查看安装日志。', mbError, MB_OK);
end;

function UninstallCmykThumbnailProvider: Boolean;
begin
  Result := RunCmykThumbnailProviderAction('Uninstall');
end;

function InstallThumbnailProvider: Boolean;
begin
  Result := False;
  if not RegisterThumbnailProvider then exit;
  if not RunQiewerThumbnailCommand('--qiewer-thumbnail-self-check',
      'Thumbnail Provider self-check') then begin
    MsgBox('Thumbnail Provider self-check 失败，安装已停止。', mbError, MB_OK);
    exit;
  end;
  Result := True;
end;

procedure CleanupOneProviderPattern(const Pattern, CurrentName: String);
var
  FindRec: TFindRec;
  Candidate: String;
begin
  if FindFirst(ExpandConstant('{app}\') + Pattern, FindRec) then begin
    try
      repeat
        if CompareText(FindRec.Name, CurrentName) <> 0 then begin
          Candidate := ExpandConstant('{app}\') + FindRec.Name;
          if FileExists(Candidate) then begin
            if DeleteFile(Candidate) then
              Log('[INFO] Removed stale thumbnail provider: ' + Candidate)
            else
              Log('[WARN] Stale thumbnail provider is still in use; keeping it for this upgrade: ' + Candidate);
          end;
        end;
      until not FindNext(FindRec);
    finally
      FindClose(FindRec);
    end;
  end;
end;

procedure CleanupStaleProviderFiles;
begin
  CleanupOneProviderPattern('QiewerThumbnail_*.dll', '{#ShellProviderFileName}');
  CleanupOneProviderPattern('QiewerImageThumbnail_*.dll', '{#CmykThumbnailFileName}');
end;

procedure SetInstallProgressStatus(const Status, Detail: String; PositionPercent: Integer);
begin
  WizardForm.StatusLabel.Visible := True;
  WizardForm.FilenameLabel.Visible := True;
  WizardForm.StatusLabel.Caption := Status;
  WizardForm.FilenameLabel.Caption := Detail;
  if (PositionPercent > 0) and (WizardForm.ProgressGauge.Max > 0) then begin
    WizardForm.ProgressGauge.Position := (WizardForm.ProgressGauge.Max * PositionPercent) div 100;
  end;
  WizardForm.StatusLabel.Repaint;
  WizardForm.FilenameLabel.Repaint;
  WizardForm.ProgressGauge.Repaint;
  WizardForm.Update;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then begin
    SetInstallProgressStatus('正在配置默认打开程序...', '请稍候，正在向系统注册所选格式关联能力', 82);
    ConfigureSelectedCapabilities;
    SetInstallProgressStatus('正在应用文件格式关联...', '请稍候，正在将选中格式设为 Qiewer 默认打开', 86);
    if not ApplySelectedUserChoiceAssociations then begin
      Log('[WARNING] Could not apply all UserChoice associations automatically; continuing setup.');
    end;
    SetInstallProgressStatus('正在注册缩略图服务组件...', '正在向系统注册 Qiewer Shell COM 扩展组件', 90);
    if not InstallThumbnailProvider then Abort;
    if not InstallCmykThumbnailProvider then Abort;
    // Force only the managed thumbnail formats (JPG and TIFF are families). The
    // Qiewer.Image Thumbnail Handler is also bound to the same raster provider;
    // default-app and file-icon registry state remain outside this path.
    // Registry writes above already notify Shell. Avoid another synchronous
    // association refresh while Setup is finishing.
    SetInstallProgressStatus('正在配置缩略图接管策略...', '正在同步格式缩略图与系统缓存', 94);
    if not RunQiewerThumbnailCommand('--thumbnail-takeover-all --no-shell-refresh',
        'managed thumbnail takeover') then begin
      MsgBox('缩略图接管失败，安装已停止。', mbError, MB_OK);
      Abort;
    end;
    // TypeOverlay/default-app badges and baked thumbnail-format badges are
    // separate Shell layers and therefore get separate targeted refreshes.
    SetInstallProgressStatus('正在刷新系统视图与角标缓存...', '正在向 Windows Explorer 发送更新通知', 97);
    QueueAssociationOverlayRefresh;
    // Refresh only visible PDF/HDR baked badge pixels at Explorer's real size.
    QueueCurrentViewBadgeThumbnailRefresh;
    CleanupStaleProviderFiles;
    RegWriteStringValue(HKCU,
      'Software\Classes\Local Settings\Software\Microsoft\Windows\Shell\MuiCache',
      ExpandConstant('{app}\{#MyAppExeName}.FriendlyAppName'), 'Qiewer');
    SetInstallProgressStatus('安装完成', '即将显示完成页', 100);
  end;
end;

function RestoreThumbnailHandlers: Boolean;
var
  ResultCode: Integer;
  Executed: Boolean;
begin
  // ShellExecAsOriginalUser is not supported by Inno Setup during uninstall.
  // The uninstaller is already elevated; execute Qiewer directly instead.
  Executed := Exec(ExpandConstant('{app}\Qiewer.exe'),
    '--thumbnail-uninstall', ExpandConstant('{app}'), SW_HIDE,
    ewWaitUntilTerminated, ResultCode);
  Result := Executed and (ResultCode = 0);
  if not Result then
    Log('[ERROR] Thumbnail handler restore failed during uninstall; Exec=' +
      IntToStr(Ord(Executed)) + '; ResultCode=' + IntToStr(ResultCode));
end;

function UnregisterThumbnailProvider: Boolean;
var
  ResultCode: Integer;
  Executed: Boolean;
begin
  Executed := Exec(ExpandConstant('{sys}\regsvr32.exe'),
    '/u /s "' + ExpandConstant('{app}\{#ShellProviderFileName}') + '"', '', SW_HIDE,
    ewWaitUntilTerminated, ResultCode);
  Result := Executed and (ResultCode = 0);
  if not Result then
    Log('[ERROR] Thumbnail Provider COM unregister failed; Exec=' + IntToStr(Ord(Executed)) +
      '; ResultCode=' + IntToStr(ResultCode));
end;


function RunFormalRegistryCleanup(const Mode: String): Boolean;
var
  Parameters: String;
  ResultCode: Integer;
begin
  Parameters := '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' +
    ExpandConstant('{app}\association\qiewer-shell-user-cleanup.ps1') +
    '" -Mode ' + Mode + ' -PlanPath "' +
    ExpandConstant('{app}\association\qiewer-owned-registry-values.json') +
    '" -AppDir "' + ExpandConstant('{app}') +
    '" -ShellProviderFileName "{#ShellProviderFileName}"' +
    ' -RasterProviderFileName "{#CmykThumbnailFileName}"';
  ResultCode := -1;
  Result := Exec(ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe'),
    Parameters, ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Result := Result and (ResultCode = 0);
end;

function CleanupFormalRegistryValues: Boolean;
begin
  Result := RunFormalRegistryCleanup('FormalCleanup');
end;

procedure CurUninstallStepChanged(UninstallStep: TUninstallStep);
begin
  if UninstallStep = usUninstall then begin
    if not RestoreUserChoiceAssociations then begin
      MsgBox('原默认打开程序恢复失败，卸载已停止。' + #13#10 +
        '未删除关联备份，可重试卸载。', mbError, MB_OK);
      Abort;
    end;
    if not UninstallCmykThumbnailProvider then begin
      MsgBox('扩展图片缩略图组件恢复失败，卸载已停止。',
        mbError, MB_OK);
      Abort;
    end;
    RestoreModelThumbnailBindings;
    if not RestoreThumbnailHandlers then begin
      MsgBox('缩略图 Handler 恢复失败，卸载已停止；未注销 COM，也未覆盖其他 Provider。',
        mbError, MB_OK);
      Abort;
    end;
    if not UnregisterThumbnailProvider then begin
      MsgBox('Thumbnail Provider 注销失败，卸载已停止；请查看卸载日志。',
        mbError, MB_OK);
      Abort;
    end;
    if not CleanupFormalRegistryValues then begin
      Log('[ERROR] Owned registry value cleanup failed; shared keys and backups retained.');
      Abort;
    end;
  end;
end;
