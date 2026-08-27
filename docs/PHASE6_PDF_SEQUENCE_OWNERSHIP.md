# Phase 6：PDF / Sequence 各自收回状态

## PDF

PDF 原来由 `ViewerApp` 直接持有 8 个 `UiAsyncGate`，分别对应打开、页预览、缩略图批次、PS 发送、文字搜索、导出、预取等操作。

本阶段新增正式 `PdfAsyncRuntime`：

- `PdfAsyncKind` 从 `main.cpp` 移入 PDF runtime，成为 PDF 自己的类型。
- 8 类 PDF 异步工作由 PDF runtime 自己持有资格 gate。
- `ViewerApp` 只发起 PDF 操作和接收结果，不再直接拿到 PDF gate。

## Sequence

Sequence 已经有成熟的 `sequence_runtime` 纯逻辑模块，本阶段不再另造一套 Controller。把原来散落在 `ViewerApp` 的：

- playback mode
- buffer UI target
- buffer UI latch

收进 `SequenceRuntimeState`，继续复用现有 `ResolveSequencePlaybackMode / ResolveSequenceBufferUiState` 等规则。

## 不做

- 不把 PDF 翻页和普通图片切图强行合并。
- 不把动图时间轴和普通浏览状态强行合并。
- 不改变 PDF/Sequence UI、行为和算法。

## Gate

- PDF runtime 严格 warning 编译和单元测试 PASS。
- Sequence runtime/state 严格 warning 编译和单元测试 PASS。
- `ViewerApp` 不再持有 `pdfAsyncGates_`。
- PDF/Sequence 原有静态合同不新增失败。

## Gate 结果

- PASS：`PdfAsyncRuntime` 以 `-Wall -Wextra -Wpedantic -Werror` 编译并通过单元测试。
- PASS：`SequenceRuntimeState` 以严格 warning 编译并通过单元测试。
- PASS：`ViewerApp` 已无 `pdfAsyncGates_ / PdfAsyncGateFor / sequencePlaybackMode_ / sequenceBufferUiLatched_ / sequenceBufferUiTarget_` 残留。
- PASS：PDF zoom、PDF OCR modal、animated sequence、state timing、full-round 等当前环境合同通过。
- PASS：`validate_source.py` 与未修改 v4.5.167 的既有失败集合完全一致，没有新增失败。
- 已同步更新总校验器中的 Sequence 旧变量名检查，使其检查新的正式状态归属，而不是把正确重构误报为缺失。

Windows/MSVC、真实 PDF/动图显示和交互不在本阶段声明通过，统一留到最终 Windows 实机验收。
