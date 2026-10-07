# AGENTS.md

## 适用范围
本文件适用于整个 Qiewer 仓库；子目录存在更具体的 `AGENTS.md` 时同时遵守。

## Architecture First
- `docs/QIEWER_ARCHITECTURE_STANDARD.md` 是当前仓库最高架构标准；长期架构修改必须以 Final HEAD 代码事实和该标准为准。
- `docs/README.md` 是当前文档导航入口；只有其中 `Current Authority` 明确列出的文档才属于当前 Authority，不能因文件位于 `docs/` 根目录就自动视为当前标准；`docs/history/` 只保存历史证据，不得覆盖 Current Authority。
- 按变更 scope 读取最小必要 Authority：Runtime / Cache / Async 读 `docs/QIEWER_OWNERSHIP_MATRIX.md` 与 `docs/QIEWER_RESOURCE_AND_ASYNC_RULES.md`；Surface / Color 读 `docs/QIEWER_DATA_AND_COLOR_CONTRACT.md`；Document / History 读 `docs/QIEWER_DOCUMENT_MODEL.md`；Worker / Process 读 `docs/QIEWER_PROCESS_BOUNDARY.md`；跨架构或框架规则修改再读 `docs/QIEWER_ARCHITECTURE_STANDARD.md` 与 `docs/QIEWER_DEVELOPMENT_RULES.md`。
- 禁止建立第二 writable authority、Global Decode Scheduler 或 Global CacheManager；Worker 不自动成为 Session Owner；Generation 只能由原 Runtime/Session authority 递增/失效。
- 架构代码变化必须同步更新受影响的 current docs；`docs/history/` 及明确标记 Historical/Superseded 的文档不得当作当前标准。
- 子目录 `AGENTS.md` 可以增加更具体规则，但不得覆盖本文件的 Architecture、Thumbnail 或 Shell 安全边界。

## Repository Structure / Framework Discipline
- 新功能优先扩展现有 Runtime / Session / Service / Policy；未证明现有 owner 无法承载前，禁止新建第二套 Manager / Controller / Cache / Runtime。
- 同一规则只能有一个 Authority。格式列表、badge policy、release target list、installer effective source、Restore authority 等不得在多个文件各维护一份 whitelist；派生列表必须由单一 Authority 生成或由契约测试验证同步。
- Production helper 只执行、适配或传输，不反向拥有 UI、Session、History、Generation 或 Persistent state；Service 执行，Runtime/Session 决策，ViewerApp 只组合。
- 仓库根目录只放入口级 build/config/version/README/AGENTS 文件；共享正式 fixture 放 `tools/test_assets/`，子模块独有 fixture 可放对应模块的 `tests/fixtures/`；运行生成物放 `test_artifacts/`、`out/` 或专用 ignored 目录。
- patch、日志、截图、临时输出、人工对比图不得提交到仓库根目录。
- 新 subsystem 若需要新增超过 2–3 个 production 文件，先确认目录归属与唯一 owner；不得继续把 root、`src/main.cpp` 或 `tools/` 平铺成第二套组织结构。
- Current docs 只保留仍约束代码的规则；计划/审计完成后移入 `docs/history/`（视为 Historical/Superseded）或明确标记 Historical/Superseded，不得继续作为当前实现 Authority。

## 接管、续跑与 GitHub 长任务
- 本批首次接管时才读取当前 TASK、根目录 `AGENTS.md`、`docs/BUILD_AND_CI_LESSONS.md`、相关 workflow 和必要文件；内容未变化时，后续 turn、超时恢复或用户说“继续”不得重新读取、重扫仓库或重跑已 PASS 项。
- 续跑直接复用已确认的 Branch/HEAD、Commit、PR/Run、已 PASS Gate、失败日志和下一执行点；只有外部状态可能变化时才检查对应 PR/Run。
- GitHub 为唯一代码源；当前工作单元开始后，以其工作分支 HEAD 为基线，不直接修改 `main`。按 TASK 顺序执行，当前项完成并合并后才进入下一项。
- 采用批量闭环：一次读取完整错误/日志，按根因统一做最小修复；接口变化后全仓搜索旧引用；开发阶段只跑必要 targeted contract/test。
- 定向验证全 PASS 后再跑完整 Gate；失败则批量修复形成新候选后重跑。本地全绿后才 commit、push、跑远端 CI；禁止“一条错误一次 push/完整 CI”。
- Windows Actions 固定使用 `[self-hosted, Windows, X64]`，禁止 GitHub-hosted；复用 Runner 环境和缓存，只跟踪当前 Run。
- `queued` / `in_progress`、Runner 排队、下载、bootstrap、构建和测试均属于正常等待，不是阻塞，不得因此结束当前 turn。禁止 30–60 秒固定短轮询；按阶段预计耗时低频检查，状态未变化时不重复查询或汇报。
- 普通编译、contract、测试和代码问题自行解决；只有产品语义无法确定、范围需要扩大、需要未授权高风险操作或确实无法继续时才询问用户。
- 关键状态变化时更新现有 GitHub PR/进度记录中的最小 checkpoint：Branch/HEAD、Commit/Run、已 PASS、当前阻塞/根因、下一执行点。不要建立第二套状态系统。
- 中途汇报最多 3–5 行，只写本轮新增事实、当前结果/Run、阻塞（如有）和下一执行点；发送后继续执行。

## Build / CI Lessons
- `docs/BUILD_AND_CI_LESSONS.md` 只记录已经确认、以后可复用的失败模式和根因；不要把一次性状态写进去。

