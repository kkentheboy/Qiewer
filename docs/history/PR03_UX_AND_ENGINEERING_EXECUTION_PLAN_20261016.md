# PR 3 执行计划：体验与工程完善

状态：**Historical / 本轮候选已完成内部验证与固定 dev 交付；完整人工验收待完成**。编制日期：2026-10-16；执行更新：2026-10-17。当前变更尚未 commit / push，未创建 PR，不宣称 PR 3 已合并或全部视觉验收完成。

本轮执行起点为 `30adef20bf6a0d5f70ed99318d1d1f499f422286`（已合并 PR 1 / #73、PR 2 / #74），工作分支为 `codex/pr03-ux-engineering-20261017`。用户在本轮明确要求 sub 协助执行；本文件自身仍不构成外部写入、系统集成或发布授权。原有 `docs/README.md` 修改及其他未跟踪用户文件保留，不清理、不纳入本轮验证结论。

### 本轮候选与验证记录（非 Authority）

- 三个固定 `gpt-5.6-luna / max` sub 分别协助 A/F、D/E、B/C；主 Agent 复核并集成共享文件、Authority 与 workflow，真实构建、CTest、GUI 和交付由主 Agent 执行。
- A：OLE 与 WM_DROPFILES 共享路径解析；多图通过原 initial-path ticket 异步验证、按路径语义去重，不替换 RAW companion。dirty 确认后再检查原 ticket，并由 FolderBrowseRuntime 安装显式来源。普通 Open 仅在接纳后切回目录来源；文件结果刷新不扩展集合。Compare/独立格式保留原路由，额外项明确报告，不批量开窗或覆盖其他栏。
- B：保留 Compare active-pane、捕获与同步 owner；新增当前窗口最多 20 条/每条 2048 字的只读通知记录及逐项查看入口。压缩提交后摘要显示实际路径、输入/输出字节、格式、尺寸和源保留状态；未知尺寸/格式明确显示未知。
- C：设置搜索派生现有控件标签、分区、tooltip 和快捷键定义，不索引密钥/路径输入内容，不保存配置；结果定位复用原 tab/scroll/focus。保留快捷键组现有恢复默认，不复制默认值表。Quick/Advanced/OCR parent canvas 与 PSD/AI native canvas 补只读 F1 帮助，文本/IME/捕获优先。
- D：Auto 纳入已提交与 tracked 暂存/未提交修改，新文件通过 ChangedFiles 显式提供；混合分类执行并集，未登记工具报告 NOT_RUN。Full 显式构建 Qiewer 与原验证 aggregate，CTest 排除 soak。安装器从当前正式源码派生 stage 输入，缺条件失败，实际调用 Inno 编译；不执行安装器。workflow 保留 self-hosted、原失败汇总，编译前执行既有 G0。
- E：隔离测试实际复现缺 digest 放行、保留 marker 后 DLL 被替换、OpenCV 错版本占位树绕过 archive 校验。PDFium 复用上游 archive digest，在既有 REVISION 中记录安装结果派生 DLL 摘要，缓存早返/导入校验实际字节；无效缓存不被静默覆盖。该派生摘要针对已复现外部二进制身份失败：Git/版本号/主键/事务/唯一约束/类型与普通测试均不能识别运行时缓存字节被替换，未新建 manifest 或第二版本 Authority。OpenCV 复用既有 pinned archive SHA；移除 path-only tree 早返与 workflow tree seed。NASM/AdvancedPreview 来源已只读核对，未扩展为依赖升级或执行未知二进制。
- F：主 Agent 真实运行新缓存测试先得到 RED：旧 meta + 替换后的 JPEG 被错误接受；补现有 physical identity fingerprint 和跨实例命名锁后同一测试 GREEN，保留有效 pair 的缺源 fallback。用户路径状态复用 AtomicFileWriter flush/write-through；未声称测试证明断电耐久。

