# PR 1 执行计划：导出与暂存文件安全

状态：**Historical / 已实施并完成本地验证；验证记录见第 10 节**。编制日期：2026-10-16。

提交交付说明：用户随后明确授权合并推送。本轮从已合并 PR #72 的 main 起点 f40abbd 建立 `codex/pr01-file-safety-20261016`，提交实现与本记录；第 10 节的未提交状态是授权前检查点。其他执行计划、`docs/README.md` 既有修改、样本和运行产物不纳入本 PR。系统集成和部署仍未执行。

本文件是后续开发的执行与设计讨论材料，不是 Current Authority、修复结果或执行授权。当前任务只编写计划；不因此创建分支、提交、推送、部署或操作系统集成。实施任务开始后，按用户当轮授权和实际代码调整本计划，不把建议接口名当成冻结契约。

2026-10-16 实施说明：用户本轮要求“sub 协助执行”，据此实施本地代码与回归；本文件编制时“只编写计划”的任务说明保留为历史上下文。提交、推送、发布、系统集成与人工包部署没有从计划自动推导授权。原工作区已有的文档修改和未跟踪产物保留。

## 1. 目标、依赖和范围

目标：保护用户已有文件和第三方占位文件；编码失败、取消、关闭、名称竞争不能授权覆盖或删除未知对象。合法、明确授权的 AI 覆盖功能继续可用。

本计划对应研究报告 W00、W01、W02、W03、W06，以及这些路径必需的 W08 结果提示。研究报告只作为问题线索，不是架构或权限 Authority。

| 纳入本 PR | 具体边界 |
| --- | --- |
| AI PNG | 单元素、多选合并、分别导出、组内入口、Photoshop 暂存的编码、发布及清理 |
| PDF PNG | 用户页导出、进程内后端、Worker 发布、宿主取消/失败清理；Photoshop 私有输出回归 |
| 临时收藏导出 | 关闭/取消/冲突时的复制结果与清理，不改收藏导航产品模型 |
| AtomicFileWriter | 区分独占暂存与合法覆盖；迁移实际受影响的调用者 |
| 设置与状态暂存 | 修已确认的创建前删除、非独占创建、失败路径清理；保留现有布局、锁、合并、DPAPI 和迁移 |
| 结果反馈 | 冲突、取消、部分成功、已提交但清理失败、结果未知的准确提示 |

不纳入：启用 T05、原生回收/恢复设计、删除业务流程、全局 Toast 改版、多文件拖入、依赖管理改造、可重建缓存的一般性能优化、系统/注册表操作。PR 1 可独立合并；“文件安全优先版”仍需结合 PR 2 评估。

后续：[PR 2 删除与功能一致性](PR02_DELETE_AND_BEHAVIOR_EXECUTION_PLAN_20261016.md)；[PR 3 体验与工程完善](PR03_UX_AND_ENGINEERING_EXECUTION_PLAN_20261016.md)。后续分支从包含本 PR 修复的已提交、已合并版本开始。

## 2. 开始前的事实确认

编制时检查点：分支 `codex/optimization-20261014`，HEAD `72f3572e6170506c3167bc9e86363ad4a2d32cf3`。报告基线为 `e75fc446b32223da91e5c9c0d789054e55c84006`。这些只是历史定位，不要求实施时回退到该提交。

