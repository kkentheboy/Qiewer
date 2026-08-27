param()

$ErrorActionPreference = 'Stop'

# Qiewer owns these COM class IDs. Older installer revisions could leave a
# per-user COM registration behind. HKCR merges HKCU\Software\Classes ahead of
# HKLM\Software\Classes, so a stale user-level entry can shadow the current
# machine-wide content-hashed shell DLL even when regsvr32 succeeds.
$clsids = @(
    '{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}',
    '{C412FD39-2F40-4A0D-B091-924BAAA99289}',
    '{A2D3C98D-1B7C-4C0C-9F4A-5C9D4D8E2B31}',
    '{9D35BC11-E109-43B2-A212-DBB33846FE16}',
    '{6A6A0C84-D721-4A43-B3DA-412F7A549DB2}',
    '{442C9D47-882F-4106-8CC1-8B0CA58D22F8}'
)

foreach ($clsid in $clsids) {
    $paths = @(
        "Registry::HKEY_CURRENT_USER\Software\Classes\CLSID\$clsid",
        "Registry::HKEY_CURRENT_USER\Software\Classes\Wow6432Node\CLSID\$clsid"
    )
    foreach ($path in $paths) {
        if (Test-Path -LiteralPath $path) {
            Remove-Item -LiteralPath $path -Recurse -Force
        }
    }
}


# Raster thumbnail providers were also registered per-user by older maintenance
# revisions. Remove only handler values that point to a Qiewer-owned CLSID so
# unrelated user thumbnail providers remain untouched.
$rasterClsids = @(
    '{754A66FE-D13E-445B-BA7E-579086FF282B}',
    '{D6F91A44-DE6E-4D70-B1D4-B4B80BF42711}',
    '{1B35749A-E425-4093-A2B0-6105FA229688}',
    '{941ABA94-C031-4E50-8A82-438105714A7A}',
    '{C33C974B-EB69-45D6-974D-C3D46AFECA3F}',
    '{17390796-9EF2-4EB9-A67D-664188865DFD}',
    '{9B6A81F4-1A4F-4A74-9EF9-53D9149B82C1}',
    '{32EE21D9-8A61-4EE6-B5C4-A93CA1CB682F}',
    '{F73C581D-C0AF-4EC2-99F1-F76AC82C340F}',
    '{FB62EB11-BECF-4D89-904A-1C8CEF675117}',
    '{0FE8F3A3-87CF-4EAA-8DFD-14B868FEA605}',
    '{32EEB9A8-7AEC-4C89-9FB4-631F2E130764}',
    '{F73C9AE0-41E8-4BC4-9C11-0E448E467A32}',
    '{FB62E4C3-9360-4914-9CCC-4030C76D095B}',
    '{0FE8A842-14F1-4EA5-BC48-4878229DA287}'
)
$thumbGuid = '{E357FCCD-A995-4576-B01F-234630154E96}'
$rasterExtensions = @('.gif', '.jpg', '.jpeg', '.jpe', '.jfif', '.tif', '.tiff', '.exr', '.hdr', '.pic', '.tga', '.pxr', '.iff', '.eps', '.svg')
$userClassesRoot = 'Registry::HKEY_CURRENT_USER\Software\Classes'

$legacyPhotoThumbnailClsid = '{C7657C4A-9F68-40fa-A4DF-96BC08EB3551}'
$legacyGenericImageThumb = Join-Path $userClassesRoot "Qiewer.Image\ShellEx\$thumbGuid"

function Test-QiewerRasterClsid([string]$value) {
    if ([string]::IsNullOrWhiteSpace($value)) { return $false }
    foreach ($owned in $rasterClsids) {
        if ($value -ieq $owned) { return $true }
    }
    return $false
}

# Clear only stale Qiewer-owned/user-shadow values (or Qiewer's historical
# reference to the stock Windows provider) so the machine-wide current binding
# can win. Unknown third-party values are deliberately left untouched.
if (Test-Path -LiteralPath $legacyGenericImageThumb) {
    $current = [string]((Get-Item -LiteralPath $legacyGenericImageThumb).GetValue(''))
    if (($current -ieq $legacyPhotoThumbnailClsid) -or (Test-QiewerRasterClsid $current)) {
        Remove-Item -LiteralPath $legacyGenericImageThumb -Recurse -Force
    }
}

foreach ($ext in $rasterExtensions) {
    foreach ($prefix in @('', 'SystemFileAssociations\')) {
        $handlerPath = Join-Path $userClassesRoot ($prefix + "$ext\ShellEx\$thumbGuid")
        if (-not (Test-Path -LiteralPath $handlerPath)) { continue }
        $current = [string]((Get-Item -LiteralPath $handlerPath).GetValue(''))
        if (Test-QiewerRasterClsid $current) {
            Remove-Item -LiteralPath $handlerPath -Recurse -Force
        }
    }
}

foreach ($owned in $rasterClsids) {
    foreach ($classRoot in @(
        "Registry::HKEY_CURRENT_USER\Software\Classes\CLSID\$owned",
        "Registry::HKEY_CURRENT_USER\Software\Classes\Wow6432Node\CLSID\$owned"
    )) {
        if (Test-Path -LiteralPath $classRoot) {
            Remove-Item -LiteralPath $classRoot -Recurse -Force
        }
    }
}

# Remove legacy per-user copies of the QiewerCompare static verb as well.
# Current releases own the verb machine-wide under SystemFileAssociations.
$associationRoot = 'Registry::HKEY_CURRENT_USER\Software\Classes\SystemFileAssociations'
if (Test-Path -LiteralPath $associationRoot) {
    Get-ChildItem -LiteralPath $associationRoot -ErrorAction SilentlyContinue | ForEach-Object {
        $verbPath = Join-Path -Path $_.PSPath -ChildPath 'shell\QiewerCompare'
        if (Test-Path -LiteralPath $verbPath) {
            Remove-Item -LiteralPath $verbPath -Recurse -Force
        }
    }
}

# Default-app ownership is intentionally untouched here. This cleanup is limited
# to stale Qiewer-owned shell/COM registrations.

exit 0
