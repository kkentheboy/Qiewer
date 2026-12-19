# PSD Editor V2 Part 1 执行交接（2026-12-19）

Status: **Historical handoff evidence**（不是 Current Authority）。

## 范围与基线

- 用户计划：`Qiewer_PSD_Editor_V2_Part1_基础修复与UI适配_中等模型_Rev1.4.docx`（只读外部计划）。
- 工作分支：`feat/psd-editor-v2-part1`；起点 `017fa0f`（当前 `main` 为 `80e6ad7`）。
- 实现 owner：既有 `PsdQuickEdit`（`external/PsdQuickEdit/src/psd_quick_edit_window.cpp`），持久内容/历史仍为同一 `psdtext::Document` 副本 + `g_undoHistory`/`g_redoHistory`；未新增第二套 Session/History/Document/Cache owner。
- Current Authority 同步：`docs/QIEWER_DOCUMENT_MODEL.md` §5 PSD 段落（画布滚轮、numeric scrub、图层树、剪贴层策略、文字几何只读、保存合成校验）。

## S0：8 项存量冲突与回归

| 项 | 实现位置/语义 | 目标回归 |
| --- | --- | --- |
| 1 | `psd_text_core.cpp` `Document::buildFile()`：`RasterizedText` 保存基线坐标；写回 layer fixed bounds 时只叠加一次 `edit.translation`，int64 校验后落 int32；宽高仍取 raster 原尺寸。 | `testCoreS0Part1Regressions`：translation+raster 保存后 `textLayerBounds`、通道尺寸/像素、merged 一致。 |
| 2 | `mutateTxt2Text()` named 分支在两次 run-length patch 之间重新调用 `namedTxt2TextModel()`，避免数字位数变化后的旧 span。 | `makeNamedTxt2Psd` + `testCoreS0Part1Regressions`：Hello→Longer text，ParagraphRun/StyleRun 均为 12。 |
| 3 | `Document::validateTextCompositeForSave()`（重新计算文字域整图并整图比对）+ `saveAs(..., prevalidatedTextComposite)`：纯文字多编辑整图重算拒绝伪图且不落盘；图文混合由 `TextDocument::saveAs` 在图片合成前通过 `validateTextCompositeForSave` 预验证，再传文字基线与最终图；缺失 prevalidated evidence fail closed，不再以单层平移图否决合法混合合成。 | `testCoreS0Part1Regressions`：translation+raster 正确图接受、篡改一个字节拒绝且无目标；双文字层 translation 整图接受/篡改拒绝；图文混合无 prevalidated baseline 拒绝。 |
| 4 | `psd_text_core.cpp` layer record 分类：`ordinaryPixel && !shape_layer`，`replace_supported` 最终也排除 shape；专用原因；UI 三个 image capability 最前显式拒绝 shape。 | shape fixture（SoCo+vmsk）断言 `shape_layer=true`、`adjustment_or_fill=false`、`replace_supported=false`、独立原因，setter 拒绝且 bounds 未变；普通 raster 既有测试保留。 |
| 5 | `CollectAttachedChildrenForBase()` 增加 `imageContainerTransformCapability` / `textContainerTransformCapability` 过滤；新增 `AttachedChildrenCanTransform()` 在 Linked 移动开始时 fail-closed；`TranslateAttachedChildrenFromBaseline()` 用基线 + 累计浮点位移一次取整。 | `runPsdQuickEditPart1UiRegression`：带 clipped child 的 base 在默认 Independent 不动 child；切换 Linked 后 base+child 同次移动；一次 Undo 全部恢复。 |
| 6 | `BuildFastInteractionBackdrop()` 统一以原始 `g_imageBasePreview` 为 base/merged-truth；有 text edit 时不走 image-only fast path；仍校验 base rgb 非空。 | 静态契约检查 fast backdrop 仅用 base；既有 PSD GUI/summary 回归通过。 |
| 7 | `WM_APP_LAYER_THUMB_READY`：`textMoveProxyOnly` 仅校验 session/document generation，仍保持选中层/索引与失败不降级已成功 proxy；普通图层/图片 proxy/精确预览仍按 revision 校验。开始移动时额外校验只有该文字 translation 是唯一视觉编辑。 | 静态契约 + GUI 文字移动/代理路径回归通过。 |
| 8 | `src/ui/numeric_scrub_edit.h`：`WM_ENABLE/WM_SHOWWINDOW(!wParam)` 取消拖拽后 `break` 透传 `DefSubclassProc`；新增 `onCommitRequested` + Enter 提交钩子。 | `QiewerToolbarLayoutTests` / `--numeric-scrub-hwnd`：lifecycle（含 disable/hide 取消）、显式消息透传探针、Enter 回调均通过。 |