| 当前源码事实 | 实施时按符号定位 |
| --- | --- |
| AI 对最终路径调用 WIC，失败删除最终路径 | `external/AiElementEdit/src/ai_element_document.cpp::SavePng`、`SaveSelectionPng` |
| 分别导出选名是存在性检查；合并导出有原生覆盖确认 | `ai_element_worker.cpp::UniquePngPath`、`ExportMerged/ExportSeparate`；`ai_element_edit_window.cpp::SavePngPath/BeginExportIds` |
| PDF 两层最终发布均允许替换 | `src/pdf_document.cpp::CopyRandomAccessStreamToFile`；`tools/pdf_backend_worker.cpp::HandleRenderPng` |
| PDF 宿主也按 envelope 路径删除暂存 | `src/ipc/pdf_worker_client_win.cpp::CleanupPdfExportTemporaries`、`RenderPng` |
| 收藏复制失败且关闭时删除 target | `src/main.cpp::CopyTemporaryGroupFileCancelable`、`UniqueTemporaryGroupExportPath` |
| 通用暂存先删除，底层写入 CREATE_ALWAYS | `src/atomic_file_writer.cpp::WriteFileAtomically/WriteFileBytes` |
| 设置 INI 有独立暂存实现，不能只修通用 writer | `src/settings_persistence.cpp::SettingsPersistenceStore::Save` 的 `writeOnce` |

主 Agent 先读取根 AGENTS、已有 TASK（如有）、`docs/README.md`、架构标准、Ownership、Resource/Async、Process Boundary、Document Model、Development Rules、Build/CI Lessons、实际 workflow 和验证策略。涉及编码/色彩时再读 Data/Color；涉及人工包时读 DEV_RUN；不得因本计划扩大到 Shell 验收。

读取实际调用链和 CMake consumers：AI 静态库、AI preview host、PDF worker、facade/smoke tests、主程序等必须都能链接所复用的事务执行能力。不能只在主 EXE 可用便认为全部接线完成。

## 3. 设计核对：先确定语义，再写实现

以下是默认实施方向。主 Agent 可依据代码事实解决常规实现选择，并记录理由；只有产品含义无法判断、范围扩大或需要额外权限时才问用户。

| 问题 | 默认方向 | 必须防止的错误 |
| --- | --- | --- |
| 编码目标 | 写任务独占、同卷的 stage；从创建句柄捕获身份 | WIC 再按路径打开时占用了别人的文件，或 CREATE_NEW 后立刻失去身份约束 |
| 新文件发布 | 复用无覆盖事务，竞争冲突时有限重选/重试 | `exists` 后使用允许覆盖的 MoveFileEx |
| AI 已有目标覆盖 | 保留明确授权覆盖；授权绑定目标对象/版本 | 对话框返回后才查询身份，将期间换入的对象当成已授权目标 |
| PDF 同名策略 | 推荐默认自动新名，显示真实路径；最终发布无覆盖 | 仅增加 UI 检查；内层安全而外层重新允许覆盖 |
| 清理 | 只删本任务捕获身份的对象；不确定则保留诊断 | 用 PID/随机名/目录位置/退出状态代替所有权 |
| writer API | 独占 stage 与明确覆盖分别表达；按消费者迁移 | 全局 CREATE_ALWAYS→CREATE_NEW 导致合法缓存更新失效 |

覆盖流程要明确“捕获目标并保护版本→用户确认该目标→编码/验证→最终身份绑定提交”。可以复用 `FileCommitTransaction::ReplaceSource` 的执行能力，但先评估其元数据、恢复语义、拒绝条件和链接边界；不能为了导出成功放松 readonly、硬链接、ADS、ACL 等现有保护。新 adapter 不拥有业务 Session、History 或 generation。

`PublishNew` 的失败行为也要读实际代码：当前某些冲突分支会清理所持 stage。不能假定失败后 stage 一定存在，再向用户提供不存在的恢复路径。需要重试时明确重新编码还是保留同一对象，避免新建第二套事务引擎。

## 4. Owner 与提交责任

| 路径 | 唯一决策 owner | 执行层职责 |
| --- | --- | --- |
| AI 导出 | 现有 AiElementEdit 请求/会话 | 编码和文件事务执行；不成为第二 AI Session |
| PDF 导出 | `PdfSessionRuntime` 的 export identity/token | worker/backend 执行，宿主传输；结果仍受 owner 当前性检查 |
| 收藏导出 | 现有 ViewerApp 导出请求；收藏内容仍归 TemporaryGroupRuntime | 复制与逐项结果，不接管收藏列表 |
| 设置/临时组持久化 | 现有 persistence/store/runtime | 执行独占暂存、写盘、发布，不新增状态 owner |
| 文件发布/清理 | 原业务 owner 授权；FileCommitTransaction 物理执行 | 使用创建时身份证据，不重新采信可变路径 |

