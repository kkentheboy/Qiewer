# Qiewer Process Boundary

HDR observation retains the same-source bounded 2D presentation and its view
transform in the existing PreviewCore session. Explicit exit restores that
static presentation on the same surface. If activation preceded a 2D commit,
the existing Browse2D request prepares the flat result while the last complete
preview remains visible. Navigation, terminal failure and shutdown retire the
applicable presentation through the existing owners.

Temporary-group store access keeps the existing bounded named-mutex wait.
Lock contention is a typed `Busy` result, never a valid empty store. Read,
parse and unsupported-version failures similarly prohibit mutation, so another
process's store cannot be replaced because the current process could not read
it. Controlled GUI checks redirect both store and mutex identity to their
project-local test root/process; production persistence retains its original
location and synchronization owner.

Status: **Current**. Process isolation changes execution location, never business authority by itself.

Interactive installation tracks only its current checkbox expansion via
`SelectedDefaultAppExtensions` while registering capabilities; historical
capabilities and advertise-only DDS/TGA entries do not expand it. At the end
of interactive `ssPostInstall`, Setup runs `Qiewer.exe --check-default-apps
"<exts>" --write-pending "<report>"` as the original user via
`ExecAsOriginalUser` to filter out formats already bound to the installed
`Qiewer.exe`. When all checked formats are ready (exit 0), the Finish page
reports that no manual step is needed and hides the Windows Settings checkbox;
otherwise it lists only pending/failed formats and offers a `postinstall nowait
skipifsilent runasoriginaluser` `shellexec` entry that opens
`ms-settings:defaultapps?registeredAppMachine=Qiewer` directly as the original
user. No standalone post-install floating window, background worker, or UI
Automation runs, and neither installation nor uninstallation rewrites protected
`UserChoice` values. The early `--check-default-apps` CLI branch remains a
read-only helper using the same effective Shell executable query without
initializing Viewer/session startup, UI, or Shell repair (exit 0: all ready;
1: pending; 2: invalid request; 3: query or report-write failure).

PDF page failed-post recovery follows the existing host mailbox/timer path
specified in the resource/async contract. Backend workers do not clear Host
PageBusy or launch the next page themselves.

Text extraction, text search, gallery thumbnails and progress also use the
existing host completion mailbox. Scalar message ids transport results without
transferring their lifetime to the HWND queue. The host's completion timer
consumes retained failed-post results, and the original PdfSessionRuntime
ticket, document and operation generations still decide admission and terminal
state. Shutdown joins producers before taking and disposing their retained
payloads; a backend worker cannot settle UI state directly.

Running-image preview query/response tags extend the existing Compare worker
window transport without changing Compare state/transfer message layouts.
The response carries the original state identity plus a bounded sRGB rendition;
request/source/version/size validation precedes copying. Older hosts fall back
to the unchanged state query and disk thumbnails. These pixels are per-row UI
presentation, never permission to edit, close, recycle or transfer the source.

The format-conversion Shell DropTarget reads the complete CF_HDROP selection
and launches one sibling Qiewer process with `--quick-compress` plus its paths.
One input retains the legacy direct compression behavior; multiple inputs open
the independent batch dialog. `--batch-convert` explicitly opens that dialog,
including an empty list from Tools. The adapter owns no task/session state and
does not read another Explorer window's selection. Oversized command lines are
explicitly rejected rather than silently truncated. Arguments use the Windows
quoting rules, including trailing backslashes. The visible conversion-window
probes are manual-only; CTest does not open them.
Selection helpers return the original HRESULT and a displayable error without
opening modal UI. Both installed and DEV adapters may launch only the sibling
QiewerShellDropHost toast on a failed user selection, then return immediately;
they never launch a partial Viewer/conversion task. Null COM data arguments
return E_INVALIDARG without starting a notification process. The independent
presentation has no COM or Session authority. It shares the Viewer's stateless
UiToastStyle and ToastFrame in ui_theme.h: light rounded card with a single
neutral border, neutral 13-DIP text and semantic glyph, bottom-center placement,
1-second default lifetime and 80ms fades. It has
no caption, buttons, activation or input capture; without a Viewer it uses the
invoking foreground window clipped to its monitor work area. Its lifetime and
rendering resources belong only to the bounded helper process. A failed toast
launch cannot replace the original error. Non-GUI extraction/command/quoting
regressions and null-Drop/no-notification behavior run in the independent CTest
hosts. The explicit host --toast-only probe checks actual window styles, unchanged
foreground focus and automatic process exit, and captures the desktop rendering;
it remains separate from non-GUI CTest and installed-Explorer acceptance.
The probes use an independent host; building it never authorizes registration or
loading a development DLL into the real Explorer.

