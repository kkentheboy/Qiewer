# Qiewer 其他生产链路：补丁型技术债修复升级执行方案

> 状态：Proposed Execution Plan / Audit Evidence，2026-10-07。不是 Current Authority、正在执行的 TASK、新 baseline 或 gate。
>
> 核对分支：`codex/stage6-audit-closure`；代码版本：`4d3f8924a7310523610a6df8aca2f7f00d5026f1`。
> 本轮交付为继续审计、项目内独立复现和执行方案，尚未修改生产代码、提交、推送、部署或执行系统集成。

## 1. 本轮范围与参考文件裁决

跳过上一份 `PATCH_TECH_DEBT_AND_ARCHITECTURE_AUDIT_20261007.md` 的 F01–F15，不将其中的问题重复计为新发现。旧问题仍然存在；“跳过”只指本轮不重新审计，不表示已经修复。

本轮检查其他生产链路：设置持久化与多实例合并；切片/动画帧导出；收藏夹跨进程读取/修改；外部编辑器探测和设置窗口交错；3D Worker 响应解析与恢复；Restore 自动优化的实际生产接线、降级与 history revisit；OCR 请求注册；recipe 保存的取消/提交边界；Clipboard/Compression/ExternalEdit 的请求退休；Sequence CPU/GPU 的质量升级。还检查了 RAW 同源 JPG 缓存失效、导航和 thread pool 的若干反例，未将所有检查对象强行列为缺陷。

用户提供的参考文件位于项目外，按用户明确提供的路径只读，没有在项目外写入。文件名是“修订8_生产路径优先版”，正文标题却是“修订6：代码逐条核对版”，列出的 main/PR #59 版本也不是当前核对版本。因此采用其中的生产路径优先、引用闭包、保留失败/取消/关闭职责等注意事项；不采用其旧版本号和未经当前代码复核的整改结论，不自动执行其中的命令。

以下原则直接采纳：

1. 先确认入口、当前 owner、成功/失败/fallback/cancel 路径，再迁移或删除。
2. UI intent、resolved target、presentation 保持三阶段；不新建大 CurrentItemSession。
3. 迁移可暂留无状态 wrapper；禁止第二 writer、永久 no-op replacement 和另一套 generation。
4. 对删除项做普通全仓引用搜索、实际编译/链接和行为验证。“Reference Closure Guard”在本方案中表示工作步骤，不建立新的 gate、冻结清单或长期状态系统。
5. 不把 180ms expanded prefetch 与 340ms held-key settle 合并；没有 retirement terminal event 前不删除 handoff 的反馈恢复机制。
6. Folder scan 的 Error != Empty 已有正确实现，继续保护，不计为新 bug。本轮发现的是另一条收藏夹存储链的 Error == Empty。

## 2. 新发现总览与证据强度

A 表示本轮独立宿主复现，并明确复现层级；B 表示生产代码及调用链确认，尚未完整动态复现用户可见故障；C 表示结构债务。P1 为先修的数据/崩溃风险，P2 为随后处理的恢复、生产接线和维护风险。

| 编号 | 优先级 / 证据 | 新问题 | 裁决 |
| --- | --- | --- | --- |
| N01 | P1 / A | 设置 Encode/Merge 与真正落盘字段表分裂，成功保存仍丢字段，二次保存回滚内存 | 合并既有持久化写入 Authority，补真实磁盘往返 |
| N02 | P1 / A+B | 切片存在性选名后直接写正式目标；动画帧原地覆盖，失败可破坏已有文件 | 收敛到既有 staging/验证/事务发布，区分新文件与明确覆盖，报告部分完成 |
| N03 | P2 / A+B | 收藏夹读取锁竞争/错误/损坏都返回正常空组，UI 接纳；mutation 可覆盖无法读取的旧 store | 区分 Loaded/ValidEmpty/NotFound/Busy/Error，失败保留最后有效状态 |
| N04 | P2 / B | 编辑器探测在 Settings 内完成时，deferred 分支只恢复配置，不续跑或退休 pending launch intent | 合并正常与 deferred 的 completion 收尾，不新增编辑器 owner |
| N05 | P2 / A+B | 3D IPC 拒绝响应后保留未消费 payload；错误恢复依赖字符串；未验证 requestId | 用现有请求身份和结构化错误收口 transport，协议失步后重新建立 worker |
| N06 | P2 / B+C | Restore artifact 只有生产读取没有写入；已有 async authority 未接线；SDK 降级被当成功 rendition 缓存 | 完成既有 owner/service/cache 的真实闭环，区分降级与成功 |
| N07 | P1 / B | 本地 OCR 先启动线程再放进 vector，注册分配失败时局部 joinable thread 析构可 terminate | 修复既有 controller 的启动/登记异常安全，复用云 OCR 的已存在处理模式 |
| N08 | P1 / B+边界模拟 | Recipe generation 检查与实际 commit 分离；过时结果可能已经改盘，却按无副作用 completion 丢弃 | 在既有 save owner 绑定取消与提交的状态转换，承接已提交结果及备份职责 |
| N09 | P2 / A+B | 多条异步链只销毁未投递结果，不退休请求；recipe pending=0 后 queued/post-action 仍残留 | 合并各既有 owner 的 terminal 行为，传输成功不再是唯一收尾条件 |
| N10 | P2 / B | Sequence 把缓存存在当作质量满足，CPU/GPU/worker 多处阻止更高 edge 升级 | 复用既有质量规则贯通入队、执行、上传、显示，旧帧只作可升级 fallback |

这十项按根因归并，均有新的生产入口或故障序列。N02 将两个导出入口合为同一发布旁路；N09 将多个功能合为同一请求退休缺口，不按功能数量重复计数。N09 与旧 F06 的 payload 所有权有关，但本条新增证据是 Busy/queued/post-action 的业务状态无法退休；仅换成 mailbox 并不能自动修复它。N08 不重复旧 F04 watchdog 强制退出问题，关注退出之前的 generation→commit 交错。

## 3. 生产路径清单

下表为本批迁移范围，不声称已给整个仓库生成穷尽 inventory。实施时将具体修改的 callsites、message/command 注册及删除项追加到相应 PR，复用项目既有进度记录。

