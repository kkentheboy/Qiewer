# 多窗口预览、原图回收与操作提示修复方案

日期：2026-10-22  
状态：**部分实施：U3–U7 的源码候选与内部验证已落地；U1/U2 未完成，真实视觉验收仍待补齐。**  
性质：执行计划，不是 Current Authority；不扩大系统操作、真实文件删除、注册表、发布或 Git 远端写入的授权。

## 1. 本轮需求与证据

用户希望：旧窗口的任务栏预览更快出现；切图后能够选择回收原图；取消、关闭与完成提示的含义明确；检查并修复其他模块的同类问题。

| 编号 | 问题 | 当前证据与判断 | 目标行为 |
|---|---|---|---|
| U1 | 多开第二个进程后，新窗口预览很快，旧窗口预览等约 2–3 秒 | 用户报告；源码未接入自定义 DWM 任务栏缩略图。具体延迟来源尚未实测，不能直接认定为重新解码 | 每个窗口复用已接受的显示图像，及时提供预览；测量应用响应与系统展示的各段耗时 |
| U2 | 切图后不能删除原图 | `OperationGate::NativeRecycleAvailable()` 固定返回 false；`MovePathsToRecycleBinWithOwner` 也明确返回不支持，不只是 UI 开关 | 切片完整保存、用户明确选择后，安全移入 Windows 回收站；身份、恢复、失败保护均保留 |
| U3 | 关闭切图完成窗口，文件仍然生成；随后还有保存提示 | `HandleSplitExportReady` 在全部输出已经发布后才弹窗。关闭只是保留原图并停留，不是取消导出 | 完成后用一次非模态提示提供结果与打开入口；回收原图是独立且明确的操作 |
| U4 | 保存窗口的 × / Esc 与“取消”不一致 | `ChooseSaveWriteMode` 只识别自定义取消 ID 2203，系统 `IDCANCEL` 会落入 Copy；`SaveCurrentEdits` 随后继续保存流程 | 只有明确选择副本或覆盖才保存；× / Esc / Alt+F4 / 对话框失败均取消 |
| U5 | 跨格式压缩的替换文案和保存结果不一致，警告与完成提示重复 | 前置文案仍写替换原图；回收不可用时输出成功却把保留原图写入 error，末尾再弹警告与完成 toast | 确认前说明实际结果；保存成功和原图处置分别表达；正常保留原图不冒充失败 |
| U6 | PSD 导出、另存副本完成后再弹阻塞窗口 | 原生 PSD 预览导出及副本发布成功后弹 MB_OK；关掉不会撤销输出 | 普通成功用现有状态/非模态提示；复杂效果限制与覆盖确认仍在执行前明确说明 |
| U7 | 批量转换“取消”可能被理解为撤销整个批次 | 取消/关闭会停止剩余工作，但已发布文件保留；与发布同时发生的取消仍可能保留当前刚完成项 | 提前明确“取消剩余任务，已完成文件保留”，完成统计准确；关闭不能让后续项目继续启动 |

U4 是代码逻辑缺陷；U3/U5/U6 是已查明的交互问题；U7 的已完成输出保留属于合理行为，修复重点是说明和反馈。U1 的性能根因和 U2 的安全实现可行性必须继续验证。本轮未逐项做真实 GUI 复现。

## 2. 统一交互原则

- 确认发生在所确认的操作之前。明确区分“确认生成文件”“处理原图”和“查看已保存结果”。
- × / Esc 关闭操作选择窗口意味着未选择执行；关闭完成通知只关闭通知，不承诺撤销已发布结果。
- 普通成功尽量一次非模态反馈，包含必要的输出位置/数量与打开入口；真实失败、部分成功、覆盖风险和恢复责任仍明确告知。
- 批量取消停止未提交工作，不暗示回滚已经完成的文件；不为满足“取消”字面含义自动删除已发布输出。
- 切图点击已有的明确导出/确认按钮即可授权生成，不机械增加一个重复确认窗口；如现有按钮含义不清，先改善标签。
- 不为去弹窗而删除源文件身份、备份、Undo、事务、覆盖确认或失败恢复保护。

