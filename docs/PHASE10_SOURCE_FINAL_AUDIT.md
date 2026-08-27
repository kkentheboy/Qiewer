# Phase 10：最终源码审计

## 结论

本阶段不再扩展架构，只做最后一轮“有没有漏接、双轨、废弃功能、重复控制和测试误导”的检查。

最终又发现一套已经退出产品、但源码还留着的旧“选图模式”。它和 Phase 1 的残留略有不同：`selection_engine.cpp` 虽然仍被 CMake 编进程序，但正式主程序没有任何入口或调用者；`selection_ui.inc` 连正式主程序都没有包含。

## 为什么确认可以删除

删除前逐层确认：

- 当前正式模式列表没有“选图模式”。
- 当前操作菜单没有“选图模式”入口。
- `selection_ui.inc` 没有被正式源码包含。
- `selection_engine.h` / `selection_engine.cpp` 没有生产调用者。
- Selection 算法符号只剩旧测试和旧校验规则引用。
- 项目自己的 P0 合同明确规定：Selection / similar-photo 产品已经移除，不应继续残留。

因此这不是隐藏功能，也不是尚未接完的新功能，而是“旧产品已经取消，但源码、构建项和测试没有一起退场”。

## 本阶段清理

删除：

- `src/selection_engine.cpp`
- `src/selection_engine.h`
- `src/selection_ui.inc`

同步清理：

- CMake 中 Selection engine 的构建项。
- `tools/tests/test_core.cpp` 中只测试旧 Selection engine 的单元测试。
- 仍然要求旧 Selection 产品存在的活动测试合同。
- `validate_source.py` 中已经过时的 Selection 产品要求。

历史 `legacy_contracts/` 只作为旧版本记录保留，不参与默认 Gate，也不作为当前产品要求。

## Gate 结果

### 1. 正式调用链

PASS：`src/`、正式 CMake 和资源中已无 Selection engine/UI 的生产引用。

### 2. Phase 0–9 架构保护

PASS：废代码保护、架构 ownership、统一后台资格、统一退出生命周期、定时器唯一性和切图 settle 合同均通过。

### 3. C++ 架构单元测试

以下测试均使用严格 warning 编译并成功运行：

- UiAsyncGate
- ViewerPipelineRuntime
- CompareAsyncRuntime
- PdfAsyncRuntime
- EditWorkspaceRuntime
- AsyncLifecycle
- BrowseNavigationState
- SequenceRuntimeState

### 4. 项目总源码校验

Phase 9 原包：19 条失败，其中 18 条是在要求已经取消的 Selection 产品继续存在。

Phase 10：Selection 相关旧失败全部清除，只剩 1 条：

> `large folders must bypass Explorer property sorting before Shell lookup`

这 1 条在未修改的 Phase 9 原包中已经存在，与本阶段 Selection 清理无关。本阶段不顺手改变大文件夹 / Explorer 排序行为，避免扩大范围。

因此 Phase 10 没有新增源码校验失败，并消除了 18 条过期架构要求。

## 当前环境没有冒充通过的项目

以下内容需要 Windows / MSVC / Explorer / 实际 GUI，当前环境不能可靠验证，因此没有放进前面 Phase Gate，也没有标记 PASS：

- Windows Release 正式编译与链接。
- 程序实际启动、关闭和高频操作。
- D2D / D3D / 4K DPI 实际显示。
- Explorer 缩略图、文件关联、拖放和宿主时机。
- RAW / HDR / EXR / PDF / PSD / AI 的真实显示链。
- Compare、编辑模式、动画和快速切图的真实视觉行为。

这些统一放到 `FINAL_WINDOWS_VALIDATION.md` 做最后实机验收。
