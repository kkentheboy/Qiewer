# Qiewer 补丁型技术债与架构腐化审计

> 状态：Historical / Audit Evidence。本文是 2026-10-07 对指定代码版本的审计证据，不是新的 Current Authority、TASK、baseline 或 gate。
>
> 分支：`codex/stage6-audit-closure`；审计 HEAD：`4d3f8924a7310523610a6df8aca2f7f00d5026f1`。
> 行号均指该 HEAD 的源码；本轮没有修改生产实现，没有 commit、push、安装、部署或系统集成操作。

## 结论

仓库已经建立了不少有效的 Runtime / Session 边界，但部分迁移仍停留在“把字段搬进类、把函数搬进 inc、用字符串契约锁住新名字”的阶段。真正需要收口的是：身份判断、结果所有权、关闭完成定义、业务状态投影以及能力内的缓存上下文。继续在这些边界补 bool、generation、timer 和特例，会进一步扩大需要人工同步的状态空间。

最高优先级不是清理死代码，而是五个问题：撤销备份并非不可变快照；业务路径身份与逻辑索引身份不一致；PDF fallback 发布存在未同步读写；关闭 watchdog 并不能保证文件提交安全边界；旧 Shell 维护入口仍能绕过当前 ownership 和 Explorer 安全要求。

需要局部重构和少量边界重做，证据不足以支持把整个 Qiewer 重写。既有快速解码、Session、文件事务、Worker 隔离和安全恢复措施都应保留。重构应让现有 owner 完整承担行为，而不是再建立 Controller、Global Scheduler 或 Global CacheManager。

## 范围、方法与证据等级

读取了根 AGENTS、当前文档导航、Build/CI lessons、Architecture / Development / Ownership / Resource & Async / Document / Process / Data & Color / Thumbnail Authority，以及当前阶段 6 任务作为背景。历史材料没有被当作当前标准。

按有效生产链路检查了以下范围，而不是仅按关键字数量计数：

| 范围 | 检查的结构问题 |
| --- | --- |
| ViewerApp、viewer_app fragments、普通图像 pipeline/load/cache | 请求身份、第一帧/升级、UI 投影、mutable 接口、通知丢失、关窗时序 |
| Compare、PDF、Sequence、EditWorkspace、DocumentSession、recipe/file save | session 与缓存身份、dirty/history、异步 retirement、后台预取与提交 |
| RAW、AdvancedPreview、model/PDF IPC、AI、PSD | owner 与执行边界、fallback、transport lease、窗口/进程/static 生命周期 |
| Win32 控件、输入、缩略图浏览、D2D 绘制、共享编辑壳 | 重复初始化、timer ID、绘制重复、命中测试与业务调度耦合 |
| Shell Provider、注册、安装/卸载、旧维护脚本 | 多写入入口、版本身份、第三方 ownership、真实系统边界 |
| CMake、release、workflow、validation 和 contracts | 实际执行入口、前置检查、文本断言是否覆盖真实故障 |

本项目主要是原生 Win32/D2D/D3D UI，没有把“未发现网页 DOM/CSS”当作缺项；相应检查对象是控件、窗口消息、共享主题、布局、命中测试和绘制。

证据等级：

- **A：独立宿主实际复现。** 明确说明调用了哪些生产函数、哪些仅验证 Win32 语义；不是整套 GUI 验收。
- **B：代码及生产调用链确认的缺口。** 结构、未同步访问或不满足规则的分支已存在；没有声称本轮复现了用户可见损坏、崩溃或颜色误差。
- **C：确认存在的结构性债务。** 需要收敛的重复状态/实现/职责，不据此虚构当前 bug。

P1 表示优先处理的数据安全、身份、并发或系统 ownership 问题；P2 表示下一批应处理的生命周期、正确性及维护风险。后面的动态验收建议沿用已有测试和执行入口，不新增 hash、冻结 contract、baseline 或 gate。

## 发现与裁决

### F01 — P1 / A：硬链接 Undo 备份不是不可变快照

**证据：** `src/file_commit_transaction.cpp:135-198`，特别是 `CreateHardLinkW` 位于 190 行；`ReplaceSource` 位于 235 行。既有 `tools/tests/test_file_commit_transaction.cpp:44-57` 验证原文件被替换后备份保持原内容，但没有保留外部旧写句柄。

本轮直接编译当前 `file_commit_transaction.cpp`、`file_identity.cpp`、`path_utils.cpp` 到项目内的独立 CLI 宿主。先调用真正的 `CreateUndoCheckpoint`，再打开共享写/删除的外部句柄，调用真正的 `ReplaceSource`，最后通过旧句柄写入。