初始 G0 与集成 G0、FolderBrowse owner 测试、TemporaryGroup 故障测试、依赖隔离行为测试已 PASS。首轮 Full 为 155/156，唯一失败为 UI contract 仍固定旧单项入口字符串；保留落点断言并适配共享入口后定向 PASS。设置 GUI 首测暴露跨进程 Edit 通知和固定搜索栏的测试适配问题，随后实测并修正低窗口分类按钮可读性：搜索结果暂用导航栏、清空恢复原分类。最终候选已重编并通过下列验证，不以早期 EXE/PASS 代替最终证据。

本轮 BuildDir 为 `C:/Users/Ken/Desktop/Qiewer/build`；证据位于 `out/pr03/`。

| 实际验证 / 交付 | 结果与证据 |
| --- | --- |
| `tools/run_validation.ps1 -Mode Full -BuildDir build` | PASS，主 Qiewer + 原验证 targets；非 soak CTest **156/156**。`out/pr03/full-validation.log`。 |
| 现有统一入口的真实 `Invoke-ToolingValidation` | PASS，实际运行语法、依赖输入、策略行为、UI contract、source validator、原生拖入和设置 GUI；不是只断言分类 JSON。`out/pr03/tooling-final.log`。 |
| 原生 OLE `IDataObject` / `WM_DROPFILES` 生产 case 34 | PASS，2/4/20/100 项、顺序/去重、混合拒绝原因、集合导航、dirty 取消、过时/重复请求、普通 Open 切源和通知容量；真实 OpenCV JPG 受控副本及生产编码的 PNG。日志在 `out/validation/tool-*/0/Logs/Qiewer.log`，准确路径见 `tooling-final.log`。 |
| 设置原生 GUI | PASS，实际 DPI **144 / 150%**，宽/低窗口搜索、无结果、清空、定位、只读 draft/INI、焦点/下拉/滚动、原 Save/Cancel/重开回归。`out/pr03/settings-gui-03.log` 及 `tooling-final.log`；截图含 `out/pr03/settings-gui-03/pr66-settings-gui-44480/settings-search-472x338.png`。 |
| PR 1/2 生产回归 | PASS：case 23 文件安全 **59**、case 33 后置身份 **14**、case 22 Split **42**、case 26 真实 RAW/JPG 配对 **55**、真实输入路由 **148** 项；测试创建的 Viewer 均退出。见 `out/pr03/regressions.log` 与 `regression-case-*.log` / `regression-input.log`。 |
| F 缓存故障试验 | 先 RED 后 GREEN；旧 meta/替换 image、空 fingerprint、有效缺源 fallback、meta 发布失败及双 writer。`out/pr03/cache-baseline-red.log`（原首次输出的保留副本）、`out/pr03/cache-green.log`；同一最终实现亦在 Full CTest 通过。 |
| E 依赖控制流与实际来源核对 | 隔离 mock PASS：`out/pr03/dependency-inputs.log`。另实际获取并校验 chromium/8009 上游包，现存 PDFium DLL 与包内字节一致，只迁移既有 REVISION 证据，DLL 未替换；随后真实 `-Offline` 复用 PASS：`out/pr03/pdfium-live-verification.log`。现存 OpenCV archive 与既有 pinned SHA 一致：`out/pr03/opencv-archive-verification.log`；未重新执行 OpenCV 自解包/完整 bootstrap。 |
| 正式安装器实际编译 | PASS，从本轮 BuildDir 派生 stage、原 registry cleanup generator、实际 Inno `/Q installer/Qiewer.iss`。`out/pr03/installer-validation.log`，产物 `dist/Qiewer_Setup_4.5.201.exe`；没有运行安装器。 |
| `tools/run_validation.ps1 -Mode Soak -BuildDir build` | 统一入口确认 scope 未变化，复用既有有效 PASS；未重复运行长测。`out/pr03/soak-validation.log`。 |
| `tools/dev_run.ps1 -Mode Deploy`，随后同一 BuildDir `-Mode Verify` | PASS，完整包交付 `C:/Users/Ken/AppData/Local/Programs/QiewerDev/Qiewer.exe`，build/fixed SHA256 相同：`BB7C618B46F7B7CE41501F9A0C8DEC5491881DC970B6A54B3DF8F1BB647F5796`。`out/pr03/dev-deploy.log`、`out/pr03/dev-verify.log`。未执行 Enable/Disable。 |