| Path | 入口 → 当前 Authority / 核心状态 → 执行与结果 | 失败 / fallback / cancel / shutdown 必须保留 | 当前关键 symbols / 测试 |
| --- | --- | --- | --- |
| P-SET | Settings 确认、排序/目录偏好、debounce → `SettingsPersistenceStore` merge snapshot → 临时 INI + atomic replace | 命名锁失败不得冒充成功；保留未知字段、DPAPI、shortcut group 原子合并、window placement 独立持久化 | `EncodeSettingsIni`、`MergeSettings`、`Save`；`tools/tests/test_settings_persistence.cpp` |
| P-SPLIT | Split 确认 → `SplitSession` geometry + Viewer intent → worker 编码 → `HandleSplitExportReady` | 一像素安全内缩、WYSIWYG、格式/alpha、取消和已发布文件归属；不完整批次不得触发删原图 | `ConfirmSplitExport`、`BuildSplitOutputPath`、`EncodeImageToFile`；`tools/test_split_mode_contract.py`、`tools/tests/test_split_geometry.cpp` |
| P-GROUP | 启动/activation/添加/取消固定 → 跨进程 store；`TemporaryGroupRuntime` UI projection → Load/Update | 8ms 有界锁、最新磁盘状态上 mutation、不可用文件 fallback、失败保留 last known；revision 不由 worker 自创 | `LoadTemporaryGroupState`、`UpdateTemporaryGroupState`、`ReloadTemporaryGroupState`；`tools/tests/test_temporary_group_runtime.cpp` |
| P-EXT | 点击外部编辑 → UI pending intent / detector executor → 配置合并 → 当前性验证 → 启动 | 用户选定 executable 优先；取消/导航/改内容须退休旧 intent；Settings 确认与取消均完成 detection 收尾 | `RequestExternalEditorLaunch`、`HandleEditorsDetected`、`ApplyDeferredEditorDetection`、`LaunchExternalEditorAfterDetection` |
| P-3D | Advanced 3D prepare/stage/activate/environment → `AdvancedPreviewHost` path/generation → client IPC → frame commit | worker 不成为 Session owner；正常模型错误、旧完整帧、crash/relaunch、lease 和真实资源关闭 | `ModelWorkerClient`、`ModelWorkerPreviewBridge`；`external/QiewerAdvancedPreview/tests/model_worker_tests.cpp`、host crash/soak tests |
| P-RESTORE | 启用/滑杆/Undo/Redo/preview miss → `EditWorkspaceRuntime` / DocumentSession → composition-owned service → rendition/artifact | immutable OriginalPreview、实际用户 intent、history semantics、source revision、取消、SDK unavailable source retention | `EnsureEditorAutoOptimizePlan`、`RefreshEditSessionPreview`、`RenderEditSession`、`BuildAutoOptimizeComponents`；edit workspace/history、Restore targeted tests |
| P-OCR | 普通图/PDF 页面 OCR → `OcrController` request epoch → local WinRT / Tencent → completion | 每请求 cancel、旧 callback 不清新 Busy、临时文件 cleanup、真实 engine/config、所有已启动线程回收 | `OcrController::Start/Cancel`、`TencentOcrClient::recognizeGeneral`；`tools/tests/test_ocr.cpp` |
| P-FRAME-EXPORT | 动画当前帧 → 用户 Save dialog → 帧像素 snapshot → PNG encoder / publication | 用户明确覆盖意图、已有目标身份、失败保留旧文件、metadata/颜色；不改变内嵌动画播放 | `ExportCurrentAnimationFrame`、`EncodeImageToFile`、`FileCommitTransaction` |
| P-RECIPE-SAVE | EditSession/toolbar recipe → `RecipeSaveRuntime` submission/token → render/staging/verify → commit → completion/post-action | 尚未提交取消、提交中完成职责、源身份、backup、Undo、drain action、线程 shutdown；不能因 UI 过时跳过真实磁盘结果 | `SaveRenderedRecipeResult`、`SaveImageOverPath`、`HandleRecipeSaveReady`；`tools/tests/test_recipe_save_runtime.cpp`、`tools/tests/test_file_commit_transaction.cpp` |
| P-ASYNC-RETIRE | Copy/Paste/Compression/WebP preparation/return probe → 各既有 request generation + Busy/overlay → worker → terminal → UI projection | success/error/cancel/stale/post failure/window close 都退休 exact request；旧请求不清新 Busy；输出只清本请求持有者 | clipboard fragment、Compression/ExternalEdit integration、`UiPayloadMailbox`、UI async tests |
| P-SEQUENCE-QUALITY | Sequence enter/play/step/resize → `SequenceSession` / cache quality → prefetch worker → CPU/GPU → frame display | 嵌入动画独立路径、低质量临时呈现、budget、时钟、buffer、完整帧保留、GPU device-loss；质量升级不得制造全量重复 decode | `QueueSequencePrefetch`、`QueuePriorityPrefetch`、`UploadSequenceFrameToGpu`、`TryShowSequenceFrame`、`PrefetchQualitySatisfies` |

当前不能删除：整个 `EncodeImageToFile`、跨进程锁、fallback pixels、外部 editor picker、正常 3D backend error handling、Restore SDK adapter、local/cloud OCR 任一引擎。它们都仍承载生产职责。

## 4. 各项代码证据、事件序列和实施步骤

### N01：设置持久化存在四份规则，其中落盘表已经落后

**代码证据。** `src/settings_persistence.cpp:349-354,389-390,403` 能读九个字段；430–440、469 行能编码；482–485、508 行参与 merge。但是 `Save` 的 43 项 `fields`（670 行附近）没有写入以下九项：

- `Viewing.ThumbnailSidebarExpanded`、`ThumbnailSidebarWidth`、`ThumbnailSortMode`。
- `Viewing.ThumbnailRecentFolders`、`ThumbnailFrequentFolders`、`ThumbnailFavoriteFolders`。
- `Viewing.BrowseSortMode`、`Interaction.WheelBehavior`、`OCR.Engine`。

732 行仍把 `settings` 和 merge snapshot 更新成“成功保存”的值。下一次保存时，这些字段相对 snapshot 已经没变，`MergeSettings` 又从 disk 起步，于是把内存也还原成旧磁盘/default 值。

**真实复现。** 直接编译生产 Store、file association helper、atomic writer，全部路径显式指定到项目内；假 OCR 配置不含任何凭据。输出：

```text
SETTINGS_SAVED=1 wheel=2/0 ocr=1/0 browse=2/0 sidebarWidth=333/280 recent=0
SETTINGS_SECOND_SAVE=1 wheel_in_memory=0 ocr_in_memory=0
```

当前 `tools/tests/test_settings_persistence.cpp` 同样从当前源码重新编译并执行，exit 0。它覆盖基础字段、DPAPI、快捷键、未知字段和多实例 merge，但没有覆盖上述新增字段真正落盘。

**执行。**