实际输出：`UNDO_ALIAS source=after! backup=MUTATE`。正式提交成功、当前源文件仍是新内容，但撤销备份已经被旧句柄改写。这不是 missing hash，而是快照存储与可写文件对象存在别名。

**裁决：重做 checkpoint 的快照语义，保留文件事务。** 备份必须有独立且可验证的内容生命周期，或有能够实际约束旧写句柄的机制；不能把“hard link 成功”视为 immutable snapshot。保留现有身份检查、原子发布、Undo 恢复与失败清理。先扩展现有事务行为测试覆盖旧句柄跨提交写入，再选择实现；不应继续加延时、重复 stat 或增加一个 hash 来掩盖别名问题。

### F02 — P1 / A+B：逻辑索引、业务路径和 fallback 身份遵循不同等价关系

**证据：** `src/path_utils.cpp:13-97` 根据目录策略创建 `LogicalPathKey`；155-156 行的 `SamePath` 无条件调用 `_wcsicmp`。`src/main.cpp:17642-17647` 用它判断编辑 Session 与当前呈现的源匹配；45890-45902 行用它允许 Flip；22953 行用于 Compare 重复源识别。临时组、选择、窗口 IPC 和回切也有同类调用。

独立宿主实际调用两套生产函数，输出：`PATH_SPLIT logical_equal=0 legacy_equal=1`。这证明相同输入在敏感目录策略下被索引识别为两个源，却被业务匹配识别为一个源。本轮没有修改目录大小写属性，也没有声称在真实敏感目录中完成整套编辑误写复现。

更深一层，`src/file_identity.cpp:92-120` 的 `NormalizeFallbackPath` 无条件小写化，138-143 行的 fallback 比较使用该结果，297-312 行在任一方缺少 stable file id 时进入此路径。逻辑 key 并没有让这一层自动继承正确的目录策略。

**裁决：合并身份规则，删除业务边界中的旧无条件忽略大小写判断。** 保持逻辑路径索引、物理文件版本、请求 generation 三者的不同职责；业务匹配应从已捕获目录策略与 owner 的源身份获得答案。不能全仓机械把 `SamePath` 替换成字符串 `==`，也不能在 UI 热路径新增 open/canonicalization。覆盖 sensitive/unknown/extended path、relative cwd 和 mixed stable/fallback 身份的行为测试。

### F03 — P1 / B：PDF fallback 是并发可变 backend，却只给写入方加锁

**证据：** `src/pdf_document_worker_proxy.cpp:24-36`：`EnsureFallback` 在 `fallbackMutex` 下写 `fallback` 和 `pageCount`；`PageCount` 在 107 行无锁读 metadata，128、165、206 行等处无锁读同一个 `shared_ptr`。主线程页加载、`QueuePdfPagePrefetch`（`src/main.cpp:36718-36743`）、缩略图 batch（35907-35940）及 PDF OCR（37423-37439）会把同一 wrapper 捕获到不同辅助线程。

transport 失败或 Disabled 后，某个调用进入首次 fallback 创建；另一个并发调用可以读取相同 wrapper 的 `fallback` / `pageCount`。锁住 `EnsureFallback` 并不保护外面的读。`shared_ptr` 的控制块线程安全不等于同一 `shared_ptr` 对象可无同步读写。Worker transport 自己的锁也不覆盖 facade 的这一访问区间。

**裁决：收敛 fallback 的 backend 状态转换。** 由现有 PDF facade 保存明确且受同一同步规则保护的 backend 状态，读者取得稳定快照；打开文档的 metadata 不能被一个恢复 helper 悄悄改写。保留 Disabled/TransportFailed fallback、Cancelled terminal、原 backend 和 host Session authority。需要并发页/预取/缩略图期间首次 transport 故障的现有 facade 测试；本轮没有注入该竞态，也没有报告崩溃已经发生。

### F04 — P1 / B：shutdown watchdog 的“safe boundary”存在旁路，并反向操作 owner 容器

**证据：** `src/main.cpp:57239-57280`。等待 atomic commit 最多 45 秒后，即使 `activeFileCommitCount_ > 0` 仍调用 `CancelShutdownSynchronousIo`，再经过 5 秒只根据 `gViewerShutdownCompleted` 决定 `TerminateProcess`，没有重新要求活动提交归零。日志中的“safe-boundary timeout”并不建立安全边界。

另外，watchdog 线程调用的 `CancelShutdownSynchronousIo` 在 34831-34855 行访问各 Runtime 的 `std::thread` 与 worker 容器；析构同时在 6941-6965 行 join、清空相同容器。没有共同的容器/句柄生命周期同步。原子 shutdown flags 不能保护这些 `std::thread` 对象。