**HUMAN_REVIEW_REQUIRED / NOT_RUN：**从固定 QiewerDev 运行包完成完整 A2/B1/C1/U1 人工交互与视觉矩阵，包括专业混合格式、Compare 各落点/同步/捕获、各专业模式 F1/IME、100%/200% 和跨显示器；本轮自动 GUI 只有实际 150% 的证据。OCR 直接配置/认证入口未触发。真实系统/注册表、安装/卸载、Explorer 视觉、T05/T08 未执行且未开放。依赖 mock 不冒充完整 bootstrap 或 OpenCV 实际解包；已有完整 fingerprint 的缺源缓存仍 fallback，旧的无 image identity 元数据按 cache miss 重建。

本轮代码与受影响 Current Authority 同批保留。后续只能基于本轮最终候选/提交继续；未提交候选不能作为后续独立分支已继承的证明。人工复核应运行上述固定 dev EXE，不能换用早期 Candidate/build EXE。

以下保留原计划作为历史设计依据，不是 Current Authority，也不授权外部写入、部署或系统配置。实际已验证范围和限制以上方本轮记录为准；未验证目标不能被当成已有 PASS。

## 1. 目标、依赖与交付范围

目标：完成拖入集合、Compare 可发现性、通知、专业帮助与设置搜索，并补足既有验证分流及有证据的依赖/持久化缺口；保持 PR 1、PR 2 的文件保护和业务一致性。

前置：[PR 1 文件安全](PR01_FILE_SAFETY_EXECUTION_PLAN_20261016.md)、[PR 2 删除与功能一致性](PR02_DELETE_AND_BEHAVIOR_EXECUTION_PLAN_20261016.md) 均已合并。分支从包含两者的已提交版本开始，先复用最终接口和有效验证证据；不能使用旧工作区或旧二进制作为继承证明。

本 PR 对应报告 W08 的剩余体验部分、W09、W10、W11、W12 和适用的 W13 交付验证。PR 1/2 已完成的准确文件结果与删除文案不在此重复重构。

严格三个 PR 时，本文件的 A–F 工作包作为同一 PR 内可审查的顺序提交，不在不同分支各造一份共享状态。不能将未完成的必选包改名“后续优化”后仍宣布本 PR 全部完成；范围调整须明确记录，超出既有用户意图的产品决策再询问用户。

不纳入：启用 T05、修改远端分支保护、购买/重置额度、依赖自动升级、重写浏览/缓存/设置架构、开发 Shell DLL 注入 Explorer、真实机注册表/安装卸载验证。T08 在可恢复隔离环境且获授权后单独验收；普通 CI 绿色不代替该边界。

## 2. 开工核查与当前事实

编制参考 HEAD `72f3572e6170506c3167bc9e86363ad4a2d32cf3`。实施时用合并 PR 1/2 后的最终代码重查受影响项，不重扫未变化部分。

| 已核对现状 | 设计影响 |
| --- | --- |
| OLE、WM_DROPFILES 主要取首个可用对象，已有多项只开第一项提示 | 多文件拖入是新增产品能力，不能仅删除 break 就算实现 |
| FolderBrowseRuntime、CompareSessionRuntime 已拥有导航/分栏状态 | 拖入集合和反馈扩展现有 owner，不新增 BrowseManager |
| ShowToast 为单槽；已有恢复记录菜单 | 增强重要消息可找回性，不能声称当前没有恢复入口 |
| 已有 ModeGuidance/模式专属行为；Compare hover 已影响活动栏 | 先列现有帮助和交互，再补缺；不改动当前鼠标捕获归属 |
| 设置已验证重复/保留/无效快捷键并定位冲突控件 | 不重建第二套冲突系统；搜索复用现有设置定义 |
| Auto 非 production 改动主要只跑 G0，混合规则未显式覆盖全部类型 | 在现有策略/入口扩充分流，不新增第二验证系统 |
| Get-ChangedFiles 当前读取已提交 diff | 未提交/暂存/新文件范围不能被误当作无改动；需明确支持方式和测试 |
| 远端 Windows workflow 已构建并运行非 soak CTest | 不宣称整个 CI 失效；核对 installer/tool 的实际执行缺口 |
| PDFium 现存 DLL 可直接返回，digest 缺失时下载仍可继续；OpenCV 部分缓存只查存在 | 保留已有摘要防护，先证明错误产物被接受的具体路径 |
| 临时组状态未明确 durable flush；JPEG/meta 分两步更新 | 用户状态与可重建缓存分别处理，不直接上全套事务基础设施 |