The unified `QiewerExportImage` (`导出图片`) verb covers `.psd`, `.psb`, `.ai`,
and all `FormatFeature::Raw` extensions derived from `format_catalogue.h`. It
uses its explicit installed (`kExportImageDropClsid`) and DEV
(`kDevExportImageDropHostClsid`, `--export-image`) DropTarget COM classes while
sharing `src/shell_integration/qiewer_shell_selection.cpp` CF_HDROP extraction,
quoting, validation, and process launch with `QiewerQuickCompress`
(`--quick-compress`). Extension-based guessing is never used to rewrite
`--quick-compress` into export; `ExportImage` routes explicitly to
`--export-image` (`--export-psd` forwards to the same `AutoExportImage` path)
and retains every selected path. Unsupported members fail explicitly per row
in the batch executor. Export starts one batch dialog automatically with
fixed native-size/automatic-format options (`ImageOutputIntent::AutoExportImage`).
Formal verb registration and DEV participation derive from
`installer/Qiewer_core.iss`; neither building nor testing this route authorizes
real Shell registration.

The DEV preview uses `QiewerShellDropHost.exe`, a single-use out-of-process
IDropTarget server with a separate LocalServer32 CLSID. Both adapters delegate
CF_HDROP parsing and process launch to `src/shell_integration/qiewer_shell_selection.cpp`;
the installed Open verb retains its bounded 64-file selection admission. The DEV server
owns only COM transport lifetime, releases activation after one request, and
exits after clients release it (or after 30 seconds without a client). It never
owns conversion jobs, persistence, UI or registration. The installer-side DEV
script derives participation from installer command rows, defaults to a read-only
plan, and changes only its explicitly approved HKCU values with typed backups
and ownership-checked rollback. Independent RPC tests use a fresh unregistered
CLSID and real CF_HDROP data; they do not register the DEV class in the registry.

The opt-in DEV registration transport in
`installer/qiewer-dev-conversion-desktop.ps1` asks the local Windows process
provider to execute that same registration authority as the same unelevated user
in a normal desktop registry context. It transports a validated mode and a
bounded, project-local result; it never chooses keys, owns backups, or changes
permissions. The worker validates user identity and bitness, reports failures
without falling back to an isolated HKCU view, and exits after the operation.
Enable also verifies its exact planned values through the independent Windows
registry provider before reporting success. This keeps a command host's isolated
view from being mistaken for the Explorer/SCM view without moving registration
ownership or changing the application runtime's process/session model.

RAW/JPEG browse preference is FolderBrowseRuntime state transported by a per-user,
Windows-session named memory mapping, with one interlocked JPG/RAW value. Only
viewer hosts attach during initialization; helper/worker invocations do not hold
or inherit its handles. New mappings start at JPG without an initialization
write racing another host. Last-handle closure, including abnormal host exit,
ends the preference lifetime. Mapping failure retains a window-local JPG/RAW
fallback without changing disk settings, navigation or decode ownership.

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

Ordinary PDF registers each live remote wrapper's execution lease in the existing
PdfWorkerClient. Closing one wrapper cannot revoke another's lease, including an
older wrapper that reopens execution resources after an interleaved temporary open.
The final registered user releases the worker; transport reset/crash does not erase
that eventual cleanup obligation. A cancelled queued Open returns before replacing
a live backend. These leases own no page, view, cache identity or Host generation.

## 3. Worker Authority

A Worker may own only execution-local state needed to service requests:

- parser/backend session;
- render/decode temporary state;
- execution-local cache/quota;
- worker scene/text/backend resources;
- exported shared resource until released/reset.

A Worker does not own current page/file/zoom/selection/mode/tool/dirty state. It receives RequestId/generation as input and returns results tagged with them.

## 4. RAW, Media, and Restore workers

Qiewer isolates heavy third-party media and restore libraries behind execution-only child processes:

- **`QiewerMediaWorker.exe` (protocol 1.0, `src/ipc/media_worker_protocol.h`)**: handles LibRaw/RawCore RAW decode (including shooting metadata and bounded drafts) and PNG perceptual quantization over an overlapped named pipe and shared-memory surfaces (`CpuSharedSurface`). After LibRaw unpack, supported classic Bayer data in the Full profile uses production RawCore (with optional CUDA acceleration and mandatory frozen CPU fallback); unsupported/fault paths retain guarded legacy LibRaw fallback. Legacy one-shot `--raw-worker-*` / `--png-worker` modes remain supported as bounded rollback paths.
- **`QiewerRestoreWorker.exe` (protocol 1.0, `src/ipc/restore_worker_protocol.h`)**: executes OpenCV-based restoration (`src/restore_engine.cpp`) out of process over an overlapped named pipe and shared memory; `ViewerApp` retains `RestoreExecutionService`, `RestoreArtifactCache`, generation, cancellation, and commit authority.

