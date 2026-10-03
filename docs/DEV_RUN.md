# Fixed development runtime

`%LOCALAPPDATA%\Programs\QiewerDev\` is the dedicated, fixed location for manual runtime and file association verification. It is completely decoupled from `build/`, `out/`, `dist/`, worktrees, and code checkouts.

The mechanism avoids creating secondary application identities or modifying Windows `UserChoice` or Explorer `OpenWithList` MRU tables. Instead, it relies on Windows `HKEY_CLASSES_ROOT` (HKCR) merge rules: creating an open command under `HKCU\Software\Classes\<ProgId>\shell\open\command` overrides the formal installation's `HKLM` command for the current user while preserving existing file associations and `UserChoice` without hash conflicts.

## 12 Formal ProgIDs

The development switch manages only the 12 ProgIDs defined by the formal installer (`installer/Qiewer_core.iss`):
- `Qiewer.Image` (JPG, PNG, BMP, GIF, WEBP, TIFF, HEIC, AVIF, etc.)
- `Qiewer.PSD` (PSD, PSB)
- `Qiewer.AI` (Adobe Illustrator)
- `Qiewer.PDF` (PDF document)
- `Qiewer.FBX` (3D FBX)
- `Qiewer.OBJ` (3D OBJ)
- `Qiewer.STL` (3D STL)
- `Qiewer.GLB` (3D GLB)
- `Qiewer.GLTF` (3D GLTF)
- `Qiewer.HDR` (High Dynamic Range)
- `Qiewer.EXR` (OpenEXR)
- `Qiewer.PIC` (Softimage PIC)

## Daily PR workflow

Every PR continues to build and validate in its ordinary `build/` or `out/` directory. Once the candidate passes internal gates and targeted contracts, deploy the validated Release bundle to the fixed directory:

```powershell
$RepoRoot = (Resolve-Path (git rev-parse --show-toplevel)).Path
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Deploy -BuildDir (Join-Path $RepoRoot 'build')
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Verify -BuildDir (Join-Path $RepoRoot 'build')
```

- `Deploy` checks that the fixed `Qiewer.exe` is not running or locked, preserves the prior bundle in `last_good/`, and copies all validated runtime files (`Qiewer.exe`, helpers, DLLs, and cascades).
- `Verify` ensures that the deployed `Qiewer.exe` SHA256 exactly matches the validated build output.
- A declared `CMAKE_RUNTIME_OUTPUT_DIRECTORY` child of the validated build directory is supported by both `Deploy` and `Verify`. Complete the helper/DLL bundle in that output directory before deployment; the original Release NMake cache and source ownership checks still apply.
- `Rollback` restores the complete prior bundle from `last_good/`.
- If the development runtime is already enabled, double-clicking any file in Explorer immediately executes the newly deployed build. You do not need to redo file associations on each PR.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Inspect
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Rollback
```

## Enable / Disable Development Runtime

Enabling and disabling the development runtime are explicit, symmetric actions:

```powershell
# Enable: overrides HKCU open commands for the 12 formal ProgIDs -> %LOCALAPPDATA%\Programs\QiewerDev\Qiewer.exe
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Enable

# Disable: removes HKCU overrides, restoring automatic fallback to C:\Program Files\Qiewer\Qiewer.exe
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Disable
```

- `Enable` requires a verified `Qiewer.exe` in `%LOCALAPPDATA%\Programs\QiewerDev\`. It records a snapshot of preexisting HKCU keys before writing overrides.
- `Disable` only undoes entries created or modified by this mechanism. Preexisting keys and custom commands are preserved.
- `Inspect` reports the active status of each ProgID and highlights any format whose current `UserChoice` points outside `Qiewer.*` (e.g., custom third-party associations) so they can be reviewed without script interference.
