param(
    [ValidateSet('Menu','Dev','Formal','Status')][string]$Mode = 'Menu',
    [string[]]$ExcludeExtensions = @('.psd', '.psb', '.ai'),
    [switch]$IncludeContextMenu,
    [switch]$NoPause
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$bindScript = Join-Path $repoRoot 'tools\bind_dev_default_apps.ps1'
$switchScript = Join-Path $repoRoot 'installer\qiewer-dev-switch.ps1'
$conversionScript = Join-Path $repoRoot 'installer\qiewer-dev-conversion.ps1'
$issPath = Join-Path $repoRoot 'installer\Qiewer_core.iss'

$devRoot = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'Programs\QiewerDev'))
$devExe = Join-Path $devRoot 'Qiewer.exe'
$convBackup = Join-Path $devRoot 'dev_conversion_backup.clixml'
$staleAppKey = 'HKCU:\Software\Classes\Applications\QiewerDev.exe\shell\open\command'
$shellHeaderPath = Join-Path $repoRoot 'src\shell_integration\qiewer_shell_selection.h'

function Get-DevContextMenuActiveState {
    if (-not (Test-Path -LiteralPath $shellHeaderPath -PathType Leaf)) { return $false }
    $headerText = [IO.File]::ReadAllText($shellHeaderPath, [Text.Encoding]::UTF8)
    $m = [regex]::Match($headerText, 'kDevShellDropHostClsidString\[\]\s*=\s*L"(\{[0-9A-Fa-f-]+\})"')
    if (-not $m.Success) { return $false }
    $clsid = $m.Groups[1].Value
    $localServerKey = "HKCU:\Software\Classes\CLSID\$clsid\LocalServer32"
    if (-not (Test-Path -LiteralPath $localServerKey)) { return $false }
    $cmd = [string](Get-ItemProperty -LiteralPath $localServerKey -ErrorAction SilentlyContinue).'(default)'
    $expected = '"' + (Join-Path $devRoot 'QiewerShellDropHost.exe') + '"'
    return ($cmd -and $cmd.Equals($expected, [StringComparison]::OrdinalIgnoreCase))
}

function Write-Section([string]$Title) {
    Write-Host ""
    Write-Host "=== $Title ===" -ForegroundColor Cyan
}

function Get-InstallerExtensions {
    if (-not (Test-Path -LiteralPath $issPath -PathType Leaf)) { return @() }
    $issText = [IO.File]::ReadAllText($issPath, [Text.Encoding]::UTF8)
    $exts = New-Object 'System.Collections.Generic.List[string]'
    $seen = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)
    foreach ($m in [regex]::Matches($issText, "RegisterCapability\('(\.[a-z0-9]+)',\s*\w+ProgIdName\);")) {
        $ext = $m.Groups[1].Value.ToLowerInvariant()
        if ($seen.Add($ext)) { [void]$exts.Add($ext) }
    }
    return @($exts)
}