Current RAW worker behavior:

- RawCore produces scene/working-linear RGB;
- supported Full-profile production RAW input uses RawCore; Draft retains bounded LibRaw half-size development;
- unsupported/fault paths retain the guarded legacy LibRaw processed-RGB fallback;
- prepared RawCore work may use optional CUDA acceleration and falls back to the frozen CPU implementation when CUDA is unavailable/fails;
- RAW worker does not own Viewer navigation or display-generation authority.

The same RAW worker handles explicit shooting metadata requests. It opens the
source with LibRaw and returns bounded display text for the camera, lens and
exposure fields without unpacking sensor pixels. The existing parent watch,
job limit, timeout and cancellation transport apply.

For a conservatively detected all-neutral ARW embedded JPEG, the same isolated
LibRaw production worker may return a version-guarded `half_size` color draft.
It is a bounded sensor development, not a second renderer and not a Full RAW
then resize. `ViewerApp` retains the generation, timeout, color-authority and
final presentation decision: it substitutes the draft only when sampled output
has meaningful color, while Full RAW remains the existing separate quality path.
Isolated preview results carry typed `RawWorkerPreviewSource` provenance
(`EmbeddedJpeg`, `LibRawDeveloped`, `WicRawDeveloped`, or `Unknown`) and
validated companion `.meta` payload checksums (`FNV-1a` over payload bytes on
persistent disk cache entries while retaining `kCacheVersion = 8`); unverified
entries remain `Unknown` (fail-closed) and only verified embedded or
sensor-developed previews prepared for display receive `ValidatedEmbedded` /
`ValidatedLibRaw` reuse authority (including low-resolution verified RAW
first-frame handoff). Transient one-shot full/draft worker invocations
(`--raw-worker-full` / `--raw-worker-draft`) write buffered BMP chunks directly
without generating persistent `.meta` files or re-reading output from disk, and
their host cleanup removes any stray `.meta` alongside the temp BMP.

## 5. 3D / AdvancedPreview worker

Host side:

- `AdvancedPreviewHost` owns current path/generation, mode intent, pending request policy, UI/surface presentation and final `CompletionStillCurrent`/apply decision;
- `ModelWorkerPreviewBridge` binds the worker and shared resource to the Host integration.

For Deferred PreviewCore 2D, admission reports rejection to the Viewer before
it can leave the foreground marked busy. An undelivered terminal completion
uses one retained Host transport slot. The UI wake or owner completion timer drains it
through the same serial, path, generation and file-identity checks as a posted
completion. A speculative EXR stage follows its existing handoff to the
foreground request. Shutdown and a newer queued request release obsolete payloads.

Worker side:

- `QiewerModelWorker.exe` executes heavy model loading, scene preparation, rendering and 2D HDR/EXR/DDS decoding;
- model protocol **1.8** (`src/ipc/model_worker_protocol.h`) uses an execution-only Overlapped Named Pipe (`src/ipc/overlapped_pipe_win.h`, current-user-only SID DACL, `FILE_FLAG_FIRST_PIPE_INSTANCE`, `PIPE_REJECT_REMOTE_CLIENTS`, zero inherited handles, no parent `PROCESS_DUP_HANDLE` granted to the child) with bounded timeouts and lock-free `cancelEvent_` wakeup so UI navigation never contends for `ioMutex_`; protocol 1.4 added `--browse2d-only` 2D HDR/EXR/DDS decode isolation (draining/rejecting 3D scene requests in browse-only mode) routed through `ViewerApp::DecodePreviewCoreHdrRaster` and `ModelWorkerPreviewBridge`.
- model protocol supports load/stage/activate, environment, control, resize, material presets, normal/shading mode switching, release and shutdown;
- Protocol 1.8 uses a compact `SurfaceReadyPayload` for source statistics,
  material availability and shading mode/angle/topology availability. Both peers
  require the exact version. Message IDs `0x0109` through `0x010b` and
  `ControlCommand::ToggleSmoothShading` (`11`) are retired and rejected.