先读根 AGENTS、docs 索引、架构标准、Ownership、Resource/Async、Data/Color、Document Model、Process Boundary、Development Rules、Build/CI Lessons、实际 workflows、验证策略和执行入口。UI/人工验收读 WINDOWS_REAL_ACCEPTANCE；交付读 DEV_RUN；涉及 RAW 色彩验收才读取 RAW corpus；触及 Thumbnail/Badge 时读取唯一契约。

## 3. 工作包 A：多文件拖入集合

### 3.1 产品语义默认方向

| 输入/场景 | 默认方向与待核对点 |
| --- | --- |
| 普通多图 | 建立一次拖入的有序输入集合，前后导航限于该集合；顺序使用数据源可提供的实际顺序，不谎称 Explorer 的全目录排序 |
| 重复项 | 按既有路径语义去重、保留首次位置；不为去重创建内容 hash |
| 混合普通图/PDF/PSD/AI/HDR/EXR/3D | 先核对现有可浏览/独立窗口策略；首版复用既有格式路由。可进入集合者进入，其他项明确说明路由/拒绝原因；不自动同时打开几十个专业窗口 |
| Compare 落点 | 保留鼠标落点分栏规则，首个可接受项替换落点；额外项不得偷偷覆盖其他栏。是否提供后续选择复用现有 Compare owner，不能静默丢弃 |
| 目录、坏路径、不可读、空输入 | 复用既有支持规则并说明接受/拒绝数量；不顺便新增递归导入 |
| 当前 dirty/正在保存 | 复用现有保存/放弃/取消及 admission；取消不安装新集合，不提前清旧内容 |
| 再次拖入/改用 Open/文件夹浏览 | 新接纳请求取代旧输入来源；切换时点由原 owner 提交，不让旧异步结果回写 |

混合格式若现有路由无法给出一致行为，主 Agent 先提出有限选项及用户影响再确认；不能用“实现方便”将原有专业格式支持取消。上述默认不是格式 whitelist，实际支持集仍来自现有单一格式 Authority。

### 3.2 实现与生命周期

OLE 与 WM_DROPFILES 复用一个最小输入解析结果，携带有序路径、拒绝原因和数量。解析层不拥有导航、generation 或 Session。FolderBrowseRuntime 扩展已有输入来源/导航投影；如现有 owner 无法承载，先写出实际原因再决定最小接口，不直接新建 owner。

接纳与提交分开：先解析、决定目标、通过 dirty/模式规则，再由对应 owner 安装集合并启动当前项。generation/cancel 沿用现有 authority。拒绝/取消保留旧集合与视图；新源加载失败按现有失败/fallback 语义显示，不将旧画面当作新文件可编辑像素。关闭先失效输入请求和 owner，再 drain/join。

## 4. 工作包 B：Compare、结果信息与通知