function Show-Diagnostics {
    Write-Section "Qiewer DEV / 正式版 关联状态"
    $global:LASTEXITCODE = 0
    & $bindScript -Mode Status -ExcludeExtensions $ExcludeExtensions
    if ($LASTEXITCODE -ne 0) {
        Write-Warning "bind_dev_default_apps.ps1 -Mode Status 退出码: $LASTEXITCODE"
    }

    # Check UserChoiceLatest mismatch (Explorer Win11 can keep stale cache hints)
    $diffs = New-Object 'System.Collections.Generic.List[string]'
    foreach ($ext in (Get-InstallerExtensions | Sort-Object)) {
        if ($ExcludeExtensions -contains $ext) { continue }
        $uc = (Get-ItemProperty -LiteralPath "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$ext\UserChoice" -ErrorAction SilentlyContinue).ProgId
        $ucl = (Get-ItemProperty -LiteralPath "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\$ext\UserChoiceLatest\ProgId" -ErrorAction SilentlyContinue).ProgId
        if ($ucl -and $uc -and -not $ucl.Equals($uc, [System.StringComparison]::OrdinalIgnoreCase)) {
            [void]$diffs.Add("  $ext : UserChoice=$uc | UserChoiceLatest=$ucl")
        }
    }
    if ($diffs.Count -gt 0) {
        Write-Host ""
        Write-Host "[提示] 发现 UserChoice 与 UserChoiceLatest 不一致（非 UCPD 保护格式若 HKCU 类别也不同，切换时会同步清理；.pdf 受 UCPD 保护会跳过）：" -ForegroundColor Yellow
        foreach ($line in $diffs) { Write-Host $line }
    }

    # Check stale legacy Applications\QiewerDev.exe pointer
    if (Test-Path -LiteralPath $staleAppKey) {
        $staleCmd = [string](Get-ItemProperty -LiteralPath $staleAppKey -ErrorAction SilentlyContinue).'(default)'
        if ($staleCmd) {
            Write-Host ""
            Write-Host "[提示] 发现旧版历史残留 HKCU\...\Applications\QiewerDev.exe：$staleCmd" -ForegroundColor Yellow
        }
    }

    # Check DEV context menu status (independent opt-in LocalServer32 override)
    Write-Host ""
    $convActive = Get-DevContextMenuActiveState
    if ($convActive) {
        Write-Host "[右键菜单 DEV 覆盖] 已启用（格式转换 / 导出图片 路由到 DEV LocalServer32；验收正式版前请关闭）" -ForegroundColor Yellow
    } elseif (Test-Path -LiteralPath $convBackup -PathType Leaf) {
        Write-Host "[右键菜单 DEV 覆盖] 未启用（保留有历史备份 $convBackup；格式转换 / 导出图片 使用正式版 HKLM）"
    } else {
        Write-Host "[右键菜单 DEV 覆盖] 未启用（格式转换 / 导出图片 使用正式版 HKLM 注册）"
    }

    Write-Host "[说明] 右键「用 Qiewer 打开」(QiewerOpen) 的 DropTarget 目前仅由正式版 HKLM Shell 扩展提供；双击与「打开方式 -> Qiewer」走 ProgID + Applications\Qiewer.exe 切换。" -ForegroundColor DarkGray
}

function Invoke-SwitchToDev([bool]$WithContextMenu) {
    Write-Section "切换到 DEV 版 ($devExe)"
    if (-not (Test-Path -LiteralPath $devExe -PathType Leaf)) {
        throw "未找到 DEV 可执行文件: $devExe。请先运行 tools/dev_run.ps1 -Mode Deploy -BuildDir <build>。"
    }
    Write-Host "排除格式（保持原状）: $($ExcludeExtensions -join ', ')"
    Write-Host "其余所有正式格式（含 .exr、3D、HDR、PIC、RAW、图片）及 Applications\Qiewer.exe（覆盖 .pdf / 打开方式）将切换到 DEV。"
    Write-Host ""

    $global:LASTEXITCODE = 0
    & $bindScript -Mode Apply -ExcludeExtensions $ExcludeExtensions
    if ($LASTEXITCODE -ne 0) {
        throw "切换到 DEV 失败，退出码: $LASTEXITCODE"
    }

    if ($WithContextMenu) {
        Write-Host ""
        if (-not (Get-DevContextMenuActiveState)) {
            Write-Host "正在启用右键菜单 DEV 覆盖（格式转换 / 导出图片）..."
            $global:LASTEXITCODE = 0
            & $conversionScript -Mode Enable
            if ($LASTEXITCODE -ne 0) {
                Write-Warning "启用右键菜单 DEV 覆盖失败，退出码: $LASTEXITCODE"
            }
        } else {
            Write-Host "右键菜单 DEV 覆盖已处于启用状态。"
        }
    }

    Write-Host ""
    Write-Host "[完成] 已切换到 DEV 版。" -ForegroundColor Green
    Write-Host "提示：若右键「用 Qiewer 打开」(QiewerOpen) 仍走正式版，这是因为其 DropTarget 目前仅存在于正式版 HKLM Shell 扩展中。" -ForegroundColor DarkGray
}

