# Qiewer UI v2.1 — Tasks 06–08 implementation audit

## Baseline and scope

- Source package: `Qiewer_Source_v4.5.201_20261215_144011(1).zip`
- Source version: `4.5.201`
- Original patch base: `a148e7a6ee1ce6ce2f33a692876cfd9de40a5495`
- Rebased main target: `89d975796ebec5262aa534913a4aedc69a25d4ee`
- External editors are outside this tasks 06–08 record; the final non-PSD cumulative patch does modify AI implementation and tests (task 24). PSD/PSB-specific work is excluded.
- Existing cumulative state applied before this batch: v2.1 tasks 01–05 cumulative patch.
- This batch covers only plan sections 06, 07 and 08. No UI framework, Session owner, decode pipeline, color pipeline, or process boundary was replaced.

Status vocabulary:
- **SOURCE PASS** — source implementation and the available source/contract checks satisfy the listed requirement.
- **NOT RUN** — requires Windows GUI, MSVC, real DPI, video, Explorer, or other unavailable runtime evidence.
- A source pass is not a claim that Windows visual acceptance passed.

## 06 — Toolbar animation and reveal stability

### Source review and implementation present in the cumulative patch

1. **Pencil / auto-optimize glyph continuity**
   - `CaptureToolbarAnimationSnapshot` now projects the complete base-position toolbar control set through `LayoutToolbarButtons` and `CreateToolbarSnapshotBitmap(base, controls)`.
   - `autoOptimizeButton_` remains a regular owner-drawn toolbar control in `LayoutToolbarButtons`; it is not removed from the snapshot projection.
   - The bitmap is presentation only. Native HWND controls remain hidden during the transition, so the bitmap does not become a clickable fake control.

2. **Editor tool rail layout order**
   - `LayoutEditorToolRailForVisualTick` calculates all five target rectangles and `fits` results before changing visibility or moving controls.
   - Non-fitting controls are hidden first. Fitting controls are moved only when their target geometry changes, then shown.
   - Existing stale/zero geometry guards and the window-resize suppression remain in place.

3. **Editor exit reveal zone**
   - `ArmToolbarRevealAfterEditorExit` reuses the current cursor position as the movement baseline and sets `toolbarRevealWaitsForMovement_`.
   - It does not create a new `toolbarRevealBlockedUntilZoneExit_` block. Existing resize/deactivation/advanced-preview blocks remain owned by their original paths.
   - `UpdateToolbarAutoHideFromCursor` requires genuine pointer movement after the baseline before revealing from the zone.
   - The helper is called from the three existing full-editor exit completion paths.

### Evidence and limitation

- **SOURCE PASS:** toolbar interaction contract, toolbar layout census contract, and the task 06 section of `test_compare_v21_ui_contract.py` pass.
- **NOT RUN:** the plan classifies the first two symptoms as root-cause hypotheses and explicitly requires reproduction before confirmation. This environment has no Windows GUI or Windows SDK, so the required frame-by-frame recording was not possible. The source correction is present and statically checked; the two runtime root causes are not claimed as reproduced.
- **NOT RUN:** 20 enter/exit cycles; stationary pointer; movement inside/outside the reveal zone; movement during animation; animation disabled; auto-hide disabled; resize during/after transition; 100/125/150/175/200% DPI.

## 07 — Compare five layouts and panes

### Requirements checked

1. **Five layouts and pane counts**
   - `SingleFlip`, `TwoVertical`, `TwoHorizontal`, `ThreeColumns`, and `FourGrid` remain the five `CompareLayout` values.
   - `ComparePaneCount` maps the visible pane counts to 1, 2, 2, 3 and 4 respectively.
   - `ComparePaneRectsForLayout` now has an explicit `TwoVertical` branch rather than relying on the generic fallback. Invalid persisted values retain a defensive two-column fallback.
   - The `CompareSessionRuntime` C++ test now iterates all five layout values and verifies the four persistent role slots and role order survive each layout.

2. **Role identity and active pane**
   - Persistent pane labels now read `原图`, `对比1`, `对比2`, `对比3`; compact A/B/C/D badges remain available for dense drag/status surfaces.
   - The active Compare pane uses the brand-light role chip and the existing thin `kPrimarySubmit` pane outline. The pane label width is measured using DirectWrite and clamped to the pane bounds to avoid narrow-pane overflow.
   - Pointer movement continues to update the Session-owned active pane; keyboard shortcuts resolve against the pointer-targeted active pane.

3. **Source card and existing actions**
   - The compact pane source card still uses the existing filename presentation, ellipsis/hover full-name behavior, format action, RAW/JPEG counterpart, and CMYK proof state.
   - Sync zoom/pan, follow navigation, difference-preview shortcut, pane-local format action, and Compare curtain divider pointer owner remain wired to their existing owners.
   - No decode, color-management, image replacement, or synchronization strategy was changed.

4. **Asynchronous state**
   - Existing CompareSessionRuntime ownership remains responsible for pane roles, camera state, request generation, proxy/native upgrade intent, stale-result rejection and failed navigation state.
   - The C++ runtime test covers the five layouts, active pane, follow-navigation toggle, existing sync/camera behavior, replacement and stale request behavior.

### Evidence and limitation