- `SetModelMaterialPreset` (`0x010c`) accepts a bounded preset selection.
  `SetModelShading` (`0x010d`) accepts a bounded `ModelShadingMode` (`Original`,
  `Flat`, `Smooth`, `Angle`) and `0–180°` threshold angle (default `30°`).
  When realtime Model3D commits a scene with shading topology, `PreviewSession::Commit`
  applies `Angle` (`30°`) by default while preserving the immutable imported GPU
  buffers for zero-recompute `Original` restoration (gracefully falling back to
  `Original` if topology or transient budget is unavailable). Both commands
  return `SurfaceReady` after rendering, including the effective state and
  availability flags. The client validates the exact request/generation and
  surface before adopting the acknowledgment. Ordinary one-way controls retain
  their existing wire path.
- rendered surfaces are returned through a DXGI shared NT handle + `ResourceLease` using the **pull-handle model**: the worker retains its local DXGI shared handle and transmits only its numeric handle value; the host validates the complete response envelope/payload before pulling the handle via `DuplicateHandle(workerProcess, ...)` into local RAII ownership;
- normal navigation (`OnCurrentFileChanged` / `LeaveAdvanced` / `ClearForNavigation`) signals `CancelPendingIo()` and sends non-blocking `ReleaseScene` when idle to keep the D3D11 device and compiled shaders warm across 3D switches (with a 200-scene bridge rotation cap and 45-second idle auto-exit when no scene is loaded); hard process reset is reserved for transport/protocol faults, timeout, crash, cancellation during an active I/O, or shutdown;
- when `QiewerModelWorker.exe` is available, standalone/interactive 3D model browsing enters the warm worker directly instead of first cold-starting `QiewerModelPreviewHost.exe` (which remains the CPU fallback and Explorer thumbnail host).

Model IPC 1.2 carries the source triangle, quad and n-gon counts and source file
size beside the initial or resized surface lease. OBJ and FBX classify the
source faces that contribute to the scene before triangulation, counting each
rendered mesh instance. glTF, GLB and STL count the imported triangles. These
scalar fields are presentation metadata.
The client applies them only with the current model surface. The producer
requires a successful keyed acquire before copying, and the viewer releases
the keyed frame after drawing and before presenting its own swap chain.
The Model3D shading menu presents `平滑着色（30°）` (`Angle` 0–180° with default `30°`), `平直着色` (`Flat`), `原始着色` (`Original`), and `设置平滑角度…（0–180°）` using a dedicated coalesced slot on `AdvancedPreviewHost`'s worker and `SetModelShading` (`0x010d`), while Protocol 1.8 retains all four `ModelShadingMode` values (`Original`, `Flat`, `Smooth`, `Angle`). Initial and reset Model3D views default to front view (`yaw=0`, `pitch=0`). `Original` preserves and restores the immutable imported GPU buffers directly with zero recomputation; `Flat`, `Smooth`, and `Angle` lazily build and reuse a per-model topology/weight `shading::Cache` in `PreviewSession` under bounded transient CPU budgets to recompute vertex normals and tangents while preserving camera, materials, lights, wireframe edges, and source statistics.

The Host material and shading menus use separate coalesced slots on the existing worker,
without advancing the scene generation or cancelling environment
work. Repeated same-source choices drain each accepted reply before applying
the next choice. Navigation, leaving Advanced preview and shutdown retire the
slot and its serial. Only an acknowledged, still-current response updates the
bridge's presentation metadata. Unavailable choices and worker failures retain
the previous acknowledged choice. Source models and materials remain untouched.
Every successful same-scene material acknowledgment wakes frame consumption,
including superseded choices, so the shared keyed mutex returns to its producer.
If navigation retires a response after it was read, the bridge resets that
producer before the next load rather than reusing an unconsumed retired frame.
New path/generation loads also retire the previous shared-output producer at
the same dimensions. The Host's existing lease retains its last complete frame;
the warm D3D device survives and the next scene receives a fresh keyed surface.

An Environment toolbar command deferred during static-to-realtime activation
returns through the same ViewerApp dispatch as a command in an active preview.
ViewerApp requests a nearby HDRI through AdvancedPreviewHost when the scene has
no environment. A current Model3D lookup failure opens the existing native
file picker. Its acceptance is checked against the original source, generation
and mode before queuing an explicit environment request. Cancelling the picker
does not queue work. The environment button toggles the scene's retained map;
its context menu allows replacing the map in an active model. A successful
replacement enables the new map, while a file preparation failure leaves the
previous map in place and shows an owned native error. ViewerApp holds no
persistent environment choice.

`ModelWorkerClient` correlates each Result/Error/SurfaceReady response with the
existing request id and carried generation, and validates its response type,
bounded payload and status. A completely consumed backend error leaves the
channel usable. Transport failure or protocol corruption retires the entire
channel through the existing worker reset; it never drains an untrusted size or
guesses another frame boundary. Later work may launch the worker again. Error
text is diagnostic only and cannot decide reset. A worker exit cannot make an
old generation current, and an unvalidated wire handle is never adopted or
closed as though it were a client-owned resource.