## S1a：统一事务与契约冻结

- 现有 PSD owner 的基线/提交仍是唯一写入路径：`BeginPsdImageInteractionTransaction`、`BeginPsdTextMoveTransaction`、`BeginPsdGroupMoveTransaction` 捕获 `SnapshotPsdDocument`；变更后由 `CommitOperationFromBaseline` 生成一条历史、推进 `g_revisionSequence`；无变化恢复基线不入历史；`CancelPsdImageInteraction` / `CancelPendingTextEdit` 恢复未提交草稿。
- `FinishPsdImageInteraction()` 在鼠标释放/数值确认提交；`WM_CAPTURECHANGED`、`WM_CANCELMODE`、Esc、workspace/control disable/hide、NCDESTROY 取消未完成草稿；单行 numeric Enter 走确认。`numeric_scrub_edit` 拖拽 Begin/Update/End 接入 PSD image/text 事务。
- 画布 `WM_MOUSEWHEEL`：`ZoomPsdCanvasByWheel` 只改展示 `g_canvasZoom`（`psd_quick_edit.h` 暴露只读 `CanvasZoomScale` 供受控测试），不进入 `g_doc`/Dirty/history/preview/save；滚轮不再改 `userScale`/`removedScale`。Inspector/History 滚轮仍只滚动对应面板。`test_static_contract.py`、`test_psd_unified_edit_workspace_contract.py` 与 `QIEWER_DOCUMENT_MODEL.md` 同步。
- 剪贴移动：默认 Independent；选中基底且有剪贴子层时属性区显示 `独立移动`/`关联移动`/`取消`（`IDC_CLIPPING_MOVE_INDEPENDENT/LINKED/CANCEL`）。Linked 才联动且先做全子层能力检查；child 当前能力不足时拒绝，不静默改不可变换层；计算从基线累计，不逐帧取整。
- 简单图层组 `Move` 行内入口 + 方向键走 `BeginPsdGroupMoveTransaction`/`ShiftGroupDescendants`，一次手势一条历史；嵌套/复杂组缩放仍明确标记 Part 2（能力禁用并附原因），不伪称完成。
- `RunPsdLayerRowAction` 统一行内动作入口：`改内容`→Text 工具并聚焦内容编辑；`替换/替换源`→ImageReplace 并调用既有替换源选择；`移动`→SelectMove + 预览焦点；`缩放`→ImageReplace 属性滑轨/数值（文字禁用）；`复位`→同一基线提交；`导入…` 当前仅禁用并解释原语缺失（Part 2 图层创建/原生写回前不伪造）。

## S2：UI v2.1 / 图层树 / 动态参数区

- 复用 `editor_shell_theme.h` / `ui_theme.h` 的 `UiPalette`、`UiTypography`（字体族/字号来源）、`ResolveButtonVisual`、`DrawButtonFrame`、`DrawDockFrame`/History 与 Lucide 绘制；新增行绘制颜色都走共享 role token，移除 layer-list 中旧的散落 RGB。
- 默认完整图层树（`LayerViewFilter::All`），Quick 仍可选；组折叠、搜索/别名/目标配置保留。行高/DPI 重算；行内显示真实异步缩略图、类型/元数据（opacity/blend/fx/像素或矢量蒙版/保护）、剪贴指向与连接条、选中双方次级高亮；长名称 tooltip 通过 `g_layerTooltip` + `TTN_NEEDTEXTW` 提供完整名称/详情。`LayerRecordInfo` 增加只读 clipping/mask/fx 投影字段供树显示。
- 选中行行内按钮由 `BuildPsdLayerRowActionHits` 统一布局/命中，`LayerListSubclassProc` 分发；禁用态点击给出原因；动作能力来自既有 capability/`PsdOperationCapabilities`。
- 动态 Inspector：未选/受限显示文档信息和状态；文字/图片选择显示名称、特性/能力、变换字段（X/Y/W/H 等）；文字 `textGeometryScale` 明确关闭，`缩放`行按钮禁用、复用 W/H/X/Y 字段设 `EM_SETREADONLY` 并提示原生写回原因；图片替换/内容/容器变换字段按现有模式动态切换，历史保留右下。
- PSD 数值输入（字号、内容 X/Y/旋转、容器 X/Y/W/H/旋转）绑定共享 `numeric_scrub_edit.h`：`AttachPsdNumericScrubControls`/`BeginPsdNumericFieldScrub`/`FinishPsdNumericFieldScrub`，范围、步长（Shift/Ctrl）、取消恢复、提交到既有 PSD 事务；`runPsdQuickEditPart1UiRegression` 实操容器 X 拖拽提交 + Undo + Esc 还原。

