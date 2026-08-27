# Qiewer v4.5.167 全量源码审计（2026-08-27）

## 结论

本轮全量检查将“是否引入回归”和“是否已经完成目标架构”分开判断：

- **源码级回归检查：PASS（当前环境可验证范围内）**。未发现原始 v4.5.167 中原本通过的正式 Python 合同因为本轮架构整理而变成失败。
- **架构标准化第一层：PASS**。异步结果资格、关闭失效、部分重复浏览状态已经有唯一 owner，并有自动合同保护。
- **完整模块化目标：NOT COMPLETE**。Load / Cache / Prefetch / Compare / PDF / Sequence / Edit 的大量具体状态和执行细节仍由 `ViewerApp` 直接持有；当前 runtime 主要是 authority/state wrapper，而不是完整业务模块。
- **Windows 实机：DEFERRED**。MSVC、Win32、D2D/D3D、Explorer、真实格式与 UI 行为必须在 Windows 最终验收。

因此当前包适合作为“架构第一层整理 + 全量源码审计基线”，但不应标记为“最终模块化完成版”。

## 1. 主类规模核对

原始 v4.5.167：

- `src/main.cpp`：50,822 行
- `ViewerApp`：约 44,599 行

当前：

- `src/main.cpp`：50,755 行
- `ViewerApp`：约 44,538 行

`ViewerApp` 实际只减少约 61 行。这说明前面 Phase 4–9 的主要收益是把异步 authority / 部分状态从散落变量收成正式 runtime，并没有完成计划中更深的业务拆分。

## 2. 已经真正落地的 ownership

当前正式源码已经落实并受测试保护：

- 普通图片 Foreground / Upgrade / Prefetch 的异步结果资格：`ViewerPipelineRuntime`
- Compare 4 个 pane 的 Load / Upgrade 异步结果资格：`CompareAsyncRuntime`
- PDF 各类异步结果资格：`PdfAsyncRuntime`
- 普通编辑工作区 prepare 的异步结果资格：`EditWorkspaceRuntime`
- Sequence 的 playback mode / buffer UI 部分状态：`SequenceRuntimeState`
- 普通浏览 burst / direction / fast：`BrowseNavigationState`
- 窗口关闭时统一让 async owners 失效：`CloseAsyncOwners`
- Win32 timer id：19 个全部唯一

这些改动不是空壳：对应 runtime 已进入正式 CMake，并有独立 C++ 单元测试。

## 3. 仍未完成的模块化

### 3.1 Load / Cache / Prefetch

`ViewerApp` 仍直接拥有并操作：

- foreground load queue / worker threads
- upgrade queue / worker thread
- cache map / identity / LRU / byte budget
- prefetch queue / in-flight / retry / worker threads
- GPU frame cache

所以 `ViewerPipelineRuntime` 目前主要负责“结果资格”，并不是完整的 Loader / Cache / Prefetch owner。

### 3.2 Compare

`CompareAsyncRuntime` 已统一异步 gate，但以下仍主要在 `ViewerApp`：

- pane path / image / bitmap / display name
- compare load threads / pending requests / condition variable
- per-pane zoom / center / current pane
- version strip / recall / difference preview / family navigation 等状态

因此 Compare 还不是独立 session/module。

### 3.3 PDF

`PdfAsyncRuntime` 已统一异步 gate，但 PDF 文档、页码、缓存、缩略图、prefetch、selection、搜索、导出和多个 cancel/generation 状态仍主要在 `ViewerApp`。

### 3.4 Sequence

目前只迁出 playback mode 与 buffer UI 状态；frames、cursor、FPS、播放/缓冲/计时/GPU resident 等大部分状态仍在 `ViewerApp`。

### 3.5 Edit Workspace

`EditWorkspaceRuntime` 目前主要持有 prepare gate；EditSession、EditRecipe、编辑工作区生命周期、工具状态和大量 UI 状态仍在 `ViewerApp`。

## 4. 正式自动检查结果

### 当前环境可编译 C++ 测试

用 `-std=c++17 -Wall -Wextra -Wpedantic -Werror` 编译并运行：

- UiAsyncGate
- ViewerPipelineRuntime
- CompareAsyncRuntime
- PdfAsyncRuntime
- SequenceRuntimeState
- EditWorkspaceRuntime
- AsyncLifecycle
- BrowseNavigationState
- ContextPopupLayout
- ToolbarLayout
- ViewportGeometry
- ViewportInteractionRoute
- SplitGeometry

结果：**13 / 13 PASS**。

### 核心源码/架构合同

