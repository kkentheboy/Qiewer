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
- Evidence run: GitHub Actions run `33147163633`, job `98770626337`
- PR00A branch head at evidence run: `89fca01f5be28189f0acae772c03ceaff8987c5d`
- Tested pull-request merge SHA: `3007b8913405c6141123c05e13bb83c99fe12c1c`
- Runner: `QIEWER-WIN-BUILDER`; actual labels `[self-hosted, Windows, X64]`; machine `DESKTOP-4NE0I35`; runner `2.337.0`; group `Default`
- CPU/GPU/RAM: `13th Gen Intel(R) Core(TM) i5-13600KF` / `NVIDIA GeForce RTX 4070 Ti` / `63.9 GiB`
- Windows build: `Microsoft Windows 11 专业版 10.0.26200 build 26200`
- VS/MSVC/CMake/Python: `Visual Studio Build Tools 17.14.37`; `VCTools 14.44.35207`; `MSVC 19.44.35228 x64`; `CMake 3.31.6-msvc6`; `Python 3.11.9`

## Build / Tests
The historical frozen source record is not accepted as the Batch 01 Gate. The results below are from the real PR00A self-hosted run identified above.

- Clean checkout SHA verification: `PASS` — `GITHUB_SHA` and checked-out HEAD both `3007b8913405c6141123c05e13bb83c99fe12c1c`; hard reset, `git clean -ffdx`, and clean status verification passed.
- Pinned dependency preparation: `PASS` — verified persistent OpenCV `4.13.0` seed, core pinned dependencies, PDFium runtime, and AdvancedPreview dependencies all passed.
- Clean configure: `PASS` — clean `NMake Makefiles` Release configure with CMake `3.31.6-msvc6`.
- MSVC Release build: `PASS` — full `cmake --build build --verbose` completed with MSVC `19.44.35228 x64`.
- Source validation: `PASS` — `python tools/validate_source.py`.
- Full CTest: `PASS` — `ctest --test-dir build --output-on-failure -C Release`.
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
- Run `33147163633` removed all `AUTO BASELINE PENDING` items by recording real self-hosted evidence; only explicitly allowed `MANUAL BASELINE PENDING` items remain.
- `MANUAL BASELINE PENDING` is permitted only where the fixture or repeatable measurement path is genuinely unavailable; it must not be replaced by estimated values.
- PR00A final branch head must pass the same full Windows Gate before merge.
- All later Batch 01 PRs must cite this baseline and run their Windows Gate on `[self-hosted, Windows, X64]`.