## M1 状态（实测）

| 项 | 结果 | 证据/说明 |
| --- | --- | --- |
| 8 项 S0 修复及对应回归 | **PASS（定向）** | 手建 `out/psd-v2-part1/native/test_psd/QiewerPsdQuickEditTests.exe --core` PASS；`--gui` PASS（含新增 Part1 clipping/numeric UI 回归）；numeric HWND lifecycle PASS。 |
| PSD 静态契约/文档同步 | **PASS** | `tools/run_contract_suite.py --suite psd` PASS（2 scripts，含 PSD unified workspace + static P0）。`architecture`、`edit_restore` suites PASS。 |
| 统一事务/滚轮/剪贴/属性/行内按钮/组移动 | **PASS（定向）** | 上述 PSD GUI/static 证据；文字几何缩放仍按计划禁用而非冒充。 |
| S2 全覆盖 DPI 100/125/150/175/200 + 真实人工视觉 | **HUMAN_REVIEW_REQUIRED / NOT RUN（完整）** | 现有 DPI 自适应静态/布局合同与受控 GUI 回归通过；固定 Dev 已部署并 validate，但没有以五档 DPI 对固定 Dev 做真实人工视觉操作，不声称人工视觉通过。 |
| G0 Preflight | **PASS** | `tools/run_validation.ps1 -Mode Preflight -Compact` exit 0。 |
| 统一入口 Auto/构建/CTest | **构建 PASS；完整非交互 CTest 99%（1 skipped / 仅 1 项无关合同失败）** | 已恢复 pinned TinyEXR/LibRaw/zstd/OpenCV/libjpeg-turbo 3.2.0（均 SHA256 校验）、OpenEXR 缓存、PDFium 与 Restore runtime；新可写 `out/psd-v2-part1/auto-build` 配置 exit 0（`BUILD_TESTING=ON`、`QIEWER_ENABLE_TEST_HOOKS=ON`）。`tools/run_validation.ps1 -Mode Auto -Compact` 构建 94 目标并运行 94 个 CTest：受限沙箱下 80 passed / 14 failed；14 项中 13 项由用户授权用现有用户权限与项目 `out/psd-v2-part1/ctest-temp` 重跑全部 PASS。独立完整重跑同标签过滤的非交互 CTest（`ctest -C Release -LE "soak\|gui-interactive\|core-aggregate"`，日志 `evidence/ctest-full-escalated.log`）结果 `99% tests passed, 1 tests failed out of 94`、1 skipped：剩余唯一失败 `QiewerThumbnailAndShellContracts` 是用户刚更新的 `AGENTS.md` 文案与原有断言不一致，未改用户 AGENTS 或无关测试。**Auto 原始 exit 1 未被包装为 PASS**；`QiewerToolbarLayoutTests`、`QiewerPsdQuickEditTests`、`QiewerPsdBackendBoundaryTests` 原生 PASS。 |
| 完整 Qiewer 构建与启动烟测 | **PASS（手工重链）** | `out/psd-v2-part1/delivery-build/Qiewer.exe` 新链接成功（与旧构建 exe SHA256 不同）；以项目内真实 PSD 样本短时启动，窗口标题 `sample_psd.psd`、进程响应、存活超过 8 秒；进程随本次受控作业边界退出，未留有 Qiewer 进程。 |
| Dev Deploy/Verify | **PASS** | 对同一 `out/psd-v2-part1/delivery-build` 依次执行 `tools/dev_run.ps1 -Mode Deploy` 与 `-Mode Verify` 均 exit 0；固定路径 `%LOCALAPPDATA%\Programs\QiewerDev\Qiewer.exe` 的 SHA256 = `038C059959118B894F711B82DF83E7272EDEB43714225CF6108D6B386253E5A0`，与源构建一致；原 `last_good` 保留。日志：`out/psd-v2-part1/evidence/dev-deploy.log`、`dev-verify.log`。 |

