# Phase 7：编辑工作区生命周期归位

## 本阶段做了什么

普通栅格编辑工作区进入后，会后台准备一个可选的工作代理。过去这条后台工作的“谁还是当前请求”由 `ViewerApp` 直接持有 `UiAsyncGate`。

本阶段新增正式 `EditWorkspaceRuntime`：

- 只管理普通编辑工作区后台 prepare 的请求资格和作废规则。
- `ViewerApp` 只负责发起进入、处理 UI、接收当前有效结果。
- PSD Quick Edit 与 AI Element Edit 的内部实现保持独立，不合并、不改业务。
- 导航离开、退出编辑、窗口关闭时仍然会让旧 prepare 结果失效。

## 不做

- 不改变 PSD/AI 编辑器内部算法。
- 不改变编辑工作区 UI、动画、快捷键。
- 不把普通编辑、PSD、AI 强行做成同一个实现。

## Gate 结果

- PASS：`EditWorkspaceRuntime` 以 `-Wall -Wextra -Wpedantic -Werror` 编译并通过单元测试。
- PASS：`ViewerApp` 已无 `editWorkspacePrepareAsyncGate_` 直接 ownership。
- PASS：公共 async authority 合同通过。
- PASS：编辑 prepare 的 latest-wins、导航取消等当前环境可验证项通过。
- PASS：`validate_source.py` 与未修改 v4.5.167 的既有失败集合完全一致，没有新增失败。
- 现有 `test_edit_workspace_contract.py`、PSD unified、shared editor shell 的既有失败与原始 v4.5.167 一致，本阶段没有扩大它们。

Windows/MSVC、真实编辑画面、动画、PSD/AI 进入退出行为不在本阶段声明通过，统一留到最终 Windows 实机验收。
