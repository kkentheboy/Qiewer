# Qiewer Process Boundary

Status: **Current**. Process isolation changes execution location, never business authority by itself.

## 1. Common wire contract

`src/ipc/process_contract.h` defines the shared envelope:

- magic `QIPC`;
- protocol version **1.0** (`kProtocolMajor=1`, `kProtocolMinor=0`);
- bounded control payload;
- `RequestId`;
- carried `GenerationTag`;
- `ResourceId`;
- `SurfaceDescriptor`;
- `ResourceLease`;
- CPU shared-memory or DXGI shared-NT-handle transport.

A protocol major mismatch is rejected. A newer minor than the Host supports is rejected by the current compatibility rule.

## 2. Host Authority

The Host keeps user-visible/session state:

- current file/path and ordinary navigation;
- current PDF page, zoom/fit, selection and generations;
- AdvancedPreview mode/path/generation/presentation decision;
- edit/document selection/history/dirty state;
- final stale-result/commit decision.

Only Host Runtime/Session authorities may mint/invalidate generations.

Ordinary PDF closes its backend on final wrapper release. The single PDF worker
transport has a lifetime lease so late release of an old wrapper cannot close a
newer open. Explicit document open obtains fresh same-path metadata; transport
recovery preserves the current lease's eventual cleanup obligation. This lease
is also protected from an already-cancelled queued open: after acquiring the
transport lock, that open returns before resetting the live backend or lease. The lease
does not own page selection, view state, cache identity or Host generation.

## 3. Worker Authority

A Worker may own only execution-local state needed to service requests:

- parser/backend session;
- render/decode temporary state;
- execution-local cache/quota;
- worker scene/text/backend resources;
- exported shared resource until released/reset.

A Worker does not own current page/file/zoom/selection/mode/tool/dirty state. It receives RequestId/generation as input and returns results tagged with them.

## 4. RAW worker

Qiewer already had RAW process isolation. The RAW worker performs LibRaw open/unpack and the production RawCore path after unpack for supported classic Bayer data.

Current behavior:

- RawCore produces scene/working-linear RGB;
- supported production RAW input uses RawCore;
- unsupported/fault paths retain the guarded legacy LibRaw processed-RGB fallback;
- prepared RawCore work may use optional CUDA acceleration and falls back to the frozen CPU implementation when CUDA is unavailable/fails;
- RAW worker does not own Viewer navigation or display-generation authority.

For a conservatively detected all-neutral ARW embedded JPEG, the same isolated
LibRaw production worker may return a version-guarded `half_size` color draft.
It is a bounded sensor development, not a second renderer and not a Full RAW
then resize. `ViewerApp` retains the generation, timeout, color-authority and
final presentation decision: it substitutes the draft only when sampled output
has meaningful color, while Full RAW remains the existing separate quality path.

## 5. 3D / AdvancedPreview worker

Host side:

- `AdvancedPreviewHost` owns current path/generation, mode intent, pending request policy, UI/surface presentation and final `CompletionStillCurrent`/apply decision;
- `ModelWorkerPreviewBridge` binds the worker and shared resource to the Host integration.

Worker side:

- `QiewerModelWorker.exe` executes heavy model/scene/render work;
- model protocol supports load/stage/activate, environment, control, release and shutdown;
- rendered surfaces are returned through a DXGI shared NT handle + `ResourceLease`.

`ModelWorkerClient` resets a broken worker/pipe; later work may launch it again. A worker exit cannot make an old generation current.

## 6. Ordinary PDF worker

Host side:

`PdfSessionRuntime` remains the writable authority for document-active state, current page, zoom/fit, page selection, search/gallery/export generations and cancellation tokens.

Worker side:

`tools/pdf_backend_worker.cpp` uses the existing `PdfDocumentSession` and text backend to execute open/page descriptor/render/text/search work and maintain a bounded worker-local render cache.

The ordinary backend is **WinRT `Windows.Data.Pdf`** (`src/pdf_document.cpp`) behind the worker façade; that execution boundary does not replace the backend with PDFium.

## 7. AI PDFium is a separate boundary

`external/AiElementEdit` dynamically uses PDFium/native Illustrator recovery for object-level AI import/edit semantics. That PDFium runtime belongs to the AI capability.

It is not:

- the ordinary PDF browse backend;
- the owner of `PdfSessionRuntime` state;
- a second global PDF parser authority.

Do not route ordinary PDF browsing through AI PDFium without a separate backend migration Gate.

## 8. SharedSurface / ResourceLease ownership

For shared process results:

1. worker creates/exports the backing resource;
2. descriptor validates width/height/stride/format/transport;
3. lease validates resource id, lease id, byte size and handle type;
4. client receives its transferred Win32/DXGI handle lifetime;
5. Host checks RequestId/generation/capability identity before presenting;
6. release/reset/shutdown tears down the lease/handle and worker resource.

`handleValue` is transport-local. Never persist it in `QiewerDocument` or treat it as a cross-run resource id.

## 9. Crash / restart

On pipe break/worker exit:

- current call fails as transport/operation failure;
- client records/attaches exit diagnostics where implemented;
- worker transport/process handles are reset;
- partial resources are discarded;
- the Host Session remains authoritative;
- a later request may recreate the worker;
- old results remain unable to commit because Host generation/path/page checks still apply.

## 10. Shutdown

Host lifecycle owner initiates shutdown. Client sends best-effort worker Shutdown, then resets pipes/process/job/handles; in-process owner joins local threads. Shared resources must not outlive the client/worker lifetime that owns their lease.

Window close while worker work is active is a required stress Gate.

## 11. Future worker rule

A new worker proposal must specify:

- which existing Host owner remains authoritative;
- exact work moved out of process;
- protocol version/messages;
- RequestId and GenerationTag behavior;
- surface/blob transport and max sizes;
- handle/lease ownership;
- cache quota/reclaim owner;
- crash/restart/fallback;
- shutdown ordering.

If the proposal also moves business authority, it is not a worker-only change and requires a separate architecture decision.
