# Fixed development runtime

`%LOCALAPPDATA%\Programs\QiewerDev\` is the dedicated, fixed location for manual runtime and file association verification. It is completely decoupled from `build/`, `out/`, `dist/`, worktrees, and code checkouts.

The mechanism avoids creating secondary application identities or modifying Windows `UserChoice` or Explorer `OpenWithList` MRU tables. Instead, it relies on Windows `HKEY_CLASSES_ROOT` (HKCR) merge rules: creating an open command under `HKCU\Software\Classes\<ProgId>\shell\open\command` overrides the formal installation's `HKLM` command for the current user while preserving existing file associations and `UserChoice` without hash conflicts.

The formal installer registers checked formats and passes only the current selection to its post-install default-app confirmation flow. Windows owns the actual default choice; Qiewer checks the effective executable and guides pending formats to native confirmation. An upgrade keeps the current choices, capabilities and uninstall backups for unchecked formats, including choices that resolve to the Dev command. The Dev switch controls the command behind a Qiewer ProgID. Windows default-app selection determines which ProgID a file uses.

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
- New deployments include and verify the independent `QiewerShellDropHost.exe`.
  Backing up/restoring an older bundle may omit this newly introduced transport;
  this exception never permits a new deployment with a missing transport. Existing
  files keep their normal copy/hash/locking checks. A transport already present
  remains available when restoring a legacy bundle's Viewer and dependencies.
- A declared `CMAKE_RUNTIME_OUTPUT_DIRECTORY` child of the validated build directory is supported by both `Deploy` and `Verify`. Complete the helper/DLL bundle in that output directory before deployment; the original Release NMake or Ninja cache and source ownership checks still apply.
- `Rollback` restores the complete prior bundle from `last_good/`.
- If the development runtime is already enabled, double-clicking any file in Explorer immediately executes the newly deployed build. You do not need to redo file associations on each PR.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Inspect
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Rollback
```

## Enable / Disable Development Runtime

The format-conversion DEV context menu is a separate opt-in preview. First deploy
and verify the complete fixed runtime, then inspect `installer/qiewer-dev-conversion.ps1 -Mode Plan`. It lists the exact HKCU named values and backup path without writing.
After the required system-integration authorization and final confirmation,
`-Mode Enable` temporarily routes the existing conversion verbs to the independent
LocalServer32 host next to the fixed Viewer.
The DEV class's AppID mapping and matching per-user AppID description are part
of the same typed backup/ownership plan; they introduce no RunAs identity or
custom permission ACL. `-Mode Disable` restores only values still matching the
preview, retaining later third-party edits and pruning only
new, empty nodes. Typed backups remain in the fixed DEV directory after rollback.
Disable can restore an intact backup even when the Viewer or Drop Host executable
is missing; only Enable requires the complete runtime.
No DEV DLL is loaded into Explorer; default associations and the ordinary DEV
ProgID switch are independent. Disable this preview when returning to formal
installation acceptance, because the HKCU override otherwise continues to win
over a later installation's HKLM conversion verb.

The same preview plan includes the installer's PSD/PSB, AI, and RAW `导出图片`
verbs (derived from the installer, whose RAW participation derives from
`FormatFeature::Raw` in `format_catalogue.h`), routed to `--export-image`
through the explicit DEV Export Image Drop Host COM class. It derives the
PSD/PSB Shell verb order from the installer: canonical Open/Edit, followed by
adjacent `QiewerOpen` and `QiewerExportImage`. Neither Qiewer verb is pinned to
the menu top or bottom. Open commands and selection transports retain their
owners. `--export-psd` remains a compatibility alias in `Qiewer.exe`
forwarding to the same `AutoExportImage` intent.
Older conversion-only, conversion-plus-export and superseded Position backups
are still validated against their exact original plans before Disable; Disable then
Enable (with the required system-integration confirmation) installs the expanded
plan. Existing backups are never replaced by a repeated Enable.

Explicit production export regression (project-local real PSD/PSB inputs are
copied into the output directory before any export):

```powershell
python tools/test_batch_conversion_gui.py --psd-export build/Qiewer.exe out/psd-export-check <real.psd> <real.psb>
```

This bounded test exercises `--export-image` and legacy `--export-psd`
forwarding, actual alpha routing, full-size RGB/CMYK/ICC/16->8 export,
multi-artboard AI & non-thumbnail failure paths, RAW full-decode failure
non-fallback, numbered collisions, retained sources, and comparison with the
viewer decoder's RGB output. The independent Shell host test also accepts
PSD/PSB/AI/RAW sources to exercise CF_HDROP through either the built DLL or the
DEV LocalServer host without registration. These tests do not establish
installed Explorer visual acceptance.

Real preview operations run the same registration script in a local
Windows-created, unelevated 64-bit process. The desktop transport owns no
registration policy or backup: `qiewer-dev-conversion.ps1` remains the sole
writer and restores original registry types and unexpanded data. This matters
when a command host supplies an isolated registry view: its own HKCU read-back
can succeed even though Explorer and the COM activation service cannot see the
values. Enable additionally reads every planned string through the independent
Windows registry provider before reporting success; failure uses the existing
owned-value rollback. The transport checks the requested user's SID, never
requests elevation or changes a job/security policy, and stores its bounded
execution result only under the project's `out/` directory. Plan and in-memory
tests do not launch the desktop transport.

Enabling and disabling the development runtime are explicit, symmetric actions:

```powershell
# Enable: overrides HKCU open commands for the 12 formal ProgIDs -> %LOCALAPPDATA%\Programs\QiewerDev\Qiewer.exe
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Enable

# Disable: removes HKCU overrides, restoring automatic fallback to C:\Program Files\Qiewer\Qiewer.exe
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Disable
```

- `Enable` requires a verified `Qiewer.exe` in `%LOCALAPPDATA%\Programs\QiewerDev\`. It records a snapshot of preexisting HKCU keys before writing overrides, including `HKCU\Software\Classes\Applications\Qiewer.exe\shell\open\command` (so UCPD-protected `.pdf` bindings or "Open with Qiewer" selections resolving to `Applications\qiewer.exe` switch with the ProgIDs).
- `Disable` only undoes entries created or modified by this mechanism (including `Applications\Qiewer.exe`). Preexisting keys and custom commands are preserved.
- `Inspect` reports the active status of each ProgID plus `Applications\Qiewer.exe` and highlights any format (derived from `installer/Qiewer_core.iss`) whose current `UserChoice` points outside `Qiewer.*` (e.g., custom third-party associations) so they can be reviewed without script interference.
- For one-click interactive switching (excluding `.psd`, `.psb`, `.ai` while including `.exr` and all other formal formats), run `switch_qiewer_dev.cmd` at the repository root (delegating to `tools/switch_dev_associations.ps1`, `tools/bind_dev_default_apps.ps1`, `installer/qiewer-dev-switch.ps1`, and optionally `installer/qiewer-dev-conversion.ps1`). The `QiewerOpen` right-click verb's `DropTarget` remains owned by the formal `HKLM` Shell extension.