- Compare 增强活动栏、同步缩放/平移状态及交换/替换反馈，复用 CompareSessionRuntime；保留 hover、捕获手势和同步策略，不引入另一 activePane 可写值。
- 压缩结果展示实际输出路径、输入/输出字节与格式、真实尺寸、是否节省空间及原件状态；以真实测量/提交数据为准，失败/未知值显示未知，不编造百分比。
- 通知按成功、进行中、冲突/失败、未知提交/恢复分级。普通成功保留短 Toast；重要结果提供现有持久入口或最小可找回投影；不把全部结果改为模态弹窗，也不无界堆队列。
- 异步旧结果可以记录本次真实结果和恢复义务，但不能盖过较新任务的进行中状态；消息归属使用既有 request id，不创造业务 generation。
- 明确动作按钮只替换确有歧义的 Yes/No；保持 Enter/Esc/关闭和默认焦点保护编辑成果。成功结果可打开所在文件夹，必须使用实际提交路径。

新增通知数据若只是显示记录，定义容量与淘汰；恢复记录仍由原文件事务/历史 owner 管理。通知列表不得成为恢复、Undo 或文件身份的第二 authority。

## 5. 工作包 C：帮助与设置可发现性

先制作模式表：普通浏览、轻量/完整编辑、Compare、Sequence、PDF、PSD、AI、AdvancedPreview、OCR 各自已有帮助、完成/取消、F1/Esc、输入控件与 IME。只补实际缺口，复用 ModeGuidance 和专业窗口现有帮助。

设置搜索复用既有设置定义/标签/分类作为候选索引；支持关键词、定位、匹配提示、无结果、清空恢复。搜索不改变配置值，不在每次输入时保存。单项恢复默认必须来自现有默认值定义，不能再写一份默认表。快捷键继续使用现有 ValidateShortcutSet 与定位逻辑，仅补搜索/冲突可发现性。

搜索过滤、滚动和焦点要一起设计：被隐藏控件不能继续接收键盘；定位后保留键盘可达性；IME 组合中不吞 Esc/Enter/F1。100/150/200% DPI、窄窗口、跨显示器按实际受影响范围验证；不借机重做已完成的设置分类/布局。

## 6. 工作包 D：既有验证入口的分类与执行

Authority 仍是 `tools/validation_policy.json` 与 `tools/run_validation.ps1`。本表是待验证目标，不在 workflow/BAT 再维护第二份永久分类表。

| 改动输入 | 应证明的实际执行 |
| --- | --- |
| docs-only | G0；不机械启动编译和长测试 |
| production | 构建实际受影响生产目标与既有验证 targets；普通完整 CTest 排除 soak |
| installer/version-only | 对有效 include 后安装器源码的现有专项检查；在具备依赖时真实 Inno 编译/打包；缺条件明确 NOT_RUN/失败，不能默默降为 G0 后宣称完成 |
| tooling/validation-only | 被改工具的行为测试、语法、引用/target 覆盖；不只有 JSON 分类断言 |
| 混合 | 相关执行取并集，不能由较轻类别覆盖较重类别 |
| 暂存/未提交/新文件 | 明确纳入本地候选范围或显式传入变更集的方式；避免 Auto 只看提交导致遗漏；不要意外纳入用户无关未跟踪产物 |
| soak 相关 | 开发 Auto 仅提示交付检查；验收阶段沿用现有 scope/PASS 复用；不修改既有长测强度 |

先扩展 `tools/tests/test_validation_policy.ps1` 等既有行为入口，模拟变更集并记录实际执行了哪些命令；再在所需环境运行工具/安装器真实验证。G0 仍须在编译前完成 release 引用存在性和 Python syntax 检查。

保留正式 `tools/validate_source.py` 入口的 effective source 展开；内部实现脚本单独失败不构成删除原断言的理由。保留现有 CI 的失败汇总：当前 continue-on-error 步骤后有最终失败判断，不能只删 continue-on-error 或只加一个永远成功的步骤。

Windows workflow 继续使用 `[self-hosted, Windows, X64]`，复用环境与缓存。源码修改和验证策略同时审查；不修改远端 branch protection 或仓库权限。需要正式发布阻断的现有边界继续保留，不给普通 UI 检查另起 gate。

## 7. 工作包 E：依赖来源与缓存校验