**裁决：重构关闭协议，而不是延长 timeout。** watchdog 应观察由 owner 发布的关闭阶段和稳定取消能力，不直接遍历正在 teardown 的业务容器。文件提交阶段必须报告真实可中止/不可中止状态；超时不应伪装成已经到达安全边界。保留现有 watchdog 和取消机制，不以删保护的方式“解决”。用可控阻塞提交、并发 join/reap 和文件系统故障模拟验证。代码分支已确认，本轮没有执行强杀，也没有制造真实文件损坏。

### F05 — P2 / B：主 Viewer、PSD static finalizer、AI reaper 有不同的关闭完成定义

**证据：** 主 Viewer 在 `src/main.cpp:7114-7121` 发布 shutdown complete 并 join watchdog。PSD 的真正 join 仍在 `external/PsdQuickEdit/src/psd_quick_edit_window.cpp:8031-8038` 的进程静态 finalizer；窗口关闭仅取消 generation/queue（4493-4504），真正 `ShutdownPreviewWorker` 在 4507-4514 行 join。AI 在 `external/AiElementEdit/src/ai_element_edit_window.cpp:3281-3286` 创建 detached reaper，真正 `worker->Stop()` 又会 join（`ai_element_worker.cpp:31-47`）。

结果是主 Viewer 的“全部生产者已经停下”不能从自己的完成标志推出：PSD 仍可能在静态析构阶段阻塞，AI 收尾线程可能仍运行。PSD static join 若被底层调用阻塞，已经停止的 Viewer watchdog 不再覆盖它。AI 的共享 worker 捕获避免了直接丢失 worker 对象，但没有建立应用最终 teardown 的完成证明。

**裁决：合并关闭完成语义，保留各能力 owner。** 子窗口仍采用非阻塞 close；现有能力应暴露 stop 与最终 drain/join，composition root 在释放公共依赖、停止 watchdog、报告 complete 前等待 owner 收尾。PSD 的 static finalizer 可保留为幂等兜底，不能继续充当主要 Shutdown Authority；AI reaper 应由现有宿主追踪，而不是继续派生 detached 生命周期。还应覆盖收尾线程创建失败。没有把 PSD `StopPreviewWorker` 误报为 UI 同步 join，也没有声称本轮复现了僵尸进程。

### F06 — P2 / A+B：异步结果仍有 mailbox 与裸指针消息两套所有权链

**证据：** `src/ui_payload_mailbox.h:22-66` 能在 Post 失败或 Close 时回收 pending payload；主 Viewer 的 progressive draft 和 Explorer order 使用它。另一方面，`src/main.cpp:12027-12029` 等处在 `PostMessage` 成功后直接 `result.release()`；消息处理者再从 LPARAM 接管。主窗口在 10223-10259 行取消后直接 `DestroyWindow` / `PostQuitMessage`，worker join 在析构以后发生，且没有覆盖所有裸指针结果的排空机制。

本轮用独立 message-only Win32 窗口实际验证 Post→Destroy→PeekMessage：`POST_CLOSE posted=1 destructor_calls=0 messages_drained=0`。成功投递不保证消费，Windows 不会替调用者 delete payload。本轮实验没有启动 Qiewer GUI；它证明了生产链路依赖的 Win32 假设不成立。

`AdvancedPreviewHost::Shutdown` 在 `src/advanced_preview_host.cpp:205-210` 才 PeekMessage 排空；如果父窗口之前已销毁，排空点也已经太晚。丢失结果中的 backend/resource 引用不能依靠 UI receiver 析构释放。

**裁决：合并 transport ownership。** 复用现有 mailbox（或同等 owned pending-result 机制），通知只携带 id；close admission 和 payload 清理由 owner 完成，最终 CanCommit 仍由原 Runtime 决定。不能仅多加一次 `IsWindow`，也不能仅放宽 generation 检查。AI 已有 DetachTarget + DrainPostedWorkerResults，不应把其整个投递链一律判为泄漏。该发现没有把进程退出时 OS 回收误称为长期 heap 泄漏；主要缺口是确定性析构与清理顺序。

### F07 — P2 / B：Compare 的文件缓存身份缺少 display context

**证据：** `CompareSessionCacheEntry`（`src/compare_session_runtime.h:85-89`）保存 proxy/native、文件 identity、recency；`LookupSessionImage`（590-605）只检验 path + file identity。`src/main.cpp:51261-51275` 可直接把缓存图片送入 Compare receiver；51134-51160 行也直接取 ReadyNative/session Native 准备 GPU 呈现。

