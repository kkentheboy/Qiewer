# PR 2 执行计划：删除能力边界与功能一致性

状态：**Historical / 原始计划已实施为本地候选；人工验收待完成**。编制日期：2026-10-16。执行记录更新：2026-10-17。

本文件保留原始计划，并在第 0 节记录本轮实际实现、验证和交付。原始计划不是 Current Authority 或系统操作授权；下文原始 NOT_RUN 矩阵表示编制时状态，本轮结果以第 0 节及其实际日志为准。当前实现语义以本轮候选代码和已同步的 Current Authority 为准。

## 0. 本轮执行记录（2026-10-17）

- 分支：`codex/pr02-delete-behavior-20261016`；基础 HEAD：`265001104004125369538a3c6009bb02d2205c4f`，为已合并 PR 1 / [PR #73](https://github.com/kkentheboy/Qiewer/pull/73)。该 HEAD 是依赖基础，不冒充本轮未提交候选。
- 本轮修改保留在工作区，未 commit、push 或创建 PR。接管时已有的 `docs/README.md` 修改及其他未跟踪文件未被清理或覆盖。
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

## 1. 目标、前置依赖和非目标

目标：当前原生回收不支持时，删除请求在编辑/磁盘/异步副作用之前拒绝；保存副本不改变“删除源”的目标；按钮、设置和结果只承诺后端实际能完成的动作。

依赖：[PR 1 导出与暂存文件安全](PR01_FILE_SAFETY_EXECUTION_PLAN_20261016.md) 已合并。实施从包含其修复的已提交版本开始，并核对 PR 1 的最终接口/结果模型；不能照搬其计划中的建议接口。后续：[PR 3 体验与工程完善](PR03_UX_AND_ENGINEERING_EXECUTION_PLAN_20261016.md)。

对应研究报告 W04、W05、W07，以及这些业务路径必需的 W08。T05 继续 fail-closed；本 PR 不实现原生 Shell 回收、不以永久删除/私有垃圾箱替代、不做注册表或安装集成。全局 Toast 与设置搜索留给 PR 3，但准确的业务文案在本 PR 完成。

## 2. 当前事实与必读材料

编制时参考 HEAD `72f3572e6170506c3167bc9e86363ad4a2d32cf3`，分支 `codex/optimization-20261014`。这不是实施起点要求。后续必须读取当时 HEAD 与 PR 1 的最终 diff。

| 事实 | 当前符号/文件 |
| --- | --- |
| 主图真实回收最终返回 ERROR_NOT_SUPPORTED | `src/main.cpp::MovePathsToRecycleBinWithOwner` |
| DeletePhotoAsset 会先处理 dirty、Chroma、保存/放弃，再经过 gate、备份与最终回收 | `src/main.cpp::DeletePhotoAsset`、`PrepareDeletedAssetUndoRecord` |
| 后置动作共享输出优先的目标解析 | `MakePostCommitAction`、`ResolvePostCommitActionPath`、`ExecutePostCommitActionIfCurrent`、`ExecutePostCommitAction` |
| 异步已有 authority、SourceRevisionToken 和 committedIdentity；部分同步路径直接执行后置动作 | 同步/异步 Recipe Save、`SaveCurrentEdits` 相关完成路径 |
| Split 有“删除并跳转”，传空 adapter 时早拒绝 | `src/split_ui.inc::HandleSplitExportReady/RecycleSplitSource` |
| 转换和新格式压缩在输出成功后尝试回收 | `src/main.cpp` 的 Recipe 完成、格式转换和 `ConfirmCompression` |
| 回收设置仍可操作 | `src/settings.cpp` 的“格式转换后回收原文件”、`src/tooltip_catalog.cpp` |
| 旧生产测试要求 delete worker admitted | `src/viewer_app_edit_session_tests.inc` 的 ordinary/thumbnail/Compare delete 用例 |

先读根 AGENTS、docs 索引、架构标准、Ownership、Resource/Async、Document Model、Development Rules、Build/CI Lessons、实际 workflow、验证入口与策略；涉及编码时读 Data/Color，涉及 helper 时读 Process Boundary，人工交付读 DEV_RUN。

本 PR 的设计事实要建立在调用链上：键盘/菜单/缩略图/Compare/保存后删除/转换/压缩/Split 的全部入口在哪里，哪个 owner 允许请求、保存提交和后置执行。不能只找到 DeletePhotoAsset 便认为覆盖完整。

## 3. 产品行为与默认决策

| 场景 | 本 PR 目标行为 |
| --- | --- |
| 当前任一删除入口，回收能力不可用 | 立即提示“当前版本暂不支持回收原文件”；不先保存、丢弃编辑、退出模式、建删除备份或启动删除任务 |
| 当前转换/压缩设置要求回收 | 提前说明原件保留；允许输出保存；不安排必失败的回收后置任务 |
| 输出成功、原件保留 | 明确展示“新文件已保存，原文件已保留”、输出路径和原因 |
| Split 导出成功 | 提供“保留原图并打开切片”“保留原图并停留”等可兑现选择；最终按钮文案按现有布局确定 |
| 回收设置 | 保留历史值，显示当前不可用且解释；不伪装生效、不悄悄覆写配置 |
| 提交未知/部分成功 | 保留 PR 1 的实际结果与恢复入口；不把输出成功改报为整体失败 |

不得为减少 I/O 删除合法 Undo checkpoint。只取消“纯为当前必失败回收”而准备的工作；每个准备步骤需说明是否还承担保存/Undo/恢复职责。

## 4. 能力判断、请求与对象身份

### 4.1 能力判断只保留一个生产来源

优先在现有 Policy/OperationGate/事务边界扩展最小能力接口，名字由实现确定。能力值同时供删除入口、Split、设置和后置动作使用，不在各处复制 `false` 或 T05 字符串 whitelist。

“产品能力不可用”与“当前 busy/过期/身份不足”是不同事实。保留 OperationGate 原有并发与状态条件，能力检查放在任何副作用前；低层真实回收入口的 fail-closed 继续保留。UI 禁用不能代替生产入口检查，改文案不能代替能力判断。

未来可注入支持能力的测试必须走显式测试 seam；不能通过设置或测试环境变量悄悄开放生产 Shell 提交。正向事务/回收 adapter 模拟继续保留，但不代表原生 Restore 已验收。

### 4.2 DeleteSource 与输出目标分离

| 动作 | 目标及版本来源 |
| --- | --- |
| DeleteSource：保存副本 | 原请求选择的源路径/对象/配对集合，输出身份不能替代源身份 |
| DeleteSource：原地保存 | 原逻辑源位置；仅可接受本次受信任替换事务产生的 committed identity，不能重查路径认领新对象 |
| OpenExternalEditor | 本次成功提交的有效输出；未生成输出时按现有明确产品语义，不复用删除目标规则 |
| Navigate/Close | 保留现有请求 authority 与当前性规则，不因路径分支修改扩大行为 |

需捕获或复用的证据：原请求源路径、稳定对象/版本、配对成员身份、SourceRevisionToken、保存 request/authority、generation/revision。它们归现有 owner 持有，不新建全局 ActionManager，也不为同一状态新增第二份可写 authority。

配对成员在发起时确定，提交前重验；不在完成时重新扫描并将新出现的同名 RAW/JPEG 纳入删除。若原地提交合法产生新对象，仅更新该受信任事务所覆盖的成员身份；其他成员保持原证据。

不要只把解析函数改成返回 source：那不能解决同步路径缺失身份、配对集合重算、过期请求或原地保存合法换 File ID 的问题。

### 4.3 生命周期责任

- Begin：检查能力，捕获 owner 当前请求及源集合；被拒绝时不获取写入/提交资格。
- 保存前取消：由原保存 owner 收尾；保留 dirty/history，不触发后置动作。
- 保存已提交：先记录真实输出和恢复义务，再判断后置 authority；旧结果不能删除或导航当前新请求。
- 目标身份变化：拒绝删除；输出事实保持成功，向用户说明原件未回收。
- 失败/部分成功：检查点按真实恢复义务保留；不能用清理逻辑删除未知对象。
- 关闭：既有 owner 停止接纳、取消/失效、join/drain；mailbox 不成为业务 authority。

## 5. 实施步骤与提交边界

1. **入口/状态地图与回归**：列出全入口、现有 owner、当前副作用顺序；将旧 admitted 用例迁移为前置拒绝和零副作用断言，保留原事务正向模拟。
2. **能力前置**：接入唯一能力判断；核查所有 UI 入口与后置动作；拒绝时仅做必要 presentation 收尾，不改变用户编辑状态。
3. **目标绑定**：区分删除/外部打开的目标策略；贯穿请求开始、同步/异步保存、原地/副本完成、配对成员和执行前重验。
4. **转换/Recipe/压缩**：成功输出与源去留分别表达；当前不可回收时不创建必失败动作；保留必要 Undo 与检查点。
5. **Split 与设置**：只暴露可兑现动作；保留空 adapter 早拒绝；设置保留原值但不可用，帮助/tooltip 与能力来源一致。
6. **整合审查**：搜索旧解析、直接 recycle 调用、旧承诺文案与测试；更新受影响 Authority；完成最终生产行为验证。

若前置拒绝使后置删除分支当前不可达，仍需用显式注入的本地模拟验证目标身份和生命周期。不能以“现在到不了”为由留下未来错目标逻辑，也不能为了测试打开真实回收。

## 6. sub 协助安排

固定 `worker=gpt-5.6-luna`、`reasoning=max`。最多三个 sub 并行；主 Agent 负责接口决策和共享文件整合。sub 只做只读分析、模拟、测试设计及明确分配文件中的可逆修改；不得自行删除、不可逆覆盖、Git 写、下载/安装、部署、凭据读取、系统/注册表或真实回收测试。

| sub | 任务 | 可分配写入范围 | 交付与主 Agent 复核重点 |
| --- | --- | --- | --- |
| A：入口与能力 | 全入口副作用地图、唯一能力接口、UI 可用性 projection | 独立 policy/gate 及对应测试；main.cpp 先只给建议 | 早拒绝是否早于 Chroma/dirty/OCR/备份；busy/代际保护是否保持 |
| B：后置身份 | 原地/副本、配对、同步/异步、旧完成目标矩阵 | 经主 Agent 分配的独立 request 类型/测试；不与 A 同写共享类型 | 捕获时点、committed identity 来源、错误对象虽匹配身份的情况 |
| C：功能兑现 | Split、设置/tooltip、转换/压缩结果文案核对 | `split_ui.inc`、设置/tooltip、相应测试；main.cpp 给建议 | 不可用设置保留值、必要 Undo、输出成功与回收失败分开 |

主 Agent 独占 `src/main.cpp`、共享请求类型最终接口、CMake、Current Authority 与验证入口的集成。若某 sub 获得共享文件写权，其他 sub 降为只读直到交回；同一文件不能因“不同行号”并行写入。

任务卡模板：

> 执行 PR 2 的【A/B/C】分析/分配内修改。先核对当前 HEAD 和已合并 PR 1 的真实接口；列明业务 owner、所有调用入口、源集合与身份时点、失败/取消/关闭责任。保持 T05 禁用，不调用 Shell 或永久删除。返回最小补丁、行为断言、执行命令与实际结果、NOT_RUN、需主 Agent 集成的片段和风险。禁止自行 Git 写、下载、删除、部署及系统操作。

主 Agent 必须亲自审阅 worker 的代码、命令、测试和风险；用真实生产入口验证其结论。受控破坏性测试只由主 Agent 在项目内自建数据上执行，不能把 sub 的路径算法模拟当作 GUI 已通过。

## 7. 验证矩阵

以下均为计划用例，初始 **NOT_RUN**；实施时记录实际测试名称、入口、命令和证据，不新增冻结/gate。

| ID | 场景 | 必须断言 |
| --- | --- | --- |
| D1 | Normal、缩略图、Compare 的键盘/菜单/按钮删除 | 当前能力不可用时均前置拒绝；目标、模式和任务队列不变 |
| D2 | dirty on/off、autosave on/off、Chroma 待提交、OCR 活跃 | 无自动保存、丢弃 dirty、结束编辑、取消 OCR、删除备份或 Undo 游标变化 |
| D3 | RAW/JPEG 配对、成员缺失/变化、反复点击、关闭期间 | 源集合不扩张；不准部分提交；拒绝不堆积任务 |
| T1 | 保存副本、RAW 强制副本后的 DeleteSource | 目标是原源/原配对；新输出不成为删除目标 |
| T2 | 原地保存后的 DeleteSource（显式模拟能力） | 只使用本次事务受信任的新源身份；不误用旧 File ID 或新路径查询 |
| T3 | 源被替换/修改、成员变化、请求过期、切图、旧结果/投递失败 | 不执行删除；不清较新请求；恢复义务保留 |
| T4 | OpenExternalEditor、Navigate、Close 的同步/异步保存后置动作 | 正确使用对应输出/owner；不被删除专用策略破坏 |
| B1 | Split 成功/部分成功/取消，两个保留原图动作 | 按钮与真实动作一致；已发布切片保留；不尝试必失败回收 |
| B2 | 转换/Recipe：原地、不同格式、副本、RAW、Undo | 输出事实与源去留正确；真正 Undo checkpoint 保留 |
| B3 | 同格式/新格式压缩，体积不降、失败、取消/关闭 | 结果不谎报回收；不删除已发布输出；必要恢复保留 |
| S1 | 旧设置迁移、重启、功能不可用、tooltip | 配置值保留，当前能力准确投影；没有第二能力列表 |
| R1 | 已有事务/回收 adapter 正向模拟、失败恢复 | 原防护继续生效；不因 T05 禁用删除测试或弱化断言 |

零副作用断言应捕获语义状态和实际源文件结果；不要为此新增持久 baseline。现有诊断计数可辅助观察，但不能只凭计数证明文件未变化。

验证采用现有入口：G0 Preflight → 按改动定向测试 → 显式重编本轮 Qiewer/helpers → `run_validation.ps1 -Mode Full -BuildDir <本轮目录>`。实际 target/case 名称从 CMake/CTest 获取，不在本计划虚构已存在测试。普通完整 CTest 排除 soak，交付阶段按策略处理适用 Soak。真实 RAW/图像样本只用受控副本，模拟不能替代受影响生产格式路径。

GUI 验证先读 gui-safe-startup-protocol skill；准备短时观察、隔离设置/日志与退出条件，只管理本请求拥有的进程。原生回收/Restore 若将来需要验证，必须另获授权并使用可恢复的隔离环境，不在真实用户机解除 T05。

## 8. 实施前需要回答的设计问题

| 问题 | 要比较的选择 | 不得跳过的证据 |
| --- | --- | --- |
| 能力接口落在哪个现有 owner？ | 既有 OperationGate/policy 表达，或既有执行边界的只读能力供上层使用 | 全入口使用同一来源；busy 与产品不可用仍可区分；无第二能力 authority |
| 请求如何携带原源集合？ | 扩展现有 post action/request context，或复用已有 SourceRevisionToken 与配对快照 | 同步/异步都能到达执行端，不在完成时采信新成员 |
| 原地提交后的源身份怎样转移？ | 使用本次事务返回的 committed identity，与原请求/成员关系绑定 | 副本不替代源；外部换位不能被一次 QueryFileIdentity 洗成合法 |
| 不可用设置怎样呈现？ | 禁用控件并说明，或只读状态说明并保留已保存值 | 旧值不丢失；用户能理解当前不会回收；无复制默认值/能力列表 |
| 哪些备份可以省去？ | 取消纯删除准备，保留保存/Undo/恢复所需 checkpoint | 按实际消费者和失败路径证明，不能只按变量名称判断 |

常规选择由主 Agent 结合代码证据解决，不为每个设计问题新增用户确认。若删除产品含义确有冲突或需启用真实回收，则停在对应边界请求用户决定，不扩展本 PR。

交接使用已有 TASK/PR 或本轮说明，保留最终 Branch/HEAD、PR 1 依赖提交、设计结论、命令/结果、NOT_RUN、恢复义务和下一执行点，不另建第二进度系统。

后续主 Agent 可直接使用：

> 按本文件实施 PR 2，从已合并 PR 1 的提交版本开始。先以固定模型 sub 分别分析入口能力、后置身份、功能兑现，再由主 Agent 集成共享文件。当前 T05 必须保持禁用；先保证零副作用拒绝，再解决原源/输出和原地新身份，最后修 Split/转换/压缩/设置与准确结果。验证覆盖生产入口和显式注入的正向模拟，不通过启用真实回收制造 PASS。提交/推送/部署按本轮授权执行。

## 9. 完成、交付和回退

- 全入口能力前置完成；当前拒绝不改变编辑、模式、源文件、Undo 或异步业务状态。
- DeleteSource 完成源集合与身份绑定；原地事务产生的新身份有明确可信来源；同步和异步一致。
- Split、转换、Recipe、压缩、设置和提示不承诺当前无法执行的回收；输出结果和恢复义务准确。
- 旧正向 adapter 模拟与事务防护保留；本 PR 不开放生产回收，也不宣称 T05 原生恢复通过。
- 最终 diff、生产行为测试和受影响 Current Authority 同批完成；PR 使用现有模板，记录失败/取消/过时/关闭以及提交前后责任。
- 需要人工运行验收时，完成内部构建与验证后，由主 Agent 对同一 BuildDir Deploy/Verify 到固定 QiewerDev；锁定则等待用户关闭。不得用 Candidate EXE 替代规定交付，不执行 Enable/Disable。
- 回退代码不会自动撤销已经保存的用户输出。恢复件和 Undo 不按年龄/路径盲删；固定 dev 回退沿用既有 `last_good`，按实际授权执行。

PR 1 与本 PR 满足各自完成条件后，可单独评估文件安全优先版本，无需等待 PR 3 的多文件拖入、设置搜索等体验功能。T08 正式安装/升级/卸载集成验收仍独立，不因普通 GUI 通过而完成。

原始计划编制时产品实现与验收均为 NOT_RUN；本轮实际结果见第 0 节。本文件已标记 Historical，最终实现以本轮候选代码、实际执行证据和 Current Authority 为准。