1. 列出 NASM、PDFium、OpenCV 等实际来源/版本、下载入口、缓存入口和已有校验；包含 bootstrap_core_archives、bootstrap_deps、setup_pdfium、workflow 的缓存导入，避免只修下载分支。
2. 在项目内隔离 fixture、mock 网络/解包/工具执行，构造错误版本、截断产物、缺摘要、错误缓存仍被接受的具体失败。不执行未知二进制、不污染真实 _deps、不读取 token。
3. 优先让既有版本/来源/摘要检查在全部入口兑现，缺失证据清楚失败；保留审核过的离线构建路径。
4. 如需新增 hash、manifest 或强制校验机制，先满足根 AGENTS 的例外要求：提供可复现失败，解释 Git、版本号、主键/事务/唯一约束、类型与普通测试为何不能解决该外部产物身份问题；不能把报告一句建议当作例外证明。
5. Action pinning 只在这轮确认的供应链范围中评估；若采用，保留版本说明和可审查升级方式，不建立第二份依赖版本 Authority。不能为了“全部统一”扩大依赖更新。

下载、安装、Git 写和任何 _deps 替换不交给 sub；主 Agent 也只在实施任务实际授权和项目范围内执行。没有必要下载即可用隔离模拟证明分支，真实来源兼容性另列所需验证，不能虚报离线/在线均 PASS。

## 8. 工作包 F：状态持久化与可重建缓存

临时收藏的用户路径列表是用户状态，JPEG/meta 是可重建缓存；分别写出成功保存承诺、异常退出和多实例语义。PR 1 已修的 owned stage/清理直接复用。

先故障注入证明实际影响：写 JPEG 后 meta 失败、两个 writer 交错、读取期间换位、源暂时不可用、旧 meta/新 JPEG。优先使用现有锁、原子发布、版本/源 fingerprint 校验与失败时 cache miss/rebuild；不默认新增 hash、永久恢复日志或 Global CacheManager。

用户状态若确认需要 durable flush，补在现有 store 的实际提交链，保留旧版本读取、busy/read-error/corrupt/unsupported 的拒绝写入规则。kill 测试只能证明进程崩溃情形，不能冒充真实断电耐久；无法测量的承诺明确保留限制。断开盘时现有 fallback 缩略图语义不可无故取消。

本包完成可以是“有针对性的故障试验表明当前保护足够，未新增代码”，但必须有证据和原因；不能把没有复现的缓存猜测写成已修复的数据丢失。

## 9. 实施顺序与 sub 协助

建议串行提交：D 验证分流 → A 拖入解析/owner 接线 → B Compare/通知 → C 帮助/设置 → E 依赖实证修复 → F 状态/缓存 → 最终整合。无依赖分析可并行，代码写入仍按文件独占；后面工作包变化后只重验受影响项。

固定 `worker=gpt-5.6-luna`、`reasoning=max`，最多三个 sub 并行。先分析后分配 patch；主 Agent 独占 main.cpp、CMake、验证策略/入口最终集成、Current Authority 和 workflow 的最终改动。sub 不自行删除、不可逆覆盖、Git 写、下载/安装、部署、系统/注册表操作或读取凭据/隐私文件。

| 轮次与 sub | 工作 | 交付物 | 主 Agent 复核 |
| --- | --- | --- | --- |
| 第一轮 A：拖入 | 两类输入解析、格式路由、owner 能力、Compare 落点与 dirty 流程 | 输入/目标矩阵、生命周期图、最小接口和可分配文件补丁 | 是否引入第二导航列表、首项之外是否静默丢失、旧结果是否可回写 |
| 第一轮 B：工程 | Auto、workflow、打包、工具及依赖所有入口，只读分析优先 | 具体可复现缺口、测试补丁、现有校验复用方案 | 不虚报 CI 失效，不绕过安全约束，真执行与 mock 区别 |
| 第一轮 C：体验 | 帮助、设置、Compare、Toast 现状与键盘/DPI | 现有能力表、缺口和文案、独立设置/帮助文件补丁 | 不重复快捷键保护，不改 session authority，不隐藏失败 |
| 第二轮复用 A | A 的导航/取消回归；先以只读复查 B/C 集成影响 | 受影响测试与反例 | 是否真实进入生产调用链 |
| 第二轮复用 B | F 缓存/状态故障分析与非破坏模拟 | 复现序列、用户影响、最小修复或无需修改证据 | 不做过度事务化、不将 kill 当断电 |
| 第二轮复用 C | 全功能键盘、帮助、可访问性与提示一致性检查 | 场景表、实际命令/结果、NOT_RUN | 不用源码 token 命中代替 GUI 验收 |