`ReloadForMonitorChange` 在 55536 行清普通 image CPU cache；`QueueMonitorColorRefresh`（55452-55464）只抓当前图片、当前 pane、interactive proxy、临时组 fallback。它没有涵盖 Compare 隐藏 session cache 或尚未展示的 ReadyNative。`DecodedImage` 本身也没有保存 display profile 身份。

接收端 `HandleCompareImageReady`（51399、51440 行）直接调用 `PrepareD2dPresentation`；后者在 22239 行开始，只选择 bitmap/tiled 上传。`CreateBitmapForImage` 在 22312 行附近直接优先使用已有 `displayPixels`，不会在命中时验证或重新转换 profile。因此缺少 context 的条目不会被通用呈现路径自动纠正。

**风险序列：** 在 profile A 下保留 Compare Native/历史 pane → 换到 profile B，当前 pane 被转换 → 回看隐藏缓存或接受未展示 Native → 同文件身份通过，但 display pixels 仍可能属于 A。

**裁决：由 Compare owner 收敛 display-context 失效/准备规则。** 可使工作像素独立于 display-prepared rendition，或让已有缓存条目携带现有 profile/context identity 并在命中时重新准备。不要清所有业务状态，更不要把 color authority 移给通用 renderer。本轮确认了缺少上下文检查的链路；多显示器颜色结果仍需真实验证，未报告视觉 FAIL。

### F08 — P2 / B：PDF 预取缓存回写只证明 generation，没有证明打开的文件版本

**证据：** `src/main.cpp:36718-36743` 的 page prefetch 直接 `RenderPreview` 后 `StorePageCache`。`src/pdf_session_runtime.h:312-329` 接口只接收 page/image/documentGeneration，并在锁内检查 generation snapshot。与此相比，前台 page render 在 `src/main.cpp:36963-36983` 有 file identity 前后验证。

正常且未重开的 backend 可以保持旧文档对象，但 transport reset / in-process fallback 会按相同 path 再次打开。路径相同、host generation 未变，不足以证明重开的 backend 仍是原文件版本。后台结果可能在没有 provenance 的接口上进入旧文档缓存。缩略图和 OCR 的薄封装也值得按同一故障模型检查，而不能假定 facade 自动替 caller 校验版本。

**裁决：合并 PDF 的 decode-to-cache provenance 边界。** 让现有 owner 的打开版本身份传入请求与结果，在现有 Store/commit 检查中验证；共享前台/预取/缩略图的版本验证，而不是各加一份 fallback 特例。保留 generation 与锁。本轮没有完成“同路径替换 + worker reset”的端到端故障注入；不得把正常 backend 已打开对象的稳定性本身判为 bug。

### F09 — P2 / C：dirty 投影和多种 history 的调度仍由 ViewerApp 手工同步

**证据：** `src/main.cpp:45901-45902`、44495-44505 等处在 Session mutation 后手工赋值 `dirty_`；17696 行的 OperationGate 读取的是 `dirty_`；32128、48969 等处也直接据此决定保存/替换。`ApplyEditedImage`（45536-45555）又有独立 dirty 写入。`undoStack_` / `redoStack_` 仍在 ViewerApp（60220-60221），与 DocumentSession 和 deleted-asset history 经 47246-47267 行手工调度，带有 `RetireCleanQuickRasterSessionForLegacyHistory` 这样的交接补丁。

现有文档允许普通直接写盘事务保留其 history authority，所以这里不是指控“存在 legacy Undo 就违规”，也不是本轮已复现的丢 Undo bug。债务在于多个路径的 dirty/history 判定与 source transition 需要 ViewerApp 逐个保持一致；Session 的单一 authority 没有自动使其 UI bool 成为只读投影。

**裁决：收敛 dirty 读取和 history 交接行为。** 活跃 Session 的 dirty 应直接从 owner 计算，legacy transaction 的 dirty/history 明确留在其现有事务 owner；ViewerApp 消费统一的只读展示/能力结果。将既有 history handoff 行为移入现有 Runtime 的明确动作，保留不同类型 history 的语义和磁盘备份，避免建立新的 Global HistoryManager。先验证快速编辑→保存→磁盘 Undo→重新进入 workspace→Redo 的完整序列。

### F10 — P2 / C：部分 Runtime 仍是可变存储袋，ViewerApp 是事实上的执行/生命周期 owner