function Invoke-SwitchToFormal([bool]$WithContextMenu) {
    Write-Section "切回正式安装版 (HKLM)"
    $global:LASTEXITCODE = 0
    & $switchScript -Mode Disable
    if ($LASTEXITCODE -ne 0) {
        throw "切回正式版失败，退出码: $LASTEXITCODE"
    }

    $convActive = Get-DevContextMenuActiveState
    if ($WithContextMenu -and $convActive) {
        Write-Host ""
        Write-Host "正在关闭右键菜单 DEV 覆盖（格式转换 / 导出图片）..."
        $global:LASTEXITCODE = 0
        & $conversionScript -Mode Disable
        if ($LASTEXITCODE -ne 0) {
            Write-Warning "关闭右键菜单 DEV 覆盖失败，退出码: $LASTEXITCODE"
        }
    } elseif ($convActive) {
        Write-Host ""
        Write-Host "[提醒] 检测到右键菜单 DEV 覆盖仍在启用。如需完全切回正式版，可在菜单中选择 [4] 关闭。" -ForegroundColor Yellow
    }

    Write-Host ""
    Write-Host "[完成] 已切回正式安装版（保留 $($ExcludeExtensions -join ' / ') 原状）。" -ForegroundColor Green
}

function Invoke-ToggleContextMenu {
    Write-Section "切换 DEV 右键菜单（格式转换 / 导出图片）"
    if (-not (Test-Path -LiteralPath $conversionScript -PathType Leaf)) {
        throw "未找到脚本: $conversionScript"
    }
    if (Get-DevContextMenuActiveState) {
        Write-Host "当前 DEV 右键菜单覆盖已启用，正在切回正式版..."
        & $conversionScript -Mode Disable
    } else {
        Write-Host "当前 DEV 右键菜单覆盖未启用，正在启用..."
        & $conversionScript -Mode Enable
    }
}

function Wait-IfNeeded {
    if (-not $NoPause) {
        Write-Host ""
        [void](Read-Host "按回车键继续")
    }
}

if ($Mode -eq 'Status') {
    Show-Diagnostics
    exit 0
}
if ($Mode -eq 'Dev') {
    Invoke-SwitchToDev $IncludeContextMenu.IsPresent
    exit 0
}
if ($Mode -eq 'Formal') {
    Invoke-SwitchToFormal $IncludeContextMenu.IsPresent
    exit 0
}

# Interactive Menu
while ($true) {
    Clear-Host
    Write-Host "=====================================================" -ForegroundColor Cyan
    Write-Host "  Qiewer 格式关联切换工具 (正式版 <-> DEV 版)" -ForegroundColor Cyan
    Write-Host "=====================================================" -ForegroundColor Cyan
    Write-Host "  DEV 路径 : $devExe"
    Write-Host "  排除格式 : $($ExcludeExtensions -join ', ') (保持原状，不修改)"
    Write-Host "  切换范围 : 其余所有正式格式 + Applications\Qiewer.exe"
    Write-Host ""
    Write-Host "  [1] 切换到 DEV 版（重绑关联 + 启用 ProgID / Applications 覆盖）"
    Write-Host "  [2] 切回正式安装版（撤销 DEV 覆盖，回退 HKLM 正式版）"
    Write-Host "  [3] 查看当前完整关联状态"
    Write-Host "  [4] 开启/关闭 DEV 右键菜单（格式转换 / 导出图片）"
    Write-Host "  [0] 退出"
    Write-Host ""
    $choice = (Read-Host "请输入编号 [0-4]").Trim()
    try {
        switch ($choice) {
            '1' { Invoke-SwitchToDev $false; Wait-IfNeeded }
            '2' { Invoke-SwitchToFormal $false; Wait-IfNeeded }
            '3' { Show-Diagnostics; Wait-IfNeeded }
            '4' { Invoke-ToggleContextMenu; Wait-IfNeeded }
            '0' { exit 0 }
            default { Write-Host "无效选项: $choice" -ForegroundColor Yellow; Start-Sleep -Milliseconds 800 }
        }
    } catch {
        Write-Host ""
        Write-Host "[错误] $($_.Exception.Message)" -ForegroundColor Red
        Wait-IfNeeded
    }
}
