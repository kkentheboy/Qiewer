# Qiewer — ChatGPT Build / CI Lessons

> 这是给 ChatGPT 后续继续维护 Qiewer 时优先阅读的项目级踩坑记录。目标不是记录流水账，而是把已经发生过、可复用的错误类型固化下来，避免再次重复。

## 使用规则

- 接手任何源码修改、编译、CI、架构迁移或 Gate 排错前，先读本文件，再读当前 TASK 和实际 workflow。
- 这里记录的是“已经踩过且以后可避免”的错误类型；一次性的业务 bug 不必加入。
- 如果以后再次出现新的可复用失败模式，确认根因后继续追加，并写清“错误模式 / 根因 / 以后怎么防”。

## 已踩坑 01：删除或改名接口后遗漏旧引用

**实际发生：PR00**

- PR00 已移除 `CompareVersionItem` 和版本条 API，但编译单测、静态 contract、audit 仍保留旧接口引用。
- 首个真实编译错误：`tools/tests/test_compare_session_runtime.cpp(66): error C2039: CompareVersionItem`。

**以后必须这样做：**

1. 删除、重命名或改变任何 C++ 类型、函数、字段、接口后，立即全仓搜索旧符号。
2. 搜索范围不能只看 `src/`，必须同时检查：
   - `tools/tests/`
   - 静态 contract
   - audit / validation
   - CMake / build scripts
   - workflow / transform / generator（如涉及）
3. 在完整 Release build 前，先做一次旧符号零残留检查和相关定向 contract/test。
4. 生产代码、编译单测和静态契约必须在同一轮修改里同步更新。

## 已踩坑 02：文本/正则 transform 把普通调用误判成函数定义

**实际发生：PR00**

- 大型 `src/main.cpp` 的 transform 规则过宽，曾把普通 `if (Foo())`、多行条件/调用续行误认为函数定义边界。
- 结果误删了正常 CompareFill 逻辑并留下残缺结构，最终表现为 MSVC 语法错误。

**以后必须这样做：**

- 不使用“看起来像函数名 + 括号”这种宽泛规则删除大型 C++ 函数。
- 函数边界识别必须排除表达式/调用上下文，例如 `if`、`.`、`->`、`=`、`!`、`&&`、`||`、`?` 等。
- transform 后先检查被修改区域的结构完整性，再进入耗时完整编译。
- 对关键普通行为块（尤其 Compare / Viewer 主路径）增加保留性 contract，防止 transform 顺手删掉正常逻辑。

## 已踩坑 03：finalizer 假设“必须存在旧残留”

**实际发生：PR00**

- transform 已经正确做到零残留，但 finalizer 仍硬性要求找到一个历史残体，导致正确候选源码被判 FAIL。

**以后必须这样做：**

- finalizer / cleanup 应以“最终状态满足 contract”为准，而不是依赖某个旧错误一定存在。
- `0` 个旧残留应当是正常成功状态；只有出现未知或多余残留时才失败。
- 清理脚本尽量做到幂等：对已清理状态再次运行，不应制造新错误。

## 已踩坑 04：验证了错误的源码阶段

**实际发生：PR00**

- 普通 `qiewer-windows-gate.yml` 对原始 checkout 可以全绿，但 PR00 真正需要验证的是 `pr00-transform.yml` 生成的候选源码。
- 原始源码 Build PASS 不能代替 transform 后候选源码 PASS。

**以后必须这样做：**

- 每个阶段先确认实际 workflow 是否包含 transform / generator / patch / preprocess。
- 如果有，验证顺序必须是：原始 checkout → 执行阶段转换 → 对最终候选源码做 contract/build/test。
- 不允许用另一个“看起来相近”的 workflow 的成功结果替代当前阶段 Gate。

## 已踩坑 05：把 MSVC 环境问题误认为源码问题

**实际发生：PR00 本地复现**

- 普通 PowerShell 中 `nmake` 不在 PATH；真正 workflow 会先进入 VS2022 x64 Developer Environment。