**证据：** `src/image_cache_runtime.h:1338,1355,1357,1378` 暴露 worker vector、mutex 和可写 atomic；`src/compare_session_runtime.h:380,488,503` 暴露 upgrade threads 与 bitmap arrays。主 Viewer 的 34816-34855 行直接操作 capability 的线程句柄；51125 起由 Viewer 决定 Native/cache promotion 与 GPU 替换。

不是所有 mutable bitmap 接口都应删除：Win32/D2D presentation 本来属于 Viewer。但 worker 生命周期、cache policy 和业务结果 currentness 在“字段已私有化”后仍可能靠外部人工同步；owner 的规则并没有被 API 本身完整表达。这与 F04 的 watchdog 反向遍历形成了实际耦合。

**裁决：收敛现有 Runtime 的行为接口。** 用 owner 的取消/停止/配额/缓存动作替代外部对线程和配置字段的直接写入；明确保留 Viewer 的 active GPU presentation 权限。按能力逐块推进，不为统一外观把所有模块塞进新 Manager，也不把物理 inc 拆分当作语义解耦完成。

### F11 — P2 / C：UI service tick 同时承载动画、业务维护和通知失败自愈

**证据：** `src/main.cpp:12589-12624` 两份较长状态表达式分别决定 ticker 启动和刷新率；`AdvanceUiFeedbackFrame`（13383-13421）执行 PDF cache maintenance、visible thumbnail work、prefetch 通知失败重试、GPU promotion retry 及多种动画。12693-12699 行还保存 ticker/Win32 timer 两套运行状态。

共享一个 wake source 已经比多套 timer 更好；关闭 UI 动画时必要 thumbnail/service work 仍在 tick predicate 里，因此本轮**没有**判定“关闭动画必然冻结缩略图”。问题是业务进度和故障恢复的唤醒需求依赖一大组 UI flags；新增功能继续同时修改两份 predicate 和执行分支，会使 omitted wake、无穷 repaint 和 stranded pending 更难发现。

**裁决：解耦 service eligibility 与动画推进，复用现有 wake source。** 由各现有 owner 提供是否有需处理的工作与 next wake，UI 仅组合一次；失败通知恢复应有 owner 的完成/重试语义。保留当前消息队列失败恢复和 timer fallback，不能以“自愈 timer 太复杂”为由直接删除它们。用消息投递失败、最小化/恢复、动画开关和 cache pressure 的组合行为测试验证 liveness。

### F12 — P2 / C：缩略图卡片仍有两份绘制实现，部分共用基础已被绕开

**证据：** 普通浏览绘制 `src/main.cpp:27285-27335` 与 Compare picker 绘制 28332-28371 都维护背景/hover/bitmap fit/格式 badge/文字/选择 outline。半径和描边、长行公式等仍在两个路径分别实现。另一方面，26404-26410 / 28067 附近已经共用 `BuildThumbnailGridLayout`，26962 / 28133 附近共用命中测试；AI/PSD 编辑壳也已共用主题与按钮渲染。

**裁决：合并无状态卡片绘制与 style 数据，保留 owner-local 状态。** 将卡片的通用 fit、hover、badge、label、outline 绘制收敛到已有 UI helper，输入只读 card spec；正常和 Compare 的选择/role/关闭状态不能因此变成新全局 UI owner。不要重新提议已经完成的 grid/hit-test/theme 抽取，也不要为了“减少文件”删除格式或模式差异。

### F13 — P1 / B：旧 Shell 维护链仍是独立可写入口，并削弱当前恢复/Explorer 规则

**证据：** `tools/cmyk_thumbnail_fix/README.txt` 仍推荐 install/uninstall/clear cache BAT。`install.ps1:6-13,50-69` 维护独立 CLSID/格式列表、`1.15.0` 目录/注册版本，并默认从开发 build 复制 DLL。`uninstall.ps1:11-25` 的 `Restore-One` 不读取当前 Handler 值，也不先确认它仍属于 Qiewer，便恢复旧值或删除 key。

与此相对，正式 `installer/qiewer-cmyk-thumbnail.ps1:230-232` 的恢复先检查 current CLSID 是否属于 Qiewer。旧入口会覆盖或删除安装后第三方/用户新选择，违反当前 ownership 规则。

更直接的遗留：`clear_thumbnail_cache.ps1:1-7` 强制 Stop-Process explorer、删除 thumbcache、重启 Explorer，并以 SilentlyContinue 掩盖失败。它仍有 BAT 和 README 入口；安装脚本末尾还建议使用该入口。这不是仅留在 history 的旧文本。

