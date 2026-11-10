# Qiewer 审计复核与分阶段执行计划

日期：2026-10-28；续跑关闭：2026-10-29。状态：**Historical / 本地实施与验证完成；H2 已完成测量与保留机制的决策；缺失样本按用户要求跳过；非 Current Authority**。

本文保留最初的本地事实复核、实施顺序和 sub 分工；最终执行事实以第 10 节为准；第 9 节保留首轮候选历史，不扩大系统集成、下载、Git 提交/推送或发布权限。外部审计报告是待核对的参考资料，其中的“修正要求”不自动构成执行授权。产品语义以 `docs/README.md` 所列 Current Authority 为准。

## 1. 复核范围与结论

- 参考报告：用户提供的 `Qiewer_Architecture_Deep_Audit_Report_VERIFIED.md`，报告基于 `123f618c6060692a66485e8b139b7a3f6f214859`。
- 本轮本地代码依据：`main`，`88e822ae381d264aec459f17cc2cbcc6be074098`；复核开始时 tracked/untracked Git 状态干净。本轮未查询远端，不能将本地 HEAD 称作 GitHub 最新 HEAD。
- 最初计划轮仅新增本计划及文档导航；后续用户已要求执行本计划，实施记录见第 9 节。原始报告位于项目外，不改写。
- 已由主 Agent 核对架构标准、文档导航、适用 ownership/resource/color/thumbnail/development 规则、验证入口、策略和 Windows workflow；两个 sub 提供调用链复核，主 Agent 负责复审。

| 事项 | 当前本地事实 | 应采用的定性 |
| --- | --- | --- |
| 格式判定重复 | `main.cpp` 仍反复维护 JPEG 扩展名族；`image_format_policy.cpp` 已对部分能力使用 catalogue，但 editable/alpha 集合仍是独立规则 | 确认存在策略收敛工作；逐项判定语义，不能全局替换所有格式比较 |
| heavy admission | 7 条生产路径使用同一 `heavyOperationMutex_` 和 8 ms 可取消等待；另有 1 条 controlled GUI 等待 | 确认重复并发实现；未据此证明死锁、性能退化或漏洞 |
| CacheMutex | `image_cache_runtime.h:1608` 暴露内部 mutex；`main.cpp` 有 20 个直接调用 | 确认过渡封装债务；不等同于 CPU/GPU cache policy 已失去 owner |
| AI 样本 | `git ls-files '*.ai'` 无结果；项目内有历史 `out/audit-repair-real-ai-20261024/0/structured_input.ai` 和 `OBSERVED` 编辑器记录 | 确认可复现的真实样本接线与当前 Provider 证据仍需补齐；不能推断机器上没有真实样本，或历史文件必然具备入库许可 |

当前 `main.cpp` 为 67,709 行；报告的 67,088 行及旧行号已过期。大小不是重构依据。本文行号仅供本次导航，后续用符号定位。

仍保留报告否定的边界：不按文件大小拆 `ViewerApp` 类，不批量删除兼容层、fallback、受控测试 seam，不引入新的全局调度器/CacheManager，不以设计模式替代现有 owner。

## 2. 执行顺序与交付拆分

采用 **A1 → A2 → C → H1 → H2（有测量依据才做）→ 最终验收**。AI 样本准备与各阶段可并行，但当前候选的宿主验证须在相应构建完成后执行。

1. **A1：JPEG family 最小收敛**。语义清楚、影响可控，先交付可验证的小改动。
2. **A2：其余格式能力逐类收敛**。重点防止 sequence、deferred、editable 与业务例外被错误合并。
3. **C：缓存同步封装**。按锁内操作分批迁移；完成一类再进入下一类。
4. **H1：可取消 heavy admission 共享实现**。先保持机制与 owner，消除重复并验证取消边界。
5. **H2：等待机制优化候选**。只有测量说明收益，且完整唤醒链可验证时才实施；H1 完成不意味着轮询已消除。
6. **R：真实 AI 验证接线与执行**。独立交付，可先补证据，不夹带 Provider 行为或注册路由修改。

这是风险与依赖顺序，不是漏洞等级排名。若任何阶段发现可复现的数据安全/关闭错误，先保留失败序列并定向修复，再恢复顺序；不以“技术债”名义隐藏真实行为缺陷。

若后续按独立分支交付，分支从含前置修复的已提交版本开始，使用 `codex/` 前缀；不得直接改 `main`，不得让下一分支依赖上一分支未提交工作。commit/push/PR/合并只在后续任务明确包含时执行，本轮执行仅创建本地工作分支；未 commit/push/PR/合并。

## 3. A1 / A2：格式策略

### A1 的最小实现

- 在现有 `format_catalogue.h` / `image_format_policy.*` 上表达 JPEG-family 语义，调用方使用一个查询；不新增第二份扩展名列表。
- 首批核对 `main.cpp:3468/6066/6916/7186/33082/49397/49629`，再核对其它直接字符串比较。逐处记录“原条件 → 新查询”，保留原先的内容检测、尺寸、CMYK/progressive、无损操作资格和 source identity 条件。
- RAW companion 目前有只接受 `.jpg/.jpeg` 的局部条件；不得自动扩成 `.jpe/.jfif`。先查 `FolderBrowseRuntime` 的配对契约，按原产品语义保留或从原 owner 派生专用查询。
- 显示名称、编码器目标格式、输出后缀归一化和输入格式族不是同一问题，不用 family 查询机械替换输出行为。