提交前取消：停止未提交工作，清理已确认自有 stage。提交后取消/结果过期：保留已发布输出并履行缓存、恢复与计数责任，不按路径“回滚”。关闭：先停止接纳、失效/取消，再等待本请求 worker 收尾；重要恢复义务不能随 UI 消息丢失。

PDF 需要特别解决 host 在终止 worker 后不知道其 stage 身份的问题。优先复用现有 IPC/请求数据、受保护对象或请求私有资源生命周期；若无法证明文件归属，保留未知文件并记录诊断。扫描文件夹、按后缀清空、终止后重新查询路径并认领，均不合格。

## 5. 分步实施与建议提交顺序

1. **建立行为回归**：在既有测试中保存危险序列和修复预期。先使用自建哨兵、真实格式样本的受控副本及项目内测试目录；不动用户原件。
2. **收藏最小止损**：移除未知 target 的手工删除；保留 COPY_FILE_FAIL_IF_EXISTS、PROGRESS_CANCEL、取消信号和已成功项；补齐完成/失败/取消计数。
3. **暂存基础修复**：核对 WriteFileBytes 全部消费者；新增或调整最小独占写入接口；迁移 AtomicFileWriter、设置 INI 及直接受影响消费者；保留多实例锁和合并规则。
4. **AI 生产链**：实现 owned stage、编码完成验证、新建/授权覆盖分支、请求结果；逐一接通五类入口和 CMake consumers。
5. **PDF 生产链**：统一最终冲突策略及逐页结果；同时修改进程内、Worker、宿主清理和协议测试；避免传输失败重试造成第二次意外覆盖。
6. **文案与恢复**：由真实结果展示最终路径、已完成数、保留原件/目标冲突/待检查证据；有恢复义务时保留持久入口。
7. **最终整合**：搜索旧危险调用和旧接口；更新受影响 Current Authority；定向回归后完成本 PR 所需构建、快速验证和人工包准备。

各步是可审查提交边界，不要求建立新的 baseline、hash manifest 或 gate。纯重构、格式化与无关缓存优化不混入。

## 6. sub 协助安排

固定 `worker=gpt-5.6-luna`、`reasoning=max`。最多同时三个 sub，主 Agent 保留一个并发槽。先只读分析，主 Agent 确认文件边界后再下发项目内低风险修改。sub 不自行删除、不可逆覆盖、安装/下载、执行 Git 写操作、部署、读取凭据/隐私文件或操作系统/注册表；危险文件测试由主 Agent 在自建隔离目录执行。sub 不得通过转派扩大权限。

| sub | 任务与建议文件范围 | 必须交付 | 主 Agent 必须复核 |
| --- | --- | --- | --- |
| A：AI 导出 | AI document/worker/window、对应 AI 测试；先给接口方案再局部 patch | 五类入口图、覆盖授权时点、stage 生命周期、测试补丁与未运行项 | 对话框授权竞态、实际 creator identity、合法覆盖、所有链接 consumers |
| B：PDF 全链 | PDF backend、worker、client/protocol、facade 测试；独占该组文件 | 两层发布+host 清理图、取消/崩溃/部分成功矩阵、补丁 | worker 终止后清理权限、fallback、逐页事实、代际与协议兼容 |
| C：writer 与回归 | AtomicFileWriter、设置持久化、临时组写盘及其测试 | 全消费者清单、覆盖与独占分类、锁/迁移保留证明、最小补丁 | 缓存合法覆盖、多实例合并、未知键/DPAPI、失败时对象保护 |

`src/main.cpp`、顶层/子模块 CMake、Current Authority 及统一验证入口由主 Agent 集成；sub 可以给出精确建议 patch，但未分配写入权前不得同时编辑。任何文件只能有一个活跃写入者。

可直接派发的任务模板：