**裁决：退休旧写入和强制 Explorer 清理入口，保留兼容恢复。** 维护动作应路由既有正式注册/恢复 Authority，保留读取旧 state/backup、迁移和 owner-checked 恢复；不要删除用户备份，不要移除当前安全措施。既有检查 `tools/test_cmyk_thumbnail_fix_contract.py` 只要求 install/uninstall 不杀 Explorer，却没有约束被推荐的 clear helper，反而锁住旧维护路径“仍可用”。整改必须同步调整这种验证盲区，不能只改 README。

本轮仅阅读脚本，没有读取真实注册表、运行 installer/helper、停止 Explorer、清缓存或加载开发 Shell DLL。第三方 ownership 的后续验证应先在模拟 registry 里执行。

### F14 — P2 / B：Release cleanup 为解除文件锁直接强杀应用，跨过编辑/保存关闭协议

**证据：** `build_release_core.bat:85-87` 清 build/dist；340-350 行的 `remove_dir_strict` 枚举 Qiewer，路径匹配就 `Stop-Process -Force`，再重试删除目录。它没有询问 dirty/save/atomic commit 状态，也不是主应用的正常 Close/Drain 路径。

这里不是 `%LOCALAPPDATA%\Programs\QiewerDev`：`tools/dev_run.ps1:38-52` 已经正确拒绝正在运行/锁定的固定 dev runtime，不会结束进程。问题是另一条 release 入口采用不同的锁定/生命周期语义。用户若从 build/dist 打开图片并有未保存编辑，构建清理可以直接结束那个实例。

**裁决：收敛锁定实例的处理规则。** 沿用 existing dev-run 的拒绝/等待语义或正常、可确认的应用关闭协议。不得把“build 输出是生成物”推导为“运行它的用户 Session 可以强杀”。保留严格目录范围、锁定检查与 release safety；本轮没有运行该清理分支。

### F15 — P2 / B+C：验证执行和架构证明仍有两套口径，文本 PASS 掩盖行为缺口

**证据：** `tools/run_validation.ps1:83-123` 的 G0 检查源码、release 引用存在性/Python syntax、coverage、policy 行为；release 从 `build_release_core.bat:24` 调统一入口。`.github/workflows/qiewer-windows-gate.yml` 则独立执行 bootstrap/configure/build，在 248、256、261、266 行附近再调用 validator/文档/最终架构/CTest，没有调用统一 Preflight。CTest 在 266 行正确排除了 soak；本轮没有指控它误跑长 soak。

证明方面，`tools/test_async_lifecycle_contract.py` 断言析构里有固定 helper 字符串，`test_state_timing_race_contract.py` 多数断言 timer/bool 文本存在，`test_final_architecture_acceptance_contract.py:77-152` 多项检查 class 名称、字段/token 和子契约。它们有防回归价值，但不能证明同一 mutable owner 没有外部写入、所有结果都被释放、fallback 读写同步或所有 shutdown producer 已经终止。

本轮这些 checks 仍 PASS，且 final architecture 为 19/19；同时 F01/F02/F06 的独立行为证据已经成立。**PASS 的真实含义需要按测试层级解释，不能扩大为“最终架构不存在结构缺陷”。**

**裁决：合并执行口径，提升已有测试的行为覆盖。** workflow 在耗时构建前调用已有 G0，验证分类沿用既有 policy/runner；关键架构结论在已有 Runtime/transaction/facade/controlled host 测试中覆盖事件序列与失败边界。保留仍有价值的 static checks，但迁移已完成的 PR 标记、函数名/字符串数量不应继续作为主要架构证明。无需增加新 gate 或新冻结清单。

## 已复现与已运行的验证

| 项目 | 本轮结果 | 能证明什么 |
| --- | --- | --- |
| `tools/run_validation.ps1 -Mode Preflight` | PASS | 现有 G0，包括源码、8 个有效工具引用、Python syntax、release target coverage、validation policy、diff check |
| `tools/test_final_architecture_acceptance_contract.py` | PASS 19/19 | 现有源码架构形状和子契约成立；不能替代并发/生命周期行为 |
| `test_state_timing_race_contract.py` | PASS | 现有状态/时序文本检查 |
| `test_async_lifecycle_contract.py` | PASS | shared async shutdown helper 源码形状 |
| `test_architecture_bypass_audit_contract.py` | PASS | 受检查入口使用现有 OperationGate |
| `test_timer_id_uniqueness_contract.py` | PASS，30 个 ID 唯一 | 已检查的主 Viewer timer ID 没有重复 |
| `test_editor_shell_shared_contract.py` | PASS | AI/PSD 已共享编辑壳 tokens/actions/button renderer |
| 独立 CLI：调用当前生产 path 函数 | 冲突复现 | sensitive key 不等、legacy SamePath 却相等 |
| 独立 CLI：调用当前生产 FileCommitTransaction | 撤销快照污染复现 | 外部旧 handle 能在 ReplaceSource 后修改 hard-link backup |
| 独立 message-only Win32 宿主 | 结果丢失语义复现 | Post 成功后 DestroyWindow 丢弃消息，payload 不会自动析构 |