### A2 的语义检查

- `FormatFeature::SequenceCandidate` 已存在，而且覆盖大量普通 raster；它不等于“实际动画”，不能替代 GIF/APNG/SVG 的特定排除。
- APNG 未在当前 catalogue 表中登记；不能为消除局部列表就将其加入通用 browse 支持，这会改变能力声明。
- DeferredPreview2D route 覆盖 EXR/HDR/PIC/TGA/DDS；HDR-domain 子集与 route 不是同义词，按实际调用目的派生能力。
- editable/alpha 是产品能力规则。先确认其唯一现有 owner，再决定由 catalogue feature 表达还是由既有 policy 派生；不复制表，也不把整个 policy 范围混入 A1。
- Badge 的映射继续服从 thumbnail/badge 自身 Authority；只在实际受影响时更新行为与版本，不做无关版本递增。

### 验证与完成条件

- 扩展既有 catalogue/policy 测试，覆盖大小写、未知扩展名、扩展名与完整路径、JPEG aliases，以及原有关键例外；测试断言行为，不冻结源码拼写和行数。
- 用真实 JPEG/PNG 与实际受影响的动画/Deferred 样本通过现有 browse/decode/thumbnail 路径；若影响 EXR/HDR/AI，必须有对应真实样本。
- 既有 `QiewerAnimatedSequenceContract`、`QiewerExrBehaviorContract`、`QiewerDeferredPreview2DContract` 等作为辅助，不能代替解码行为。实际运行集合由统一 Auto 选择并复核缺口。
- 完成条件：已迁移的同义判定无独立列表，旧条件行为保持，生产消费者确已重编，相关行为测试通过；未纳入范围的判定明确列出理由。
- 仅在普通测试无法防住具体回归时再论证额外检查；不新建 hash、冻结 contract、baseline 或 gate。

## 4. C：CacheMutex 同步边界

### 先确认 20 个调用的真实职责

主 Agent 与 sub 将调用分为：thumbnail CPU 条目的查找/写入/失效/清理、ICC/profile 派生失效、cache 与 thumbnail 共享像素的内存计量/回收、受控测试读取。为每类写明锁内字段、线程、相邻 owner 调用、锁顺序及返回对象生命周期。

- 先抽取返回快照或 shared_ptr 的窄接口，保持条目 identity、pixel provenance、alreadyBadged、profile-currentness 等校验。
- Runtime 内部已有受锁保护及 caller-holds-lock 方法，必须区分；不得在持有同一 mutex 时调用会再次锁它的公共方法。
- 例如 `main.cpp:34724` 的 thumbnail 失效和 `62618` 的 fast-feedback thumbnail 读取，不得只替换 lock_guard 而失去原子性或来源检查。
- GPU/COM 释放、解码、文件 I/O、等待/join、外部可重入回调不进入新增长临界区；既有必要同步不能凭此删除，先保留其正确性再缩短锁范围。
- shared_ptr 快照取得后，在锁外销毁昂贵资源；同时验证失效后旧快照不能重新发布。

### 迁移与边界

1. C1 先在既有 ViewerApp thumbnail owner 内封装查找/写入/失效等窄操作，集中临时同步访问；不因为名字含 cache 就直接将 thumbnail 容器并入 `ImageCacheRuntime`。`viewer.thumbnail-cache` 的独立 ResourceBudget 注册、CPU/bitmap 计量和 UI reclaim 语义保持。
2. monitor/profile 选择仍留原 owner。向 cache 传入已确定的 profile/currentness 信息，或调用窄失效接口；不把 UI 色彩配置变成 cache policy。
3. C2 再处理 shared-payload 的跨 cache 计量/回收与 active/current protection。`TrimThumbnailImageCacheLocked()` 在锁内调用 `IsPresentationProtectedLocked()`，当前资源 Authority 明确保留同锁原子检查；不能只用保护路径快照加另一把锁替代。主 Agent 必须在 C1 后对具体 typed owner 接口做竞争原型与锁序验证，证明现有 owner 为什么需要调整、谁唯一写入以及哪些计量仍独立，再决定是否迁移 CPU thumbnail residency。能由现有 owner 承载就不迁移；不为删 accessor 虚构合并理由。证据不成立时交付 C1 的过渡改善并保留 accessor，将 C2 标记未完成，不能声称彻底封装。
4. 按类迁移生产 caller 和测试 caller。若中间批次仍有外部锁，明确标为过渡状态；不得声称已经完成封装。
5. 全仓检查没有外部依赖后，最后删除 public `CacheMutex()`；不留下泛型“带锁执行任意 callback”作为等价后门。

验证优先扩展 `QiewerImageCacheRuntimeTests` 及现有生产 route：并发读取/失效、共享像素字节计量、profile 切换、fast feedback、清理/关闭、锁外快照的陈旧发布拒绝。`QiewerImageCacheOwnershipContract` 只提供静态辅助。Authority 同轮更新实际迁移后的 cache/resource/color 职责，禁止先写成已经完成。

## 5. H1 / H2：heavy admission

当前生产路径如下。实施前还须逐处列出 request/source 身份、取消触发点、获得锁后检查、异常释放、结果递交、terminal/lease 清理和 shutdown join。`8969` 的受控 GUI 消息等待不在该列表。