## 3. 开始执行时的候选与依赖

规划时分支为 `codex/remove-recent-notifications`，HEAD 为 `0fefdc226ebb3c5d9344e837aac95ff2dcd9b323`。工作区已有大量未提交源码、Authority、安装与验证工具修改；本计划按当前工作区检查，不把该 HEAD 单独当作最终候选。

执行前复查受影响 diff 和现有 TASK/PR，保留用户修改，不重置/清理工作区，不机械新建工作树丢掉依赖。需要独立后续分支时，先由主 Agent 在获授权范围内整理并提交所依赖候选，再从该提交开始。

与 [2026-10-18 审计计划](QIEWER_AUDIT_REPAIR_PLAN_20261018.md) 的 F10/F12、保存/导出与验证工具修复重叠时，按当前代码合并工作，不重复建立事务实现或把历史 PASS 当作本轮证据。

继续遵守根 AGENTS.md 和 docs/README.md 的 Current Authority。U1 适用 Architecture、Ownership、Resource/Async、Data/Color，跨进程接线时加 Process Boundary；U2 适用 Document、Process、Resource/Async 和真实 Windows 验收要求；U3–U7 按其实际改动读取对应 Session/保存 Authority。架构变化同步更新受影响 Authority，本文不替代它们。

## 4. sub 分工与并发

固定 **worker=gpt-5.6-luna，reasoning=max**，最多主 Agent + 3 个 sub。

| 角色 | 分配工作 | 文件与权限边界 |
|---|---|---|
| 主 Agent | 复核需求、候选和 owner；实现/整合 U4/U5 与 DWM 主入口；牵头 U2；串行构建、验证和交付 | `src/main.cpp`、`file_commit_transaction.*`、`operation_gate.*`、根 CMake、共享验证入口和 Current Authority 由主 Agent 统一写入 |
| sub A：取消与行为回归 | U4 的失败序列、选择结果矩阵及生产调用链；复核 U5；第二波交叉检查 U3/U6/U7 | 第一波只读分析共享源码，提供精确补丁建议；可修改明确分配的既有专用测试，不与其他 sub 共改共享脚本 |
| sub B：PSD 与窗口预览 | 第一波 U6；第二波 U1 的 DWM 消息/图像复用/生命周期方案及专用测试 | 可低风险修改 `external/PsdQuickEdit/src/psd_quick_edit_window.cpp` 和模块专用测试；DWM 主入口交主 Agent，适配文件须先明确目录和 owner |
| sub C：切图与批量反馈 | 第一波 U3/U7；第二波 U2 的隔离失败模拟、恢复责任与调用者清点 | 可修改 `src/split_ui.inc` 的提示/导航部分、`src/batch_conversion_ui.cpp` 和明确分配的测试；不得触碰真实回收或自行开启回收能力 |

每次派发必须列出允许改动的文件和验证命令。sub 不做删除/不可逆覆盖、系统/注册表操作、下载或安装、Git 写入、部署发布、读取凭据/隐私文件。测试只用项目内的自有副本，真实原图不作为破坏性实验对象。

同一时间每个文件只有一个写入者。`main.cpp` 的 U4 → U5 → U1 → U2 接线由主 Agent 串行整合。构建统一排队；不能共用一个构建树并发写。每个 sub 回报失败序列、修改文件、生产入口、测试命令/结果、未测项和风险；主 Agent 重读 diff 与关键调用链后才接受。

## 5. 执行顺序

### 第一波：先修取消语义与明显重复提示

主 Agent 整合 U4/U5；sub A 做取消回归；sub B 做 U6；sub C 按顺序做 U3/U7。互不争用文件的工作并行。