宿主源码与构建脚本：`out/patch_debt_audit_20261007/audit_probe.cpp`、`build_probe.bat`。构建输出和复现 fixture 均留在该 ignored 目录。宿主直接编译当前生产源文件，没有用既有 build 的旧 EXE 充当本轮新证据。

重放：在该目录运行 `cmd.exe /d /c build_probe.bat`，再分别运行 `audit_probe.exe` 和 `audit_probe.exe post-close`。所有测试文件/备份都在项目内；后一个模式只创建自动销毁的 message-only window，无交互式长驻 GUI、无 Shell COM 注册。

本轮没有完整重建 Qiewer、完整 CTest、Soak、真实多显示器颜色测量、受控主 GUI 验收、安装包或真实 Explorer 视觉验收。报告不能作为这些项目的 PASS，也没有要求用户运行 build/Candidate EXE 做人工验收。

## 反向审计：从“检查已通过”主动寻找遗漏模型

| 故障模型 | 为什么容易遗漏 | 本轮证据/状态 | 后续最小行为验证 |
| --- | --- | --- | --- |
| 名称不同却被业务当同一个源 | cache key 测试正确，会让人以为全链路已统一 | F02 已复现比较冲突 | sensitive/unknown/extended path 经选择、Compare、编辑、保存的完整身份序列 |
| generation 当前但 backend 已换文件版本 | generation 只跟用户操作，不跟同路径外部修改 | F08 版本绑定缺口 | 原路径替换 + transport reset + 预取回写，旧记录不能接纳新版本页 |
| 当前 target 与旧 visible presentation 分离 | stale-while-revalidate 是合法行为，UI bool 容易误认 owner | F02/F09/F10；未复现错误编辑 | JPG→HDR→JPG，在首帧等待、升级、编辑入口和 resize 间检查呈现身份 |
| Post 成功但未消费 | 很多测试只覆盖 Post=false | F06 Win32 宿主已复现 | 结果已入队后 Close/Destroy；pending payload 和 resource refs 精确回收 |
| host 宣布 complete，子模块还在收尾 | 单独检查每个模块都有 join 会漏掉 join 时机 | F05 确认 static/reaper 生命周期 | 挂起 PSD open/AI stop，再关闭主应用，complete 必须位于所有 owner drain 之后 |
| watchdog 超时却仍处于 commit | bounded 等待看起来像安全措施；日志名具有误导性 | F04 分支确认，未执行强杀 | 可控阻塞文件事务，不以时间经过代替 publication/cancellation safe boundary |
| 备份存在且读回正确，但并非快照 | 只验证当前 path replacement，漏掉旧 inode/handle 别名 | F01 当前生产事务已复现 | 保留旧写句柄跨提交写入，Undo bytes 仍必须来自原 snapshot |
| fallback 首次激活与正常 reader 同时运行 | 后台正常成功和单独 forced fallback 测试均可 PASS | F03 未同步访问确认 | 多 reader + 首次 transport 故障，backend/metadata snapshot 不得竞态 |
| file identity 正确，display context 错误 | cache hit 通常只测试文件版本和像素尺寸 | F07 链路缺口，待真实颜色验证 | 不同 ICC monitor，Compare hidden Native/回看/升级保持当前 context |
| owner-local budget 正确，producer/alias 在清理时继续使用 | 普通稳态内存曲线不覆盖 device loss/reclaim/close | 未据此宣称新 leak | current presentation + pressure reclaim + GPU loss + delayed result 交错 |
| 主 installer 恢复正确，旧 maintenance 仍覆盖第三方 | contracts 只检查“主要路径没有危险 token” | F13 旧恢复/clear 入口确认 | 模拟注册表：A备份→Qiewer写入→第三方C→卸载，C不得被修改 |
| build 输出可删除，运行的编辑 Session 却不可强杀 | 路径范围正确会遮蔽进程状态风险 | F14 确认强杀分支 | 锁定 build/dist EXE 时清理退出且保留 Session，不执行强杀 |
| UI 能重画，但业务 pending 永久 stranded | 截图/一次 click 正常，消息失败与动画关闭组合漏测 | F11 结构耦合；未复现冻结 | Post failure + minimized/restore + animations off，任务 terminal 与 wake 都能退休 |
| 原子发布没有 partial file，仍可能覆盖别人的新版本 | atomicity 不等于文件版本 compare-and-swap | `ReplaceSource:245-289` 是检查再替换；本轮未故障注入 | check-to-publication 窗口中外部替换；沿现有文件事务验证锁定/冲突策略 |