| 位置 / lane | 现有取消条件（均含 shutdown） | 不能误改的执行范围 |
| --- | --- | --- |
| 20187 OCR regional | OCR ticket + OCR generation + image generation | 只串行化区域源的全尺寸解码/recipe 重放 |
| 52671 recipe save | 任务携带的 latest-generation token | RecipeSaveRuntime 保留队列、终态、join/未投递责任 |
| 56769 Compare detail | pane upgrade generation + ticket | Compare owner 保留 pane 当前性及 worker 回收 |
| 58238 / 58885 自定义/常规压缩 | compressionGeneration | 锁覆盖的不止解码，还含编码、校验/预览等 |
| 59926 WebP→JPG 外部编辑准备 | externalEditPrepareGeneration | 解码发生在拿锁前，不能顺手扩大串行范围 |
| 63805 recipe preview | workspace recipe-preview generation + image-load generation | workspace 保留 preview worker 生命周期 |

### H1：先收敛，保持机制

- 共享 primitive 是 ViewerApp 现有 heavy-operation 执行边界的局部资源，不是调度器、Session owner、FIFO 队列或新的 generation authority。
- 第一次实现可以保留原 bounded try-lock 等待；明确它只消除 7 份重复，不宣称已经完成无轮询优化。
- primitive 返回 RAII 持有结果或明确取消。cancel predicate 在尝试前、等待中、获得许可后均检查；取消后释放已得许可，不执行新的业务工作。
- caller 保留其运行中取消、最终 currentness、不可逆事务提交和 terminal 收尾。等待取消不能成为直接 return 丢失 busy/lease/mailbox 责任的理由。
- `58238` 周边在退出等待后仍进入 COM/解码初始化，`59926` 的等待还有 HRESULT/image 前置条件；必须专门覆盖这些差异，不能用文本批量替换。

### H2：再决定是否换机制

测量 H1 下空闲、单任务、竞争、等待取消、获得许可瞬间取消、supersede、窗口关闭的等待/退场时间与 CPU 唤醒；记录观测范围，不从一次静态搜索推断性能收益。

若采用 condition_variable/event 等：所有持有者以 RAII 释放并通知；取消、generation 失效与 shutdown 从原 authority 触发相应唤醒。状态修改和 wait predicate 遵守同一同步协议，覆盖 missed wakeup、虚假唤醒、异常退出与析构等待者；predicate 不在可能重入的锁内调用。若无法完整接入取消唤醒，保留有界取消检查，不能换成不可取消的 `lock()`，也不能将 `sleep_for` 改名为 timed wait 后称为无轮询。

验证扩展既有 `QiewerAsyncLifecycleTests` / `QiewerUiAsyncGateTests`，并增加相应 controlled production 场景：持有任务未结束时第二任务取消能退场、旧代获得许可不能开工/发布、取消竞争不丢终态、抛异常后下一任务能进入、关闭等待者无残留。独立 primitive 单测不能替代七个生产 caller 的接线证据。已有取消/关闭时限不得放宽；先跑现有实测作比较，不凭空设一个新 SLA。

## 6. R：真实 AI 样本与 Provider 证据

1. 先核对已有项目内样本来源、是否真实 Illustrator 输出、许可与再分发范围。历史 `structured_input.ai` 可用于确认线索；其来源及授权未核实前不复制进 tracked fixture。
   既有 AI export selftest 已支持 `QIEWER_AI_EXPORT_SAMPLE` 或 `tools/test_assets/ai_export_real.ai` / `ai_export_sample.ai`；缺真实输入时会打印 real sample NOT_RUN 而 synthetic 继续执行。该入口可复用，但它测试编辑器导出，不是 Provider 验证，二者不能互认 PASS。
2. 优先复用现有独立宿主：`QiewerThumbnailProviderProbe --isolated-render <输入> <输出>` 已支持文件输入。先检查该模式内部路径和输出含义，再补充当前缺少的断言；不为接入真实样本另建 Provider 宿主。
3. 许可允许时，真实 fixture 放 `tools/test_assets/`，保留来源/许可证，纳入现有 CTest/Auto 消费链；争取覆盖 PDF-compatible 与 native/non-PDF 两条实际支持路径。只有一种样本时只报告对应覆盖。
4. 无法入库时，在现有 Windows acceptance 文档明确外部样本参数、所需类型、缺样本的 NOT RUN、执行命令和证据位置。私有路径不硬编码到公共测试，不将可选跳过标为 PASS；不自行下载或搜索项目外私人文件。
5. 对本轮最终 Provider DLL 由独立宿主直接加载，输出到项目 `test_artifacts/`，记录 HRESULT、bitmap 尺寸、Alpha、实际内容及无 baked Ai label。真实输入须有可信的预期参考，不能只断言“返回了位图”。
6. synthetic smoke、real-sample 独立 Provider、安装后的 Explorer 外观分别记录。历史编辑器 OBSERVED 不替代其中任何一项；普通 PDF 的成功也不等于 AI native 路径成功。

本轮不注册开发 DLL，不调用注册/反注册导出、不向真实 Explorer 注入开发扩展。未来正式包 Explorer 验收须独立满足现有系统授权流程；未执行则标待验收，不阻塞其余局部重构与独立宿主证据交付。