**以后必须这样做：**

- Windows/MSVC 构建前先确认与 workflow 一致的 VS2022 x64 Developer Environment。
- `cl` / `nmake` / SDK 不可用时先判断环境初始化，不要立刻修改源码。
- 环境错误和源码错误必须分开记录。

## 已踩坑 06：被连锁错误和 warning 带偏

**以后统一规则：**

- 编译失败先找第一处真实 `Cxxxx` / `LNKxxxx` / CMake fatal / script exception / test assertion。
- 后面的连锁错误只作为结果，不先修。
- `D9025`、`LNK4104` 等 warning 不能当根因，除非 Gate 明确将其升级为 error。

## 后续排错顺序（固定）

遇到新的源码/编译 Gate 问题时优先按这个顺序：

1. 确认目标分支、最新 HEAD、实际 workflow。
2. 确认是否存在 transform/generator/patch。
3. 对接口变化做全仓旧符号搜索。
4. 跑定向 contract / syntax / 相关 target，先消灭低成本错误。
5. 找第一处真实编译/链接/测试错误并做最小根因修复。
6. 候选源码稳定后再执行 Clean Release + Source Validation + Full CTest。
7. 最终才把 GitHub self-hosted Gate 当作验收，不把它当作逐个语法错误的调试器。

## 已踩坑 07：Windows 内存 Soak 测试将单个物理页提交（4 KiB）误判为持续内存泄漏

**实际发生：PR24 / Main Gate Run 34027769294**

- 3D Worker 在 15 分钟长时循环下，句柄与专用显存 0 增长，但 Windows 虚拟内存私有提交（`PrivateUsage`）因堆分配器（LFH）/ 驱动内部线程池在首个 5 分钟后提交了 1 个物理页（4096 字节 = 4 KiB），触发了 0 字节容差断言 `laterPrivateMin <= firstPrivateHigh`。
- 随后 10 分钟内存完全平稳未再增长任何字节，但测试仍判定为“持续增长”。

**以后必须这样做：**

1. Windows `PrivateUsage` 属于虚拟内存提交指标，最小粒度为系统页面大小（4096 字节 / 4 KiB）；长时运行下堆/驱动激活 LFH 桶或工作线程会引起单页级别的系统提交，此类提交不会被自动释放回系统。
2. 判定“持续增长（sustained growth）”必须考量：
   - 允许单个 OS 物理页（`sysInfo.dwPageSize`）级别的分配器定型容差。
   - 检验后续稳定窗口之间是否发生单调递增（例如 window 3 > window 2）；若跨窗口未增长则说明系统已完全进入稳态，并非内存泄漏。
3. Worker 侧在场景重置/释放阶段主动调用 `RetireGpuPipeline()` 刷新延迟驱动资源，并调用 `HeapCompact(GetProcessHeap(), 0)` 回收空闲堆段。

## 已踩坑 08：PNG 内置小标污染任务栏/PWA应用图标；移除小标未纳入刷新导致缓存残留

**实际发生：缩略图反馈 09105**

- Qiewer 接管系统 `.png` 缩略图后加盖了蓝色 "PNG" 格式小标。在 Windows 中，PWA（如 ChatGPT 网页版快捷方式）或 Electron 应用将其窗口与任务栏图标存储为本地 PNG 图像，Windows Shell 请求其缩略图生成任务栏与 Alt+Tab 预览时，导致应用原生 Logo 像素被直接盖上了 "PNG" 蓝色小标。
- 历史版本曾开启 PSD/PSB/AI 画面小标并在用户 Explorer 本地缓存数据库（`thumbcache_*.db`）中生成了带标位图。源码移除小标时，若将这些格式从 `ParticipatesInBadgeRefresh` 中排除，且刷新机制未显式覆盖用户桌面目录（`FOLDERID_Desktop`），则本地未修改的老文件将一直直接读取历史带标缓存。

**以后必须这样做：**

