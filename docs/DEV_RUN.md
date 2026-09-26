# Fixed development runtime

`dev_run/` is the ignored, fixed location for manual file association tests. It is
separate from `build/`, `out/`, `dist/`, installer staging, and PR builds. The
scripts do not change the formal installer or its release/CI flow.
The location is always in the primary Git checkout (the parent of the shared
`.git` directory), including when a build or this script runs from a registered
Git worktree.

## Deploy after internal validation

Build and test in the ordinary build directory. Once that specific candidate
passes the relevant internal checks, deploy it with its explicit CMake build
directory (NMake, Release):

```powershell
$RepoRoot = (Resolve-Path (git rev-parse --show-toplevel)).Path
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Deploy -BuildDir (Join-Path $RepoRoot 'build')
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Verify -BuildDir (Join-Path $RepoRoot 'build')
```

The script derives `Qiewer.exe` from that build directory and the root Qiewer
target's NMake output. It never searches for a newest EXE. It stages the main
EXE, runtime DLLs, four helper EXEs, Restore runtime and face cascades, then
checks each copied file. `Qiewer.last_good.exe` and `last_good/` retain the
previous complete working bundle before replacement. A running or locked
`dev_run/Qiewer.exe` stops deployment with an error; no process is terminated.
The first deployment has no previous fixed version; the next deployment creates
the first `last_good` backup.
For a registered worktree, pass its actual build directory to both commands;
the script checks that the build belongs to the same Git repository and verifies
the fixed EXE against that worktree's Qiewer target output.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Inspect
powershell -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Rollback
```

Rollback restores the complete prior bundle to the same fixed path. Windows
registration needs no change after a deploy or rollback.

## Development identity

First inspect the installed formal Qiewer's current `Capabilities` list, then
register the development entry for that exact extension set:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File installer/qiewer-dev-associations.ps1 -Mode Inspect
powershell -NoProfile -ExecutionPolicy Bypass -File installer/qiewer-dev-associations.ps1 -Mode Register
```

`Register` requires a deployed EXE. It adds `Qiewer Development` to the current
user's RegisteredApplications, creates distinct `Qiewer.Dev.*` ProgIDs pointing
to `dev_run/Qiewer.exe`, and advertises them through per-extension
`OpenWithProgids`. This follows the discoverability part of the formal installer's
`RegisterCapability` logic. The formal `qiewer-associations.ps1` handles
`UserChoice` and therefore is not called here. The development script never
changes `UserChoice`, extension default values, HKLM, or HKCR. Choose Qiewer
Development as a default manually in Windows once, if desired.

To switch the currently advertised format set to the development app in one
operation, inspect the current choices and then apply the bulk default change:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File installer/qiewer-dev-defaults.ps1 -Mode Inspect
powershell -NoProfile -ExecutionPolicy Bypass -File installer/qiewer-dev-defaults.ps1 -Mode Apply
```

The bulk operation uses the same bundled PS-SFTA helper as the formal installer.
It saves the previous per-extension defaults in ignored
`dev_run/previous_default_apps.json` before changing any default. Later PR
deployments only replace the fixed runtime files and do not reselect defaults.
To restore the saved defaults, run `-Mode Restore`; it changes only extensions
that still point to the development ProgID, leaving later manual choices alone.
Restore defaults before unregistering the development app.

Rerun `Register` after changing the formal installer's selected formats. To
remove only this development registration:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File installer/qiewer-dev-associations.ps1 -Mode Unregister
```