> 只处理 PR 1 的【A/B/C 工作包】。先读 AGENTS 与本计划相关 Authority，按当前 HEAD 核对调用链。输出入口、唯一 owner、现有 API 可复用性、失败/取消/关闭责任和最小测试方案；获得主 Agent 的文件分配后再做可逆修改。禁止 Git 写、删除、部署、下载、凭据和系统操作。返回修改文件、命令原文、实际结果、NOT_RUN、残留风险与需主 Agent 决策项，不能将模拟或静态检查写成生产验收。

主 Agent 接收结果后逐文件审 diff；亲自确认生产接线、命令副作用、测试断言和实际日志。worker 的 PASS 不直接成为最终证据。

## 7. 验证矩阵

以下 ID 仅用于本计划索引，不是新增契约冻结。实施时补上实际 test case/CTest 名称、命令和证据路径，初始状态全部 **NOT_RUN**。

| ID | 受控场景 | 必须断言 |
| --- | --- | --- |
| A1 | 真实 AI 单元素/合并导出；WIC 工厂、初始化、写入、Commit 失败 | 成功前最终目标未被编码；无授权时哨兵字节/对象不变 |
| A2 | 确认覆盖；确认期间/后外部目标换位、修改；目标是源别名 | 仅已授权对象可替换；身份冲突拒绝；源 AI 不受损 |
| A3 | 分别导出名称竞争、部分失败、关闭、Photoshop | 逐项结果准确；成功项保留；仅 owned stage 可清理 |
| P1 | 真实 PDF 页导出，目标子目录已有同名 PNG，混合页冲突 | 默认不覆盖；真实输出路径/页数正确 |
| P2 | 进程内/worker 写入取消、发布冲突、timeout、crash、fallback | 目标保护、请求归属、无错误补偿删除；未知暂存不被认领 |
| P3 | 关闭/部分命令发送失败、宿主清理；Photoshop 私有输出 | 无未知对象删除；资源和 busy 收尾；已提交页保留 |
| G1 | 收藏已有目标、选名后抢占、失败同时关闭、进度取消 | 竞争者保留；计数准确；不额外删除 target |
| I1 | 暂存同名占位、写入/flush/rename 失败、路径换位 | 不预删/截断占位者；只清理捕获身份的对象 |
| I2 | 设置/窗口/临时组正常保存，双实例、未知键、迁移、异常退出 | 既有语义保持；错误不覆盖最后有效状态 |
| R1 | 已提交但清理失败、提交未知、UI 投递失败 | 不误报安全失败；恢复证据、最终路径和责任保留 |

真实 AI/PDF 样本必须进入受影响生产路径；合成哨兵证明文件保护，不代替真实格式功能验证。正常失败与提交未知分别断言，不能把所有失败都要求为“路径完全没变”。

执行方式：先 `tools/run_validation.ps1 -Mode Preflight`；开发阶段定向执行既有测试；收敛后显式构建本轮主程序及所有受影响 helpers，再通过统一入口执行 `-Mode Full -BuildDir <本轮目录>`。Full 不保证 Qiewer 主目标已更新。CTest 普通完整运行排除 soak；适用 Soak 只按现有策略在交付阶段执行/复用。Auto 当前只按已提交差异分流，不替代未提交候选的影响分析。

GUI/事件循环验证先读取 gui-safe-startup-protocol skill，短时观察并设明确退出条件；只清理本请求拥有的测试进程。测试数据/日志放 `test_artifacts/` 或 `out/`，不向项目外写自建数据；不得运行真实用户文件上的破坏性测试。

## 8. 实施前需要回答的设计问题

这些问题用于主 Agent 与 sub 的设计推演，不是新增审批步骤。可由现有代码和用户语义确定的事项自行解决；仅把无法确定或超出授权的部分交给用户。