## 7. sub 分工与主 Agent 责任

遵循本轮用户明确设置：普通 sub 使用 **gpt-6-luna / reasoning=max**；将来确需 computer use 时优先 **gpt-6.1-terra / high**。根 AGENTS 中旧型号不覆盖本轮显式设置。总并发不超过 4（主 Agent + 最多 3 个 sub）。

| sub 工作包 | 可独立协助内容 | 写入范围与交接物 | 主 Agent 必须完成 |
| --- | --- | --- | --- |
| S1 格式/样本 | 枚举同义/不同义判定；A1/A2 policy 与既有测试的低风险修改；空闲后核对 R 的样本来源与宿主入口 | 预先指定的 catalogue/policy/对应测试；输出 old→new 对照、例外、测试命令与结果；不改 `main.cpp` | 复核语义和真实调用点，亲自完成 ViewerApp 接线及相关 Authority 同步 |
| S2 缓存 | 列出 20 点字段和锁序；设计/实现 C 的窄 owner 方法及单测 | 预先指定 `image_cache_runtime.h` 与对应测试；列出迁移批次、重入风险、剩余 caller | 判断 cache/ICC 权属，亲自分批迁移 caller，复查所有竞争与最终 accessor 删除 |
| S3 异步 | 列出七条取消/终态；H1 primitive 与既有单测；H2 给测量结果和建议 | 先只读；接口经主 Agent 定义后再授予指定局部文件；不得与 S2 同改共享测试 | 亲自改七条生产路径、取消/关闭接线与事务边界，复核终态和测量 |
| 按需 GUI 协助 | 仅在后续任务要求真实 GUI 时，按受控启动规则执行指定回归 | 占用一个已释放 sub 槽位；输出截图、时间线、所属 PID 和正常退出证据 | 先读 GUI/电脑使用技能，审核完整命令，限定只清理自有测试进程，复审视觉证据 |

**并行只用于无冲突工作**：当前两个 sub 仅做只读分析。未来 S1/S2/S3 可并行分析、测试设计；`main.cpp`、共同测试文件、CMake、validation policy、Current Authority、docs 导航由主 Agent 单写。若出现真实文件交叉，停下其中一个写入任务再交接，不靠最后覆盖解决冲突。

每次交接必须包含：实际文件/符号、原行为与候选行为、diff 范围、实际执行命令/退出码、未测项与风险。不把建议当作事实，不把 sub 的 PASS 直接当最终结论。主 Agent 重新查看最终 diff 和必要证据，检查生产接线，运行整合候选的验证。

Sub 不得删除、不可逆覆盖、下载/安装、Git 写入、读取凭据/隐私文件、改注册表或系统、部署发布；不得扩大样本扫描到项目外。低风险修改也须在其明确指定文件中进行。

## 8. 验证、交付及停止条件

唯一验证分类/执行入口仍为 `tools/validation_policy.json` / `tools/run_validation.ps1`，本文不另建分类表、PASS 缓存或 gate。以下是已有接口调用示例，不表示本轮已执行生产验证。

```powershell
# 在项目根目录；先确认 BuildDir 确为本轮配置的候选及工具链已初始化。
# 使用相对路径，沿用脚本当前路径处理；不要把下面示例误作已有构建证据。
$candidateBuild = 'build'
$candidateBase = (git rev-parse HEAD).Trim() # 在本阶段开始、改代码之前记录
& .\tools\run_validation.ps1 -Mode Auto -BaseRef $candidateBase -BuildDir $candidateBuild

# 仅在显式 Full、范围无法可靠缩小或现有 CI/交付要求时：
& .\tools\run_validation.ps1 -Mode Full -BuildDir $candidateBuild

# 相关实现和快速验证收敛后的适用验收阶段：
& .\tools\run_validation.ps1 -Mode Soak -BuildDir $candidateBuild
```

- Auto 已包含一次 G0；同一轮不再单独重复 G0。选择范围包含整合候选的真实依赖；不以生产文件名判断是否无关，也不把定向 PASS 称为全量 PASS。
- 共享 catalogue 头位于既有 soak scope，修改后要按入口提示在交付阶段检查匹配证据；是否重跑以现有有效性规则为准，不每改一行就跑十五分钟。
- 复核本轮主 EXE、Provider 和所需宿主已实际重编。MSVC include 依赖接线正确，旧 `.obj` 或别的候选的 PASS 不算当前证据。现行 Full 同时构建主应用与 validation aggregate，继续核对实际日志。
- 若后续要求人工运行本轮程序：内部构建/相关验证完成后，先读 `docs/DEV_RUN.md`，由主 Agent 对同一 BuildDir 执行 `dev_run.ps1 -Mode Deploy` 和 `-Mode Verify`，再交付固定 `%LOCALAPPDATA%\Programs\QiewerDev\Qiewer.exe`。保留现有来源、锁定、last_good 与 SHA256 校验；固定版运行/文件被占用则等待用户关闭，不自行结束。
- 最初计划文档轮不触发上述项目外 dev 部署；当前本地实施未要求用户运行程序，仍不触发 Deploy。任何注册表/管理员/系统集成动作仍需明确授权、完整列出命令与影响/回滚并再次确认；不能从实施或人工程序验收请求推导系统权限。
- 阶段失败保留失败输入/日志，先修最小根因，再重跑受影响项。普通本地候选回退只在明确文件范围恢复本阶段改动，保留用户和其它阶段工作，不用全仓 reset/clean。
- 缺真实样本、交互桌面或系统验收授权时，明确列对应 NOT RUN；继续不依赖它的包。若影响该阶段正确性结论，则该阶段保持未完成，不能靠放宽断言交付。

