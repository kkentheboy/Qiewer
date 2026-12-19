param(
    [string]$Docx = "",
    [string]$OutDir = "test_artifacts/active_plan",
    [string]$BuildDir = "build"
)

$ErrorActionPreference = "Stop"
$issues = [System.Collections.Generic.List[string]]::new()

Write-Host "=== [1/4] Checking build directory write access ($BuildDir) ==="
if (Test-Path $BuildDir) {
    $probe = Join-Path $BuildDir ".dsh_write_probe_$([guid]::NewGuid().ToString('N'))"
    try {
        [System.IO.File]::WriteAllText($probe, "ok")
        Remove-Item $probe -Force
        Write-Host "OK: $BuildDir is writable."
    } catch {
        $issues.Add("BUILD_NOT_WRITABLE: '$BuildDir' cannot be written (likely cross-agent/sandbox ACL lock). Error: $($_.Exception.Message)")
    }
} else {
    Write-Host "WARN: '$BuildDir' does not exist yet (will need configure)."
}

Write-Host "=== [2/4] Checking _deps directory ==="
if (-not (Test-Path "_deps") -or ((Get-ChildItem "_deps" -Force -ErrorAction SilentlyContinue | Measure-Object).Count -eq 0)) {
    $issues.Add("DEPS_MISSING: '_deps' is missing or empty. Run tools/bootstrap_deps.ps1 on host before full build.")
} else {
    Write-Host "OK: '_deps' is populated."
}

Write-Host "=== [3/4] Locating MSVC toolchain ==="
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vcvars = $null
if (Test-Path $vswhere) {
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
    if ($vsPath) {
        $candidate = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
        if (Test-Path $candidate) { $vcvars = $candidate }
    }
}
if ($vcvars) {
    Write-Host "OK: MSVC vcvars64.bat -> $vcvars"
} else {
    $issues.Add("MSVC_NOT_FOUND: Could not locate vcvars64.bat via vswhere.")
}

if ($Docx -ne "") {
    Write-Host "=== [4/4] Extracting DOCX plan to UTF-8 Markdown + img ==="
    if (-not (Test-Path $Docx)) {
        $issues.Add("DOCX_NOT_FOUND: '$Docx' does not exist.")
    } else {
        $pyExe = (Get-Command python -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1)
        if (-not $pyExe) { $pyExe = (Get-Command py -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1) }
        if (-not $pyExe) {
            $issues.Add("PYTHON_NOT_FOUND: Python 3 is required to extract DOCX.")
        } else {
            New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
            $pyScript = @'
import sys, zipfile, xml.etree.ElementTree as ET
from pathlib import Path

docx_path = Path(sys.argv[1])
out_dir = Path(sys.argv[2])
img_dir = out_dir / "img"
img_dir.mkdir(parents=True, exist_ok=True)

W = "{http://schemas.openxmlformats.org/wordprocessingml/2006/main}"

def text_of(elem):
    parts = []
    for node in elem.iter():
        if node.tag == W + "t" and node.text:
            parts.append(node.text)
        elif node.tag == W + "br":
            parts.append("\n")
        elif node.tag == W + "tab":
            parts.append("\t")
    return "".join(parts).strip()

lines = []
images = []
with zipfile.ZipFile(docx_path, "r") as zf:
    for name in sorted(zf.namelist()):
        if name.startswith("word/media/") and not name.endswith("/"):
            fname = Path(name).name
            (img_dir / fname).write_bytes(zf.read(name))
            images.append(fname)

    root = ET.fromstring(zf.read("word/document.xml"))
    body = root.find(W + "body")
    for child in body:
        if child.tag == W + "p":
            txt = text_of(child)
            if not txt:
                continue
            pStyle = child.find(f"{W}pPr/{W}pStyle")
            style = pStyle.attrib.get(W + "val", "") if pStyle is not None else ""
            if "Heading1" in style or style in ("1", "Title"):
                lines.append(f"# {txt}")
            elif "Heading2" in style or style == "2":
                lines.append(f"## {txt}")
            elif "Heading3" in style or style == "3":
                lines.append(f"### {txt}")
            else:
                lines.append(txt)
            lines.append("")
        elif child.tag == W + "tbl":
            rows = []
            for tr in child.findall(W + "tr"):
                cells = [text_of(tc).replace("\n", " / ").replace("|", "\\|") for tc in tr.findall(W + "tc")]
                if any(cells):
                    rows.append(cells)
            if rows:
                cols = max(len(r) for r in rows)
                norm = [r + [""] * (cols - len(r)) for r in rows]
                lines.append("| " + " | ".join(norm[0]) + " |")
                lines.append("| " + " | ".join(["---"] * cols) + " |")
                for r in norm[1:]:
                    lines.append("| " + " | ".join(r) + " |")
                lines.append("")

if images:
    lines.append("## Extracted Images")
    for img in images:
        lines.append(f"- [img/{img}]")
    lines.append("")

plan_md = out_dir / "plan.md"
plan_md.write_text("\n".join(lines), encoding="utf-8")
print(f"OK: Extracted -> {plan_md} ({len(images)} images in {img_dir})")
'@
            $pyScript | & $pyExe - $Docx $OutDir
            if ($LASTEXITCODE -ne 0) {
                $issues.Add("DOCX_EXTRACT_FAILED: Python extractor exited with code $LASTEXITCODE.")
            }
        }
    }
} else {
    Write-Host "=== [4/4] No -Docx specified, skipped extraction ==="
}

if ($issues.Count -gt 0) {
    Write-Host ""
    Write-Host "PREFLIGHT FAILED ($($issues.Count) issue(s)):" -ForegroundColor Red
    foreach ($i in $issues) { Write-Host "  - $i" -ForegroundColor Red }
    exit 1
}

Write-Host ""
Write-Host "PREFLIGHT PASSED." -ForegroundColor Green
exit 0