最后一项保留为待验证模型，未冒充已证实数据丢失，也未要求增加新 hash。普通身份检查、事务、锁与行为测试应先被正确使用。

## 反证与应保留的结构

以下内容检查后不能作为“补丁腐化”机械删除：

- `ReapAuxiliaryThreads` 在 `src/main.cpp:49259-49269` 已回收退出的辅助线程；不是永久只增不减的线程袋。
- AI 有 `DetachTarget`、`DrainPostedWorkerResults`；不能把所有 `result.release()` 都判为同一种泄漏。其最终 reaper 生命周期是另一个问题。
- PSD `StopPreviewWorker` 是 cancel-only，不是 WM_DESTROY 里直接 join；真正问题是 static finalizer 迟于 host complete。
- 主 Viewer 的 30 个 timer IDs 通过唯一性检查。没有证据支持全局重复 timer ID 指控。
- 普通 CPU cache 在 monitor context change 时确实清空（`src/main.cpp:55536`）；F07 只针对未覆盖的 Compare retained/ready 数据。
- 普通与 Compare 的 grid layout / hit testing、AI/PSD 编辑壳视觉已共享；F12 不重复提出已经完成的抽取。
- `DocumentSession` 与 `EditSession` 是 alias，不是两个并行 Session。PSD/AI 的 normalized/shadow document 不是第二 edit owner。
- `UiAsyncGate::DeliverIfCurrent` 的 producer 预检与 receiver 最终 currentness 分离本身合理；不能把两次检查之间的时间窗口一律称为允许 stale commit。
- ordinary RAW/ARW guarded legacy、CUDA CPU fallback、普通 PDF Disabled/TransportFailed fallback、unsupported AI/PSD provenance、最后完整帧 retention 都有明确能力/质量/可用性目的。整改其身份和生命周期，不直接删除 fallback。
- `ImageSurface` / `DecodedImage` compatibility、普通 JPG/PNG direct fast path 受到当前 Authority 明确保留；没有证据支持为架构“整齐”强制全面 Surface/IPC/Document 化。
- 安全恢复、身份检查、原子发布、provider 版本化、已有 provenance/hash/锁定校验不在本次“简化删除”范围内。

## 整改边界与顺序

建议分为五个闭环，每个闭环先行为验证、再最小实施，沿当前 Runtime/Service/Session 演进：

1. **数据与系统 ownership：** F01、F02、F13。重做快照语义，统一源身份，退休旧危险写入口但保留迁移恢复。三个问题分别有事务、路径和注册 Authority，不能合成一个全局 Manager。
2. **关闭与结果 ownership：** F04、F05、F06、F14。一个应用完成定义，现有 owner 分别 stop/drain/join，结果 mailbox 在窗口销毁前关闭，锁定实例保留 Session。不要先统一 timeout 或再加 watchdog。
3. **PDF 与 Compare 恢复/缓存正确性：** F03、F07、F08。PDF facade 同步 backend 转换并绑定 opened identity；Compare 自己拥有 display-context 失效。保留现有缓存预算和 quality policy。
4. **业务与 UI 收敛：** F09、F10、F11、F12。移除手工 dirty 镜像依赖，封装 owner 生命周期行为；共用纯展示 helper，继续保留每个模式的业务 owner。不得再用 inc 物理移动来宣称语义完成。
5. **验证证据收口：** F15。复用现有统一入口，把上述确定事件序列放入现有行为测试。文本检查保留在其真实能力范围；当前项目内独立 probe 在修复时可融入既有 transaction/path/host tests，无需建立另一套长期状态系统。

适合直接删除/退休的是旧无条件业务路径等价实现、旧危险 Shell 维护写入口、已经被通用卡片 renderer 覆盖后的重复绘制分支，以及失去当前行为约束意义的历史文本断言。适合合并的是 transport ownership、dirty 展示读取、验证执行入口；适合重构的是 Runtime 行为 API、backend fallback 和子模块 shutdown；确实需要重做的是 immutable Undo snapshot 与跨 owner 的 shutdown 安全协议。整个应用、成熟 decoder/backend 和既有安全措施不需要由此推导出全面重写。

本轮交付为审计报告与项目内复现证据，生产实现尚未修改。