任务卡模板：

> 处理 PR 3 的【工作包/分配文件】。先读根 AGENTS 与本计划相关 Authority，以已合并 PR 1/2 的最终代码为准。说明现有 owner、实际用户入口、拟扩展接口、取消/失败/关闭责任。先报告现有能力与可复现缺口，再做分配范围内可逆修改。不得 Git 写、删除、下载/安装、部署、系统操作或读取凭据；共享 main.cpp/CMake/workflow 只给集成建议。返回 diff、测试入口、命令与真实结果、NOT_RUN、风险和待决策项。

主 Agent 审每个 sub 的命令、修改、证据与权限判断；不能直接转述其结论为最终结论。真实文件故障测试与需要终止本请求进程的测试由主 Agent 执行。sub 编码完成不等于工作包验收完成。

## 10. 验证矩阵与执行方式

以下用例初始均 **NOT_RUN**。每包实施时绑定既有测试入口或新增并登记的测试，不建立新的契约冻结或独立状态系统。

| ID | 场景 | 核心断言 |
| --- | --- | --- |
| A1 | OLE/WM_DROPFILES，1/2/4/20/100 项、重复、坏路径/目录 | 顺序、数量、拒绝原因一致；集合内导航正确 |
| A2 | 普通/专业混合格式、Compare 左右/多栏落点 | 路由真实；不批量开窗或覆盖其他栏；额外项有解释 |
| A3 | dirty 保存/放弃/取消，保存中、重复拖入、旧结果、关闭 | 原编辑与集合保护；owner 当前性、失败和任务退休正确 |
| B1 | Compare hover/捕获、同步、交换、加载失败 | 状态投影与真实 owner 一致；图像和视图不无故跳变 |
| B2 | 压缩输出变大/变小、不同尺寸/格式、部分成功/未知 | 真实字节、尺寸、路径、源去留；不编造节省率 |
| B3 | 连续/乱序通知、切窗、恢复入口、取消/关闭 | 较新任务状态不被旧结果覆盖；重要记录可找回、资源有界 |
| C1 | 各模式 F1/Esc/Enter，文本框、IME、已有帮助 | 补缺不抢输入；退出不丢编辑，完成/取消一致 |
| C2 | 设置搜索/无结果/清空/定位/默认值/冲突/重启 | 搜索不改值；单项默认来源唯一；原冲突保护仍生效 |
| U1 | 100/150/200% DPI、窄/低窗口、键盘焦点、可访问性 | 可读、可达、无隐藏控件抢输入；按实际 UI 证据报告 |
| D1 | docs/source/installer/version/tools/混合、未提交候选 | 模拟分流与实际执行均覆盖；相关失败传到最终结果 |
| E1 | 错版本、截断、缺/错摘要、缓存与离线来源 | 已有校验不可绕过；未知产物不被当成已审核 |
| F1 | 双 writer、JPEG/meta 中断、缺盘、异常退出、状态读取失败 | cache miss 可重建；用户状态不被空覆盖；耐久结论不夸大 |
| R1 | PR 1/2 受影响文件保护/删除/保存/Undo 回归 | 体验/工程更改不削弱先前修复与 fail-closed |

执行 G0 Preflight 后进行 targeted 测试，收敛后显式构建主 Qiewer 和受影响 helpers，并通过统一入口 Full 执行非 soak 完整测试。D 包测试中 mock 只验证分流，实际构建/打包/运行另留证据。需要真实 AI/HDR/EXR/RAW 等行为时用真实样本受控副本，不能只用合成图。

