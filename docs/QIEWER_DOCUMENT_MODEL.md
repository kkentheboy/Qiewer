# Qiewer Document Model

Status: **Current**.

## 1. QiewerDocument = persistent content

`QiewerDocument` contains persistent/structural content only:

- `DocumentId`;
- canvas dimensions;
- `QiewerLayerTree` / document objects;
- resource references;
- metadata;
- `contentRevision`.

It explicitly does **not** own selection, active tool, Undo/Redo cursors, dirty state, busy flags, async queues or worker lifetime.

`BeginRaster()` creates a persistent raster root. `BeginStructured()` imports normalized structured roots and preserves/normalizes object ids. `Snapshot()` is persistent content data, not a Session snapshot.

## 2. DocumentSession = unique action/history authority

`DocumentSession` is the existing raster `EditSession` evolved in place. `using EditSession = DocumentSession` exists only for source compatibility; it is the same type/storage and is not a second authority.

It owns:

- active raster edit state;
- selection/edit state represented by the existing raster payload;
- checkpoints/history;
- Undo/Redo;
- revision and saved revision;
- dirty/unsaved comparison.

History deduplication and dirty comparison have separate semantic seams
(`HistoryEquivalent` and `PersistentEquivalent`). Restore SDK analysis,
diagnostics, timing, and provenance are runtime metadata rather than edit or
saved-recipe authority, so they do not by themselves create an Undo entry or
make a document dirty.

Render reuse has a third seam: `AutoOptimizeRenderKey` combines the owning
source revision with user/render inputs and engine identity. It deliberately
excludes Restore diagnostics and must not be inferred from history or dirty
equality.

Auto Optimize now exposes explicit migration boundaries for `AutoOptimizeIntent`,
`RestoreArtifactRef`, and `RestoreDiagnostics`. The old `AutoOptimizePlan`
fields remain as a compatibility view for legacy/parity callers, but Restore
diagnostics are sidecar metadata and the artifact reference is the deterministic
Undo/Redo identity. Its semantic fields are source identity/revision, engine,
input color-contract version, and Restore render signature; its runtime artifact
id is excluded from semantic equality. `RestoreArtifactCache` canonicalizes
strength inputs before storing component images, so a history revisit can reuse
the same artifact without treating a new SDK analysis as the authority.

Do not reintroduce a parallel Session with its own Undo/Dirty/Revision.

## 3. EditWorkspaceRuntime

`EditWorkspaceRuntime` is the workspace lifecycle owner around the session. It owns enter/exit, prepare, preview asynchronous work and save/exit coordination. It may expose the unique `DocumentSession` to domain editing code, but worker/thread implementation details remain encapsulated.

The split is:

```text
QiewerDocument      persistent content
DocumentSession     active action/history/dirty semantics
EditWorkspaceRuntime workspace lifecycle + async preview/save coordination
ViewerApp           UI composition/presentation
```

## 4. Raster adapter

Raster edit remains the reference Session behavior. Legacy `DecodedImage`/edit recipe rendering can remain behind adapters while persistent content is represented by `QiewerDocument`. Do not force ordinary browsing through Document just because edit mode can adapt it.

## 5. PSD backend boundary

Current Final HEAD has:

```text
PSD file
  -> IPsdBackend / CurrentBackend
  -> normalized psdbackend::DocumentSnapshot
  -> ToQiewerDocument() read-only adaptation
```

This seam is structural/read-only. Existing PsdQuickEdit model/UI retains production selection/edit/render/save authority. The adapter does not own Undo/Redo, dirty state, save, worker lifetime or UI state.

PhotoshopAPI is not present as an adopted Final HEAD backend. A future backend must enter through `IPsdBackend`, run Shadow/Parity Gate, and switch Save Authority separately.

Unsupported PSD features keep metadata/fallback evidence; they are not silently rewritten into a lossy new authority.

## 6. AI import and neutral content

Current AI architecture reuses the existing AiElementEdit identity/PDFium/native-recovery path and adds a normalizing seam:

```text
PDFium objects + Illustrator native recovery
  -> AI Import Normalizer
  -> AiNeutralDocument (geometry/text/style/image/provenance/fallback)
  -> retained scene / spatial index / dirty-region renderer
  -> optional QiewerDocument shadow adaptation
```