1. PNG 与 JPG 作为通用图像、系统快捷方式及 PWA 软件图标的核心载体，严禁加盖任何内置格式小标，必须保持 100% 纯净直出。
2. 任何格式取消内置小标时，必须继续保留在 `ParticipatesInBadgeRefresh` 中，并同步递增 Provider 版本与缓存修订号。
3. `RefreshOpenExplorerThumbnails` 必须显式探测并纳入用户桌面目录（`FOLDERID_Desktop`），以实际桌面图标规格强制执行 `WTS_FORCEEXTRACTION` 刷新。

## 已踩坑 09：GitHub Release 下载地址不可达导致 CI 在编译前失败

- PDFium 准备步骤可成功取得固定 revision 的 GitHub Release metadata，却在 `browser_download_url` 下载时报连接失败；这是依赖准备失败，不能归因产品编译或测试。
- 同一 asset 的官方 API 支持 `Accept: application/octet-stream` 下载。直链连接失败时可改走该 API；仍需在解包/复制 DLL 前执行原有 asset digest 校验，不能借备用路径换版本、接受错误字节或跳过校验。
- 排错应先看完整失败步骤，验证正常下载、备用下载、摘要不匹配和两路失败，再提交最小修复；不要修改 Runner 系统代理或用反复 push 来诊断网络。

## 已踩坑 10：静态架构契约过度耦合具体函数参数字面量

**实际发生：Stage 2 PR #51**

- Stage 2 为 RAW provenance 扩展了 `StoreCpuImage` 参数，但旧静态契约脚本仍逐字要求 4 个参数的调用字符串，导致 Gate 报 Final Architecture Acceptance 失败。
- 静态架构契约应验证关键架构不变式（如通过 ImageCacheRuntime 写入、ViewerApp 不直接访问内部容器、RAW 携带 provenance），避免锁死函数的完整调用字面量或临时参数个数。
- 演进生产 API 时，必须同步更新受影响的契约测试，确保 CI/Gate 整体结论真正全绿。

## 已踩坑 11：PowerShell 7 启动 Windows PowerShell 时继承错误模块路径

- 从 PowerShell 7 经 MSVC 环境启动 `powershell.exe -NoProfile`，继承的 `PSModulePath` 可令 Windows PowerShell 无法自动加载自带 Utility 模块，表现为既有验证脚本中的 `Get-FileHash` 不存在。此时不是产品代码或摘要验证失败。
- 为该构建子进程显式设置 Windows PowerShell 的内置模块目录后，同一 G0 验证可通过。只修正子进程环境，不修改系统模块、注册表、用户 profile，也不删除摘要验证。

## 已踩坑 12：MSVC include 输出语言不一致令 NMake 漏掉头文件依赖

- 已复现：新增格式头文件修改后，`preview_probe.cpp.obj` 未重编译，独立生产路由宿主仍读取旧的 feature 值；对应 `.obj.d` 为空，`compiler_depend.make` 仅记录源 `.cpp`。构建成功和旧测试通过不能证明新头文件已经进入所有对象。
- CMake 的 `CMAKE_*_CL_SHOWINCLUDES_PREFIX` 与编译器实际输出的语言和字节编码必须一致。本机只安装了 2052 编译器语言资源，设置 `VSLANG=1033` 不会生成英文 include 行；构建子进程使用 UTF-8 console code page 后，既有中文前缀才可正常解析。仅调整本地构建子进程和构建目录配置，无需安装语言包或修改系统语言、注册表、用户配置。
- 修复后必须确认实际 `.obj.d` 记录受影响头文件，并重编其生产与测试消费者、运行实际行为测试；单纯改时间戳或做前置检查不能代替重编和测量。
- 现有 NMake cache 也可能把正确的 UTF-8 CMake 前缀生成成 CP936 `build.make`。本轮在 UTF-8 console 下复现 `.obj.d` 为空及新 renderer 布局与旧 `preview_session.cpp.obj` / 测试对象混链，导致访问异常；只看 compiler 配置中的中文字符串仍不足。对该 cache 使用匹配 CP936 的构建子进程后，真实重编产生包含 renderer/session/asset 头的非空依赖文件。清除并重编 build 内缺失依赖的生成对象，重新执行行为测试；不修改系统代码页或编译器安装。