- **U4**：按明确动作 ID 分支，未知返回值一律取消。验证副本、覆盖、自定义取消、×、Esc、Alt+F4、调用失败；同时验证勾选默认覆盖后取消不改变偏好。覆盖普通保存、未保存编辑后导航/关闭、外部编辑前保存等实际调用者，不能只测复制出来的判断表达式。
- **U3**：输出成功后只反馈一次“保存了几张、跳过几张、保存位置”，提供打开首张的入口；默认停留。关闭反馈不产生新写盘或隐式回收。部分失败仍保留已发布切片和原图，准确报告；全部空白、失败和过时结果不得显示完整成功。
- **U5**：清点快速/自定义压缩、PNG→JPEG 与跨格式输出的前置说明。确认前说明“覆盖当前文件”或“生成新文件并保留原图”的真实行为。成功后的正常保留结果走一次完成反馈；真实错误、部分完成和恢复警告保留。压缩预览的取消仍只清理自有未提交 stage。
- **U6**：替换普通导出/副本成功 MB_OK，复用 PSD 现有状态呈现；不把 PSD 塞进 Viewer 的第二套通知 owner。保留复杂图层效果限制、覆盖确认、保存失败与恢复说明。使用真实 PSD/PSB 副本验证，普通 PNG 导出与有透明内容的输出分别检查。
- **U7**：取消按钮/说明清楚表达“取消剩余”；保留已完成计数和输出路径。关闭时显示正在取消，等待当前安全收尾后关闭。覆盖首项前取消、若干项后取消、编码中取消、发布前后竞态、×/Esc、PSD 自动导出入口；断言取消后不会启动后续项。

U3 无须等待 U2 才能交付；先去掉误导性的完成选择窗口，原图保留事实必须说清。

### 第二波：任务栏预览性能

sub B 分析/实现所分配适配与测试，主 Agent 串行整合 U1；sub A 复核身份/过时与生命周期；sub C 并行准备 U2 隔离测试。

1. 先用 2–3 个自有窗口复现前台、完全遮挡、最小化、第一次/重复悬停。记录请求到达、应用提供位图、实际可见的时间，区分 UI 线程阻塞、窗口绘制、DWM 请求和系统展示延迟。
2. 在现有 ViewerApp 呈现职责内持有有界的小位图；复用已接受的显示图像，图像身份沿用当前 path/generation/编辑修订。悬停响应不重新读盘/解码，不同步读回整张 GPU 大图，不建立跨进程全局缩略图缓存。
3. 接入 `WM_DWMSENDICONICTHUMBNAIL` / `DwmSetIconicThumbnail`；启用自定义 iconic 属性时，同时处理 Peek/live preview 与失败回退，不能只让小预览变快却破坏 Alt+Tab/Peek。
4. 换图、旋转/编辑、显示变换变化后更新；未接受的新结果不得冒充当前画面。保留最后已接受的有效预览，并正确标记待更新，避免串图。请求尺寸、Alpha、纵横比和 DPI 正确，关闭释放 GDI/DWM 呈现资源。
5. 普通图优先；HDR/EXR、PDF、PSD/AI 和 3D 使用各自已接受的呈现结果或安全回退，不能拿文件嵌入缩略图冒充编辑后的画面。涉及 HDR/EXR/AI 的实际行为验证使用真实样本。
6. 对同一复现条件比较优化前后，报告实测数据与系统悬停延时；缓存命中应直接供图，但不预先承诺 Windows 所有情况下零延迟。真实任务栏外观未观察时只能报应用侧验证。

### 第三波：安全恢复原图回收

这是 U2 的独立功能修复，不能用去掉提示或只改 bool 代替。