## Part 2 交接挂接点（必须保留）

1. **稳定 Layer ID / 目标**：`UnifiedLayerRef` 定义于 `psd_quick_edit_window.cpp`（约 1613 行），字段 `kind`（Text/Image/Other）、`sourceIndex`、`stackIndex`、`depth`、`group`；`stackIndex` 来自 `psdtext::LayerRecordInfo::stack_index` / `LayerInfo::stackIndex` / `ImageLayerUiInfo::stackIndex`。没有独立 `LayerId` typedef；Part 2 若引入应映射到该已有身份，不新建第二稳定表。
2. **能力定义**：核心 `psdtext::LayerRecordInfo`/`ImageLayerInfo` 的 `replace_supported`/`unsupported_reason`/`shape_layer`；UI `LayerCapability { bool supported; std::wstring reason; }`（约 1682 行），操作查询 `imageSourceReplacementCapability`、`imageContainerTransformCapability`、`imageContentTransformCapability`、`textContainerTransformCapability`、`TextVisualEditCapability`；只读汇总 `PsdOperationCapabilities { canPreview, canCommitEdit, canSavePSD, canExportFlattened, reason }`（约 2636 行，`DescribePsdLayerCapabilities`），仅投影不授权，真实写入前仍逐项复核。
3. **真实 Alpha 命中挂接点**：`HitTestWorkspaceLayer(double canvasX,double canvasY)`（约 4434 行）当前 image/text 分支已有 original/pending/proxy alpha 近似阈值 `>=10` 与 mask 默认值处理；Part 2 S3/S4 应在这里接入可信真实 Alpha（仅替换命中数据来源，不把 UI 结果写回 Session）。`TextMoveProxyPresentationEligible` 目前防止旧原图 proxy 在其他视觉编辑后继续 live 呈现。
4. **GPU 合成挂接点**：`RebuildImagePreviewCache()`（约 7011 行）保持 UI 线程不发布部分合成；`QueueExactPreviewAsync` worker 仍为精确结果接纳入口；`BuildFastInteractionBackdrop()`（约 7436 行）为 bounded D2D fast backdrop；`g_canvasZoom` 仅展示变换，不参与合成状态；`PsdOperationCapabilities` 的 `canPreview/canCommitEdit` 仅是投影，下一阶段替换为真实 GPU/Alpha 能力时仍由原 PSD owner 和 generation/currentness 检查决定接纳。
5. **保存/文本校验**：`Document::validateTextCompositeForSave`、`saveAs(..., prevalidatedTextComposite)`（`psd_text_core.cpp` 约 5806 行起）与 `TextDocument::saveAs` 的预验证顺序；Part 2 若引入非破坏性原生写回，必须更新同一 authority 文档并保留 fail-closed 验证，不绕过 prevalidated 证据。

## 未完成/风险

- 统一 Auto 构建已恢复并可复现，但本次 Auto 原始 exit code 仍为 1：唯一未消化的 `QiewerThumbnailAndShellContracts` 是用户更新 `AGENTS.md` 带来的无关文案断言漂移；其余 13 个沙箱失败已在用户授权下重跑通过，不修改无关合同或用户 AGENTS。100/125/150/175/200 DPI 的固定 Dev 真实人工视觉验收仍为 `HUMAN_REVIEW_REQUIRED`。
- Dev Deploy 使用了会话权限提升（写固定 Dev 目录由仓库 AGENTS 交付条款授权）；没有执行注册表/系统集成操作。
- 行内蒙版显示当前是明确的 `M` 角标（真实 mask 缩略图需 Part 2 bounded worker 数据）；空图层导入、复杂组缩放/穿透、嵌套组完整语义、真实 Alpha/GPU 合成器均留给 Part 2，并未硬编码假状态。
- `runPsdQuickEditPart1UiRegression` 受控窗口会短暂显示本机测试窗口（为了真实 `IsWindowVisible` numeric scrub capture），使用独立 thread/workspace 并在测试末 `RequestClose(false)`；不写用户配置/注册表。