## 6. Ordinary PDF worker

Host side:

`PdfSessionRuntime` remains the writable authority for document-active state, current page, zoom/fit, page selection, search/gallery/export generations and cancellation tokens.

Worker side:

`tools/pdf_backend_worker.cpp` uses the existing `PdfDocumentSession` and text backend to execute open/page descriptor/render/text/search work and maintain a bounded worker-local render cache.

The ordinary backend is **WinRT `Windows.Data.Pdf`** (`src/pdf_document.cpp`) behind the worker façade; that execution boundary does not replace the backend with PDFium.

Optional verbose `PDF_PHASE` records reuse the existing diagnostics sink for
WinRT render completion, WIC decode, shared-surface allocation/copy and client
roundtrip/mapping/copy. Roundtrip includes worker work and is not additive with
its internal phases. Viewer page acceptance and successful `EndDraw` records
observe the existing owner; they do not certify GPU completion or compositor
visibility and do not change request eligibility or the wire protocol.

Cancellation is an owning request capability. `PdfCancellationProbe` is copied
into the call rather than mirrored by a helper thread or borrowed from a stack
capture. The worker client checks it before launch, quota setup, payload writes
and response reads. A request cancelled while waiting behind another call is
retired before backend work starts. Cancellation observed while reading a
response terminates and resets the worker; a timeout, broken pipe or crash takes
the same reset path, and a later request may relaunch the worker. Only
explicitly disabled (`Disabled`, `QIEWER_PDF_WORKER=0`) or pre-launch
unavailable (`WorkerUnavailable`, e.g. missing `QiewerPdfWorker.exe` or blocked
launch) calls retain the in-process fallback; a post-launch `TransportFailed`
(worker crash, timeout, broken pipe, or protocol corruption) fails closed
without rerouting the potentially malformed PDF into `Qiewer.exe`, and
`Cancelled` remains terminal for that request without creating a new generation.

For the in-process WinRT path, cancellation requests native cancellation and
waits for terminal status and completion notification within the operation
deadline plus grace. A pending operation at that deadline moves into retirement
on the same self-owned document executor. Closing the facade can return while
that executor retains the operation/page/stream/document/input and initialized
MTA; it rejects new work and cannot publish a late result. Close is deferred until
native completion. The final local owner also retains its MTA if COM server
reclamation exceeds the two-second grace, rather than ending the apartment with
native references still alive. Other initialized PDF owners may take over that
MTA lifetime. No helper becomes a Session/generation authority, and no DLL is
manually freed or system COM configuration changed. Detailed ownership and
permanent-native-hang behavior are specified in the resource/async rules.
ViewerApp still cancels and joins its PDF callers before its D2D/COM teardown;
the retained backend executor has no references to those caller/UI resources.
OpenDocument results also retain their backend in the existing PDF completion
mailbox until UI consumption. Posted messages carry a mailbox id; destroying the
HWND cannot orphan a raw result/session. A failed post leaves the result for
the existing UI owner timer. Shutdown closes the mailbox after producers join and before COM
teardown. The normal PdfSessionRuntime ticket/generation checks still decide
whether a delivered result can commit.

The production `QueuePdfThumbnailBatch` and PDF-page OCR paths both enter the
facade through the same caller seams. Thumbnails carry the owning
`PdfSessionRuntime` token; OCR carries its existing UI ticket and request/image
currentness probe. The `PdfCancellationProbe` owns that adapter by value, without
borrowing a UI stack flag or moving page/presentation authority to the facade. The independent controlled
PDF caller entry (message 6) runs with an active PDF and exercises both shared
execution seams and the real `QueuePdfThumbnailBatch` / `RequestOcrForRegion`
entries. It waits for the backend's render-start event before cancelling,
checks terminal busy/presentation state, and measures cancellation-to-retirement
latency. OCR uses the local engine and cancels during PDF preparation.
The PNG Stage 3 entry has no PDF branch. The standalone facade test remains the
executing, timeout, reset and cleanup evidence for both backends.

PDF PNG export creates its inner sibling with `CREATE_NEW`, writes and flushes
through that creator handle, and captures the completed object's identity before
closing it. `FileCommitTransaction::PublishNew` verifies that identity and
publishes without replacing a destination. The worker carries the actual inner
publication identity into the second envelope-to-final `PublishNew`; a fresh
query of the envelope pathname cannot authorize that second commit.
The successful export reply carries a fixed-width physical identity from that
final `PublishNew` result. The host validates the complete response's version,
request, generation, payload and identity flags before returning the optional
`FileIdentityRecord`; it never queries the final pathname to manufacture this
evidence. Failure, cancellation and an incomplete reply leave that output empty.
The identity describes the published version, not a lease on a path which may
have changed before response delivery.
Normal backend failure cleans through the held creator handle. After worker
termination the host lacks creator evidence and retains unknown siblings with
diagnostics; a request-derived name alone cannot authorize deletion.