## 9. 首轮执行记录（2026-10-28，Historical，状态已由第 10 节取代）

工作分支：`codex/audit-execution-20261028`；基础 HEAD：`88e822ae381d264aec459f17cc2cbcc6be074098`。开工已有 `docs/README.md` 修改及本计划未跟踪文件，均保留。全部运行产物在 `out/audit-execution-20261028/` 和 `test_artifacts/audit-execution-20261028/`；无提交、推送、远端 CI、安装或注册表操作。

### 已实施的代码与边界

| 阶段 | 本轮实际候选 | 保留边界 / 未完成项 |
| --- | --- | --- |
| A1 | catalogue 新增 JPEG family feature；host policy 提供大小写无关的完整路径/裸扩展查询；已接线 7 个首批消费者及其它同义输入族判断 | RAW companion 的 `.jpg/.jpeg`、UI filter 的特定子集、PBR 的 JPEG 子集、后缀生成/归一化仍保留原语义；显示名称和 encoder container 的输入族分支复用查询，输出 GUID/后缀不变 |
| A2 | 原 editable 与 alpha-editable 集合移至现有 catalogue feature；policy 派生查询 | 没有扩容 browse/route；APNG 不登记；SequenceCandidate 不冒充动画，Deferred route/HDR 子集仍保留不同语义 |
| C1 | ViewerApp typed lookup、usage/identity snapshot、profile、invalidation、guarded store/trim；淘汰像素锁外析构 | thumbnail CPU / bitmap 独立预算不变；cache -> folder 原有锁序保留；唯一剩余非 helper 直接写入是 controlled case32 的来源注入 seam，测试读取已用正式快照 |
| C1 竞争修复 | 现有 epoch 在删缓存前失效；thumbnail store 在共享锁内检查 epoch/ticket/shutdown/profile，并经 FolderBrowseRuntime 写指纹 | 防止旧 thumbnail 和其指纹在失效后回插；无新 generation、scheduler 或 cache owner；普通 CPU 路由仍沿原既有接口 |
| C2 | 完成同锁保护发布与读取竞争原型、旧 producer 被拒绝的实际线程回归；保留 accessor | **未做 residency 迁移，未完成 accessor 封闭**。原 owner 可承载窄操作，同锁 active/current protection 仍有实际用途，不据此虚构新 owner 或另加锁 |
| H1 | 7 条生产等待统一 `AcquireCancellableLock`；获得许可后再查取消；压缩取消不启动 COM/WIC；原 terminal/mailbox/lease/事务/join 保留 | 仍为 8 ms 有界 try-lock；WebP 解码仍在 admission 前；controlled UI 消息等待不迁移；不宣称无轮询 |
| H2 | 已执行 helper 局部争用/取消测量与真实 recipe-preview 退场观测 | **未换等待机制**；局部退场数据不能证明 CPU 唤醒收益，也没有完整取消通知链的实现证据，故保留原机制 |
| R | 用户明确允许已有样本本地验证；复用现有 isolated-render，增加 HRESULT/位图/Alpha/内容统计；真实 PDF-compatible AI Provider 渲染与独立 export commit 测试已运行成功 | 样本未入库；来源许可仍待补。无 native/non-PDF AI 样本；无可信参考图，不能报告内容/色彩视觉通过；未运行安装包 Explorer 验收 |

A1 首批原条件对照（原行号只供追溯）：3468 embedded crop、6066 Shell cache repair、6916 JPEG fast decoder、7186 ICC fallback、33082 pathological CMYK probe、49397 lossless rotate eligibility、49629 transform execution，均只将四个 JPEG aliases 判定替换为共享查询；尺寸、traits、CMYK/progressive、原 source identity 与事务条件保留。其它同义调用包括完整性检测、benchmark eligibility、Auto Optimize、显示名称、container fallback、自定义/常规压缩与 quick-compress。`.jpg/.jpeg` RAW 配对、输出后缀候选、filter 和 PBR 子集未扩宽。

Current Authority 同轮更新：architecture、ownership、resource/async、data/color、development；Windows acceptance 补充私有真实 AI 输入、分路径 NOT RUN 和独立宿主命令。没有新增 hash、冻结 contract、baseline 或 gate。

### 运行证据与待收敛项