1. 先在现有测试中加入九字段的 Save→新 Store Load→无关第二 Save→再次 Load；包含已有磁盘旧值和首次创建两种情况。
2. 先最小修复缺写，避免当前数据继续丢失；随后让 Store 从 `EncodeSettingsIni` 的有效 section/key 集合写入其负责的字段，移除独立手写 `fields`，不新增第五份 schema 白名单。
3. 保留快捷键完整 group 的特殊合并/写入语义、未知 key、DPAPI、单独 window placement，不可简单 Serialize 整文件覆盖所有内容。
4. 只有真实发布成功后推进 effective settings 与 merge snapshot；失败保留未保存的当前值，并沿既有反馈/重试入口报告失败。
5. 用同一测试追加两实例修改不同字段、同字段冲突的既定 last-writer/merge 语义；不增加 hash 或冻结 schema gate。

**完成标准。** 九字段往返与无关二次保存都保持用户值；未知/安全字段/shortcut 保留；UI 选择的 OCR 引擎重启后仍一致。仅 Encode→Decode 内存 round-trip 不够。

### N02：切片导出绕过了已有安全的“新文件发布”路径

**代码证据。** `src/split_ui.inc:899-909` 先 `exists` 选名，遇到错误或 suffix 上限也仍返回 candidate。1001–1005 行随后对这个正式 path 调 `EncodeImageToFile`，失败直接 `DeleteFileW(outputPath)`。`src/main.cpp:45176` 的 WIC stream 用 `GENERIC_WRITE` 打开目标。

同仓已有正确 publication replacement：`src/main.cpp:47820` 开始的 `SaveImageToChosenPath` 使用 sibling staging、重新解码验证和非替换发布，并明确禁止按目标名字 DeleteFile。此次发现是切片生产路径没有承接该规则。这里仅认可该 helper 的发布方式，不宣称它的取消/生命周期也已完整，后文 N08 会单独处理。

同一根因的另一个入口是 `src/main.cpp:21879-21906` 的 `ExportCurrentAnimationFrame`：Save dialog 使用 `OFN_OVERWRITEPROMPT`，随后把选中的正式 path 直接交给 `EncodeImageToFile`。用户同意覆盖不等于同意编码失败时破坏旧文件；WIC 打开已截断后，后续 Write/encoder Commit/metadata 失败没有 staging 或恢复路径。没有完整 GUI 动态注入，不声称本轮已制造动画导出失败。

**真实复现层级。** 项目内宿主模拟名字未占用→外部写入方创建 sentinel→使用当前编码器相同的 WIC 打开/写入调用，输出 `EXPORT_NAME_FREE=1 WIC_HR=0 final=X`；第三方内容被覆盖。本轮没有执行完整 Split GUI 或完整 encoder。源代码证实其采用此调用方式；失败清理误删与极限命名尚未动态注入。

**执行。**

1. 把正式文件名视为候选，使用现有 sibling staging / `FileCommitTransaction::PublishNew`；collision 必须返回明确结果，按既定命名策略重新选名或报告，不覆盖碰撞者。
2. 抽取或扩展既有保存 service 的非 UI publication helper，让切片复用；保留切片自己的 container/quality/density/alpha 规则，不能直接套一个改变产品行为的默认 quality。
3. 只删除本请求确实创建并仍持有的 staging；不会因为编码失败删除正式候选名。
4. 明确批量结果：全部成功、部分成功、取消、失败，携带已发布路径与失败位置。保留已成功文件并报告部分完成，避免现在失败只显示一个消息、已生成文件却不透明。
5. 只有所有预期切片完整发布、验证通过且用户选择现有“删除并跳转”时，才继续原图 recycle；部分完成/取消不得走该动作。
6. 动画帧同样先 sibling staging、重新解码验证；不存在的目标用 PublishNew，用户明确选择的既有目标用既有受身份保护的 replacement。不能把允许覆盖入口改成永远拒绝覆盖，也不能只加一次确认框继续原地编码。dialog 后目标被外部换掉时重新确认或明确失败。

**验证。** 使用真实 PNG/JPEG 等受影响样本检查尺寸、颜色/alpha 和一像素内缩；注入选名后占用、N 张中第 K 张失败、编码中取消、只读/锁定目标、命名耗尽。保留第三方 sentinel；只产生完整可解码文件；重试不会静默覆盖先前结果。动画帧再覆盖已有 sentinel，注入编码和 Commit 失败，旧文件内容/身份保持；成功时帧索引、alpha/颜色及 metadata 与选中帧一致。

### N03：收藏夹 store 的 Error/Busy 被压缩成空状态

**代码证据。** `src/temporary_group.cpp:250-266` 对 open/size/read/parse 失败返回默认 state，`LoadTemporaryGroupState:287-293` 锁竞争也返回 `{}`。`src/main.cpp:14232-14271` 把不同 revision 的返回值 commit 到 Runtime；当前有效组 revision 非零时，Busy 的 revision 0 会被接受，UI 被清空。303 行的 mutation 从同一无状态 Load 起步，再保存成功，因此读取旧文件失败也可以发布“新组”。

**真实复现。** 编译当前 `temporary_group.cpp`，仅在宿主将 known-folder API 与 mutex 名重定向到独立项目 fixture/独立测试命名对象，不接触用户真实 store：

```text
GROUP_INIT=1 CONTENTION_ITEMS=0 CONTENTION_REV=0 HEALTHY_ITEMS=1
GROUP_CORRUPT_MUTATION_SUCCESS=1 RESULT_ITEMS=1
```

这分别证明有数据时锁竞争与空组无法区分，以及损坏的已存在 store 被 mutation 当空基底覆盖。没有声称完整 UI 已复现，也没有使用真实用户收藏夹。

**执行。**

1. 在现有 store 返回类型中区分 Loaded（含有效空）、NotFound、Busy、ReadError、Unsupported/Corrupt；只有 NotFound 可以按既定首次创建语义从空开始。
2. `ReloadTemporaryGroupState` 在 Busy/Error 时保留 last known UI 和 fallback，不 commit revision 0；按既有 activation/显式刷新事件重新读取，不能用新增轮询 timer 掩盖错误。
3. mutation 在读失败时返回失败，保留原始文件；不要把“不认识的新格式”写成旧版格式。
4. 保留跨进程锁下 reload→mutation→publish，8ms 有界等待与现有原子 writer。不要增加独立 GroupManager、长期重试队列或另一份磁盘 mirror。
5. 测试路径与 mutex 注入收敛到现有测试支持；审计宿主的宏重定向只用于复现，不带入 production。

**完成标准。** Busy/拒绝访问/损坏/future version 均不清空 UI、不覆盖旧文件；合法空组可以正常清空；两个实例 mutation 不丢彼此修改。

### N04：deferred editor detection 没有闭合用户 launch intent

**代码证据。** `src/main.cpp:54199` 保存 `pendingExternalEditRequestPath_`；`HandleEditorsDetected:53959-53961` 在 Settings 打开时只保存 detected 并 return。普通分支 53965–53969 会取出 pending intent、校验当前源并 launch；`ApplyDeferredEditorDetection:53918-53923` 却仅更新配置。`OpenSettings:32090` 调这个 deferred helper 后没有 replay/retire pending intent。

