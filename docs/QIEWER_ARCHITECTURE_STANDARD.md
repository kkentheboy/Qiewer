# Qiewer 架构标准

> 适用范围：Qiewer 主程序后续新增、修改、重构与清理。
> 核心目标：让“改一个功能不容易破坏另一个功能”，而不是单纯追求文件更小或代码更少。

## 1. 不可破坏的基本原则

1. **一个职责只有一个主要负责人**
   - 切到哪个文件：Navigation 负责。
   - 把内容准备出来：Load 负责。
   - 已准备结果的保存与复用：Cache 负责。
   - 提前准备后续内容：Prefetch 负责。
   - 一个结果当前能否真正上屏：Display/Presentation 负责。
   - Compare、PDF、Sequence、Edit 只负责自己的特殊业务。

2. **真正相同的共同行为只能有一套标准入口**
   - 请求内容。
   - 取消/作废旧请求。
   - 查询现成结果。
   - 提交新结果。
   - 判断结果是否仍然属于当前状态。
   - 请求刷新显示。
   - 请求预加载。

3. **模块不能越权修改其他模块内部状态**
   - 模块之间通过清楚的请求、结果和状态接口沟通。
   - 禁止为了省事直接拿到另一个模块的内部变量后修改。

4. **新旧两套实现不能长期并行**
   - 新入口正式接管后，旧入口必须退出正式调用链。
   - 允许短期迁移适配，但必须明确删除条件，不能留下“以后再说”的僵尸代码。

5. **特殊功能保持独立，不做假统一**
   - PDF 页、动图帧、PSD/AI 编辑等有自己的业务规则。
   - 只共享真正相同的底层行为，不把不同概念硬合并。

6. **所有后台结果都有“显示资格”**
   - 用户已经切走、退出模式或开始了更新请求后，旧结果即使晚完成，也不能覆盖当前画面。
   - 每类后台任务必须有明确所属、有效期和失效条件。

7. **删除前必须证明安全**
   - 查正式构建。
   - 查 include / 类型 / 函数 / 注册 / 创建 / 继承等调用。
   - 查测试、脚本、资源、配置依赖。
   - 删除后再次全局检查，并运行当前环境可执行的验证。

8. **主窗口只做总调度，不继续吸收业务细节**
   - 新功能不得默认继续堆进 `src/main.cpp`。
   - `ViewerApp` 最终目标是接收用户/Windows 事件，并把工作交给对应模块。
   - 禁止把代码从 `main.cpp` 机械搬到另一个新的“超级文件”。

## 2. 模块职责边界

| 模块 | 主要负责 | 不应该负责 |
|---|---|---|
| ViewerApp / Window Router | 接收用户与 Windows 事件、总调度 | 具体解码、缓存算法、PDF/Compare/Edit 内部业务 |
| Navigation | 当前应该查看哪个项目、前后切换意图 | 解码、缓存实现、直接绘制 |
| Load | 按请求准备图片/页面结果 | 决定用户当前看谁、长期缓存策略 |
| Cache | 结果查找、保存、淘汰 | 决定页面/文件导航 |
| Prefetch | 根据当前状态提出提前准备请求 | 决定当前显示内容 |
| Display / Presentation | 判断返回结果是否仍有效、提交上屏 | 文件扫描、PDF 页逻辑、编辑业务 |
| Compare | 多视口关系、当前视口、同步关系 | 自建第二套通用加载/缓存机制 |
| PDF | 文档、页码、PDF 专属状态 | 普通图片导航规则 |
| Sequence | 帧、播放/暂停、时间 | 普通图片导航规则 |
| Edit Workspace | 编辑模式生命周期与编辑上下文 | 直接接管普通查看器全部状态 |
| PSD / AI Editor | 各自格式/编辑专属能力 | 重复实现通用请求、缓存、结果有效性规则 |

## 3. 共同行为标准

任何可能异步完成并影响画面的工作，统一遵守：

1. 发起请求时获得明确的请求身份/代次。
2. 请求交给所属模块处理。
3. 完成后先检查：所属模块还存在吗、请求还有效吗、用户当前状态还接受这个结果吗。
4. 只有通过检查的结果才能提交显示。
5. 失效结果可以安全释放，但不能回写当前画面。

缓存命中、低清代理、高清升级、邻图预取都遵守同一套“结果资格”规则，不能各自维护互相矛盾的判断。

## 4. 开发修改规则

