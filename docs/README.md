# Qiewer Documentation Index

This directory separates current Authority from historical implementation evidence.

## Current Authority

Only the files explicitly listed in this section are Current Authority. A file is not Current merely because it lives directly under `docs/`.

- `QIEWER_ARCHITECTURE_STANDARD.md` — highest repository-wide architecture standard.
- `QIEWER_DEVELOPMENT_RULES.md` — hard development and framework rules.
- `QIEWER_OWNERSHIP_MATRIX.md` — writable state ownership plus async lifecycle ownership.
- `QIEWER_DATA_AND_COLOR_CONTRACT.md` — data/color semantics.
- `QIEWER_RESOURCE_AND_ASYNC_RULES.md` — resource and async lifecycle rules.
- `QIEWER_DOCUMENT_MODEL.md` — document/history semantics.
- `QIEWER_PROCESS_BOUNDARY.md` — process and worker boundaries.
- `QIEWER_THUMBNAIL_AND_BADGE_CONTRACT.md` — thumbnail/baked-badge behavior; Shell ownership must also obey root `AGENTS.md`.
- `WINDOWS_REAL_ACCEPTANCE.md` — manual/system-integration acceptance that automation cannot replace.
- `RAW_VISUAL_CORPUS.md` — reference corpus contract required by RAW real-machine acceptance.
- `BUILD_AND_CI_LESSONS.md` — confirmed reusable build/CI failure patterns; not product-state Authority.
- `DEV_RUN.md` — fixed development runtime deployment, rollback and per-user Open With registration.

## Execution plans (non-Authority)

The following documents are planned work and design discussion material, not current implementation Authority or execution authorization. Their files are currently absent from the working tree; the names below preserve navigation context without linking to missing files. Their historical task status is not the status of the current candidate.

- 2026-10-18 audit repairs and sub-agent work plan (`plans/QIEWER_AUDIT_REPAIR_PLAN_20261018.md`, absent) — F1–F19 repair packages, dependencies, worker assignments and verification; historical plan status requires later execution evidence.
- 2026-10-22 window preview and operation UX repair plan (`plans/QIEWER_WINDOW_PREVIEW_AND_OPERATION_UX_PLAN_20261022.md`, absent) — U1–U7 in-app running-image cards, source disposition, cancellation and completion feedback. Section 10 recorded the clarified pre-export choice and user-authorized Undo-backed Split removal. Its former native-recycle prohibition is superseded by the user's 2026-10-25 source-change confirmation policy in Current Authority; the standard native implementation and its real-system acceptance are separate evidence.

## Historical evidence

Retained plans, migration ledgers, execution logs, responsibility snapshots and superseded baselines belong under `docs/history/` and must not override Current Authority. Retired files remain available through Git history for traceability; their removal does not establish acceptance of the current candidate.

- [2026-10-28 audit verification and execution plan](history/QIEWER_AUDIT_EXECUTION_PLAN_20261028.md) — historical format/cache/admission execution record; local implementation and validation completed on 2026-10-29, including C2 and the H2 retain-mechanism decision; missing AI samples/references skipped by user direction; installed-Explorer acceptance remains separate; non-Authority.

The following historical files are also currently absent from the working tree; their existing deletions are preserved:

- PR 1 local candidate execution — `history/PR01_LOCAL_CANDIDATE_EXECUTION_20261016.md`.
- PR 2 delete and behavior execution plan — `history/PR02_DELETE_AND_BEHAVIOR_EXECUTION_PLAN_20261016.md`.
- PR 3 user experience and engineering execution plan — `history/PR03_UX_AND_ENGINEERING_EXECUTION_PLAN_20261016.md`.
- 2026-10-12 Windows data-safety acceptance and supporting artifacts — `history/windows-data-safety-20261012/Qiewer_Windows_Data_Safety_Acceptance.md`; historical HEAD and test results, not acceptance evidence for the current candidate.