Settings 入口在普通/Sequence 模式可用（17995、19523–19526）；它不因 detector pending 而被禁止。残留 intent 还会影响 `CanBecomeExternalCompareSession`（49658–49659）等资格判断。

**触发序列。** 当前编辑器无效→点击外部编辑→异步检测开始→打开 Settings→检测完成被 deferred→关闭 Settings。配置可能已经修好，但用户已接受的 launch 没有执行也没有明确取消，pending path 继续存在。代码链确认；本轮没有扫描真实已安装编辑器或启动外部应用。

**执行。**

1. 在现有 integration 中提取一个 completion 收尾入口，正常和 deferred 两条路径都调用；它合并配置，再消费或退休原 UI intent。
2. 保持 UI intent 在 ViewerApp，detector 只返回 data。用已有源 generation、content revision、已捕获身份来绑定 intent，不能仅凭 A→B→A 后路径相同就恢复早已失效的操作。
3. Settings 的确认/取消都完成 deferred 收尾；用户选定 executable 优先于 detector，失效 intent 不打开 picker、不启动应用，且必须清理 pending/overlay。
4. 若未来产品需要取消 launch，应明确退休 intent，不通过阻止打开 Settings 回避这条生产路径。

**验证。** 用可控 detector 和 fake launcher 驱动上述事件，不真实启动 editor：Settings 确认/取消、导航 A→B→A、同源编辑、检测失败、picker 取消；每个 intent 至多一次 terminal 行为，之后 Compare eligibility 恢复。

### N05：3D RPC 缺少请求相关性与协议损坏退休

**代码证据。** `src/ipc/model_worker_client_win.h:336-420` 两个 reader 只核 generation，未核 requestId。Worker 已回填 requestId（`external/QiewerAdvancedPreview/tools/model_worker.cpp:608-613,649-654`）。某些 envelope/type/size 校验只读 header 就 return；60–65、68–79、96–104 行只有 `PipeWasBroken(error)` 才 reset。455 行 helper 根据错误字符串识别 pipe，协议损坏不会命中。

**真实复现层级。** 独立匿名 pipe 调用当前 header 中真正的 `ReadResultLocked`，审计编译仅开放 private 访问；未启动真实 3D worker、未创建 GPU：

```text
MODEL_WRONG_REQUEST_ID_ACCEPTED=1
MODEL_STALE_ACCEPTED=0 UNREAD_AFTER_REJECT=56 NEXT_VALID_ACCEPTED=0
```

证明 reader 接受不同 requestId，以及拒绝旧 envelope 后残留字节令下一条合法响应解析失败。正常客户端同一 ioMutex 串行 request 是已有防护；这里不声称正常 FIFO 响应必然错配，而是错误边界无法恢复。

**执行。**

1. 将已有 NextRequestId 的值传到 reader，验证 requestId、generation、type；不新增另一套请求身份或 Worker business generation。
2. 将结果分为成功、已完整消费的 backend/domain failure、transport failure、protocol corruption。替代用错误文本决定资源生命周期的 `PipeWasBroken` 分类；文本继续用于诊断。
3. protocol corruption / 不完整响应关闭当前 channel、退休其 resources 并 reset 现有 client；后续请求沿已有 EnsureWorker 重启。正常模型 LoadFailed 且 envelope/payload 完整时不必强杀 worker。
4. 不试图按 untrusted payloadSize 无限 drain 或继续猜下一帧边界；保留已有大小/stride/format/lease 校验。只关闭可证明为本客户端持有的 transferred handle，不盲目 CloseHandle 任意 wire 数字。
5. fake responder 覆盖 Result 和 Surface 两种 reader；真实独立 host 再验证下一次 Load/Environment 恢复、上一完整呈现保留、资源不串 epoch。

**完成标准。** 错 requestId 不提交；损坏响应后下一请求可从新 channel 成功；正常模型错误可恢复；旧 lease 不进入新 worker。沿现有 model3d scope 的交付 Soak 验证，不新建 gate。

### N06：Restore cache/async 边界是已建结构，生产接线尚未闭合

**代码证据。** `src/main.cpp:43410-43432` 有 immutable artifact Find 分支；43509 行把 `plan.restoreArtifact` 放入 state。`src/auto_optimize_restore_adapter.cpp:274-304` 生成 plan/components，却没有 Store/ref 写入。生产范围全仓搜索只有 `restore_artifact_cache.cpp` 的 Store 定义和 main 的 Find，Store 调用出现在单元测试。`EditWorkspaceRuntime::BeginRestoreRequest/CanCommitRestore` 也仅在 runtime 实现和单测使用，未在生产 renderer 接线。

实际 GUI preview cache miss 直接调用 `RenderEditSession`（main 43430），后者调用 `ApplyAutoOptimizeSplit`（`src/edit_session.cpp:802-806`）再执行 SDK。现有普通 CPU/GPU preview cache 能避免部分重复计算；不能声称每次 Undo 都重跑。确定缺口是 artifact 层从未投入生产，miss 后的 heavy work 仍处在 UI 调用链，没有本轮延迟测量。

恢复问题：adapter 290–294 行在 SDK Unavailable/Failed 时返回 exact source clones 和 true；Apply 层不透传完整 execution status，main 43440 附近把所得 preview 当成功缓存。SDK 后来恢复时，同 preview key 仍可保留降级像素。source retention 本身正确，问题是状态被抹平，无法区分成功、降级和可重试。

**执行。**

1. 首先定义既有渲染返回值的 execution status、components、diagnostics、source/request 绑定；复用 `RestoreSdkRunStatus`，不新增另一套成功标志或 cache owner。
2. composition 仍持有 `RestoreExecutionService` 和 `RestoreArtifactCache`，EditWorkspace/Session 持有业务决策。执行成功才以现有 source revision、engine、input color contract 和参数语义存 canonical artifact，并把 ref 带回现有状态提交边界。不能仅在 ViewerApp 随手加一次 Store 而保留其余旁路。
3. 将 expensive cache miss 适配到 existing EditWorkspace preview/Restore request 生命周期；Begin/Cancel/CanCommit 的 sourceRevision 必须按真实 Session/source 含义核对，不能盲用当前与 recipe revision 相比的未接线 API。generation 仍由原 Runtime 管理。
4. 命中 artifact 时纯 compose；miss 可 recompute；UI 保留完整旧 frame，结果提交验证 source/revision/context/currentness。SDK 失败仍保留 source，不把降级结果登记为 canonical 成功 artifact。
5. 降级 preview 携带明确状态；重试由显式用户操作或既有恢复事件触发，避免新增自愈 timer。后续 save 也必须知道处理状态，不能继续默认为“优化成功”。
6. 保持 diagnostics/runtime artifact id 不影响 history equivalence、dirty 和 render semantic key；不建立永久内容 hash、固定 baseline 或另一套 Restore whitelist。