## 已踩坑 13：资源窗口按循环吞吐加权，不能代表同长窗口的时间分布

- 3D Soak 的每个五分钟窗口曾将每轮观测都放入 median/P95 向量；实际窗口循环数相差最高约八倍。快时段被过度加权，窗口间吞吐变化会改变统计总体。已用确定性回归复现：低句柄状态仅占前三分之一时间、循环却快十倍时，循环中位数为 391，时间中位数为 395；交换循环速度后时间统计应保持一致。
- 保留每轮真实加载、消费、释放 barrier、指标读取与 extrema；仅将 median/P95 统计按同一 `steady_clock` 时间网格采样。慢循环错过时间点时不复制样本补齐，不让补采突发再次改变权重；日志分别输出 cycles 与 statistics-samples，三个窗口的统计向量仍须非空。
- 不因重分布放宽句柄 median `+2` / P95 `+4`、内存/显存阈值或增长判定，不延长 warmup 吸收晚到资源，不缩短十五分钟及三个窗口。采样回归同时检查持续多出四个句柄仍在原有失败范围；短诊断不能代替完整 Soak。

## 已踩坑 14：Full 验证 targets 不保证主 EXE 已重编

- `run_validation.ps1 -Mode Full` 构建 `QiewerReleaseValidationTargets` 后执行非 soak CTest；该 target 的依赖列表不包含主 `Qiewer` target。修改 `main.cpp` 或其 `.inc` 后，Full PASS 可与旧的主 EXE 同时存在。
- GUI 行为测量与人工包交付前，必须显式构建本轮 `Qiewer` target，确认构建完成，再用同一 BuildDir 运行真实行为验证与 Deploy/Verify。验证 targets 的 PASS 不能替代主程序重编。


## 已踩坑 15：测试样本查找依赖 build 目录深度

- `QiewerDeferredPreview2DTests` 曾只在工作目录与上两层查找真实 HDR fixture。把候选放在 `out/<task>/final-build` 后，样本存在却触发 `!samplePath.empty()` 断言。
- CTest 用 `WORKING_DIRECTORY` 明确设为仓库源目录，使真实样本查找独立于构建目录深度；不能复制假样本、跳过断言或把没有执行的解码算成 PASS。

## 已踩坑 16：BAT 的 Git blob 换行与既有属性不一致

- `.gitattributes` 的 `*.bat text eol=crlf` 要求 Git blob 保存 LF，Windows 工作文件使用 CRLF。已提交的 CRLF blob 可在 checkout/刷新文件状态后被 Git 的 clean 转换判为修改，导致正确 SHA 的干净 Runner checkout 仍报 tracked dirty。
- 已在未改字节的本地 BAT 上刷新时间戳复现：`git ls-files --eol` 显示 `i/crlf w/crlf attr/text eol=crlf`，随后 status 为 modified。仅对具体文件执行 `git add --renormalize -- <file>`，确认 `i/lf w/crlf`，并用忽略行尾差异的 diff 证明命令内容未变。
- 提交规范化后的 blob，再验证 checkout 清洁和原 CI；不能删除 dirty 检查、忽略 BAT 的真实修改或修改 Runner 系统配置。

## 已踩坑 17：全新 CMake cache 未登记条件测试

- 当时顶层仅使用 `enable_testing()`，部分既有 Python 契约另以 `BUILD_TESTING AND Python3_Interpreter_FOUND` 登记；`enable_testing()` 不会定义 `BUILD_TESTING`。本地 cache 中该值为 ON，而全新 Runner configure 未传该值，导致同一候选本地 Full 156 项、CI 仅 149 项，且 CI 仍为成功。
- CI 的 Release configure 显式传入 `-DBUILD_TESTING=ON`，与本地完整验证配置一致。比较实际 CTest 名称和日志确认全部既有测试登记；不能只凭 Job 绿色推定条件测试已执行。
- 本地干净配置随后同样复现 161/168 项差异，因此顶层现已声明默认 ON 的 `BUILD_TESTING` option，保留显式 OFF。只修 workflow 参数不能覆盖其他配置入口；修复须用新 cache 验证默认登记及显式 OFF，而非仅重用已有 ON 的 cache。