1. 主 Agent 复核现有 `FileCommitTransaction::RecycleSource`、`RecycleSplitSource`、普通删除 Undo 和转换/压缩后处理。明确现有事务 owner 继续负责源身份、提交、备份、取消与恢复；sub 仅分析和做隔离模拟。当前普通删除已走 `RecycleSource`，但格式转换/压缩仍在 `main.cpp` 的约 51515、52485、57593 行直接传原路径；Split 完成处则传入空 adapter。必须逐一迁移并接通，不能开启总能力后留下旧路径。
2. 先证明 Windows 执行适配能同时满足“只回收所授权的物理对象”和“原生还原回到正确原名/原目录”。现有 private staging 的恢复名语义是必须调查的问题；`RecycleSource` 在调用 adapter 前已释放原 handle，因此 stage 路径交接时被替换也必须验证。仅在调用前查询一次路径身份不足以消除竞态。
3. 不允许永久删除、私有垃圾箱、按路径重试删除、静默覆盖恢复目标等降级方式。若原生 API 方案无法满足现有保护，提交具体实验结果和所需产品决策，本项保持未完成，不擅自削弱要求。
4. 隔离覆盖原路径及 stage 路径被替换、占用/共享冲突、缺失、回收取消、部分成功、回调失败/异常/假报成功但未移走对象、结果投递失败、关闭/崩溃恢复、恢复目标被占用、JPG/RAW 成员独立结果。复用既有 `test_file_commit_transaction.cpp` 和编辑会话测试，不新增第二事务 authority。
5. 满足真实回收/还原验证后，才由主 Agent 更新生产 capability 和受影响回归。统一切图、普通删除、保存转换、压缩和设置入口；禁止某个模块绕过总能力判断。
6. 切图只在完整发布全部有效切片后提供“原图移入回收站”，明确显示原文件；保留和关闭不回收。回收失败时输出继续保留、原图/恢复路径准确说明，不假报回收成功或自动跳转掩盖失败。
7. 真实 Windows 回收/还原会触及系统回收站；本规划不授权执行。需要执行时由主 Agent 按根 AGENTS.md 列出具体命令/测试宿主、只属于本轮的测试副本、影响和回滚，再按要求取得授权与最终确认。不得拿用户 F: 原图做实验。

## 6. 验证与交付

- 唯一选择入口仍为 `tools/validation_policy.json` 与 `tools/run_validation.ps1`。先 G0；开发按 Auto 的实际依赖选择增量构建和相关测试，无法缩小范围再说明并用 Full。一次验证不重复 G0，不把定向 PASS 写成全量 PASS。
- 本次规划已运行 `tools/run_validation.ps1 -Mode Preflight`，退出码 0；它不是任何功能修复的证据。内部测试夹具打印的模拟 Full/Soak PASS 不代表生产程序已做全量或长稳态验证。执行阶段候选变化后按工具规则重新验证。
- 优先扩展现有行为测试：`tools/test_ui_interaction_contract.py`、`tools/test_split_mode_contract.py`、`tools/test_batch_conversion_gui.py`、`tools/tests/test_operation_gate.cpp`、`tools/tests/test_file_commit_transaction.cpp` 和现有受控编辑会话测试。静态字符串检查只辅助接线，关键取消/副作用必须由实际生产入口断言。
- 新增专用测试必须接入既有验证入口或记录明确运行条件并实际执行；不增加 hash、冻结、baseline 或新 gate。若命中已有 soak scope，按现有策略在交付验收时运行或复用有效 PASS，不能机械对纯文案跑长测。
- GUI 按 `gui-safe-startup-protocol`：明确输入副本、目标、短时观察和退出条件，只关闭本轮自有测试进程。真实 GUI 观察、启动级检查、单测和模拟分别报告，不能互相替代。
- 主 Agent 对最终整合候选复核所有共享入口与 Authority，并执行适用完整验证。没有获得 commit/push/PR/发布授权时不自行外发；本计划不修改既有远端状态。
- 需要交给用户运行验收时，先构建并验证完整包，再由主 Agent 对同一个构建目录执行 `tools/dev_run.ps1 -Mode Deploy -BuildDir <本轮构建目录>` 和 `-Mode Verify`，交付固定 `%LOCALAPPDATA%\Programs\QiewerDev\Qiewer.exe`。复用既有来源、哈希、last_good 与锁定保护；不自动注册/启用 Shell，也不结束用户运行中的固定版。
- 最终逐项报告 U1–U7：已改行为、生产接线、实际测试、未完成验收。U1 缺实测或 U2 缺安全回收/原生还原证据时分别标记待验收/未完成，不能用其他 UI 修复的 PASS 代替。