**验证。** 在现有 edit workspace/history 与 Restore targeted tests 中加入完整入口→执行→artifact→Undo/Redo→evict→recompute；fake SDK 注入 Unavailable→Success、Cancelled、delay、A→B→A。用受影响真实图像验证正式 SDK 输出、alpha/color、预览与 full-quality save；测量 cache miss 的 UI 响应及 SDK 执行次数。本轮没有运行 SDK，也未证明像素已经不稳定。

### N07：本地 OCR 的线程启动登记不具备异常安全

**代码证据。** `src/ocr/ocr_controller.cpp:167-182` 在 try 内先创建局部 `LocalWorkerRecord` 并启动 thread，再 `localWorkers_.push_back`。push 分配失败时 stack unwind 会先析构局部 joinable thread，按 C++ 语义 terminate，外层 catch 来不及正常返回 Failed。线程已经自然完成也仍是 joinable。与此相对，`src/ocr/tencent_ocr_client.cpp:604-618` 在登记失败时取消并 join pending worker。

**执行。**

1. 在现有 controller 中先准备/登记可回滚的 worker storage，再启动；或让局部 owning record 在任意登记失败时 cancel+join。不是单靠 reserve 一个经验容量。
2. 所有 allocations 和 thread construction 的异常路径都恢复 Busy/State/currentCancel；保证已启动线程持有的 callback/controller/context 在 join 前有效。
3. terminal completion/done 标记在异常时也能收尾；不要通过吞掉 callback 异常把 temp cleanup 当作已经完成。
4. 保留每请求 cancel flag、requestEpoch 和旧 callback cleanup，不合并 local/cloud 引擎，不用 detach 绕过 join。

**验证。** 向现有 OCR 本地执行 adapter 注入无网络、可控 finite worker，在启动前 allocation、启动失败、登记失败、completion exception、cancel→new request 四处做故障注入；应返回明确失败或安全结束，不 terminate，不留下 Busy。当前代码缺口经主 Agent 复核，本轮未实际耗尽内存或启动 OCR。

### N08：Recipe 取消检查没有与不可逆提交形成同一个状态边界

**代码证据。** `src/main.cpp:45457-45464` 在调用 `ReplaceOriginalFile` 前检查 shouldCancel；47859–47867 行在 `PublishNew` 前也检查一次。真正的 `FileCommitTransaction::ReplaceSource:245-305` 校验 source identity 和 fallback 重试，但不承接 recipe token；检查通过之后、操作进入之前，UI 仍可 supersede/cancel 原 generation。检查再多次也不能定义谁先取得提交权。

窗口关闭选择“取消尚未完成的保存”（main 10167–10189）会失效 generation token 并继续 shutdown。另一方面，`HandleRecipeSaveReady:48424-48430` 假设所有 obsolete jobs “leave no final output”，遇到 superseded completion 就 return；已提交的旧 revision 可能因此跳过 Undo/backup/post-action 的后续处理。worker 单线程串行执行不能阻止 UI 在线程外提交新 generation。

**已有保护与边界。** source identity 校验、备份和 `activeFileCommitCount_` 都应保留。watchdog 也确实观察这个计数（57237–57259），不能宣称完全没有提交保护；旧 F04 处理的是 watchdog 最终强制退出。本条关注取消/提交状态语义。新文件路径还有 `main:48380-48387` 的提交后取消补偿，这是有效防护，但源文件替换没有对称补偿；该 DeleteFileW 按名字清理也应复核是否仍持有自己发布的输出，不能删除被外部换掉的新文件。

**边界模拟。** 宿主按当前生产的组合次序调用实际 Runtime token 与实际 `ReplaceSource`，只写项目独立 fixture，输出：

```text
RECIPE_COMMIT_BOUNDARY precheck_passed=1 cancelled=1 committed=1 final=STALE_RESULT
```

证明 token 已失效仍能通过现有文件提交 API 改盘；宿主刻意把取消插入 pre-check 与 commit 之间，不是完整 GUI/shutdown 竞态复现。需要实施阶段的 barrier 驱动真实保存入口确认可达性、备份后果和提示行为。

**执行。**

1. 在现有 `RecipeSaveRuntime`/submission 中明确 Queued→Rendering→ReadyToCommit→Committing→Committed/Failed/Cancelled 的最小必要状态，不再建立第二 save manager。UI cancel/supersede 与进入 Committing 必须协调：取消先取得结果则不提交；提交先取得结果则由 owner 承接不可撤销的结果。
2. 这是一项 request 生命周期修复，不是新增 release gate。低层 FileCommitTransaction 仍负责身份/文件发布；应用层负责 exact source/revision 的提交权，不能让通用文件工具反向拥有 UI/Session。
3. 已提交结果即使 UI 不再显示该源，也要完成必要 backup/Undo/accounting；可以拒绝更新当前 UI，但不能把真实文件副作用当成没有发生。post-action 继续核其独立 authority，不执行过时的外部启动/删除。
4. shutdown 对尚未提交者立即取消；已取得提交权者保留完成/安全恢复职责，并沿已有关闭路径与提示区分“取消成功”和“已经提交”。不得在 UI 上无界 join codec，也不得用再加 sleep/stat 或强杀进程替代职责。
5. 若撤销新文件 publication，仅在确认本请求仍拥有同一输出对象时清理；源文件替换的恢复依照现有安全 backup/Undo 规则，不能盲目覆盖后来第三方修改。旧 F01 的备份问题是实施依赖，不在本批宣称已经解决。

**验证。** 在现有 recipe/file transaction 行为测试和可控保存入口注入 barrier：编码前取消、验证后提交前取消、Committing 之后取消、新 revision supersede、源外部修改、new output 被换掉、窗口关闭、completion stale。观察磁盘、backup、pending、queued、post-action，必须有唯一 terminal 结果。当前 `test_recipe_save_runtime.cpp` 重新编译执行 PASS，但只覆盖逻辑 supersede/accounting，没有真正 commit 交错。

### N09：结果销毁与业务请求退休是两回事，多条链只完成了前者

**代码证据。** 以下分支均经过主 Agent 复核，按同一故障模型合并：