## 已踩坑 18：在服务 Runner 执行 OpenCV 图形自解包入口

- PR03 首次远端 Run `39086107849` 已成功导入 pinned archive，但随后直接执行 OpenCV SFX 的步骤 20 分钟超时，未进入 configure。`-y` 不能作为该图形入口在服务会话中可完成的证据。
- 保留现有 archive SHA256 校验，用 Runner 已有的 `7z.exe x <archive> -o<stage> -y -bd` 读取其 7z payload，不执行 SFX 图形 stub。缺少 console extractor 或原生返回非零均失败；不恢复 path-only cache 早返，也不延长超时掩盖问题。
- 本地同一 verified archive 真实 console 解包成功（8,131 文件），并验证成功/失败退出码与非交互参数。解包后仍按原布局检查再发布 staging。

## 已踩坑 19：Release 子构建仍使用 Debug 编译器探针

- NMake 的 `CMAKE_BUILD_TYPE=Release` 不会自动让 `try_compile` 使用 Release。本轮隔离候选及 Restore SDK 子构建均在默认 `/Zi` 探针中复现 C1902（程序数据库管理器不匹配），而正常 Release 编译可用。
- 对这类纯 Release 子构建显式传入 `-DCMAKE_TRY_COMPILE_CONFIGURATION=Release`，实际执行编译器 ABI/链接探针，再继续构建。不能用 `CMAKE_CXX_COMPILER_WORKS` 或跳过探针伪造工具链可用，也不因此修改系统安装。

## 已踩坑 20：必跑测试误用 ignored 目录中的临时样本

- PR76 的干净 Windows Runner 在 JPEG EXIF 回归中复现 `!fixture.empty()`；旧查找遍历本机 `_deps` 与 `build/repair-temp`，本机实际命中临时生成的 JPEG，不能证明干净检出具备真实样本。
- 必跑回归的默认真实 JPEG 随仓库放入 `tools/test_assets/jpeg_exif/`，同时保留上游来源、许可证和版权说明；默认路径不再扫描临时构建目录或依赖可省略的缓存内容。显式 fixture 覆盖仍受文件存在性和 JPEG 魔数检查约束；不能以跳过测试或合成样本掩盖必需真实样本缺口。

## 已踩坑 21：隔离注册表视图的本地回读不能证明 Explorer 可见

- DEV Shell 预览曾在命令宿主内写入、回读全部 HKCU 值成功，但真实 COM 启动返回 `REGDB_E_CLASSNOTREG`。普通进程的 `NtQueryKey` 也显示预期用户路径，不能据此排除隔离视图。
- 独立 `StdRegProv` 对同一用户的确切类路径返回不存在；Windows 创建的同用户、非管理员只读进程也返回不存在，而原宿主及其普通子进程仍能读到。ETW 同时记录了正常用户根与 `Registry\\WC\\Silo...` 对象。该对照确认了视图差异，不能将失败先归因为位数、路径引号或 Explorer 缓存。
- 实际注册继续由原脚本执行，使用 Windows 本地进程创建接口传递给普通用户进程，并在写入后通过独立注册表服务验证相同键值；保留原类型/原始数据备份、所有权恢复与空节点清理。不改系统隔离或安全配置，不以提权、重启 Explorer 或扩展注册范围解决。

## 已踩坑 22：用进程总句柄瞬时变化判断单个资源是否接管