## 7. 执行时的首批派发

1. 主 Agent 复查当前未提交候选和已有依赖，执行适用 G0，认领 `main.cpp` 的 U4/U5。
2. sub A：复现 U4 返回值错误，提出生产入口回归与精确补丁；未经分配不改 `main.cpp`。
3. sub B：修 U6 普通成功提示，保留 PSD 安全/效果限制提示，回报真实样本验证条件。
4. sub C：先改 U3 完成反馈，再改 U7 取消说明与结果统计；不改回收实现。
5. 主 Agent 复核第一波并验证，随后进入 U1；U2 可行性分析与隔离测试并行，真实回收执行仍遵守独立授权边界。

## 8. 本轮执行记录（2026-10-23，非 Authority）

候选：`codex/remove-recent-notifications`，HEAD 仍为
`0fefdc226ebb3c5d9344e837aac95ff2dcd9b323` 加当前工作区；保留接管时已有修改。
使用 3 个 `gpt-5.6-luna / max` sub，主 Agent 复核并整合；未 commit/push/建立 PR。
本节记录本地候选证据，不宣称整个 U1–U7 计划完成。

| 项目 | 本轮实现与生产入口 | 验证与未完成事项 |
|---|---|---|
| U1 | 未改动生产 DWM 路径。未采用只提供小图、无法验证 Peek 的方案 | 两个自有窗口的独立 DWM 注册/更新返回成功，但 GDI/HWND 捕获均未取得镜像合成像素，无法建立有效延迟对比；未实测真实任务栏悬停/Peek。**未完成** |
| U2 | `NativeRecycleAvailable` 继续关闭，未提交真实回收适配 | 主 Agent 复核 `RecycleSource` 暂存、原 handle 释放及路径 adapter 调用；现有路径 API 方案尚不能同时证明物理对象身份与原名/原目录原生还原。既有隔离事务测试执行；未触及系统回收站、注册表或用户原图。**未完成** |
| U3 | `HandleSplitExportReady` 单次非模态提示计数/跳过/目录/保留原图；默认停留；右键菜单显式打开首张切片，走正常导航保护 | case 22 PASS：完整/部分/空白/过时/投递失败/关闭及保留与显式打开；空输出不报完整成功；真实外观待人工检查 |
| U4 | `ChooseSaveWriteMode` 只接受明确 Copy 或安全 Overwrite，其他返回与失败一律取消；默认覆盖偏好只在确认覆盖时更新 | case 23 通过实际 `SaveCurrentEdits` 覆盖自定义取消、IDCANCEL、0、未知 ID、失败 HRESULT、不安全覆盖，断言源字节/身份、目录、dirty、history、队列、偏好均不变；明确 Copy/Overwrite 选择通过。真实 ×/Esc/Alt+F4 手工动作未逐一观察 |
| U5 | 压缩前置说明与对比摘要展示实际覆盖/新文件处置；`ConfirmCompression` 正常保留原图不走 error，完成摘要只提示一次 | case 23 的跨格式发布、保留源身份、replacement-only Undo、占用与恢复测试 PASS；真实错误警告和撤销备份保留 |
| U6 | 原生 PSD 渲染导出成功改为现有 workspace 状态；副本成功复用现有 host 通知，移除第二个阻塞成功窗；效果、覆盖、失败保护保留 | PSD 静态/模块 CTest PASS；真实 8-bit PSD、PSB、GIMP 透明 PSD 自动导出 PASS（这是自动导出入口证据，不冒充原生编辑器导出/副本正向验收）。原生 save sequence 的多段文字样本触发既有安全拒绝；原生普通副本/渲染导出的正向 GUI 验收仍待补齐 |
| U7 | 取消说明明确剩余任务与已完成输出；取消后由原 dialog owner 阻止 timer 自动重新检查；关闭仍等待 worker 收尾 | 实际批量 GUI PASS：取消完成、剩余取消计数、源文件保留、输出集合跨 timer 周期稳定；初始检查取消及发布前后竞态的全部专门序列仍未完整覆盖 |