| 问题 | 需要比较的方案 | 决策依据 |
| --- | --- | --- |
| WIC 怎样写同一 owned object？ | 复用现有 creator-handle stream adapter，或小范围增加编码适配 | 保护句柄与共享模式是否允许编码；不通过重新打开可变路径丢失所有权 |
| 原生保存对话框的确认怎样绑定目标？ | 利用可靠的对话框通知/保护流程，或选择路径后再对已捕获目标做明确确认 | 外部换位的受控反例；不能仅凭 OFN_OVERWRITEPROMPT 就宣布授权绑定成立 |
| AI 合法覆盖如何保留恢复能力？ | 复用 ReplaceSource 现有协议，或在既有事务内做最小适配 | 元数据/拒绝语义、各 consumer 链接、提交未知责任；不新建全局事务 owner |
| PDF 批量冲突如何交互？ | 默认自动新名；若增加跳过/授权覆盖则明确各自提交语义 | 最少操作、逐项结果与取消；首版不必同时实现所有策略 |
| worker 被终止后如何安全清理？ | 传递 creator identity、保护请求资源，或保留无法证明的暂存 | 能否保护占位者；保留文件的成本低于删除未知文件的风险 |

建议把决策、修改文件、真实执行命令/结果、未运行原因、剩余风险和下一执行点记录在已有 TASK/PR 中；没有既有记录时使用本轮交接说明，不另建状态系统。提交 SHA 是证据定位，不建立新 baseline。

可直接用于后续主 Agent 的开工提示：

> 以本文件执行 PR 1，先核对当前分支、已提交起点、AGENTS 与必要 Current Authority。先让固定模型的 sub 做 A/B/C 分析，主 Agent 解决本节设计问题并划分独占文件，再实施最小修复和相关回归。保留合法覆盖、Undo、恢复与元数据防护；不做系统集成。验证和交付按当轮授权完成，尚未授权的提交/推送/部署不能由计划自动推导。报告必须对应最终候选及真实生产接线。

## 9. 交付、完成条件和回退

- 本 PR 的纳入项全部接入真实生产入口；上述相关测试有实际执行记录，没有用 helper 单测代替生产接线。
- 正常新建、AI 合法覆盖、PDF 冲突、取消、关闭与部分成功行为明确；保留事务、Undo、恢复和元数据安全要求。
- 架构语义变化同批更新受影响 Authority；按 `.github/pull_request_template.md` 写最终问题、归属、证据和剩余风险。
- 用户要求人工运行验收时，主 Agent 先完成内部构建/验证，再对同一 BuildDir 执行 `dev_run.ps1 -Mode Deploy` 和 `-Mode Verify`，交付固定 `%LOCALAPPDATA%\Programs\QiewerDev\Qiewer.exe`。运行版锁定则等待用户关闭，不代为结束。
- 部署不包含 Enable/Disable、注册表或 Explorer 集成；没有正式包真实验收不宣称 Explorer 视觉通过。T05 仍禁用，T08 仍单独验收。
- 软件回退使用既有 Git/固定 dev `last_good` 机制，按实际授权执行；不删除用户输出、恢复件或日志来制造“回退干净”。已经发生的外部文件操作不能由代码回退自动撤销。

本计划编制时的产品修复、行为矩阵、构建与人工验收状态均为 **NOT_RUN**；文档检查通过不改变这些状态。实施完成后将本计划移入 history 或明确标记 Historical，并以最终 PR 和 Current Authority 记录实际实现。

## 10. 2026-10-16 本轮本地实施记录（非 Authority）

本节记录本地候选事实，前文保留为历史设计材料，不作为第二份实现契约。工作分支仍为 `codex/optimization-20261014`，已提交起点仍为 `72f3572e6170506c3167bc9e86363ad4a2d32cf3`；本轮没有提交、推送、创建 PR、部署或系统集成。

三个固定模型 sub 分别完成 AI、PDF 和 writer 分析与局部修改；主 Agent 复核修改、补齐 ViewerApp/CMake/Authority 接线，并亲自执行以下验证。原工作区已有的文档修改和未跟踪文件没有清理。