Export transport failure is publication-ambiguous, so neither the client retry
macro nor the proxy's in-process fallback replays that file request. A disabled
worker may still select the in-process backend before export admission.
The user export caller chooses new names, submits pages individually and retains
the actual successful paths/counts. Candidate selection is only a naming hint;
the transaction refuses a concurrent occupant. Already committed pages survive
cancellation, stale UI completion and close. Photoshop outputs also retain
unknown objects rather than recursively cleaning a directory by name or age.

Native recycle and native restore are execution boundaries in FileCommitTransaction
(`RecycleNativeSource` and `RestoreNativeRecycledSource`). `RecycleNativeSource`
uses IFileOperation on the approved original path without creating an independent
backup copy for ordinary deletions, checks the approved version before admission
and in PreDeleteItem, requests recycle rather than permanent deletion, and records
the actual PostDeleteItem result and returned recycle item. `RestoreNativeRecycledSource`
verifies original slot availability, parent directory existence, and Recycle Bin
object identity (`FOLDERID_RecycleBinFolder` + `SIGDN_FILESYSPATH` +
`SIGDN_NORMALDISPLAY`) before invoking the Shell `undelete` verb and confirming the
restored file identity without overwriting third-party occupants. The existing
deletion/Undo worker owns cancellation and per-member Undo state in `ViewerApp`
without a second Undo manager. Edit overwrites, Split removal and legacy recovery
retain their checkpointed `Checkpoint` execution path; save/conversion/compression
pass their expected source versions to that same adapter. No helper becomes a
Session or generation owner. The existing controlled GUI test context refuses live
native Shell recycle and restore before admission, exercising only identity-verified
controlled hooks (`RestoreNativeRecycledSourceForControlledTest`) so automated
tests cannot modify the real system Recycle Bin. Explicit independent native
probes (`tools/recycle_native_probe.cpp`) reuse `FileCommitTransaction::RestoreNativeRecycledSource`
and require the separate system-operation authorization prescribed in AGENTS.md.
Late cancellation cannot erase an already confirmed recycle effect.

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

- current call fails closed as transport/operation failure without falling back into the host process;
- client records/attaches exit diagnostics where implemented;
- worker transport/process handles are reset;
- partial resources are discarded;
- the Host Session remains authoritative;
- a later request may recreate the worker;
- old results remain unable to commit because Host generation/path/page checks still apply.

### Bounded child-process launch governance (`src/ipc/isolated_process_launch.h`)

All isolated child-process launch sites (`QiewerPdfWorker`, `QiewerModelWorker`,
`--qiewer-png-worker`, `--qiewer-thumbnail-self-check`, `QiewerAiPreviewHost`,
and `QiewerModelPreviewHost`) share the execution-only
`LaunchBoundedChildProcess` helper (which owns no Session, cache, or generation
state):