### 新增功能前
- 先判断它属于哪个已有模块。
- 如果是共同能力，先确认项目里是否已有统一入口。
- 如果已有入口，必须复用，禁止复制一套类似实现。
- 如果确实需要新公共能力，先定义职责边界，再增加接口。

### 修改公共行为前
- 先列出会受影响的调用者。
- 不能只验证当前正在修的功能。
- 公共行为修改必须增加或更新可自动执行的防回归检查。

### 删除代码前
- 必须完成构建引用、源码引用、测试/脚本/配置依赖三类检查。
- “名字像旧代码”不能作为删除理由。

### 重构时
- 用户可见行为默认不变：UI、快捷键、现有操作规则、格式能力都不因架构整理顺手改变。
- 已确认的明确错误可以在独立阶段修复，并增加防回归保护。

## 5. 阶段 Gate 规则

每个架构阶段固定执行：

**检查现状 → 修改 → 全局调用关系检查 → 当前环境可执行的自动/静态验证 → Gate 判定 → 通过后才交付该阶段完整源码包。**

阶段结论只有三种：
- **PASS**：本阶段 Gate 全部通过，可以进入下一阶段。
- **FAIL**：存在当前环境可验证的失败，继续修，不把阶段标成完成。
- **DEFERRED**：当前环境无法可靠验证，记录到最终 Windows 实机验收，不伪装成通过。

## 6. 当前迁移顺序

1. 建立本标准和职责边界。
2. 审计并安全清理已放弃、未接入正式运行链的 controller/trace 残留。
3. 修复已经确认的内部编号冲突并增加防回归检查。
4. 建立共同行为标准入口。
5. 整理 Navigation → Load → Cache → Prefetch → Display 主链。
6. 整理 Compare。
7. 整理 PDF 与 Sequence。
8. 整理 Edit Workspace。
9. 统一后台任务生命周期。
10. 瘦身 ViewerApp，并做源码级最终审计。
11. 最后统一进行 Windows 实机验收。

## 7. 最终 Windows 实机验收（只在最后执行）

当前非 Windows 环境无法可靠替代以下验证，因此不得塞进中间 Phase Gate：

- MSVC 正式构建与安装包。
- Windows Explorer / Shell 集成。
- D2D / D3D 实际渲染。
- 4K / DPI、窗口、鼠标、快捷键、动画。
- 真实快速切图与低清→高清升级体感。
- RAW / HDR / EXR / PDF / PSD / AI / 动图真实显示与编辑。
- Compare、OCR、外部拖入文件。
- 各模式高频交叉进入/退出。
- 正式程序退出与后台任务收尾。
- 文件关联、Thumbnail Provider 与 Explorer 最终外观。

这些项目必须在最终 Windows 包上统一验收；中间阶段只能验证源码结构、调用关系和当前环境可执行的自动检查。

## 8. Phase 9 后的正式 ownership 映射

以下 ownership 已落到正式源码并受自动合同保护：

| 行为 | 正式 owner |
|---|---|
| 普通图片 Foreground / Upgrade / Prefetch 请求资格 | `ViewerPipelineRuntime` |
| Compare 各 pane 的 Load / Upgrade 请求资格 | `CompareAsyncRuntime` |
| PDF 各类后台请求资格 | `PdfAsyncRuntime` |
| 普通 Edit Workspace prepare 请求资格 | `EditWorkspaceRuntime` |
| Sequence 播放模式与缓冲 UI 状态 | `SequenceRuntimeState` |
| 普通浏览 burst / direction / fast 状态 | `BrowseNavigationState` |
| 窗口关闭时统一让所有 async owner 失效 | `CloseAsyncOwners` |

`ViewerApp` 仍然是 Win32 主窗口和大量 UI/格式编排的宿主；后续开发不能以“它现在还很大”为理由继续往里堆新的独立业务状态。新增可独立测试的状态和公共生命周期控制，优先进入对应 runtime/session 模块。

## Modularization V2 ownership status

- Phase 1: foreground image-load and full-upgrade mutable state is owned by `ImageLoadRuntime`; `ViewerApp` may orchestrate UI hand-off but must not reintroduce parallel load queues/threads/generation fields.
- Phase 2: normal decoded cache, speculative prefetch scheduler/threads and rendered GPU frame cache are owned by `ImageCacheRuntime`; `ViewerApp` must not reintroduce parallel cache/prefetch storage.

## Modularization V2 Phase 3 ownership lock
- Compare business state belongs to `CompareSessionRuntime`; do not reintroduce pane paths/images/load generations/workers/transforms into `ViewerApp`.
- PDF business state belongs to `PdfSessionRuntime`; do not reintroduce document/page/cache/prefetch/search/cancellation state into `ViewerApp`.
- Compare/PDF HWNDs and transient presentation geometry may remain in `ViewerApp`; business state must not.