`BuildQiewerDocumentShadow()` is explicitly shadow adaptation. It does not create a new AI session, worker, Undo/dirty owner or PDF parser authority.

Neutral nodes preserve provenance (`backendObjectId`, paint order, contributing/collapsed ids) and mark unsupported/local raster fallback explicitly. Retained render state tracks visibility/spatial/dirty rendering inside the existing AI capability; it is not a second DocumentSession.

## 7. Resources

Document objects refer to resources; they do not require every raster/vector resource to be copied into document-owned memory. Actual pixel resources use the `ImageSurface`/resource-owner contract. External/shared/GPU lifetime remains with the producing owner/lease.

Ordinary PDF page images belong to the existing `PdfSessionRuntime`, separate
from persistent content and the worker backend. Its local cache retains at most
32 pages. Cache hits and same-page updates refresh recency; an update cannot
discard other pages or replace a larger raster with a smaller preview. A hit is
complete only when its dimensions satisfy the requested edge and known page
aspect ratio. Zoom-detail requests may reuse an adequate retained raster while
preserving the existing view transform. A miss still uses the existing PDF
render route; retention does not guarantee that an evicted page avoids rendering.

The committed page remains the session owner's state. Only document open and
accepted page commits publish the cache's mutex-protected current-page snapshot;
speculative worker targets cannot change it. Opening another document, failing
an open or exiting releases local pages and reservations. Old document results
remain subject to the owner's generation and receiver currentness checks.

When navigating away from an active PDF document (B5 short-return policy), `PdfSessionRuntime`
preserves a bounded `InactiveDocumentRecord` (capped at 2 inactive documents, 30s TTL).
The record retains the verified `LogicalPathKey`, opened `FileIdentityRecord`, page count and last-viewed `pageIndex`,
view bookmark (`zoom`, `fit`, `pan`), and the decoded CPU page working set. The active backend
session is fully closed and released upon exit, avoiding false retention of worker sessions.
Exit cannot restamp old pages with a newer file identity. Active and inactive page buffers
share an owner-local byte budget, including both source and display pixels; inactive LRU
documents are reclaimed before active non-current pages. Only the committed current page
may exceed the budget, and becomes reclaimable on exit. Existing maintenance prunes idle TTL.
Returning to the same PDF re-opens the document through the backend to obtain authoritative
metadata (increasing open count), but skips rendering when the cached page meets requested quality
(render count stays constant), restoring the page index and view bookmarks immediately.
Background identity snapshots must agree before and after open/render and with the retained
record. Changed page count, insufficient page quality or rejected restore uses the cold route;
the receiver cannot display a rejected cached candidate. UI entry/exit/commit uses only
the existing folder identity snapshot. A render upgrade preserves the bookmarked zoom's
document scale instead of interpreting it at a different raster width.
Active page navigation also rejects a known changed opened identity before a UI cache hit,
and validates background render identity before committing a page. Overdue or rejected open
results retire their backend on the existing auxiliary thread path, as does normal navigation
exit; shutdown retains its existing synchronous owner teardown.
Inactive lookup and invalidation resolve paths through the existing folder index policy.
The background PDF identity query ingests the known directory policy before indexing a
return record; case-sensitive directories keep distinct keys.

A Document may contain raster, group, text, smart-object-like/provenance/fallback structures as supported by the importing adapter. Lack of a normalized representation must produce an explicit unsupported/fallback path rather than inventing fidelity.

## 8. Save authority

Save Authority is capability-specific and cannot move implicitly with an importer or renderer.

- raster save remains the existing edit/save chain (`DocumentSession` state + workspace/recipe save lifecycle);
- PSD save remains existing PsdQuickEdit until separately gated;
- AI export/save remains existing AI capability rules;
- a read-only `QiewerDocument` adapter is never sufficient evidence to switch round-trip save.

## 9. Unsupported/fallback rule

Importers must prefer:

1. normalized native representation when supported;
2. provenance-preserving local fallback for unsupported objects;
3. existing production backend fallback when parity is not proven.

They must not flatten an entire document merely to make the new model appear complete.

## 10. Review rule

Any new structured format must answer separately:

- persistent content owner;
- Session/action-history owner;
- workspace owner;
- renderer;
- resource owner;
- import provenance;
- unsupported fallback;
- save authority.

If two components can both write selection/Undo/dirty/revision, the design fails architecture review.
