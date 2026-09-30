# Qiewer AdvancedPreview hook map — Final HEAD

Status: **Current symbol map**. Do not use historical 4.5.91 line numbers or the retired first-integration bridge API.

## `src/advanced_preview_host.h/.cpp`

This is the Qiewer-owned integration authority.

- current path/generation are the only commit identity for AdvancedPreview work;
- `OnCurrentFileChanged`, `RequestProbe`, `RequestBrowse2D`, `RequestAdvanced`, environment requests and `ApplyCompletion` are the Host seam;
- Host owns child-surface visibility/resize/input/mode/presentation;
- pending heavy work remains bounded and stale completion is rejected.

## `src/ipc/model_worker_preview_bridge.h`

This bridges Host requests to the isolated model worker and binds shared-resource budgeting. It does not own Viewer navigation or generation.

## `src/ipc/model_worker_client_win.h`

- launches/resets `QiewerModelWorker.exe`;
- sends versioned RequestId + carried generation messages;
- owns client-side pipe/process/job/transferred-handle lifetime;
- resets broken transport and lets later requests relaunch the worker.

## `tools/model_worker.cpp`

Worker-side heavy model/scene/render execution. It may own execution-local scene/resources only. It must not acquire current path/mode/presentation authority.

## `src/main.cpp` / ViewerApp implementation fragments

ViewerApp remains the sole composition root. It routes file change, toolbar/input/navigation and viewport events to `AdvancedPreviewHost`. Do not add a second AdvancedPreview controller or duplicate Host state in an implementation fragment.

## `CMakeLists.txt`

Current main already vendors `external/QiewerAdvancedPreview`, builds the worker/integration targets and marks ViewerApp fragments as private implementation pieces. Future changes should modify current targets rather than re-running the original vendor/link recipe.

## Regression boundary

Any hook change must preserve ordinary raster fast paths, rapid-navigation no-parse-storm behavior, path+generation stale-result rejection, worker crash/reset, shared-surface lifetime and clean close/exit.
