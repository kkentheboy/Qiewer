# Phase 18 WIP - GitHub / Windows Gate Handoff

Status: **WIP. Do not treat this package as a passed Phase 18 release.**

Baseline: `Qiewer_v4.5.167_MODV3_Phase17_TEMPORARY_GROUP_BEHAVIOR.zip`

Current Phase 18 target: move RecipeSave orchestration behind `RecipeSaveRuntime` behavior APIs.

Current work already applied:
- generation / per-file cancellation ownership moved toward RecipeSaveRuntime;
- queue replacement / deduplication and pending accounting moved toward RecipeSaveRuntime;
- worker wait/stop/join and completion bookkeeping moved toward RecipeSaveRuntime;
- shutdown cancellation now adjusts queued pending accounting instead of leaving stale "still saving" state;
- an independent RecipeSave state-machine test has been used locally to verify stale-generation replacement and pending-count cleanup.

Still required before Phase 18 can pass:
1. Windows/MSVC full configure and compile.
2. CTest on Windows.
3. Phase 17 -> Phase 18 formal Python-contract comparison with PASS->FAIL = 0.
4. Final source/ownership audit and clean delivery ZIP.

GitHub Actions:
`.github/workflows/qiewer-windows-gate.yml` runs the Windows gate automatically on push / pull request / manual dispatch.

Important boundary:
- actual decoding/rendering/WIC file writing remains outside RecipeSaveRuntime;
- RecipeSaveRuntime owns scheduling/accounting/lifecycle, not image algorithms or Windows UI behavior.