### 已执行证据

- `tools/run_validation.ps1 -Mode Auto -BaseRef HEAD -BuildDir build` 退出 0，
  因共享 UI/专用测试无法可靠缩小依赖而回退 Full；主 `Qiewer` 已重编。
  非 soak CTest：165 项、0 失败，其中 `QiewerAiExportCommitTests` 按既有条件跳过；
  tooling 与正式安装包编译通过，未运行安装程序。
  日志：`out/window-ux-auto-final.log`。
- 后续仅修正受控 U4 夹具收尾（通过现有 owner 撤销并退役 quick Session），
  重新构建同一 `Qiewer` target，未改变业务实现；case 23 再跑 PASS，
  证据 `out/window-ux-file-safety-verified/0/Logs/Qiewer.log`。
  case 22 PASS 位于 `out/window-ux-split-final/0/Logs/Qiewer.log`。
- `tools/test_batch_conversion_gui.py build/Qiewer.exe out/window-ux-batch-verified`
  PASS：真实 JPEG/PNG、重复项、各格式、重试、碰撞、取消与原图保留。
  首轮测试误捕获其他前台窗口已修正为自身 HWND 捕获并核对目标；误捕获截图已清理。
- `--psd-export ... out/window-ux-psd-export-verified` 使用来自 psd-tools 的真实
  `2layers.psd`、`2layers.psb`、`transparentbg-gimp.psd`；全尺寸、RGBA、碰撞编号、失败继续和源保留 PASS。
  自动输出与 Viewer 无损参考（JPEG 再用相同参数编码）逐像素一致。
  不再对任意 JPEG 有损输出断言与无损图的固定 MAE < 5。
  来源与许可证位于 `test_artifacts/window-ux-real-psd/`，未新增正式 fixture 或格式支持承诺。
- 额外 32-bit `transparentbg.psd` 真实样本返回 `0x88982F80`；主 Agent 已核对
  源 header 与现有 8/16-bit 限制，未绕过保护。多段文字 `text.psd` 的 native save
  sequence 被既有 multiple-paragraph-runs 保护拒绝，不记为成功保存证据。
- UI/Split/PSD 静态回归、Architecture 文档检查和最终 G0 PASS；
  本轮未改动 soak scope，未执行长稳态测试或真实 Explorer 外观验收。
- 同一个 `build` 完整包已执行 `tools/dev_run.ps1 -Mode Deploy -BuildDir build`
  和 `-Mode Verify -BuildDir build`，均退出 0；固定 EXE 与本轮构建 SHA256 一致。
  人工运行入口：`%LOCALAPPDATA%\Programs\QiewerDev\Qiewer.exe`。
  没有 Enable/Disable、Shell 注册、结束用户进程或系统级集成操作。

### 下一执行点

U1 需要可观察真实任务栏/Peek 的复现与测量，再决定完整 DWM 呈现接线；
当前探针不足以推断 2–3 秒来源，更不构成优化成功。
U2 需要满足身份与原生还原语义的可行方案，真实回收实验仍须根 AGENTS 的独立授权与再次确认。
原生 PSD 正向完成提示与全部手工视觉动作继续从固定 dev 入口验收。