## Modularization V2 Phase 4 ownership lock
- Sequence frame/playback/buffering/detection state belongs to `SequenceSessionRuntime`. Win32 ticker/QPC scheduling may remain in `ViewerApp`.
- Normal raster edit session/recipe/preview authority belongs to `EditWorkspaceRuntime`. PSD/AI remain separate editors.
- Do not reintroduce Sequence or normal Edit business-state member groups into `ViewerApp`.

## Modularization V2 Phase 5 ownership lock
- Folder scan, initial-path resolution, folder fingerprints and RAW/raster companion indexes belong to `FolderBrowseRuntime`.
- Recipe disk-save queue/generation/failure/worker state belongs to `RecipeSaveRuntime`.
- Temporary-group persistent/background availability/cache-maintenance state belongs to `TemporaryGroupRuntime`; gesture/D2D animation state remains presentation-owned by `ViewerApp`.
- Compare prefix navigation rule state belongs to `CompareSessionRuntime`.
- Do not reintroduce the retired raw member groups into `ViewerApp`.

### V2 boundary after Phase 5
`ViewerApp` is still allowed to coordinate Win32/UI behavior, but new feature-specific mutable business state must not be added to it. V2 establishes ownership; it does **not** justify adding more reference-style state accessors indefinitely. Future behavior modularization should replace mutable reference access with intent-level APIs and move pure business procedures into the owning modules.

## Modularization V3 Phase 6 behavior/API lock
- `ImageLoadRuntime` owns foreground/full-upgrade generation, queue, pending-request and cancellation behavior behind intent-level methods. `ViewerApp` must not reintroduce direct mutable access to foreground/upgrade queues, mutexes, conditions, stop flags or pending request fields.
- Normal CPU cache lookup, commit and LRU trimming belong to `ImageCacheRuntime`. `ViewerApp` may supply file identity and policy limits, but it must not reimplement the cache-map mutation sequence.
- Viewport-prefetch pause and prefetch epoch changes must use `ImageCacheRuntime` intent methods instead of reference-style mutation.
- Prefetch worker scheduler internals and GPU-frame cache behavior remain explicitly deferred to the next behavior/API phase; Phase 6 does not claim those are encapsulated.

## Modularization V3 Phase 7 prefetch scheduler lock
- `ImageCacheRuntime` owns speculative-prefetch queue selection, in-flight ownership, retry/backoff, failed-sequence accounting, batch tickets, notification coalescing and worker stop/reset behavior behind intent-level APIs.
- `ViewerApp` may decide *which* paths are worth prefetching and may perform format/UI-specific decode/thumbnail work, but it must not directly mutate prefetch queue/maps/stop flags/condition variables/tickets.
- New-epoch cancellation must preserve old in-flight path ownership until the cancelled worker actually unwinds; never clear in-flight ownership early just to make a new request runnable.
- Visible-thumbnail retry/backoff policy belongs to `ImageCacheRuntime`; UI code only reacts to Ready/Failed notifications.
- ICC profile snapshot and the legacy thumbnail-image cache keep their existing synchronization boundary in this phase. GPU-frame cache behavior remains a later phase.

## Modularization V3 Phase 8 GPU cache behavior lock
- Rendered GPU-frame lookup, touch/LRU, store/replace, invalidation, byte accounting and trimming belong to `ImageCacheRuntime`.
- `ViewerApp` must not directly mutate `gpuFrames_`, `gpuCacheBytes_` or `gpuUseCounter_`, and raw mutable accessors for those fields must not return.
- Direct2D bitmap creation and COM AddRef/Release remain presentation-owned; this platform lifetime must not be pulled into the cross-platform cache runtime merely to reduce `main.cpp` size.
- Sequence UI/session counters react to eviction results returned by the cache owner; they do not own the cache container itself.

## Modularization V3 Phase 9 CPU cache behavior lock
- CPU image-map, file-identity, LRU, byte-accounting, protected-path and current-cache-path mutation belong to `ImageCacheRuntime` and must not be re-exposed through mutable reference accessors.
- Equivalent-path lookup, bulk invalidation, gesture proxy lookup, sequence proxy release and identity snapshots must use intent-level APIs.
- `CacheMutex()` may remain temporarily visible only for the legacy thumbnail-image/monitor-ICC synchronization boundary; it must not be used as justification to expose cache containers again.