| 入口 | terminal 缺口 | 已有反证/限定 |
| --- | --- | --- |
| Clipboard Copy | `src/viewer_app_clipboard.inc:224-227,253-255` 取消或 failed-post 时不投递；281 行依赖 handler 清 Busy | `main:46702-46703` 的 ResetEditSession 会清理；普通导航多处调用它，因此不能断言普通导航一定永久 Busy。loadGeneration-only 取消和 failed-post 需分别验证 |
| Clipboard Paste | `main:20040-20042` failed-post 后仅销毁 result；20055–20058 才清 Busy/pending/lease | monitor restart 在 55515–55520 已显式清理；不把这条正常取消路径误报成无清理 |
| Compression custom/quick | `main:53236,53599-53600` failed-post 没有业务退休；53612–53635 才清 Busy/overlay | CancelCompression 和 stale handler 有清理；缺口是未到达 handler 的当前请求，不是所有取消都错 |
| ExternalEdit WebP preparation | `main:54097-54102` 取消/failed-post 仅按输出 path 清文件，54120 才清 Busy/lease | 保留源身份/内容/currentness 验证；不能为了完成操作删除取消保护 |
| ExternalEdit return probe | `main:54275-54284` 取消/failed-post 没有 probe terminal；54294 清 Busy | 新 editor 和 shutdown 有清理；仅 failed-post 后仍存活的 current probe 会持续阻止重新探测 |
| Recipe save | `main:48010-48015` failed-post 只调用 `AccountUndeliveredCompletion`；`recipe_save_runtime.h:252-269` 只减 count，不退休 source maps/actions | 正常 AccountCompletion、shutdown cancellation 已承接部分职责；不应从 worker 无锁访问 UI-owned maps 来“补一次 erase” |

**真实复现。** 当前 `RecipeSaveRuntime` 独立宿主 Begin→Enqueue→Take→attach post-action→AccountUndeliveredCompletion：

```text
RECIPE_UNDELIVERED pending=0 queued=1 revision=1 post_action=1
```

此后 HasPending 为 false，HasQueuedSource/IsRevisionQueued/PendingPostActionAuthority 仍为 true。这些并非 fixture 伪造的结果，而是实际 public API 返回。Clipboard/Compression/ExternalEdit 本轮仅做调用链分析，未注入真实窗口消息队列失败。

**执行。**

1. 每个现有 owner 用自己的 request identity 表达唯一 terminal：Success/Failed/Cancelled/Retired/Undelivered。复用现有 Runtime/controller 和 UiAsyncTicket；不新增跨功能 GlobalAsyncManager。
2. payload 用现有 `UiPayloadMailbox` 等可回收传输承接；业务终结也要有独立、可同步的 owner 记录，不能仍把唯一 cleanup 放在成功投递的 handler。需要 UI 投影时用已有 completion/service wake 和下一动作的状态读取收口，不新增 watchdog/self-heal timer。
3. generation invalidation 先退休 exact request，再让 worker cooperative cancel；旧 completion 不得清新 Busy。失败清理只处理本请求仍持有的 staging/output/lease。所有 terminal 路径 count 恰好减一次。
4. Recipe 的 source maps/post-action 仍遵守 UI/Runtime 同步边界，采用既有 owner 可消费的 completion 记录或 thread-safe terminal API；不得简单在 failed-post worker 里调用现有非线程安全 AccountCompletion。
5. 常规 decoder/backend 失败继续反馈用户；导航退休旧操作可安静结束。完成语义测试后移除分散的临时 bool cleanup，保留必要 currentness 检查。

**验证。** fake PostMessage/可控 worker 驱动 success、decode error、cancel、stale、failed-post、post 成功后 window close、新请求开始后旧结果到达。检查 payload 释放与业务退休两个维度；Busy/lease/count/queued/action 全部正确，下一次 Copy/Paste/Compression/return probe 可以正常启动。泛型 mailbox 单测 PASS 不能代替真实入口接线。

### N10：Sequence 的缓存质量规则在不同层发生分裂

**代码证据。** `src/main.cpp:39278-39284` 的 SequenceProxyEdge 随 viewport 变化；`QueueSequencePrefetch:39928-39932` 与 `QueuePriorityPrefetch:39950-39960` 却只看 CPU/GPU 是否存在。39895 行的 AllFramesResident 提前 return 也不核当前需求质量；39411–39418 行仅按 ready/failed 数量形成该状态。

`TryShowSequenceFrame:40095-40108` 直接接纳 CPU；GPU-only 40013–40053 核 identity/尺寸但没有 requested edge；`UploadSequenceFrameToGpu:22364-22368` 复用已有 bitmap，批量上传 22411–22412 直接跳过已有 entry。主 Agent 进一步复核了 worker：`main:58372-58389` 虽有 displayProxy edge 判断，却排除了 `request.sequenceProxy`，所以仅修入队也会在执行层被缓存短路。

已有 `ImageCacheRuntime::PrefetchQualitySatisfies`（`src/image_cache_runtime.h:710-716`）负责 in-flight 请求质量；普通预取 `main:59024-59032` 对某些非 sequence proxy 会核 edge。它们提供既有规则基础，但不能盲目把实际图像 width 当作该 helper 中“0 表示 native”的请求值。GPU entry 也必须足够表达实际 native/proxy/source dimensions，避免新建第二身份和质量 whitelist。

**触发模型。** 在较小窗口先缓存/上传低 edge sequence proxy→放大 viewport 使需求升高→重新 prefetch/step/display。缓存存在令入队或 worker return；已有低质量 GPU 又阻止更高 CPU image 替换。低质量图可以暂时显示，但不能永久满足更高需求。本轮代码链已确认，未执行 GUI 或测量放大后视觉。

**执行。**

1. 在现有 ImageCacheRuntime/Sequence policy 收敛一个带 actual native/proxy/source size 的“是否满足当前需求”判断，调用方不再各自拼 cachedSatisfies。原图本来小于 requested edge 时应视为足够，避免无限升级。
2. 同时迁移入队、worker cachedRequest 分支、GPU ready/residency、上传复用和当前帧显示。AllFramesResident 区分“可播放驻留”与“当前质量已满足”；现有 budget/保护窗口继续有效。
3. 已有低质量帧保持可播放 fallback，但请求更高质量的 exact path/context；高质量 CPU ready 后允许替换旧 GPU bitmap，ready count 不重复加，旧 GPU 安全释放。
4. viewport 变化通过已有 settle/resume 触发升级；不加全局质量 generation、周期全量 decode 或另一个 cache。嵌入 GIF/WebP 已解码帧路径继续复用，不强行走文件 Sequence 预取。
5. 如果某些播放状态有明确性能限制，可由现有 policy 降低当次 requested quality，并在停播/step/settle 后恢复；不能用“缓存有数据”隐式代替这种产品决策。

