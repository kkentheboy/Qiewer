# PR02 实施与验证记录：删除能力边界与功能一致性

状态：**Historical / 已完成实施与本地验证；人工验收待完成**。编制日期：2026-10-16。执行记录更新：2026-10-17。

本文件记录本轮实际实现、验证和交付，属于历史证据，不是 Current Authority 或系统操作授权。当前实现语义以同批代码和已同步的 Current Authority 为准。

## 0. 本轮执行记录（2026-10-17）

- 分支：`codex/pr02-delete-behavior-20261016`；基础 HEAD：`265001104004125369538a3c6009bb02d2205c4f`，为已合并 PR 1 / [PR #73](https://github.com/kkentheboy/Qiewer/pull/73)。该 HEAD 是依赖基础，不冒充本轮未提交候选。
- 本轮代码、测试与 Authority 更新按用户要求进入本次 PR 交付；确切 commit、PR 与远端检查以 Git 历史和关联 PR 为准。接管时已有的 `docs/README.md` 修改及其他未跟踪文件不纳入本次交付，未被清理或覆盖。
- 三个固定 `gpt-5.6-luna / max` sub 分别协助入口能力、后置身份、功能兑现；共享 `main.cpp`、接口整合、最终复核、构建、生产测试和交付由主 Agent 完成。
- 唯一能力来源为现有 `OperationGate` 的只读接口；原生回收继续不可用，无生产设置或环境变量可开启。删除在编辑、OCR、保存、备份和队列副作用前拒绝，原 busy/关闭条件保留。
- `EditCommitPostAction` 捕获原源/配对成员版本和视图 generation。副本身份不替代源；原地提交仅转移 transaction 返回的主成员 identity。同步路径携带 source token、绑定 presentation authority 并按 RAII 退休；legacy 异步路径仅允许经过检查的自身单次 reload 转移视图 generation，外部导航、过期请求、变化成员继续拒绝。
- 转换、Recipe、压缩报告真实输出与源去留；保留 source 时沿用 replacement-only Undo，不创建纯回收备份；原地保存仍强制检查点。实测发现并修复了默认 WIC factory 缺失，以及生成输出被占用时 Undo 记录被消耗的问题。占用失败保留精确输出身份与 Undo 记录供重试。
- Split 仅展示可兑现的两个保留原图动作；历史回收设置值保留、控件禁用并显示原因。受影响的 Architecture、Ownership、Resource/Async、Document、Development Authority 已同批更新。

本轮 BuildDir：`C:/Users/Ken/Desktop/Qiewer/build`。主 Qiewer 与 helpers 已显式 Release 构建；主对象依赖文件包含本轮 `.inc` 和共享头文件。最终生产测试均使用同一候选 EXE，真实 JPG/RAW 仅使用项目内受控副本，测试自建 Viewer 均已退出。

| 验证入口 / 实际命令 | 实际结果与证据 |
| --- | --- |
| `tools/run_validation.ps1 -Mode Full -BuildDir build` | PASS，G0 + 验证 targets + 非 soak CTest **156/156**；`out/pr02/delivery-full-validation.log` |
| `tools/run_validation.ps1 -Mode Soak -BuildDir build` | 统一入口确认 scope 未变化，复用有效 PASS；`out/pr02/soak-validation.log`，现有证据 `out/validation/soak-evidence.json` |
| `tools/test_other_path_production.py build/Qiewer.exe out/pr02/identity-03 33` | PASS，14 项生产保存/完成处理/显式本地身份回调断言；`out/pr02/identity-03.log` |
| `tools/test_other_path_production.py build/Qiewer.exe out/pr02/file-safety-03 23` | PASS，59 项，包括真实转换、压缩、输出占用失败与 Undo 重试、原有事务/恢复保护；`out/pr02/file-safety-03.log` |
| `tools/test_other_path_production.py build/Qiewer.exe out/pr02/pair-03 26 out/pr67-continuation/production-raw-converged-final/0/alias-original.ARW` | PASS，55 项，含 48 组入口/dirty/autosave/Chroma/OCR 零副作用组合；`out/pr02/pair-03.log` |
| `tools/test_other_path_production.py build/Qiewer.exe out/pr02/split-03 22` | PASS，42 项，含成功后保留并停留/打开第一切片、部分发布、过期/关闭和本地 adapter 模拟；`out/pr02/split-03.log` |
| `tools/test_input_routing.py build/Qiewer.exe out/pr02/input-03` | PASS，148 项真实 WndProc/控件路由断言；`out/pr02/input-03.log` |
| `tools/test_pr66_settings_gui.py build/Qiewer.exe out/pr02/settings-03 --scroll-cycles 3` | PASS，原生设置控件禁用、解释文字、历史 checked 值和 Cancel/Save/重开后的磁盘值保留；`out/pr02/settings-03.log`，截图在该目录 |
| `tools/dev_run.ps1 -Mode Deploy -BuildDir C:/Users/Ken/Desktop/Qiewer/build`，随后同目录 `-Mode Verify` | PASS，完整包已交付固定 `C:/Users/Ken/AppData/Local/Programs/QiewerDev/Qiewer.exe`；build/fixed EXE SHA256 相同。见 `out/pr02/dev-deploy.log`、`out/pr02/dev-verify.log` |

执行中失败均已保留日志：默认工厂缺失、被占用输出的 Undo，以及静态脚本锁死完整处理器签名。最终修复后运行上述最终入口，不以失败前候选或早期 PASS 代替最终证据。最后一项静态脚本修正保留全部行为断言，只放宽函数入口定位，不改变生产 EXE。

**待人工验收 / NOT_RUN：**固定 dev 运行包的人工交互与视觉确认；真实 Shell 回收/Explorer 原生 Restore、注册表与安装集成未执行且未开放，不把本地 callback/adapter 模拟或设置截图当成这些边界的 PASS。下一执行点是从固定 QiewerDev 运行包人工核对删除拒绝、源文件保留、Split 两个动作与设置解释。原生回收若将来启用仍需独立授权和隔离验收。