## 缩略图视觉契约
- Thumbnail Provider 与 Baked Badge 的格式参与、视觉、共享实现和缓存刷新规则以 `docs/QIEWER_THUMBNAIL_AND_BADGE_CONTRACT.md` 为唯一 Current Authority；不得在 Provider、AGENTS 或其他文档复制第二套格式/样式 whitelist。
- 子目录规则与 Thumbnail 契约不得突破下方 Shell 集成安全边界。

## Shell 集成规则
- Provider 像素、Explorer 缓存、文件关联、ProgID、Thumbnail Handler、Icon Handler、叠加层必须分层取证，未检查 CLSID、DLL 路径/版本、ProgID、`TypeOverlay` 前不得先归因缓存。
- 程序小标只服从 Windows 当前真实默认启动程序：优先 `UserChoice\\ProgId`，否则扩展名真实默认 ProgID；`OpenWithProgids` 绝不能当默认程序。
- 仅在真实默认程序不存在时，Qiewer 才可按既定规则临时写空 `TypeOverlay`；必须备份原值并在真实默认程序出现、关闭接管或卸载时恢复；非空第三方值永远优先。
- `DefaultIcon`、`IconHandler`、Thumbnail Handler、`TypeOverlay`、`Treatment` 职责独立，不得挪用其他层修问题。
- 安装、应用内修复、验证、升级迁移、卸载逻辑必须一致；只恢复 Qiewer 自己写入且仍由 Qiewer 持有的值。
- Provider 输出变化时按需要同步更新 Provider 标识、版本化文件名和缩略图缓存修订号。

## 诊断与安全
1. 先用用户原始问题文件在独立缩略图宿主复现并记录 HRESULT、位图尺寸、Alpha、输出和小标。
2. 再检查扩展名、SystemFileAssociations、ProgID、CLSID、DLL 路径/版本、`TypeOverlay`、缓存；对比独立 Provider 与 Explorer 输出后再决定改哪一层。
3. 独立验证通过且获得系统集成授权后，才做真实 Explorer 验收。
- 禁止结束/重启 `explorer.exe`；禁止在真实机器运行 `regsvr32`、`DllRegisterServer`、`DllUnregisterServer`；禁止把开发目录 Shell Extension DLL 加载进真实 Explorer。
- 未经用户明确授权并再次确认具体命令/目标/影响，禁止修改 HKLM、HKCR、Program Files 或 Windows 目录。
- 常规修改和生成物限制在项目目录及其构建/输出目录。

## 验证分级 Authority
- `tools/validation_policy.json` 是验证分类的机器 Authority，`tools/run_validation.ps1` 是统一执行入口；不得在 workflow / BAT 中再维护第二套独立分类表。
- 所有改动先跑 G0 Preflight；普通完整 CTest 必须排除 `soak` 标签。开发/PR 迭代的 Auto 只跑快速验证，命中 soak scope 时提示交付前检查，不直接执行长稳态测试。
- 相关实现收敛、构建与快速验证通过后，在交付验收/正式发布阶段通过统一入口执行 Soak；匹配的 PASS 可复用，scope fingerprint 变化或缺少有效 PASS 时执行。显式稳态诊断使用 `-Mode Soak`，强制重跑使用 `-Mode Soak -ForceSoak`。
- 已 PASS 的长 Gate 可在 scope 未变化时复用；修文档、PNG/Release 脚本、Installer 或其它无关模块不得机械重跑 15 分钟 3D soak。
- Release 脚本引用的 `tools/*.py|ps1|bat` 必须在任何编译前完成存在性和 Python syntax 校验，禁止运行十几分钟后才发现失效入口。

## 验证与交付
- 共享小标、注册路由、Provider 版本或缓存修订号变化时必须新增/更新契约测试。
- 涉及文件解码、Provider、色彩或格式行为时，必须使用受影响格式的真实样本；涉及 EXR/HDR/AI 时不得只用合成样本。
- 验证阶段、分类与执行入口以 `tools/validation_policy.json` 和 `tools/run_validation.ps1` 为 Authority；workflow / BAT / AGENTS 不再复制另一套固定执行顺序。
- 静态检查、编译、独立宿主、受控启动、安装包、真实 Explorer 外观分别报告，禁止互相代替。
- 只有安装后的正式包在 Explorer 中完成受影响文件验收，才能报告视觉通过；否则明确标记待验收。
- Task 要求人工验收或返回 `HUMAN_REVIEW_REQUIRED` 时，必须先把本轮已验证的完整运行包部署到 `%LOCALAPPDATA%\Programs\QiewerDev\Qiewer.exe`，再对同一构建目录运行 `tools/dev_run.ps1 -Mode Verify -BuildDir <本轮构建目录>`，核对固定 EXE 与本轮构建的 SHA256；ZIP 隔离 Candidate 也适用。此类 Task 授权仅为交付写入固定 dev 目录，不授权注册表或系统级操作；不得改让用户运行 Candidate/build EXE。
- 部署以本轮已完成的内部编译和相关验证为前提，使用 `tools/dev_run.ps1 -Mode Deploy -BuildDir <本轮构建目录>`；用户明确要求跳过 Gate 或测试时，仍须按其要求完成构建与部署，不得把中途编译产物当作最终产物。工具不支持隔离 Candidate 时，在不削弱来源、锁定、`last_good` 和哈希校验的前提下解决；未完成 Deploy/Verify 不得报告可人工验收。固定运行版正在运行或文件被锁定时，报告并等待用户关闭，不得默认结束进程。