- PDF 取消测试曾要求 probe 时进程句柄总数不增长，以此间接证明尚未接管 worker mapping。确定性回归在 probe 中创建调用者自有 event，复现总句柄 `315→316`，而 PDF 实际资源转移尝试仍为 `213→213`；因此总数变化不能识别句柄所属路径。原偶发失败的额外句柄对象未被识别，不能直接归因为 COM 或驱动。
- 对取消前不得接管资源的断言，观察客户端真正 `DuplicateHandle` 前的转移尝试，并验证正常 render 确实触发该观测。统计不是请求、generation 或 lease authority；重置 transport 不清空它。probe 内不能递归获取调用方已持有的 mutex。
- 所有权断言与泄漏检测分开：保留原有最终进程句柄 `initial+2` 上限和完整循环数，不因上述代理指标错误而放宽泄漏阈值。调用者 event 在最终计数前按 RAII 关闭。

- 多页 PDF churn 的初始计数不能只预热第 0 页。50 页样本实测冷启动 `479→483` / `479→485`；PSS 对象快照净增为 Semaphore/Timer 成对增长，File/Section 无净增，后半轮不再累计。该证据只能识别本次对象类型，不能直接推广为所有未知增长都来自线程池。既有测试先预热本轮实际访问的有界页集合，再完整执行原有 100 轮和 `+2` 检查；冷启动诊断模式仍保留原始失败及对象差分。另以保留 3 个 mapping 句柄的负对照确认泄漏仍被拒绝，不增加阈值。

## 已踩坑 23：目标级源码指纹扩大增量编译范围

- 同一 Release 构建中，只给 Inspector 绘制所在源文件加一行注释，旧配置重编了 Qiewer 的 76 个 C++ 对象。根因是诊断专用的源码指纹随内容变化进入全目标编译参数。
- 保留原指纹计算和诊断输出，通过构建目录内的生成头把指纹传给唯一读取方 `diagnostics.cpp`。同类改动复测只重编绘制单元和诊断单元，实际依赖文件应包含该生成头。度量增量成本时要改文件内容，仅更新时间戳不会检验这个依赖。

## 已踩坑 24：CTest 恢复环境后遗失空的 Git 配置值

- 单独运行来源打包测试可通过，按顺序执行前 31 项时 `git init` 稳定失败。诊断确认 `GIT_CONFIG_COUNT=10` 与配置键保留，而原本为空的 `GIT_CONFIG_VALUE_0/5` 在 CTest 环境恢复后消失；不应读取或输出可能含凭据的配置值来排错。
- 来源打包测试的临时 Git 仓库隔离运行时 Git 配置以及全局/系统配置，并在退出时恢复调用方环境。原有真实 commit、归档、HEAD/dirty/manifest 断言完整执行；同一前 31 项序列随后全部通过。此隔离只用于测试夹具，不修改候选仓库、系统 Git 配置或生产打包的来源判断。

## 已踩坑 20：Self-hosted Windows Gate 的 GUI 测试运行在不可见服务桌面

**实际发生：PR101 / Windows Gate #48280654823**

- GUI Artifact `16273575146` 的 `desktop-context.jsonl` 在启动前、窗口创建后和 raster session inactive 三个阶段均记录：harness Session=0、Viewer Session=0、活动控制台 Session=1。
- 进程 Window Station 为 `Service-0x0-3e7$`，`window_station_visible=false`；`OpenInputDesktop` 返回 WinError 1。Viewer 窗口线程桌面为服务会话中的 `Default`，不是活动控制台的交互桌面。
- 同一轮日志出现前景 bitmap commit HRESULT `-2005270494 / 0x887A0022 (DXGI_ERROR_NOT_CURRENTLY_AVAILABLE)`，受控测试报告 raster session 未激活。
- 该证据确认这次 GUI Gate 没有在用户可见的交互桌面中运行。HRESULT 是呈现失败证据，但在恢复交互式 Runner 前，不能据此断定产品 D2D/DXGI 初始化本身有缺陷。

**以后必须这样做：**