**验证。** 在现有 image cache/Sequence 行为测试中构建低 edge CPU-only、GPU-only、双层；升级为高 edge、再缩小、native 原图尺寸不足、同源变更、budget eviction、GPU loss。实际 Windows GUI 用真实序列图像验证 window resize/播放/拖动/停播，记录解码次数、峰值内存和 frame latency；只新增真正必要的测试，不冻结帧数或 symbol 文本。

## 5. 执行批次与升级顺序

每个批次先覆盖能复现的事件序列，再修改相关 owner。文档/注释与 Authority 更新跟实际代码变化同步，不能先将计划写成“已实现”。

| 批次 | 工作范围 | 先后关系 | 验收与退出条件 |
| --- | --- | --- | --- |
| E0 | 核对实施当时的 HEAD 与当前 Authority；补充受影响入口/引用闭包 | 所有实施之前；本文件版本号只标证据来源 | 明确当前 owner、成功/失败/取消承接，无新的全仓 gate |
| E1 | N01 设置落盘；N02 切片/动画帧事务发布；N07 OCR 登记异常安全；N08 保存取消/提交边界 | 分成可独立评审的小项，先数据/崩溃止损；N08 与旧备份/关闭问题记录依赖 | 磁盘往返、第二保存、外部 claim、编码失败原目标保持、partial、线程异常、commit 交错通过 |
| E2 | N03 收藏夹结果类型；N04 deferred intent；N09 async terminal | 不依赖大 UI 重构；N09 先 recipe terminal，再逐个迁移其他入口 | Busy/Error 不清空/覆盖；intent 恰好 terminal；count/queued/lease/actions 退休且旧结果不清新请求 |
| E3 | N05 3D RPC correlation/坏 channel retirement；N10 Sequence 质量贯通 | 复用既有 worker/cache/controller；各自交付，不同时换解码框架 | fake 故障 + targeted Windows host/build；低质量→升级→替换，budget/播放/设备恢复；需要的既有交付 Soak |
| E4 | N06 Restore 真实接线、typed execution status、异步 miss、artifact revisit | 分阶段：先状态贯通，再生产 Store/currentness，再 offload 与 cache semantics | SDK unavailable→recovered、cancel/ABA、history/render/dirty、真实样本、测量通过 |
| E5 | 下节候选模型故障注入与回查；移除已被 replacement 承接的旧实现 | 确定 replacement 行为后删除 | 引用闭包、build/link、行为验证，不凭文件行数宣布“架构清洁” |

旧 F01–F15 不进入本批新增发现。实施时若某个修改直接触碰旧问题，应在原问题记录里处理依赖：例如 N02 可复用 PublishNew，不必为了它同时重写 Undo；N06 offload 需要保持已有结果/关闭安全边界，不能引入另一套 detached 生命周期。旧数据安全问题不得因本批“跳过”而被当作已消失。

实施文件边界与文档同步按下面的最小范围安排；开工时仍以 `docs/README.md` 的 Current Authority 为准：

| 范围 | 主要既有实现落点 | 发生架构行为变化时同步的 Current docs |
| --- | --- | --- |
| N01/N03 | SettingsPersistenceStore、TemporaryGroup store/runtime、对应现有 tests | Ownership；若读结果/跨进程规则变化再更新 Resource & Async / Process |
| N02/N08 | FileCommitTransaction / 既有保存 helper、RecipeSaveRuntime、导出 callsites | Ownership、Resource & Async、DocumentModel；数据/颜色变化才改 Data & Color |
| N04/N07/N09 | 既有 editor integration、OCR controller、各 request owner/mailbox | Ownership、Resource & Async；不让 service 拥有 intent/history |
| N05 | 现有 ModelWorkerClient / bridge / host | ProcessBoundary、Resource & Async；generation/lease 的原 authority 保持 |
| N06 | Restore service/adapter/cache、EditWorkspace、DocumentSession、preview callsites | DocumentModel、Ownership、Resource & Async、Data & Color |
| N10 | ImageCacheRuntime、SequenceSession/policy、生产 caller | Resource & Async、Ownership；native/proxy 数据含义变化同步 Data & Color |

按已有 TASK 顺序和工作分支推进；本方案不授权直接在 main 修改，也不宣称覆盖或完成当前 TASK。若后续整改需要跨已有 TASK 依赖，应先将具体范围归入现有工作记录，避免第二套永久台账。新增 production 文件超过项目要求的 2–3 个时，先确认目录和唯一 owner；拆出小 helper 不等于引入新 subsystem。

## 6. 删除与迁移闭包

拟退休的是职责已由既有 replacement 覆盖的实现，不是能力：

| 旧节点 | replacement | 删除前必须确认 |
| --- | --- | --- |
| Store 内独立 `fields` 表 | `EncodeSettingsIni` 的实际有效字段 + 已有特殊 group 写入 | 所有 owned fields 实盘往返；unknown/DPAPI/shortcuts 不受损 |
| 切片直接写正式目标及按名字删除失败目标 | existing staging + verify + non-replacing publication | 全部切片输出入口、失败/取消/碰撞/partial 清理已迁移 |
| 动画帧原地覆盖正式目标 | 同一 publication service 的明确覆盖 / 非替换发布两种行为 | dialog 意图、目标身份、编码失败保留、帧颜色/alpha 已承接 |
| 收藏夹无结果状态的 Load 返回 | 同一 store 的 typed read result | 所有 startup/activation/mutation/cache writer caller 都处理 Busy/Error；不能用临时 `value_or(empty)` 留旁路 |
| detection 正常/deferred 的两份收尾 | 同一 intent 消费/退休入口 | Settings 确认和取消都覆盖；picker 与显式 executable 优先级保留 |
| RPC 错误字符串决定 reset | 结构化 execution/transport/protocol outcome | 每个 Load/Activate/Environment/Result/Surface caller 迁移，正常 backend error 不误 reset |
| Restore Find-only / 同步 miss 旁路 | existing owner-managed render/artifact 执行闭环 | 普通编辑、Undo/Redo、滑杆、保存、eviction、SDK failure/cancel 都已承接 |
| recipe pre-check 代替提交权 / stale completion 当无副作用 | 既有 save owner 的提交状态和结果退休 | cancel/supersede/shutdown、backup/Undo/post-action 承接，不弱化 file identity |
| handler-only Busy/accounting cleanup | 各现有 owner 的 exact-request terminal + UI projection | payload 与业务状态双重验证；不让 worker 无锁操作 UI maps |
| Sequence 多处“存在即满足” | 同一 cache quality policy + GPU replacement | scheduler/worker/residency/upload/display 都迁移，保留低帧 fallback 和 budget |

搜索范围包括 `src/*.cpp|h|inc`、`external/`、`tools/`、`tools/tests/`、CMake、workflow；注册、message、timer、callback、lambda capture 按 live caller 对待。一次迁移先改 callers，必要时留无状态 wrapper；行为通过后再删 wrapper。不新增永久清单来冻结 symbol 名称，不删除有效行为测试来让删除“通过”。