- `preflight.log`：本次统一验证的 G0 PASS，仅执行一次。
- `unit-final.log`：QiewerPathUtilsTests / QiewerImageCacheRuntimeTests / QiewerAsyncLifecycleTests，3/3 PASS；主 Agent 已复核并修正 cache 竞争原型必须先锁后启动 writer，避免测试自身的调度竞态。
- `build.log`：主程序、Provider 两 DLL 和既有独立宿主编译成功；`.obj.d` 确认 catalogue、async helper 与 controlled `.inc` 被主 EXE 实际消费。后续最终测试准备修改须再次重编主 EXE，不能使用旧二进制作为最终证据。
- 首轮 Auto 对外部 catalogue Python 测试无法可靠缩小依赖，按既有入口回退 Full；167 个非 soak CTest 中 4 个旧字面量/签名定位检查失败，已按新共享查询/typed 方法更新并定向 PASS，没有删除原有行为断言。另 PDF native retirement 出现一次 `retired=0`；`pdf-recheck.log` 单项重跑 PASS（82.01 s），原因未确定，保留原阈值和 fail-safe。
- `production-10.log` 的新增 preview 子场景没有确认 worker 真正入场，**不能作为 H1 持锁取消证据**。更严格的 `production-10-final.log` 与 `production-10-corrected.log` 均拒绝该准备状态。复核发现实际原因是 browse-only workspace 已关闭，直接 SetRecipeSource/ReplaceRecipe 未打开 owner；全幅 crop 会归一为空的最初推测被 `EditRecipe::Append` 代码否定。现已通过 `EnsureRasterEditSession` 打开原 owner，在其 Join 后才允许重新入场，并使用 request-scoped 观测确认争用和真实取消消息。`build-verified.log` 与 `production-10-verified.log` 为修正后的最终证据：观察到失败 try-lock、持锁时取消 join、真实 ERROR_CANCELLED 消息经正常 handler 消费，`COMPLETE failures=0`，`cancel_join_ms=15 holder_retained=1`，所属 Viewer 正常退出。缓存失效、identity、profile、ticket、计量断言也通过。
- `ai-provider.log`：`QiewerThumbnail.dll` 直接加载，各阶段 HRESULT 均为 `S_OK`；输出 256×256、32 bpp、WTSAT_ARGB；65536 像素 Alpha 均 255；实际 BMP 为黄色/白色图标，主 Agent 已查看输出，未见额外 Ai 字样。这是观察，缺参考图不构成视觉正确性 PASS。
- 原 AI 输入 PDF header 为 `%PDF-1.6`，XMP 声明 CreatorTool 为 Adobe Illustrator 27.0 (Windows)，属于 PDF-compatible 覆盖；元数据不等同于来源/再分发许可证明。`ai-export.log`：显式 `QIEWER_AI_EXPORT_FIXTURE` 下现有 export commit 测试 PASS；不与 Provider 互认。
- `auto-final.log`：统一入口 Auto 因外部 catalogue Python consumer 无可靠缩小范围而执行 Full；167 个非 soak CTest，0 失败（166 PASS，1 个 AiExportCommit 因未设置 fixture SKIP）；Full 的 PDF 项 PASS（63.43 s）。独立设置真实 fixture 的 AI export PASS 另见上文。随后 tooling checks、policy regression、source validation 与 Final Architecture 19/19 PASS。后续仅受控测试准备及 guarded store 的逻辑 key 来源复核有小修，最终主 EXE/受影响检查继续补测，不将旧 EXE 当最终结果。
- `delta-final.log`：最终两项 C++/inc 变化经统一入口重新计算依赖，选择主 EXE、ShellHost test target 与 91 项受影响检查；91/91 PASS（18.40 s）。未变化的 native/helper/catalogue/Provider 测试沿用同候选依赖仍有效的全套及定向证据；这是完整验证后的增量补证，不能独自称为又一轮全套。
- `alias-production.log`：同一真实 JPEG 在 `.jpg/.JPEG/.JPE/.JFIF` 四个后缀以及真实 PNG，均经当前主 EXE 达到 Viewport Ready、执行 case10 的正式 cache/preview/cancel/terminal 接线并正常退出（五项均 PASS）。样本拷贝和 settings/temp/logs 仅在该项目内的独立 run 目录。
- `alias-raster-thumbnail.log`：现有 `--raster-stream-thumbnail` 直接加载当前 `QiewerCmykThumbnail.dll`，四 JPEG aliases 输出 BMP 字节相同，4/4 PASS。`png-raster.log`：同一宿主真实 PNG PASS，192×144、WTSAT_RGB、badgeExpected=0、opaqueBadge=0。最初 `alias-thumbnail.log` 将 JPEG 送到结构化 `QiewerThumbnail.dll` 的 `--isolated-render`，得到 BADIMAGE；属于宿主路由选择错误，保留该失败日志，未据此修改 Provider。
- `heavy-measure.log`：补充原语测量（非生产总性能）：100000 次无争用约 1.305 ms；争用释放 15.1532 ms、等待取消 15.2262 ms、supersede 15.6951 ms、owner-close 模型 0.0015 ms 为信号到线程退出时间；获得许可瞬间取消后不持锁。线程 CPU 计数差为 0 ms，只表示当前计时粒度下未累计，**不等于零 CPU 或零唤醒**。predicate 次数不冒充 OS wakeup 数。真实程序目前直接实测 recipe-preview；其它六 lane 的接线由主 Agent 逐处代码复核，helper 与既有 owner 测试辅助，未声称每个产品入口都做了 GUI 操作。
- `soak.log` / `soak-ctest.log`：原 PASS 与本 scope 不匹配，本轮经统一 Soak 入口实际运行 **900.88 s，PASS**。三个五分钟窗口各有 3000 个按时间采样的统计样本，cycles 分别 292383 / 291311 / 128995；handles 范围 479–487 / 481–483 / 477–483；VRAM 三窗恒为 11124736 bytes。现有句柄、private commit、VRAM 的稳态断言均通过，未改时长/采样/阈值。工具已将当前 scope 的 `tests_executed=true` PASS 写入其原有 `out/validation/soak-evidence.json`。这是实际十五分钟执行，不是 G0 模拟输出。
- 主 Agent 已复核全部 worker 的最终建议、diff、运行日志与生产接线；纯源码复核未代替实际构建、真实样本、受控生产或长期测量。最终 `git diff --check` 与文档 Authority 检查通过。