1. 先读取本轮 GUI Artifact 的 `desktop-context.jsonl`，对照 harness / Viewer / active console session、Window Station 可见性和 `OpenInputDesktop` 结果，再分析前景呈现 HRESULT。
2. 若 Runner 与 Viewer 均在 Session 0、Window Station 不可见且活动控制台位于其他 Session，明确标记 GUI 环境无交互桌面；不得把测试失败简单归因于产品 renderer，也不得把它报告为 GUI 通过。
3. 不延长等待、不伪造 raster session ready、不跳过 GUI assertion、不更改系统桌面/服务配置。恢复真实交互式 Runner 后，重新运行同一 GUI harness 和完整交互回归。
4. 在有效交互桌面恢复前，继续执行不依赖 GUI 的源码验证、构建、单元测试和文档检查，但真实 GUI 与截图仍保持未验收。

## 已踩坑 25：发布子进程继承不可写的用户 Temp

- 2026-12-22 的发布记录中，12 项原生测试访问默认用户 Temp 报 `Access is denied`，只给构建/测试子进程重定向 `TEMP/TMP` 后全部通过。当前用户在目录 ACL 中有完全控制权限，不能证明受限子进程具有同样的有效访问权限。
- `build_release.bat` 在现有 `setlocal` 范围内使用 ignored 的 `tmp/release`，让构建、验证和打包子进程继承相同目录；该目录不在流程会重建的 `build/dist` 内。脚本退出即恢复调用方环境，不写永久环境变量、不修改用户 Temp ACL。
- 回归执行真实 BAT 入口的初始化和原生子进程，检查 Windows 临时路径 API、实际创建文件，以及成功/失败时调用方环境恢复。此修复只覆盖发布进程环境；独立启动的安装包不继承它，不能据此宣称安装器 Error 5 或 SmartScreen 已修复。

## 已踩坑 26：工作区带沙箱 Low Mandatory Level 导致 `dist\` 安装包双击触发 SmartScreen 与 Error 5

- **现象**：普通双击 `dist\Qiewer_Setup_*.exe` 同时触发 SmartScreen 蓝窗拦截，点击“仍要运行”后在 UAC 提权前报 `Error 5 (Access is denied)`；右键“以管理员身份运行”可启动。用鼠标同盘拖拽到桌面后 Error 5 消失，但仍触发 SmartScreen（文件无 `Zone.Identifier` 流）。用本机普通 PowerShell 执行 `Copy-Item` 复制到项目外桌面后，新文件双击无 SmartScreen 也无 Error 5。
- **根因**：Codex Windows 沙箱会给项目根目录打上可继承的 NTFS 完整性标签 `Mandatory Label\Low Mandatory Level:(OI)(CI)(NW)`，导致 `dist\` 下生成的 `Qiewer_Setup_*.exe` 自动继承 `Mandatory Label\Low Mandatory Level:(I)(NW)`（`icacls` 已证实）。带 Low 标签的 `.exe` 普通双击时以低完整性权限启动，被禁止写入 Medium 级别的 `%LOCALAPPDATA%\Temp`（触发 Error 5），并被系统视为不可信来源触发 SmartScreen。同盘拖拽属于移动（rename），会保留异常状态；复制到干净目录会重建文件并继承目标目录的正常完整性级别。安装包本身及 `.iss` 配置无问题。
- **规避方式**：不要修改项目目录或 `dist\` 的 NTFS 权限/继承标签（避免破坏沙箱写权限）。`build_release.bat` 在打包校验完成后通过 `whoami /groups` 检测当前进程完整性级别（按 SID `S-1-16-4096` / `S-1-16-0` 及标签名判断）：
  - 在非沙箱本机终端运行时，自动用 `copy /Y`（禁止 `move`）将 `dist\Qiewer_Setup_*.exe` 复制到项目外干净目录 `%USERPROFILE%\Desktop\Qiewer_Releases\`，并用 `icacls` 校验副本不含 `Low Mandatory Level` / `Untrusted Mandatory Level`。
  - 在沙箱（Low/Untrusted）环境下运行时，跳过外部导出并在末尾提示不要直接双击或拖拽 `dist\` 下的安装包，同时输出一行本机 PowerShell 的 `Copy-Item` 导出命令。