- children are created with `CREATE_SUSPENDED | CREATE_NO_WINDOW` and bound to
  a Win32 Job Object before `ResumeThread` so parent crashes/timeouts tear down
  the child tree immediately (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`);
- Job Objects enforce `JOB_OBJECT_LIMIT_ACTIVE_PROCESS` (`1` for leaf workers;
  `2` for `--qiewer-thumbnail-self-check` to permit its single nested
  `QiewerAiPreviewHost` self-test) and per-role `JOB_OBJECT_LIMIT_PROCESS_MEMORY`
  ceilings (PNG worker 1.5 GiB, thumbnail self-check 512 MiB, PDF worker 2 GiB,
  3D model worker 4 GiB, model preview host 768 MiB, AI preview host per
  `AiPreviewProcessMemoryLimitBytes()`);
- inherited handles are restricted via `PROC_THREAD_ATTRIBUTE_HANDLE_LIST`;
- background/thumbnail helpers run at `BELOW_NORMAL_PRIORITY_CLASS` with
  best-effort Windows EcoQoS (`ProcessPowerThrottling`), while interactive
  foreground PDF/3D workers retain `NORMAL_PRIORITY_CLASS`.

The same rule applies to export files: transport failure may hide a completed
publication and does not authorize replay or pathname rollback. The request
envelope is diagnostic context, never ownership evidence for host cleanup.

## 10. Shutdown

Host lifecycle owner initiates shutdown. Client sends best-effort worker Shutdown, then resets pipes/process/job/handles; in-process owner joins local threads. Shared resources must not outlive the client/worker lifetime that owns their lease.

Viewer shutdown first calls the existing PDF runtime's `CancelOperations`,
setting its Open/Page/Gallery/Text/Photoshop/Export tokens without clearing state
or releasing the session while producers can still access it. Closing UI async
gates alone does not cancel these producer tokens. After callers have joined,
the active backend session is released and `PdfWorkerClient::Shared().Shutdown()`
is invoked explicitly before the Viewer releases its UI COM/D3D lifetime, so
text-only/search invocations without a document session lease cannot leave
`QiewerPdfWorker.exe` alive until static destruction. A proxy may retain
an in-process fallback, so deferring backend destruction to Viewer member
destruction is unsafe even when all request threads have returned.

Native AI close detaches its target before draining posted HWND results. Its
existing native execution owner tracks joinable stoppers; completed entries are
reaped before reopening, and the Viewer calls ShutdownNativeExecution after
ForceClose and before shared pool/PDFium/COM teardown. Export transport stays
open through producer Stop/join, then CloseAndTake processes retained results
without deleting published outputs. Native PSD's exact-preview executor owns a
thread-local COM apartment for WIC text rasterization, released after its native
render resources retire. Failed base/text preparation emits the existing phase
diagnostics and cannot become a successful result. Native PSD uses its original posting mutex
to order final generation validation/post against stop/drain. Its explicit
ShutdownNativeExecution joins the existing preview/open/layer workers before
the Viewer releases shared dependencies; window close itself remains nonblocking.

Window close while worker work is active remains a required stress Gate. The
owner shutdown path must cancel or invalidate pending calls, send best-effort
Shutdown, reset process/pipe/job handles before release, and join in-process
owners. The controlled GUI shutdown probe first cancels and joins preexisting
PDF auxiliary work, resets its named event, then queues an uncached, executing
PDF thumbnail request through `QueuePdfThumbnailBatch`; it waits for the
backend render-start event and then closes the real Viewer window. It is run
once per worker and in-process backend. The standalone facade still covers queued/executing
cancellation, timeout/reset, crash recovery, shutdown recovery and final-file
preservation for both worker and in-process backends.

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

### Phase 3 architecture evaluations (`3.2C` & multi-window worker pool)

- **`3.2C` AI/PSD heavy mutation isolation evaluation**: `AiElementEdit` (PDFium vector edit/export) and `PsdQuickEdit` (TySh/layer edit/export) currently remain isolated behind their dedicated workspace sessions and worker threads in-process (upgraded in M3-4 to Direct2D 1.1 hardware presentation). Moving full interactive mutation graphs and undo history out of process would require serializing mutable PDFium/PSD document graphs and duplicating transaction/undo state; because existing single-file crash blast radius is already bounded to one `Qiewer.exe` window and no second writable authority is permitted, full out-of-process AI/PSD mutation is **evaluated and deferred**. Trigger criteria to revisit: reproducible production crashes in PDFium/PSD mutation on valid user files that cannot be mitigated via input validation or read-only preflight.
- **Multi-window shared stateless worker pool evaluation**: Qiewer currently launches per-window child workers bound to each `Qiewer.exe` host Job Object. Sharing a per-user named-pipe stateless pool for `QiewerMediaWorker` / `QiewerRestoreWorker` across multiple open `Qiewer.exe` windows could amortize LibRaw/OpenCV DLL working sets across 3–4 concurrent windows, but introduces cross-window crash blast radius (one poison file killing a shared worker interrupts other windows), cross-process fair cancellation/priority contention, and complex reference-counted pool shutdown instead of deterministic Job Object teardown. Per-window worker isolation with idle auto-exit (30–60 s) is therefore **retained as the current architecture**, and cross-window worker pooling remains **evaluated and deferred** unless measured multi-window memory pressure justifies an explicit brokered lease design.


### Release preflight artifact scope

`check_qiewer_instance_preflight.py --target <Qiewer.exe>` is a read-only artifact conflict check, not process ownership. A Qiewer executable from an unrelated path must not block compiling or exercising the target artifact. An instance with an inaccessible executable path is conservatively considered a possible conflict and is reported, never terminated. Existing release/GUI scripts pass the exact build executable as `--target`; calling preflight without a target is diagnostic only. No PID, name or path permits termination of user instances. Production file locks and deploy/verify checks remain authoritative for actual artifact modification.


PNG compression creator identity (PR67): the existing isolated PNG execution
worker writes only CREATE_NEW stages and returns the final creator object's
physical identity through a versioned POD result mapping inherited by that one
CreateProcess call. STARTUPINFOEX restricts inheritance to that mapping. The parent
retains the original process handle for cancellation/timeout and validates the
result before publication; it does not authorize output by querying a pathname.
An interrupted worker without confirmed output identity leaves unknown artifacts
for diagnosis instead of path-based cleanup. This transport neither moves
compression/session ownership nor creates a worker generation authority.

The 3D client uses protocol 1.3 pull-handle semantics: the untrusted worker receives
no parent `PROCESS_DUP_HANDLE` handle and only sends its worker-local DXGI NT handle
value. Only after validating the complete response envelope, request id, generation,
and surface/lease descriptor does the host pull the handle via
`DuplicateHandle(workerProcess, ...)` into local RAII ownership; any invalid value or
failed pull retires and resets the worker without adopting an unvalidated handle.

PDF replies use the PDF-specific wire revision **1.4** over the shared execution-only
Overlapped Named Pipe (`src/ipc/overlapped_pipe_win.h`, zero inherited handles,
no 15 ms `PeekNamedPipe` polling sleep), retaining the 1.1 pull-handle, 1.2 export
identity, and 1.3 ring/batch semantics while adding:
- **high-zoom viewport region rendering** (`RenderPreviewRegion = 0x020c` with `RenderRegionPayload`
  over `foregroundChannel_`, reusing `SurfaceReady` and ring slot 0) backed by WinRT
  `Windows.Data.Pdf` `PdfPageRenderOptions::SourceRect` (clamped strictly to page DIP bounds,
  output capped at 4096×4096) so >4096 px zoomed views render crisp local regions on top of the
  existing full-page base bitmap without replacing WinRT with PDFium;
- **dual-channel decoupling** (`foregroundChannel_` for `Open` / `PageDescriptor` /
  interactive `RenderPreview` / `RenderPreviewRegion`; `backgroundChannel_` for `RenderPreviewBatch`,
  `ExtractTextPages`, `SearchText`, `HasText`, and `RenderPng` export) with independent
  `ioMutex_` and worker processes so background thumbnails/search/export never block
  foreground page flips;
- **worker-side multi-document LRU** (capacity 4, indexed by canonical path key +
  `FileIdentityRecord` freshness validation on `Open`) so `Open()` does not kill a warm
  worker across multi-PDF switches while modified/replaced files reopen cleanly, plus a
  30-second idle auto-exit timeout and final-lease retirement in `ReleaseSession()`;
- **pre-mapped 4-slot shared-memory ring** (`kPdfRingSlotCount = 4`, grown on demand
  and duplicated once per slot generation) eliminating per-page `CreateFileMappingW` /
  `DuplicateHandle` / `ReleaseResource` churn on `RenderPreview` and `RenderPreviewBatch`;
- **composite `RenderPreviewBatch` burst message** (chunks of up to 4 pages with
  optional descriptors over the ring) reducing thumbnail-wall roundtrips by 12× while
  preserving per-chunk cancellation and text `BlobReady` lease release semantics.
Shared process versions remain unchanged and older PDF peers reject the new revision.

AI's existing PDFium runtime adapter serializes library initialization, document,
page/object, render/mutation and teardown calls across documents and threads.
Recursive entry within one document operation shares that execution lock. Worker
queue locks are released before execution and before joining index/render work;
PDFium serialization does not transfer AI session/history authority to the runtime.

3D resize carries bounded Host dimensions and the current generation through the
existing AdvancedPreviewHost executor. One coalesced resize marker is serviced
after pending navigation work; it cannot overwrite a queued load/environment.
During live sizing the child HWND follows the client first. Settling compares
against the last viewport sent to the renderer, so moving the HWND cannot skip
the final GPU resize. Staged activation reconciles earlier frame dimensions on
the existing executor before committing. A later size change that races that
commit uses the same coalesced resize path.
The worker returns a newly sized shared-surface lease. UI Render validates and
adopts only the latest generation/resize serial while retaining the old frame.
Focus maps child-client coordinates to the accepted remote surface and rejects
picks while resize is pending. Shutdown cancels the same executor and detaches
its scheduling/render callbacks after join; no second thread or Session owner
is introduced.

For continuous model orbit, the ViewerApp presentation ticker accumulates
pointer motion. The bridge submits an orbit batch and polls its current shared
surface without waiting on the keyed mutex. It services the frame before
submitting the next accumulated batch and bounds retries if the worker stops
delivering frames. The existing host retains the last complete presentation
while rendering is pending and clears motion on source or mode changes.