输出语义复审：`DisplayFormatName` 与 `CompressionFinalPath` 查询带点扩展，当前四 alias 与旧集合完全一致；压缩保留当前 JPEG 后缀，其他源仍按原规则生成 `.jpg/.png`。没有把 family 查询当作编码器选择或改写输出后缀的授权。后续若扩 family，要重新复核该消费者，而非自动认为输出行为无影响。

### 未执行的验收 / 外部动作

无注册表、Explorer 注入或正式包安装；无 dev Deploy/Verify（本任务不交付人工运行程序）；无 commit/push/PR/远端 CI。首轮结案时真实 AI reference、native AI、正式包 Explorer 外观为 NOT RUN，C2/H2 尚未关闭。此历史状态由下方续跑结果取代；本节不构成实现 Authority。


## 10. 最终续跑结果（2026-10-29，本地授权范围关闭，Historical）

用户要求继续完成整个计划，并明确：样本只检查 `C:\Users\Ken\Desktop\testfile`，该目录缺少的样本或参考图直接跳过。主 Agent 据此完成 C2、H2 生产实测及最终整合验证，没有再次把样本缺口作为停止条件。

| 阶段 | 最终处置 |
| --- | --- |
| A1 / A2 | 完成。第 9 节的 catalogue/policy 收敛及业务例外保持；本次最终 EXE 和全套验证覆盖整合候选。 |
| C1 / C2 | 完成。全部生产与受控测试 caller 使用 typed thumbnail 操作及 `ImageCacheRuntime::ThumbnailSyncLease`；public `CacheMutex()` 已删除，`IsPresentationProtectedLocked` 已私有化。 |
| H1 | 完成。七条真实生产路径使用同一个可取消 RAII primitive，保留各自 request/generation、事务、terminal/mailbox、lease 和 shutdown/join owner。 |
| H2 | 完成测量与决策：保留原 8 ms try-lock 重试。已测出轮询的周期数和调度活动，但没有证明切换机制的产品收益，也没有验证完整的七 lane 取消通知协议；不增加 condition_variable/event 调度框架。 |
| R | 已有 PDF-compatible AI 的独立宿主及 export 验证完成。指定目录仅有与既有本地样本相同的 PDF-compatible AI，没有 native/non-PDF AI 或独立参考图；这两项按用户明确要求 **SKIPPED**。未再分发样本；未把内嵌 Creator thumbnail 当作独立参考。 |

### C2 的实际边界与主 Agent 复核

- `ThumbnailSyncLease` 为不可复制、不可移动的 RAII 凭据，构造函数私有；只暴露 presentation protection 和 prefetch epoch/stop 两个查询。没有 mutex handle、手动 unlock 或任意 callback 接口。
- lease 使用原私有 cache mutex。UI protection 发布与 thumbnail trim 在同一同步域内线性化；guarded thumbnail/fingerprint store 的 epoch/ticket/shutdown/profile 检查及写入保持同锁。cache → folder 锁序不变，FolderBrowseRuntime 窄方法不回调 cache。
- ViewerApp 仍唯一写 thumbnail map/profile；ImageCacheRuntime 仍唯一写普通 CPU/GPU residency 和既有 epoch。thumbnail CPU/bitmap 的预算、计量及 pressure callback 保持独立；现有 owner 已能承载，无 residency 迁移。
- 删除、替换和 trim 继续把退出的 shared payload 保留到锁外销毁。锁外 snapshot 只能保留像素，不能重新授权旧发布。主 Agent 亲自复核最终 diff、guarded store 与失效顺序，并重新运行整合候选。
- unit 竞争原型证明 writer 开始后尚未完成、lease 释放后可看到新保护值；10 ms timeout 不声称证明线程已抵达 OS mutex wait。正式 case10 另覆盖真实 Viewer owner 的像素/identity/provenance、独立 CPU/bitmap 计量、失效后旧 snapshot、旧 epoch/fingerprint 拒绝、profile 切换和 cancelled ticket。

### 七条生产路径与测量

已有 `viewer_app_async_terminal_tests.inc` 承载 case40；`tools/test_other_path_production.py` 复用受控 Viewer 启动、项目内 settings/TEMP 和正常 WM_CLOSE，且已接入 `tools/validation_policy.json` 的既有 tooling 验证入口。没有增加新 gate 或状态 Authority。