GUI/事件循环验证先读 gui-safe-startup-protocol skill，设置项目内隔离根、短时观察和退出条件；只处理本请求进程。运行结果保存 test_artifacts/out。适用 Soak 在交付阶段按现有有效性条件执行/复用；不因无关帮助文档机械重跑，也不因文件名像 2D 就排除共享依赖。

## 11. 实施前需要回答的设计问题

| 问题 | 推荐思考顺序 | 所需输出 |
| --- | --- | --- |
| 拖入集合的来源模型怎么接入现有浏览？ | 先看 FolderBrowseRuntime 当前输入投影，再比较可复用接口与最小扩展 | 单一 owner、切换/失败/取消时点；不能只给一个新增 vector |
| 混合专业格式/Compare 的额外文件怎么办？ | 先复用实际格式路由，比较有序集合/明确排除说明/现有选择入口 | 可向用户解释的行为表；无批量弹窗、无静默覆盖；语义冲突再确认 |
| 重要通知怎样可找回？ | 先复用已有恢复/结果入口，再考虑有限展示记录 | 显示记录与文件恢复 authority 分离、容量、过期和键盘路径 |
| 设置搜索索引从哪里派生？ | 查看现有设置定义和控件元数据，比较派生索引与最小只读适配 | 无第二默认值/能力来源，过滤与焦点一致 |
| Auto 如何包含本地候选？ | 比较传入显式 changed set 与获取 tracked staged/unstaged 变化 | 与远端提交范围一致的测试；不把无关 untracked 产物自动判为源码 |
| 依赖/缓存是否真的需要新增机制？ | 先有可复现失败，再看已有版本/摘要/锁/事务能否修复 | 例外必要性或无需新增的证据；不默认建立 manifest/hash/gate |

这些是设计任务，不是自动审批清单。主 Agent 可按证据解决；产品行为无法从现有语义确定、范围扩大或系统操作才另询用户。每包记录最小设计结论和真实验证于已有 TASK/PR，无既有记录时用本轮交接，不新增专门状态系统。

后续主 Agent 可直接使用：

> 以本文件完成 PR 3，起点须包含已合并 PR 1/2。按 sub 两轮分工先核对现有能力和问题证据，再决定 A–F 的最小实现，主 Agent 集成共享文件。保持现有 owner、文件保护与 T05 fail-closed；不把体验目标扩大为架构重写或系统集成。各包必须有实现/无需修改证据和实际验收，mock 与真实执行分开报告。PR/推送/部署按本轮授权执行；不以旧候选 PASS 证明最终整合版本。

## 12. 完成、交付和回退

- A–F 各包有实际实现或有证据的无需修改结论；未交付范围明确列出，不能用总 CI 绿色覆盖未执行项。
- 多文件集合和专业格式/Compare 路由有明确用户行为；原 Session、保存、导航 generation 和缓存 owner 保持单一。
- 必要结果准确性来自 PR 1/2；本 PR 的通知/帮助/搜索只投影真实状态，没有第二恢复/设置 Authority。
- Auto/工具/安装器分流有行为测试和所需真实执行；依赖修复满足已有安全要求，不默认增加 hash/manifest/gate。
- 最终代码、受影响 Authority、PR 模板证据和已知限制同批交付；未测的 T05/T08 保持独立未验收状态。
- 人工验收前主 Agent 完成内部验证，对同一 BuildDir Deploy/Verify 到固定 QiewerDev，交付固定 EXE；锁定时等待用户关闭。不得执行 Enable/Disable 或真实 Explorer 集成。
- 软件回退沿用既有 Git/last_good；保留用户配置和兼容性，不靠清空缓存、用户状态或恢复记录掩盖回归。已经导出的用户文件不会因代码回退自动撤销。

本计划只规划工作，没有产品 PASS。后续完成后移入 history 或标记 Historical，以最终代码、Current Authority 与真实验收证据承接，不长期保留为第二实现标准。
