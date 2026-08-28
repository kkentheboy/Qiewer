# Qiewer Architecture Migration Pre-change Baseline

> Batch 01 pre-change baseline. All before/after comparisons must use the same self-hosted Windows machine, power/build configuration, and fixture set, or explicitly state that the values are not directly comparable. No value below is invented; unavailable measurements are marked pending.

## Identity
- Repository: `kkentheboy/Qiewer`
- Baseline main HEAD: `8c747a941c4b4b985eb4767a99161c61ddbb9d6d`
- Baseline tree / source fingerprint: `aadc5f5aebbb4a23552337b694c58242cb22e395`
- Qiewer version: `4.5.167`
- Source revision: `V45167_PHASE0_10_FINAL_AUDIT`
- Baseline date: `2026-08-28`
- Required runner labels: `[self-hosted, Windows, X64]`
- Runner name/actual labels: `AUTO BASELINE PENDING — fill from first PR00A self-hosted Gate`
- CPU/GPU/RAM: `AUTO BASELINE PENDING — fill from first PR00A self-hosted Gate`
- Windows build: `AUTO BASELINE PENDING — fill from first PR00A self-hosted Gate`
- VS/MSVC/CMake/Python: `AUTO BASELINE PENDING — fill from first PR00A self-hosted Gate`

## Build / Tests
The historical frozen source record is not accepted as the Batch 01 Gate. The rows below must be replaced with results from the self-hosted PR00A run before merge.

- Clean checkout SHA verification: `AUTO BASELINE PENDING`
- Clean configure: `AUTO BASELINE PENDING`
- MSVC Release build: `AUTO BASELINE PENDING`
- Source validation: `AUTO BASELINE PENDING`
- Full CTest: `AUTO BASELINE PENDING`
- Thumbnail provider isolated result: `MANUAL BASELINE PENDING — no standalone fixture command has yet been identified in this batch`
- Hosted CI: `NOT USED for Batch 01 Gate`
- Real Windows acceptance baseline: `MANUAL BASELINE PENDING`

Historical reference only (`SOURCE_REVISION.txt`, not the new Gate):
- Local Windows Build: `PASS`
- Local Source Validation: `PASS 151`
- Local CTest: `98/98 PASS`
- Thumbnail Provider Probe: `PASS`
- Previous GitHub Windows Gate: `BLOCKED before runner assignment`
- Previous Real Windows Acceptance: `PENDING`

## Performance baseline
No reproducible fixture/benchmark set is committed for these user-visible timings at the frozen main HEAD. Per Batch 01 rules, values are not guessed. They remain manual baseline items until the same fixture set can be measured on the self-hosted runner or on the designated Windows acceptance machine.

| Scenario | Fixture | Metric | Baseline | Notes |
|---|---|---|---:|---|
| Cold start | not fixed | ms | MANUAL BASELINE PENDING | same machine/config required |
| JPG first visible | not fixed | ms | MANUAL BASELINE PENDING | fixture required |
| JPG next navigation | not fixed | ms | MANUAL BASELINE PENDING | fixture required |
| PNG first visible | not fixed | ms | MANUAL BASELINE PENDING | fixture required |
| Large TIFF/EXR first visible | not fixed | ms | MANUAL BASELINE PENDING | fixture required |
| Large TIFF/EXR viewport | not fixed | ms | MANUAL BASELINE PENDING | fixture required |
| PDF first page | not fixed | ms | MANUAL BASELINE PENDING | fixture required |
| PDF next page | not fixed | ms | MANUAL BASELINE PENDING | fixture required |
| RAW preview | not fixed | ms | MANUAL BASELINE PENDING | fixture required |
| RAW full | not fixed | ms | MANUAL BASELINE PENDING | fixture required |
| AI open / first visual | not fixed | ms | MANUAL BASELINE PENDING | fixture required |
| 3D enter / first frame | not fixed | ms | MANUAL BASELINE PENDING | fixture required |
| Edit eye-toggle | not fixed | ms | MANUAL BASELINE PENDING | target <=100 ms where applicable |

## Resource baseline
- ordinary browse peak RAM: `MANUAL BASELINE PENDING`
- RAW peak RAM: `MANUAL BASELINE PENDING`
- PDF RAM/handles: `MANUAL BASELINE PENDING`
- large TIFF/EXR peak RAM: `MANUAL BASELINE PENDING`
- 3D VRAM: `MANUAL BASELINE PENDING`
- worker/process count after repeated enter/exit: `MANUAL BASELINE PENDING`

## Product behavior guards
- Compare automatic version group/strip is present at frozen 4.5.167 baseline: `YES — known conflict; PR00 must remove it`.
- Final desired rule: `NO automatic version stack/group/association/display; pane label may display the current filename suffix only`.

## Traceability / update rule
- This document records the source baseline that later PRs modify, not the PR00A documentation commit itself.
- PR00A must not merge while any `AUTO BASELINE PENDING` item remains.
- `MANUAL BASELINE PENDING` is permitted only where the fixture or repeatable measurement path is genuinely unavailable; it must not be replaced by estimated values.
- All later Batch 01 PRs must cite this baseline and run their Windows Gate on `[self-hosted, Windows, X64]`.