## 7. 反向审计与待验证模型

以下是继续执行的验证任务，不全是已确认 bug；必须先复现/测量，再裁决改代码。不能用这个表新增全局 Manager 或一批保险 timers。

| 模型 | 已有防护与容易漏掉之处 | 最小事件序列 / 判定 |
| --- | --- | --- |
| 设置 pure Encode PASS、Store Save PASS，实际字段仍未发布 | merge/锁/atomic 都正常，真正写入集合缺字段 | N01 已复现；全字段实盘往返，而非只比较内存 document |
| 输出名“唯一”，但发布不是独占 | 名字只是 hint；其他路径已有 PublishNew | N02 WIC 覆盖语义已复现；目标被外部 claim 后零覆盖/零误删 |
| 不阻塞的 store lock，失败却让 UI 看见空数据 | 8ms wait 正确，返回语义错误 | N03 已复现；锁竞争、读失败、合法 empty 分开 |
| completion transport 成功，但延后 consumer 丢失 intent | detector/data 都可正常，modal 分支截断后续 | N04 代码链确认；Settings 中完成后 intent 必须消费或退休 |
| process 活着，但字节流已经不能解析 | ioMutex 正确；不是每个 failure 都是 domain error | N05 reader 复现；坏 envelope 后新请求从新 channel 成功 |
| 容器/authority 单测成立，却没有生产写入/Begin | artifact 与 Restore Runtime 本身有实现 | N06 生产接线确认；从真实入口观察 Store/Find/Begin/Cancel 的有效闭环 |
| fail-open 保护像素，却把能力恢复隐藏掉 | exact source retention 应保留 | N06 待注入 SDK recovery；降级 rendition 不永久冒充成功 |
| 成功启动线程，登记阶段失败反而立即崩溃 | thread constructor 的 catch 不覆盖 joinable 局部析构 | N07 代码确认；受控注册分配失败，不真实耗尽用户机器 |
| generation cancel 已生效，但不可逆提交已跨边界 | identity/counter 防护不等于 recipe 提交权；同源 worker 串行不隔离 UI token | N08 边界模拟；在真实入口 pre-check→commit 之间插入 cancel，再查盘/Undo/backup |
| payload 已释放，业务状态仍永久待完成 | mailbox 与 currentness 检查各有效，缺 terminal 合流 | N09 Runtime 复现；failed-post/window close 后 owner 收口，新请求可用 |
| 缓存足够播放，被误当足够当前质量 | CPU/GPU/worker 各有缓存，却没有共同 demand 判定 | N10 代码链确认；低 edge→viewport 增大→高 edge 入队/执行/GPU 替换，native 小图不循环 |
| JPG 失效已驱逐 RAW alias，但旧 RAW producer 在之后重新写回 | `main:32185-32192` 已联动驱逐，不能说“完全没有失效” | 候选模型：sibling identity-after 通过→JPG 改变并 invalidate→旧 RAW logical Store；检查旧像素是否可回灌。依赖版本/owner cancellation 先验证，不先加第二 epoch |
| retirement 没有 terminal event，handoff 靠 observer 恢复 | 现有 timer 有必要，不应先删 | 验证 exact request retired、Post failure、held key release/lost release、A→B→A；先让 owner 提供 terminal retirement，再决定 observer 能否收敛 |
| pool 某个任务失败后捕获引用仍被其他 child 使用 | `ParallelFor` 已逐个 get 并收集异常，是正确防护 | 保留现有 join-all；分别验证 submit failure、task failure、cancel，不把正常 future join 当重复生命周期 |

本轮已否定/收窄的候选：Settings 的 wheel/tab ID 数字重复，但 command 分支区分 notification type，没有据此报告已证实误路由；RAW/JPG 已有 alias eviction；Recipe save 的 Session failure 不进入 legacy failed-recipe retry，不能仅因 snapshot 字段少就判为丢失 Session；ThreadPool 构造失败会 stop/join，ParallelFor 会 join 所有已提交 futures，不能批量宣称所有线程启动都不安全。Clipboard 普通导航有 ResetEditSession 清理，Paste monitor restart 有显式清理，不能笼统报告“任意取消都永久 Busy”。

## 8. 验证、回滚与交付纪律

验证分类和命令沿 `tools/validation_policy.json` / `tools/run_validation.ps1`。实施每批先既有 G0，随后 affected target 增量 build、相关现有行为测试；稳定候选再统一完整验证。普通完整 CTest 排除 soak；命中 model/Restore 等 scope 的长期测试按既有政策在交付阶段执行，不每次小改动重跑，也不降低样本、阈值或超时要求。

涉及 GUI 时使用受控启动和明确退出条件。涉及真实图像行为使用受影响格式真实样本；fake SDK/pipe 的 PASS 不能替代真实颜色、SDK、GPU 或 Explorer 验收。人工验收需要交付运行包时，按既有 dev_run Deploy/Verify 和固定运行版规则执行，不让用户用临时 build EXE 代替。当前仅方案交付，没有开展这些实施/验收步骤。

回滚按可评审的小提交/PR：设置修复保留旧文件/未知字段可读，收藏夹新读取结果不擅自改格式；IPC 不更换 wire protocol 或增加不必要版本，复用已有 requestId；Restore diagnostics/artifact 不写成第二持久化 Authority。回滚代码不得删除用户生成结果、收藏夹文件、备份或进行系统级恢复。

本轮所有宿主源码、EXE、OBJ、fixture 在 `out/other_path_audit_20261007/`，属于审计生成物。已有 Settings 和 RecipeSaveRuntime C++ 测试从当前源码重新编译并 exit 0；settings/WIC、group、model reader、recipe terminal/commit 四个宿主均编译成功、exit 0，并打印上面的预期问题输出。exit 0 表示问题按宿主预期复现，不表示产品已修复。完整证据/命令和复现层级保存在同目录 `evidence.txt`；这些临时宿主不会自动变成新 gate。

尚未执行完整 Qiewer build/CTest/Soak、正式 SDK、真实 GUI、多显示器、安装包或 Explorer 验收。没有网络 OCR 请求、真实凭据读取、真实收藏夹读取、外部 editor 启动、注册表操作或系统进程操作。前一轮既有检查 PASS 仅作历史证据，不冒充本轮新实施验收。

交付完成条件是每批的问题行为被真实 replacement 修复、现有 owner 能覆盖 success/failure/cancel/shutdown、旧 live callers 清零并实际编译/行为通过。不能以文件变小、类名增加、字符串契约 PASS 或“未发现更多”宣布所有技术债已经清除。