重新执行并通过：

- dead-code cleanup
- timer id uniqueness（19 个）
- WM_APP message id uniqueness（61 个）
- app message collision（69 个）
- architecture ownership
- common async authority
- async lifecycle
- state/timing race
- navigation settle
- async navigation
- cache/thread deep audit
- nonblocking shutdown
- shutdown/raw-folder
- compare session state machine
- edit workspace
- animated sequence
- PDF reading UI（18/18）
- large-folder Explorer stall
- full-round audit

结果：**全部 PASS**。

### `validate_source.py`

全量检查时确认原 validator 的大文件夹规则仍匹配旧函数签名，导致假失败。运行逻辑本身已有 512 项保护旁路，独立合同也通过。

已只修正 validator 匹配当前签名，不改运行代码。

结果：**VALIDATION PASSED，检查 142 个源码文件**。

## 5. 正式 CMake Python 合同对比

当前 CMake 注册 Python 合同：59 个。

- 当前：**35 PASS / 24 FAIL**
- 原始 v4.5.167：**29 PASS / 26 FAIL**（当时还没有 4 个新增架构合同）

关键结论：**没有任何原始版本中 PASS 的正式合同因为本轮整理变成 FAIL。**

当前 24 个失败均能在原始 v4.5.167 复现，属于既有测试/产品债务，包括：旧版本号硬编码、旧函数/布局标记、OCR/Compare/PSD/AI 等既有合同失败。它们不能被写成“本轮通过”，但也不是此次架构整理新增回归。

## 6. 全量检查中修正的测试残留

本轮额外发现并修正 3 个检查工具问题，不修改运行逻辑：

1. `validate_source.py` 的大文件夹检查仍找旧版 `ReadExplorerSortColumns` 签名，造成假失败。
2. `test_opencv_restore_v13_contract.py` 在 Selection 产品删除后还留下对未定义 `selection` 变量的潜在引用；该脚本目前被更早的 4.5.165 旧版本断言挡住，所以此前没有暴露。
3. `test_ui_spatial_semantics_contract.py` 仍把已经取消的 Selection UI 当作 Compression 布局的结束标记。

这三项均为测试/校验器卫生修正，不改变程序运行行为。

## 7. 已删除功能/死代码复核

- Phase 1 的 16 个 zombie controller/trace 文件没有重新进入生产链。
- Selection engine/UI 已从 `src/` 和正式 CMake 移除。
- `src/*.cpp` 没有发现未被 CMake 引用的孤立实现文件。
- 仍出现 `ChromaKeySelectionMode` 等名字的是抠像“选择范围”概念，与已取消的 Similar-photo Selection 产品无关。
- `legacy_contracts/` 中保留的 Selection 文本仅作为历史合同存档，不参与当前正式 Gate。

## 8. 打包检查

- Phase 10 ZIP CRC 完整性通过。
- 无 Selection 生产源码。
- 无 `__pycache__` 构建残留。
- 原始包和当前包都不包含 `_deps`；`test_pack_source_contract.py` 要求 `_deps/DEPENDENCIES.txt`，因此该历史合同在原始 v4.5.167 和当前包都会失败，属于既有打包合同不一致。
- 原始包中存在一条第三方文档的异常超长/乱码 ZIP 文件名，Linux 常规 unzip 无法落盘；该问题原包即存在，本轮没有引入。ZIP 本身 CRC 正常。Windows 实际解压行为留最终实机检查。

## 9. 下一轮架构应该做什么

在进行最终 Windows 产品验收前，若目标仍是“真正模块化”，建议继续按以下顺序完成：

1. **ViewerLoadCoordinator**：真正接管 load / upgrade queue、worker、generation、取消。
2. **ViewerCache**：接管 CPU cache / identity / LRU / budget / GPU cache 的明确边界。
3. **ViewerPrefetch**：接管 prefetch queue、in-flight、retry、workers，并只通过 Cache/Load 接口工作。
4. **CompareSession**：迁出 pane/session/load state，保留 UI 绘制在 ViewerApp 或独立 view 层。
5. **PdfSessionState**：迁出 document/page/cache/prefetch/search/export lifecycle。
6. **SequenceSession**：迁出 frame/playback/timing/cache state。
7. **EditWorkspaceState**：迁出 EditSession / EditRecipe / workspace lifecycle 和非 Win32 控件状态。
8. 最后让 `ViewerApp` 主要保留 Win32 消息、控件句柄、绘制入口和模块调度。

每一步仍按“源码 Gate 先过、Windows 行为最后统一验收”的规则执行。