- phase0：真实 RecipePreview 单次开工及 2.5 s 争用/supersede；真实 RecipeSave queued worker 由新 submission supersede，并经正常 mailbox/accounting 收尾；常规/自定义压缩由原 generation 取消；Compare pane 真实 proxy/detail request 由原 upgrade owner 取消；regional OCR 在本地准备阶段由 CancelOcr 取消，不进入识别。
- phase1：真实 WebP 解码后进入 heavy wait，测试持有者保持 mutex；正常 WM_CLOSE 设置原 shutdown authority，两个自有 worker 正常退出。EXE exit=0，`acquired=0/business=0/output_created=0`，源与副样本字节保持，无新增 JPEG，没有启动外部编辑器。
- helper unit 另覆盖 pre-cancel、获得许可瞬间取消、竞争、shutdown、predicate 异常后的 RAII 释放。case10 在持有者不释放 mutex 时实测 preview cancel/join 为 **16 ms**，真实 ERROR_CANCELLED completion 经正常 handler 消费，`holder_retained=1`，`COMPLETE failures=0`。
- 观测 record 只记录原 worker 的 lane/TID、wait、FILETIME 和 cycles，不参与开工、取消或发布。UI 在 worker join / 原 terminal accounting 后记录同一 record 的 `settled` 快照，避免仅依赖可被取消的 worker 日志写入；不伪造 completion。

最终统一入口 case40 的观测如下。wait 是 admission 总等待时间，包含人为持锁；短任务的总等待不能称作“取消信号到退出”时间。

| 实际 lane / 场景 | admission wait | predicate checks | thread cycles |
| --- | ---: | ---: | ---: |
| RecipePreview 单任务 | 0.0015 ms | 2 | 6,638 |
| RecipePreview 争用 + supersede | 2532.4775 ms | 329 | 4,470,211 |
| RecipeSave 争用 + supersede | 2545.1735 ms | 329 | 4,805,999 |
| 常规压缩等待取消 | 35.0803 ms | 5 | 55,205 |
| 自定义压缩等待取消 | 32.7110 ms | 5 | 55,555 |
| Compare detail 等待取消 | 12.6133 ms | 3 | 47,518 |
| OCR regional 等待取消 | 16.8319 ms | 3 | 25,856 |
| WebP 正常关闭取消 | 219.1202 ms | 29 | 467,145 |

各项 GetThreadTimes 的 user/kernel 差值在本次 FILETIME 粒度下均为 0，不代表零 CPU。PDH 只保留本轮子进程日志中的 worker PID/TID：preview 的 3 个有效样本覆盖 2293.25 ms，context-switch raw counter 增量 **156**；save 的 2 个有效样本覆盖 1325.88 ms，增量 **91**。其余短任务没有有效窗口，标 unavailable，不写成 0。整体 PDH 为 **PARTIAL**；本机单次全局计数采集约 1 s，计数窗口不等于精确 admission 边界，上下文切换也不等于 mutex wakeup。H2 据此保留有界取消检查，不声称性能提升或“无轮询”。

### 最终整合验证与证据

- `out/audit-execution-20261028/continuation/preflight.log`：本次验证 G0 PASS；同次不重复 G0。
- `continuation/unit-integrated.log`：PathUtils / ImageCacheRuntime / AsyncLifecycle **3/3 PASS**。
- `continuation/build-measured.log` 及 `continuation/auto-final.log`：最终 Qiewer、两 Provider、独立 probe 及 release validation targets 均编译成功；实际主 EXE 已运行新增 case40。
- `continuation/auto-final.log`：统一 Auto 对外部 catalogue Python consumer 无可靠增量覆盖，按既有入口回退 Full。**167/167 非 soak CTest PASS，0 失败、0 跳过，158.50 s**；真实 AI fixture 已显式传给 AiExportCommit。PDF facade **61.60 s PASS**，没有改阈值或 fail-safe。其后的 tooling/source/policy 检查及 case10、case34、case40 全部 PASS。
- 最终 case10 原日志：`out/validation/tool-bb35240015364fb38ffcf373dc792753/0/Logs/Qiewer.log`；case40 原日志及 `heavy_admission_pdh.json/.log`：`out/validation/tool-64744cbc365246e3ae1fd0b273dc80f0/0/`。phase0 六 lane 5.406 s，phase1 WebP 正常关闭、全程七 lane、exit=0。`continuation/case40-final.log` 也保留此前直接执行七 lane 的成功结果。
- 首次 case40 测试准备中的 const native_handle/authority API 编译错误、TEMP 尾分隔符及日志字段匹配错误均已修正，失败日志保留。未修改产品取消语义、测试时限或识别/外部编辑行为来凑 PASS。
- `continuation/soak-reuse.log`：统一 Soak 入口确认 fingerprint 仍为 `c89af68faf79b5675571777504818cbd8b502f3de0c83c9299bb320800dd2534`，复用第 9 节实际 **900.88 s PASS**；没有把 G0 的模拟输出当作长期执行。
- A1/A2 真实 JPEG aliases / PNG 主程序与 raster Provider 证据、真实 PDF-compatible AI 独立 Provider 输出沿用第 9 节未变化依赖的成功证据。两个 Provider 本次仍由最终构建入口确认；没有把 synthetic 或 export PASS 当作独立视觉验收。

### 本轮关闭与外部边界

授权内的本地实施、可执行验证和 H2 决策均已关闭；缺失的 native AI / 独立参考图按用户选择跳过。当前实现只服从 Current Authority，本计划为 Historical 证据。

未进行 commit/push/PR/远端 CI、正式包安装、注册表/Shell 集成或 Explorer 视觉验收。未要求用户人工运行，也没有 HUMAN_REVIEW_REQUIRED，故未触发 dev Deploy/Verify。正式安装包 Explorer 外观保持 NOT RUN，不能从本轮独立宿主或受控 GUI 的 PASS 推导出来。
