# AdvancedPreview current-main maintenance guide

Status: **Current**. The module is already merged into Qiewer; do not repeat the historical vendor/`QiewerPreviewBridge` integration procedure.

## 1. Keep the existing boundary

Current integration is:

- `src/advanced_preview_host.*`: Qiewer-owned Host authority and UI/presentation integration;
- `src/ipc/model_worker_preview_bridge.h`: bridge between Host and process transport;
- `src/ipc/model_worker_client_win.h`: worker process/pipe/lease client;
- `tools/model_worker.cpp`: heavy model worker entry;
- `external/QiewerAdvancedPreview`: PreviewCore and rendering implementation.

Do not copy PreviewCore implementation into `src/main.cpp` and do not create another controller around the Host.

## 2. Browse routing

Extension/lightweight routing stays cheap during rapid navigation. Model/deferred-preview formats must not accidentally enter the ordinary raster prefetch/decode path merely because they are in folder enumeration.

## 3. Advanced mode

ViewerApp sends user intent to `AdvancedPreviewHost`. The Host owns current path/generation/mode/presentation. Heavy model/environment work may cross to `QiewerModelWorker`; returned surfaces are presented only after Host currentness checks.

Input/navigation remains Host-owned. Worker controls are execution commands, not authority transfer.

## 4. Resource/process behavior

Shared DXGI surfaces use the common IPC `ResourceLease` contract. Broken worker transport is reset and may be relaunched by later requests. ResourceBudget coordinates pressure but does not own model textures/scene eviction semantics.

## 5. Regression Gate

Before accepting AdvancedPreview changes, test ordinary Qiewer paths plus model rapid-browse placeholder behavior, model entry/exit, HDR 2D/360, PBR, TGA/DDS as applicable, repeated fast switching, resize/DPI, worker crash/restart and immediate close during heavy work.

Architecture changes must also keep `docs/QIEWER_PROCESS_BOUNDARY.md`, `QIEWER_OWNERSHIP_MATRIX.md` and the documentation contract synchronized.