- **SOURCE PASS:** `compare_split` contract suite, task 07 source contract, role/version-strip contract, and CompareSessionRuntime C++17 test pass.
- The C++17 runtime test was compiled with a small host-only `SameFileIdentity` stub because the real Windows file identity implementation includes Win32 APIs. This validates CompareSessionRuntime logic, not Windows file identity behavior or the full application build.
- **NOT RUN:** actual GUI screenshots for 2/3/4 images in each layout; SingleFlip interaction; pointer capture and curtain divider drag; keyboard shortcuts; format changes; DPI; narrow windows; long-name hover; image-content color neutrality; stale async completion under a real Windows worker/UI loop.

## 08 — Compare pane picker and browser sidebar

### Source changes in this batch

1. **Explicit target identity**
   - Compare picker chrome now has a dedicated 32-DIP header with a target-specific title (`对比1 · 选择图片`, etc.) and a close hit target.
   - The existing path/search row and filter/sort row are shifted together below the header; normal browser geometry is unchanged.
   - The Compare chrome still calls the shared `BuildThumbnailBrowserChromeLayout`, so path, search, filter, sort, count, thumbnail size, folder tree and sidebar continue to use the normal browser owner and measurements.

2. **Close and reopen semantics for automatic empty panes**
   - Each role's existing `ThumbnailBrowserState` now tracks `suppressAutomaticEmptyPicker`.
   - Closing an automatically displayed empty-pane picker can leave a real empty pane instead of immediately reopening the automatic picker.
   - The picker can be reopened with the existing F/toggle command or by clicking the empty pane. Clearing/resetting a role clears the suppression state.
   - `ThumbnailInputComparePane` now recognizes automatically displayed empty-pane pickers even before the search edit is focused or the pane is hovered. Escape therefore closes the picker after the existing popup/sort/filter/search priority, instead of accidentally exiting Compare.
   - Close/reopen mouse actions suppress the second message of a double-click so it cannot close and immediately reopen the picker or select a card unexpectedly.

3. **Card states and existing browser semantics**
   - Added a distinct `加载中…` thumbnail placeholder with three dots. Missing and decode-failure placeholders retain their separate existing visuals.
   - Existing selected/current/hover/marquee/drag-target states, long-name ellipsis and full-name hover tooltip remain in the shared card renderer.
   - Existing per-role picker state, FolderBrowseRuntime, folder tree/sidebar, search/filter/sort/count, thumbnail size, drag/drop target resolution, and separate pane/normal-thumbnail/Compare-thumbnail context-menu routes remain intact.
   - Short-pane source information continues through the existing compact `DrawComparePaneInfo` / `BuildFileInfoCardLayout` path.

### Evidence and limitation

- **SOURCE PASS:** task 08 source contract; `compare_split` contract suite; thumbnail card status, tooltip, folder/sidebar, menu-route, Escape-priority, close/reopen and drop-target contracts pass.
- **NOT RUN:** Windows GUI verification of automatic and explicit pickers for each target pane; narrow-window and multi-pane layouts; search/folder changes; empty directory; missing/decode failure/retry; drag/drop; popup/Escape order; mouse capture; 100/125/150/175/200% DPI; actual native tooltip and context-menu rendering.

## Validation record

| Check | Result | Notes |
|---|---|---|
| `git diff --check` | PASS | No whitespace errors in this batch. |
| `python tools/test_compare_v21_ui_contract.py` | PASS | Focused task 06–08 contract. |
| `python tools/run_contract_suite.py --suite compare_split` | PASS | Includes the new task 06–08 contract. |
| `python tools/test_ui_interaction_contract.py` | PASS | Updated persistent Compare role labels. |
| `python tools/test_ui_state_cleanup_regression_contract.py` | PASS | Existing async/UI cleanup contract. |
| `python tools/test_toolbar_mode_census_contract.py` | PASS | Existing toolbar census. |
| `python tools/run_contract_suite.py --suite thumbnail` | PARTIAL | 11 checks pass; the PowerShell-dependent check cannot run because PowerShell is unavailable in this environment. |
| `python tools/run_contract_suite.py --suite viewer_ui` | PARTIAL | The remaining failure is the Linux `INPUT` ABI-size assertion in `test_async_navigation_contract.py`; this check expects the Windows structure size. The focused UI interaction and task contracts pass. |
| `test_compare_session_runtime.cpp` (C++17) | PASS | Compiled/run with the host-only file-identity stub described above. |
| `python tools/validate_source_contract_impl.py` | PRE-EXISTING FAIL | Same failure reproduced against the untouched source baseline: installer upgrade contract expects `GetMD5OfFile(PackageStageDir + "\\QiewerThumbnail.dll")`. Not introduced by tasks 06–08. |
| Windows/MSVC Release build | NOT RUN | No Windows SDK/MSVC in this environment. |
| Windows GUI, recording, DPI and Explorer acceptance | NOT RUN | Must be verified on Windows; no pass is claimed. |

## Rollback

- Apply the tasks 06–08 incremental patch after the previously delivered tasks 01–05 cumulative patch; reverse it with `git apply -R` to return to the tasks 01–05 state.
- The cumulative patch applies directly to the original 4.5.201 source base; reverse it with `git apply -R` to return to the original source.
- Both application and reverse application are checked on fresh copies as part of this delivery.
