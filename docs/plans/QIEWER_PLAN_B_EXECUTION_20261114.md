# Qiewer 方案 B · 异常路径修复与架构复核执行手册

审核基点为 2026-11-14 本地 `main` 的 `fd9d3920537287a3b1ed319cb40bf548f657bdd2`。本文记录源码证据、拟修复项和验收准则。实现标准见 [Current Authority](../README.md)。实施前按函数名复核当前分支上的实际接线。

## 1. 排期

| 顺序 | 范围 | 结束条件 |
|---|---|---|
| B1 | F-03 终态活性复现 | 每个终态在只剩 owner timer 时可被消费，旧请求不能消掉新请求。按复现结果修改 |
| B2 | F-15/F-17 N09、recipe、运行中图片面板、Compare 升级 | 无输入也能结束，失败后下一次入口重新准入，recipe 修复供 [方案 A 的 A4](QIEWER_PLAN_A_EXECUTION_20261114.md#5-a4--f-26-普通旋转与离图保存) 使用 |
| B3 | F-16 删除/撤销以及 F-03 AI worker 异常边界 | 线程异常、发布失败、完成丢失分别可验证，提交与恢复职责有证据 |
| B4 | F-19① 关闭期线程容器竞争 | 关闭路径不并发访问拆除中的线程对象，取消同步 I/O 的现有能力继续有效 |
| B5 | F-01 GPU payload 匹配 | 先复现错误匹配与确认缓存语义，随后修复或记录推迟理由 |
| B6 | PDF / RAW / 3D 故障复核 | 分别记录 worker、宿主、资源和重试结果，仅对复现缺口立实现项 |

B1 到 B4 可以各自验证，也可按实际改动将相邻完成态修复合并交付。A1、A2、A3 可独立推进。

## 2. B1 · 验证五个终态的活性

1. 对照 [OwnerCompletionTransportActive](../../src/main.cpp#L63122)、[MaintainOwnerCompletions](../../src/main.cpp#L63177) 和 [WndProc 的定时器入口](../../src/main.cpp#L10578)。当前消费了以下五项，活性判断没有读取它们。

   | 槽 | 当前消费点 |
   |---|---|
   | `rightCompareCandidateTerminal_` | `HandleRightCompareCandidateTerminal`，generation |
   | `temporaryGroupExportTerminalFailure_` | 现有选片篮导出单活动任务终态 |
   | `pdfExportTerminalFailure_` | `ExportGeneration` |
   | `pdfPhotoshopTerminalFailure_` | `PhotoshopGeneration` |
   | `aiPhotoshopTerminalFailure_` | `aiElementEditGeneration_`，另有 in-flight 计数 |

2. 先确认实际缺口。Right Compare、选片篮导出和 PDF 有 UI Pending/Busy 续表，单凭缺少原子槽检查不能证明会停表。AI 有具体竞态窗口：维护先读到空邮箱/终态，worker 随后发布结果、减少 in-flight，活性判断可能先看到空邮箱再看到计数已归零，或只看到标量却未检查它。用同步点固定该顺序。修复时先读 producer 计数，再读 mailbox 和终态，确保发布发生在归零之前且可见；只在找到相应失效顺序时为其他槽补检查。保留原 generation 检查与结果处理器。
3. 在 [现有异步生产验证](../../src/viewer_app_async_terminal_tests.inc) 对每项安排：timer 已启动→首次 tick 时生产者尚未完成→注入结果投递失败和对应 admission/终态路径→放行生产者→除 timer 外不发送任何唤醒消息→从结果/日志读一次消费和停止条件。再测过期 generation、正常投递、取消、关闭及启动 timer 失败。测试应该区分“邮箱入队但 Post 失败”和“邮箱入队失败”，并确保故障在报告中可见。

## 3. B2 · 无后续窗口消息时继续完成

### 五条 N09

| 用户路径 | 实际入口 | 需核对 |
|---|---|---|
| 复制 | [QueueClipboardCopy](../../src/viewer_app_clipboard.inc#L363) | 当前选择/源、复制请求、结果和 terminal generation |
| 普通粘贴 | [StartNormalClipboardLoad](../../src/main.cpp#L22508) | 源替换门禁、dirty 确认、粘贴代次 |
| 压缩 | [StartCompression](../../src/main.cpp#L62141) | 压缩模式、活动源，避免消费旧结果时丢一次性选项 |
| WebP 外编准备 | [StartWebpPhotoshopConversion](../../src/main.cpp#L63413) | 路径、身份、准备代次和已有启动外编授权 |
| 外编回窗检查 | [HandleExternalEditReturn](../../src/main.cpp#L63751) | 当前源、前次观察职责、是否仍可刷新 |

1. 对每条确认 busy 或 in-flight、邮箱与对应 `*TerminalFallbackGeneration_` 槽。生产请求准入时由 UI 侧启动既有 owner timer，工作未结束时维持，直到完成、取消或关闭。若 timer 创建失败，遵循已有可恢复失败路径，保留请求或退役状态；在产生文件副作用前验证该失败路径。
2. 用原有 ready/terminal handler 排空。优先消费有完整结果的 payload，防止随后同一代次的标量终态重复修改 busy、lease 或结果。Post 恢复后，晚到的旧消息应成为无效通知。关窗复用 [CloseN09AsyncMailboxes](../../src/main.cpp#L39654) 与现有回收。
3. 当前入口发现旧结果或终态后 `return`。修改为处理旧结果，然后重新读取 workspace、请求意图、源身份和 busy，用原门禁决定新请求能否继续。处理旧结果可能触发打开、刷新、切换或关闭，需保留这类返回。测试旧结果确实不改变新操作前提时，一次用户动作就执行；反过来，前提已变时命令安全拒绝。

### recipe、运行中图片面板与 Compare 升级

| 通道 | 实际缺口与应做步骤 |
|---|---|
| Recipe | [Worker 发布与 fallback](../../src/main.cpp#L56461) 有邮箱、runtime retained 结果和标量兜底。[共享排空入口](../../src/main.cpp#L56525) 同时服务 Delete/Undo。每次可接受提交在 UI 侧接既有 wake 机制，活性覆盖请求、邮箱和所有未消费 fallback。长寿命 worker 已启动不能替代每轮提交的唤醒。复用共享排空，逐一验证 pending 计数、close-after-drain、已提交 checkpoint 与失败快照。 |
| 运行中图片面板 | [StartRunningImagePanelRequest](../../src/main.cpp#L13672) 覆盖 Refresh、Compare、CloseOthers、CloseReconcile。接入 query/action 活动状态、邮箱和确有必要的失败终态，复用 [DrainRunningImagePanelResults](../../src/main.cpp#L13772)。现有 worker 忽略 `PublishRetained` 的入队失败结果，单加 PendingCount 仍会卡住。复用受控模式的 `QIEWER_TEST_RUNNING_PANEL_FAIL_POST` 验证投递失败，另覆盖入队失败、旧刷新与后继刷新、现有 450ms reconcile、关闭后的处理。 |
| Compare 升级 | [现有失败记录](../../src/main.cpp#L60929) 经 [CompareSessionRuntime](../../src/compare_session_runtime.h#L284) 取 exact role ticket。核查升级入场和生产者生命周期，把仍在生产的升级和未消费终态接到 owner timer，在维护路径复用已有 settle。对比 Load 与 Upgrade 两条 lane，分别核对 generation、role、ticket 与已显示帧。 |

现有 [WndProc 入口排空](../../src/main.cpp#L9011) 保留。由于 timer 消息先执行 WndProc 入口，再进入维护函数，行为测试需要记录实际是谁消费了结果，并证明 timer 在结果发布前始终活跃。重入、关闭、聚合状态与保留镜像均走已有 owner。

## 4. B3 · Delete / Undo / AI worker 的异常边界

1. 在 [UndoLastDeletedAsset worker](../../src/main.cpp#L54696)、[DeletePhoto worker](../../src/main.cpp#L55885)、[AI Photoshop worker](../../src/main.cpp#L64625) 给线程内部建立统一的异常结算范围，覆盖结果分配、事务、发布与退出的可抛位置。外层线程创建 catch 已经存在。内层用局部生命周期保护保证计数或线程资源恰好归还一次。低内存 catch 走无需动态分配的终态标记，先记录可核实的提交状态，再退役 in-flight。
2. Delete/Undo 已加入 timer 活性，结果邮箱由共享 `DrainUndeliveredRecipeSaves(false)` 处理。在该路径加 exact generation 的 admission 失败/异常终态，UI owner 解除对应 busy、lease 并刷新当前显示。终态只说明传输或执行停止，文件是否已经改变由事务状态、journal、checkpoint 与真实对象身份决定。
3. 删除和撤销各复测提交前异常、部分提交、完整提交后入队失败、失败通知也失败、过期终态、关闭。若无法确认结果，沿现有 recovery 处理保留对应文件与映射；不能将不确定结果作为“源未改动”向用户报告。AI 路径同样区分暂存已经生成与真正的启动外编结果。使用项目内副本和现有模拟/受控恢复入口。
4. 验收生产入口：关闭窗口之前请求收尾一次，下一条合法命令可执行；每条在已经提交时仍有可核查的恢复证据。涉及原生回收和真实外编的验收按项目权限与真实 Windows 验收要求执行。

## 5. B4 · Watchdog 并发

1. [ArmShutdownWatchdog](../../src/main.cpp#L66983) 在 12 秒普通等待与最长 45 秒文件提交等待后的超时分支调用 [CancelShutdownSynchronousIo](../../src/main.cpp#L39832)。该函数读取多个 owner 的线程对象，包含辅助 worker、Compare 升级、解码等；[析构](../../src/main.cpp#L7716) 同期 join/clear。检查范围覆盖整个取消函数，避免只照顾两组容器。
2. 推荐在 UI 关闭阶段、关闭任务准入后，由线程对象 owner 在其安全访问期取得 watchdog 所需的独立、RAII 管理的有效线程句柄。watchdog 重试只使用这些句柄，工作线程退出和容器回收后也不会访问原 `std::thread` 对象。若选择同步设计，证明互斥覆盖整个读取/修改临界区，且任何锁都不会跨阻塞 join。单纯检查 atomic “尚未开始 join” 存在检查后立即进入析构的窗口。
3. 在受控测试缩短等待或用可控同步点，制造取消和析构同一时刻，覆盖线程自然退出、句柄获取失败、长提交仍在运行、同步 I/O 取消成功和超时诊断。保留关闭前的取消、挂起提交的恢复责任和不强杀宿主的策略。同步资源/关闭 Authority。

## 6. B5 · GPU 匹配

1. [MatchesGpuFramePayload](../../src/image_cache_runtime.h#L217) 先比 variant，然后检查 weak binding，binding 失效时普通光栅仍可能按旧地址匹配，地址字段为空也可通过该回退。对照 [读缓存](../../src/main.cpp#L24894)、[写缓存](../../src/main.cpp#L24954) 以及 [编辑预览读取](../../src/main.cpp#L49991)。文件版本检查有作用，不能证明是同一个已接受的像素载荷。
2. 在 [缓存测试](../../tools/tests/test_image_cache_runtime.cpp#L630) 用普通光栅模拟弱引用过期、相同地址或空地址与相同 variant，先确认旧行为。再验证真实浏览往返、重用 GPU Proxy/Native 和 CPU 项先淘汰时的预期，量化重上传或首帧变化；只有确认该缓存应按活 payload 绑定时，才移除回退与字段的所有读写。
3. 改动后测试活绑定且同对象的命中、不同对象、过期绑定、variant 不同、已验证与未验证 RAW、PSD、普通快速往返，报告 GPU 命中变化。不同对象的断言不依赖分配器恰好复用地址。同步具体改变的缓存身份/保留规则。

## 7. B6 · 三种 Worker 分别故障验证

按 [Process Boundary](../QIEWER_PROCESS_BOUNDARY.md)、[Resource/Async](../QIEWER_RESOURCE_AND_ASYNC_RULES.md) 和各客户端的实际传输分开取证。只针对测试启动、控制且能识别的子进程，判定已接收请求后再注入退出或断开。测新请求接管期间旧结果不会退休新 lease。记录操作、请求身份、退出事实、宿主结束状态、资源计数与下一请求结果。

| Worker | 已有入口与证据 | 实施时补齐的证据 |
|---|---|---|
| PDF | [客户端](../../src/ipc/pdf_worker_client_win.cpp) 的 `CrashProbeForTest`；[Smoke](../../tools/pdf_worker_smoke_test.cpp#L80) 验证崩溃后再次 Open；[Facade](../../tools/pdf_worker_facade_test.cpp) 覆盖部分宿主边界 | 用受控 Viewer 观察正在处理的 Open/Page/只读请求所属 Busy 与 lease。核对共享 surface 资源释放。对已发出的导出，仅验证结果不确定时保留输出与提示，维持禁止自动重放。 |
| RAW | [raw_worker.cpp](../../src/raw_worker.cpp#L1482) 每次启动子进程，等进程并从输出文件取回数据 | 用项目内真实 RAW 的隔离解码模式，验证非零退出、超时与取消、job/句柄及临时输出的善后、下一次新建子进程。查父端 fallback 与正确代次的当前帧。按该传输的实际资源逐项观察。 |
| 3D | [ModelWorkerClient](../../src/ipc/model_worker_client_win.h)、[AdvancedPreviewHost](../../src/advanced_preview_host.cpp)。[WorkerTests](../../external/QiewerAdvancedPreview/tests/model_worker_tests.cpp#L928) 已验证崩溃后客户端重启，`QiewerModelWorkerHostCrashTests` 验证宿主退出后的 Worker 回收 | 补 Worker 在 Viewer 实际请求中途退出及 transport 失败的宿主证据，观察 loading、租借 surface 和恢复路线，包括重新打开模型。触及 3D Soak scope 的实现进入现有交付验收。 |

不能取得具备条件的 fixture 或互动桌面时，记录对应场景和缺失证据。B6 只有复现新的生产缺口才改代码。

## 8. 原审计其他编号的处置

| 编号 | 核对结论 |
|---|---|
| F-02、F-10、F-20 | Runtime 可变引用确有其处，保留当前所有权和使用方式，遇到具体缺陷再评估接口。 |
| F-04 | PDF 文本抽取与搜索共用通道。结合现行 SearchBusy、请求当前性和单槽替换逻辑处理。本轮保留 allocation-free fallback，单槽本身不足以证明正常生产流丢数据。 |
| F-05、F-06 | ViewerApp 负责组合资源与 teardown；完成维护清单继续使用现有 timer 和 Runtime。B1～B4 只处理可定位的漏接与竞争。 |
| F-07、F-08、F-09 | 80ms 导航反馈、450ms 面板 reconcile 以及不同目录投影各有职责。F-08 的完成丢失单独归 B2。 |
| F-11、F-12、F-13 | PDF native retirement 保留对迟到原生操作的寿命保护；稳定句柄身份用于副作用；邮箱持锁回调维持现有非阻塞约定。 |
| F-14、F-18、F-19②～⑤ | DPI 绘制重复、同步探测、一般线程/WIC/OCR 项保留为观察。任何性能改动先收集可复现延迟、资源或寿命证据。 |
| F-21、F-22、F-23 | 保留 PBR 单件/打包职责、真实 Viewer 受控入口及当前模块范围。 |

保留原稿列出的 Restore legacy 适配、TypeOverlay 迁移、旧配置升级、序列回退时钟、PDF 导出禁止盲目重试、关闭安全和受控生产验证。PDF 离开/返回的 session lease 按新建会话查证；保留现有 lease 边界。

## 9. 验证命令与交付

从仓库根目录使用已配置的 Release 构建。先启动一次 Auto，它自行执行 G0；记录实际命中的增量范围和补跑项。使用已有脚本和受控生产模式，脚本输出目录使用新的项目内位置。

```powershell
$candidateBase = 'fd9d3920537287a3b1ed319cb40bf548f657bdd2'
$buildDir = 'build'
$buildPath = (Resolve-Path -LiteralPath $buildDir).Path
$viewerExe = Join-Path $buildPath 'Qiewer.exe'
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/run_validation.ps1 -Mode Auto -BaseRef $candidateBase -BuildDir $buildDir -Configuration Release
ctest.exe --test-dir $buildPath -C Release -N
```

以下是补跑示例。使用本次范围对应的命令并先确认目标已构建。生产用例 10 是异步终态，44 是保留完成态，45 是 Advanced 完成态。现有用例需按 B1～B3 的具体故障注入补齐，原有 PASS 只覆盖其实际场景。仅改 C++ 时检查 Auto 是否实际运行 Python 受控用例，其规则与脚本文件变更有关。

```powershell
python.exe tools/test_other_path_production.py $viewerExe (Join-Path $PWD 'test_artifacts/plan-b-case10') 10
python.exe tools/test_other_path_production.py $viewerExe (Join-Path $PWD 'test_artifacts/plan-b-case44') 44
ctest.exe --test-dir $buildPath -C Release --output-on-failure --no-tests=error -R '^(QiewerImageCacheRuntimeTests|QiewerCompareAsyncRuntimeTests|QiewerRecipeSaveRuntimeTests)$'
ctest.exe --test-dir $buildPath -C Release --output-on-failure --no-tests=error -R '^(QiewerPdfWorkerSmokeTests|QiewerPdfWorkerFacadeTests|QiewerModelWorkerTests|QiewerModelWorkerHostCrashTests)$'
```

用户可见的异常恢复改动按 [方案 A 的 Dev 命令](QIEWER_PLAN_A_EXECUTION_20261114.md#6-各包验证与-dev-交付) 对同一构建 Deploy/Verify。实际命中 Soak scope 时，在相应交付阶段用统一入口检查匹配 PASS 或运行 Soak。只读核查注明证据等级。架构变更把实际接线和失败、取消及关闭处理写入对应 Authority，与实现同候选交付。
