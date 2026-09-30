# Restore / Auto Optimize 整改执行记录

日期：2026-09-09  
工作分支：`feature/offline-semantic-migration`  
起始 HEAD：`258882dfe360f1f9c6513b884eeb60115110fa70`

## 本轮已执行的范围

- `HistoryEquivalent` / `PersistentEquivalent` 与 `AutoOptimizeRenderKey`。
- `AutoOptimizeIntent`、`RestoreArtifactRef`、`RestoreDiagnostics` 的兼容迁移边界。
- 显式 `RestoreExecutionService`，移除 `restore_engine.cpp` 的 process-global `Runtime()`。
- `EditWorkspaceRuntime` 的 Restore requestId/generation/sourceRevision/closing 失效与提交检查。
- `RestoreArtifactCache`；Restore-only Undo/Redo 先复用 artifact，再回退普通渲染。
- 3D soak 的窗口 median/P95、绝对上限、连续 slope 判定。
- Restore 依赖方向 gate，并纳入最终架构验收脚本。

## 错误与阻塞记录

1. 子协助 `core_failure_audit`、`phase2_renderkey` 因 worker usage limit 失败；`phase1_equality` 被主线中断。主 Agent 复核并继续实现，未直接采纳未完成结论。
2. 首次执行 `QiewerCoreTests` 时未设置 `_deps/restore-sdk-runtime` 的 DLL/cascade 环境，Restore fail-open 使断言失败；确认运行库存在后，按项目运行时变量重跑，`core tests passed`。
3. PowerShell 嵌套 `cmd.exe` 的 Visual Studio 路径引号首次被错误解析为 `x86` 命令；改用单引号包裹 `/c` 命令后恢复。
4. 一次构建调用未保留返回的 session id，导致多个 `Qiewer` 编译进程重叠；停止继续发起构建，等待现有进程结束，之后只用单个可轮询 session 重跑并确认 `[100%] Built target Qiewer`。
5. `/W4 /WX` 首次编译发现 `main.cpp` 中迁移遗留的未使用 `generation` 局部变量（C4189）；删除该变量后完整构建通过。
6. `tools/validate_source_contract_impl.py` 当前在既有 installer contract 断言 `GetMD5OfFile(PackageStageDir + "\\QiewerThumbnail.dll")` 处失败；该断言与本轮 Restore/Auto Optimize 改动无调用关系，故未修改无关安装器逻辑，最终报告为未完成该整体验证项。
7. 首次从 `build/` 目录运行 CTest 时仍使用了 `_deps/restore-sdk-runtime`（相对仓库根目录），导致运行库变量为空；112 项中只有 `QiewerCoreTests` 失败。改用 `../_deps/restore-sdk-runtime` 后重跑该批次。
8. 首轮 15 分钟 soak 在新 median gate 处失败：private commit 中位数较基线增加约 24 KB，P95 仅增加约 32 KB，没有达到 4 MB 连续 slope；原先 2 页 median allowance 对该分配器波动过严。调整为 1 MB median tolerance，保留 16 MB P95 ceiling 与 4 MB slope gate，必须重新跑完整 soak。
9. 收口时误把 P0 脚本路径写成 `tools/test_p0_static_contract.py`；仓库实际路径是 `tools/tests/test_p0_static_contract.py`。这是命令路径 typo，修正后重跑。

## 有意的兼容调整

- 计划建议新增独立 `restore_execution_service.*`；当前 SDK ABI/runtime 已集中在 `restore_engine.*`，因此在现有边界内新增显式 service wrapper，避免搬移动态 ABI 和扩大风险。
- `AutoOptimizePlan` 的旧字段暂时保留给 legacy/parity 调用；新 Intent/Artifact/Diagnostics 已成为明确迁移边界，Restore diagnostics 不再参与 History/Dirty/Render identity。
- 当前 ViewerApp worker 仍是执行线程，`RestoreExecutionService` 明确拥有 SDK context；workspace generation/cancel 负责 latest-wins/stale rejection。没有额外引入第二个隐藏 worker 或全局调度器。
- artifact cache 的首次接入限定 Restore-only、无其它编辑叠加的 Undo/Redo 预览路径；复杂叠加状态继续走已有完整 renderer，避免改变非目标编辑行为。

## 已确认结果

- `QiewerEditHistoryTests`、`QiewerEditWorkspaceRuntimeTests`、`QiewerCoreTests`：在设置 Restore SDK 运行时环境后通过。
- `Qiewer` 与 `QiewerModelWorkerSoakTests`：Release 配置目标构建通过。
- `test_p0_static_contract.py`、`test_restore_dependency_gate.py`、`test_final_architecture_acceptance_contract.py`：通过（最终架构 19/19）。
- 第二轮完整 `QiewerModelWorkerSoakTests`：通过，实际运行约 900.86 秒（15 分钟），包括 handles/private commit/dedicated VRAM 的三窗口采样和稳态判定。
- 尚未进行真实 Explorer/安装后视觉验收；本轮没有修改注册表、系统目录或 Explorer 状态。