- AI 实际编码改为 creator HANDLE → WIC stream → 同句柄解码验证 → 身份绑定事务。原生路径选择后捕获/保护目标，再进行明确覆盖确认；文档层独立拒绝源文件及其别名。分离导出有限重新编码，已成功项保留。AI 完成结果改为保留式 mailbox 与按需 timer。
- PDF inner/envelope 两层改为无覆盖事务，outer 使用 inner 实际返回的身份。host 不按请求派生名称删除未知对象；已发送导出的 transport failure 不再 retry/fallback。用户批量入口逐页自动选名并记录成功路径；选名后再发生竞争时停止并显示页号、候选路径和部分结果。没有通过解析错误文案决定是否重新提交结果未知的请求。
- 收藏复制保留 `COPY_FILE_FAIL_IF_EXISTS` / `PROGRESS_CANCEL`，去掉关闭竞态中的目标路径补偿删除；完成、失败、取消分别计数。收藏和 PDF/AI Photoshop 的终态复用 mailbox/timer，未知暂存不再按目录名称或年龄递归删除。
- 通用 writer 独占创建并保持 creator handle，失败清理和发布绑定对象；合法最终覆盖继续存在。设置 profile API 使用不带 DELETE access 的 creator handle 保持对象不被换位，保留原锁、合并、未知键、迁移和 DPAPI。提交结果未知时保留最终检查路径并停止本次自动重试；后续明确保存仍可执行。
- `PublishNew` 的 rename 成功但随后身份确认失败，现以 `publicationUnknown` 和最终检查路径表示；它不再与普通未提交失败混为一谈。对应回归实际执行 rename，再模拟确认失败。

实际构建与验证：

| 项目 | 本轮证据 |
| --- | --- |
| G0 | 统一入口通过；第一次 Full 的 PowerShell 模块路径问题按既有 Build/CI Lessons 修正子进程环境后重跑，没有改系统模块或校验逻辑 |
| 显式构建 | `Qiewer`、`QiewerAiPreviewHost` 及全部受影响测试/helpers 构建通过，记录 `out/pr01-delivery-build.log`、`out/pr01-final-build-3.log` |
| Full | `tools/run_validation.ps1 -Mode Full -BuildDir build`，156/156 PASS，普通 CTest 排除 soak；记录 `out/pr01-full-2.log`、`out/pr01-full-ctest.log` |
| 真实 AI | 用户提供 `C:/Users/Ken/Desktop/testfile/qiwer_logo2.ai`，只在 `out/pr01-corpus/qiwer_logo2.ai` 副本上执行生产 SaveSelectionPng；新建、同名保护、源对象拒绝、合法覆盖和目标版本变化拒绝均通过；另有无条件合成回归 |
| 真实 PDF | 用户提供目录中的真实 PDF 复制至 `out/pr01-corpus/real-document.pdf`；进程内和 worker 生产 PNG 导出、已有输出保护均通过。取消、timeout、crash、fallback 与提交后响应丢失由既有 facade 回归覆盖 |
| writer / 设置 / 收藏 | 既有 CTest 中新增独占冲突、无覆盖保护、发布未知、后续明确保存和复制关闭/取消序列；既有未知键、DPAPI、迁移和双实例合并回归通过 |
| 启动级 | 最终主程序在项目内 controlled root 中进入事件循环并正常关闭；没有强制结束进程。测试副本与用户原件的字节对比通过 |
| Soak | 统一入口 `-Mode Soak -BuildDir build` 实际运行 901.21 秒，三个五分钟窗口 PASS；记录 `out/pr01-soak.log`、`out/pr01-soak-ctest.log` 与既有 `out/validation/soak-evidence.json` |

本轮没有把后台 API/合成测试写成原生保存对话框交互、逐个 WIC 初始化/写入/Commit 故障注入或 Photoshop 实际启动的验收。人工 UI 点击、正式安装包、真实 Explorer 外观没有执行；没有人工验收交付请求，因此没有部署固定 dev 目录。程序结果与 Current Authority 以本轮最终源码和上述实际日志为准。
