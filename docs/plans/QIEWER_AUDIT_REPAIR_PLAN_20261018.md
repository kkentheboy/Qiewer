# Qiewer 全面审计修复计划与 sub 分工

日期：2026-10-18\
状态：**待执行；本轮仅编制计划，未开始修复。**\
范围：本轮审计 F1–F19，以及另列的待核线索。本文是执行计划，不是 Current Authority，也不授权注册表、系统集成、发布或其他高风险操作。

## 1. 目标与实施依据

优先修复会丢编辑、覆盖错误文件、越界访问及跨线程不安全的问题，再统一设置、Shell 恢复和验证工具的行为。沿用现有 Runtime / Session / 文件事务与验证入口，不新增第二套业务 owner。

审计时的分支为 `main`，HEAD 为 `4944883b3938ae29202c39474287568707882ea3`。当时主程序与验证目标构建成功，非 Soak CTest 156/156 通过，但已有测试没有覆盖报告中的失败序列。**这些 PASS 是审计时的证据，不能代替修复后候选的验证。**

详细证据见 [本轮审计报告](../../out/Qiewer_CODE_AUDIT_20261018.md)。该报告位于输出目录，可能被清理；下文完整保留问题编号、任务及验收要求，不依赖报告存在才能执行。

实施前遵守 [根 AGENTS.md](../../AGENTS.md)，从 [文档导航](../README.md) 读取相应 Current Authority。复用本会话已经读过且未改变的结论；只有源码、HEAD、相关文档或验证范围变化时复查受影响项。

既有 PR01/PR02/PR03 计划及其中实施记录保留，不自动移动、删除或重写。它们与本计划涉及同一问题时，合并为同一个实际修复任务；是否已修复以当前代码、生产接线和本轮复现为准，不能只凭历史计划中的 PASS。本文不新增拖入、帮助界面等无关产品需求。

## 2. sub 工作方式与职责

固定 `worker=gpt-5.6-luna`、`reasoning=max`。同时最多主 Agent + 3 个 sub。允许并行的是彼此独立的检查、测试和文件修改，不是同时改同一文件或共用一个构建目录。

| 角色 | 职责 | 交付 |
|---|---|---|
| 主 Agent | 核实当前候选；决定现有 owner/API；实现或整合共享事务及高风险边界；串行维护共享文件；复核全部 sub 结果；执行最终验证 | 最终 diff、实际生产接线、验证结果、剩余限制 |
| sub A：编解码/原生编辑器 | EXIF、PSD 历史、AI/PSD 编码与保存适配；按阶段分配文件 | 可复现序列、低风险补丁、失败/成功断言、真实格式证据 |
| sub B：运行时/文件行为 | 缓存同步、路径配对、对象提交测试分析、PBR 导出与生命周期 | 线程/对象责任说明、定向测试、取消/过时/关闭分析 |
| sub C：工具/设置/Shell | 验证脚本、打包、配置、隔离 registry mock 与恢复状态机 | 工具补丁、故障注入结果、状态转换与错误传播证据 |

角色可在阶段间复用，任务包的文件归属优先于角色名称。sub 不自行删除、不可逆覆盖、修改系统或注册表、下载安装、Git 写入、部署发布、读取凭据/隐私文件或执行其他超授权动作。涉及这些动作的验证，由主 Agent 改用允许的隔离模拟，或按既有权限流程处理。

共享编辑约束：

- `src/main.cpp`、根 `CMakeLists.txt`、Current Authority、共用验证入口由主 Agent 统一整合。sub 可提供精确补丁建议及只读分析，未经明确分配不直接编辑。
- `psd_quick_edit_window.cpp` 同一时间只有一名写入者。先完成历史修复，再接保存与预览导出。
- `file_commit_transaction.*` 的生产变更由主 Agent 牵头；sub 先提供测试和 Windows 对象语义分析，不能各写一套提交方案。
- 每次派发列出允许修改的文件和测试目录。编译统一排队；确需独立构建时使用项目内各自的 `out/` 子目录，不能争用同一构建树。
- sub 回报包括：修改文件、失败序列、修复原理、生产调用者、执行命令/退出结果、未执行项和风险。主 Agent 重新读 diff、复核关键断言和调用链后才纳入候选。

## 3. 开始执行前的准备

1. 核对工作区、HEAD、未提交修改及既有 TASK。保留用户原有修改，尤其 `docs/README.md`、AdvancedPreview 构建脚本及未跟踪计划；不清理 `$null`、artifacts 或其他既存文件。
2. 修复工作放在 `codex/` 工作分支，不能直接修改 `main`。Git 写操作由主 Agent 在后续实际修复授权范围内执行；本次写计划不创建分支或提交。
3. 先运行既有 G0；逐项核对 F1–F19 是否仍在当前候选复现。已被其他修改修复的项只补证据或必要回归，不重复重构。
4. 把输出目录中的关键复现迁入现有测试体系：共享 fixture 放 `tools/test_assets/`，模块独有 fixture 放模块 `tests/fixtures/`，日志与运行物留在 ignored 输出目录。抽取函数 probe 可作定位证据，最终修复验证须覆盖真实生产函数及接线。
5. 明确每项生产 owner、提交/取消责任和验证 target。准确的 target、case 与 CTest 标签从当前 CMake/CTest 获取，不把本文拟新增测试当作已存在入口。

## 4. 顺序、依赖与并发安排

阶段号是工作顺序，不是新增 gate。各阶段需先完成相应定向验证，再整合后续依赖。独立包只有在文件和接口无交叉时才能并行；正式独立后续分支必须从已提交的依赖修复开始，有 PR 串行依赖时从已合入版本开始。

| 阶段 | 工作包 | sub 安排 | 进入下一阶段的条件 |
|---|---|---|---|
| S1 | 工具安全与验证可信度：F1/F2/F3/F5 | C 修改验证入口；A 负责独立打包文件；B 只读复核。共享验证契约由主 Agent 整合 | 不再误关用户实例；零测试不能生成 PASS；本地改动分类完整；旧 ZIP 失败保留 |
| S2a | F15 EXIF、F6 PSD 历史、F4 设置 | A=EXIF，B=PSD，C=设置；互不修改共享入口 | 三包定向回归通过，历史节点与编码接口稳定 |
| S2b | F14 缓存同步；补做 S3 的事务测试设计 | B 分析缓存，主 Agent 改 main.cpp；A/C 分别只读复核事务和测试 | worker 不读未同步 UI 字段，无锁重入；S3 有明确失败序列 |
| S3 | F12 共享提交语义与恢复责任 | 主 Agent 实现；A 复核 Win32 对象语义；B 做故障注入测试；C 检查调用者和链接 | 原始竞态被真实行为测试覆盖；强保证、拒绝条件、恢复路径清楚 |
| S4 | F7/F8/F9/F13 保存与导出接线 | A=AI，B=PBR；主 Agent 串行整合 PSD F7/F9；C 复核覆盖确认/失败矩阵 | 每个生产出口使用 S3 能力，真实格式成功/失败路径验证通过 |
| S5 | F11 精确配对 → F10 删除对象绑定 | B 分析与测试；主 Agent 按此顺序修改 main.cpp；A 复核；C 做非破坏模拟 | 目标配对正确；替换对象不被回收；部分成功有恢复责任 |
| S6 | F16/F17/F18/F19 Shell 与安装恢复一致性 | C=PowerShell；A=隔离 mock；B=C++ 分析，主 Agent 整合；同文件串行 | 错误传播及恢复状态机在隔离环境通过，独立 Provider 宿主通过 |
| S7 | 最终候选整合、适用 Soak 与交付证据 | 主 Agent 执行；sub 分别交叉评审代码、测试、文档 | 满足第 8 节，尚未完成的真实验收明确列出 |

S6 的隔离分析可与 S4/S5 的独立工作并行，但不能争用 `main.cpp`、CMake、验证入口或构建目录。S2a 只有三个 sub 任务，F14 明确放到下一波，避免超出并发容量。

## 5. 逐项修复与验证要求

### S1：先让工具和测试结果可信

| 编号 | 修改位置与要求 | 必须验证 |
|---|---|---|
| F1 构建误关实例 | `tools/check_qiewer_instance_preflight.py`、release/VSCode 调用者及相关静态契约。保留占用/锁定检测；用户实例只报告，不按名称强杀。测试清理绑定本轮创建的进程身份 | 其他安装路径、固定 dev、不可查询路径和同名非自有实例均不被关闭；本轮测试进程按既有受控退出规则清理；占用时正确返回失败并传播 |
| F2 零测试 PASS | `tools/run_validation.ps1` 与既有 validation-policy 测试。真实 CTest 无匹配测试必须失败，不能生成新 PASS | 空树、无 soak 标签、测试失败、成功、有效 PASS 复用；检查历史证据有效性，不能让旧的零测试 PASS 继续掩盖失败，也不无条件删除合法证据 |
| F3 漏工作树 | 同一变更分类函数，合并分支/staged/unstaged/适用 untracked 路径 | 项目内临时 Git 仓库覆盖新增、删除、重命名、空格/中文路径和无有效 BaseRef；测试 Git 写入由主 Agent 执行，不扩大为 worker Git 权限 |
| F5 打包删旧输出 | `pack_source.py` 在同目录独占写临时 ZIP，沿用内容验证，成功后发布；失败只清自有 stage | 版本解析/收集失败、ZIP 写失败、验证失败时旧包不变；正常覆盖、重新打包与既有版本同步行为保持 |

不得为了 F1 删除占用检查，也不得为了 F2/F3 跳过原有验证。更新的是行为回归，不新增 hash、冻结、baseline 或第二套验证分类。

### S2：独立的高优先级修复

| 编号 | 现有 owner 与改动 | 必须验证 |
|---|---|---|
| F15 EXIF 越界 | 两个既有 JPEG 元数据处理入口：`jpeg_fast_decoder.cpp`、`jpeg_transform.cpp`。在指针运算前检查 offset/剩余长度/count，不能靠更宽类型掩盖其他溢出 | 最大 offset、截断 IFD、异常 count、大小端、边界合法值；真实 JPEG 副本走快速保存与无损旋转，验证 EXIF/ICC/方向保留，无越界且像素方向正确 |
| F6 PSD 脏态 | 现有 PSD history/session 分配不复用节点身份，保存点绑定节点；不建立第二 History。复核 thumbnail/async 中 revision 消费者 | A→保存→Undo→B 必须 dirty；跨保存点 Undo/Redo、分支缩略图、关闭取消；只有保存真正成功后更新保存点；清洁与脏状态都保持正确 |
| F4 设置密文 | `SettingsPersistenceStore` 区分未设置、解密成功、解密失败，用户未编辑凭据时保留原始不可解密密文 | 合成密文失败后改 FPS 不抹原值；显式替换与清空成功；DPAPI 仍启用；未知键、快捷键组、迁移与多实例合并回归保持。只用合成测试数据 |
| F14 缓存竞争 | UI 仍拥有展示状态，缓存 owner 提供同步的不可变 key/快照。后台 trim 不读 UI 可变字符串 | 预取完成与 UI 导航/清空/关闭交错；当前项保护与回收策略保持；已有 CacheMutex 内不能调用再次锁同一 mutex 的 snapshot；复核锁顺序与取消路径 |

### S3：共享文件提交边界（F12）

这是后续保存、导出与删除接线的共同依赖。主 Agent 先读取所有 `ReplaceSource/PublishNew/RecycleSource` 生产调用者、链接消费者和已有测试，再在现有 `FileCommitTransaction` 中实现。

要求：

1. 分清新建、覆盖已确认目标、替换源文件和回收对象，业务 owner 决定操作，helper 执行。明确源身份、目标身份、staging ownership、提交状态与恢复信息。
2. `ReplaceFileW` / `MoveFileExW` 没有“比较此前 FileIdentityRecord 后条件替换”的接口。重复 stat、sleep、generation 或更多路径检查不能证明消除了竞态。
3. 强保证必须对应实际持有的对象/共享模式与提交协议；不能安全绑定或文件系统不支持时明确拒绝。若某段仍依赖路径替换，必须说明剩余窗口，不能宣布无竞态。
4. 保留原有 readonly、ACL、文件时间、硬链接/别名、ADS、重解析路径等已支持语义；不为成功率削弱现有保护。不能保证的情形返回清楚的失败/恢复路径。
5. 发布前取消只清本请求自有 stage；发布成功后取消或 completion 过期，不能按最终路径删除输出“回滚”。失败恢复不能覆盖刚出现的其他文件；不能判明结果时保留恢复材料并报告。
6. 补查 Undo 快照独立性：sub 提出的“共享可写旧句柄→hardlink checkpoint→替换源→旧句柄写旧对象→备份被污染”序列先由主 Agent 复现。若成立，纳入本包修复，不把对象绑定提交视为已经解决备份内容独立性；不未经核实就删除已有快照优化。

测试采用项目内 Windows/NTFS 自建文件，受控地在检查、rename、publish、恢复与结果投递处交错：源被原地写/替换/删除；目标被抢占；stage 被替换；共享冲突；部分写/flush/commit 失败；提交前后取消；发布后同名新文件；旧句柄写入。断言既有文件、第三方新对象、撤销点及恢复路径各自正确，不只检查返回码。文件系统条件与 fallback 路径分别报告。

### S4：把共享能力接到真实保存与导出

| 编号 | 实际入口与要求 | 必须验证 |
|---|---|---|
| F7 PSD 原文件保存 | PSD owner 在打开时捕获源版本；沿用序列化及重开结构校验，接 S3 提交；成功后才推进保存点 | 打开后源被更新/替换/删除；编码/结构验证失败；冲突保留当前编辑；正常保存后 Undo/Redo 可跨保存点 |
| F8 AI PNG | `SavePngPath → worker → SaveSelectionPng/SavePng` 全链路使用自有 stage，禁止失败删除最终文件；拒绝源文件及物理别名 | COM/工厂/stream/frame/write/Commit 故障；已有 sentinel、确认后目标替换、新建目标抢占；源路径/硬链接别名；合并及分别导出、批量部分成功与关闭 |
| F9 PSD 预览导出 | 最终扩展名在确认前确定，或变化后重新确认真正目标并捕获身份；WIC 只写 stage | PNG/JPEG/TIFF 分别覆盖“输入扩展名与过滤器不同”；已有兄弟扩展名文件未确认不得覆盖；逐个编码故障、取消对话框、已发布结果不得被后续清理删除 |
| F13 PBR | ZIP 和单贴图均从 `AdvancedPreviewHost` 原入口接入事务，不直接 trunc 最终文件；检查 write/flush/close | 已有 sentinel、部分写/flush/close/发布失败、新目标抢占、ZIP 内容、各支持贴图输出、切源/关闭及过时 completion；提交成功的输出保持 |

真实 AI/PSD/PBR 样本只用受控副本。主程序、静态库、preview host、测试及相关 helper 的 CMake consumers 都必须链接成功；不能只修一个 EXE 的可见路径。PSD F7 与 F9 串行整合，且继承 F6 节点身份修复。

### S5：先选准对象，再执行删除

1. **F11**：沿用扫描 owner 的 `LogicalPathKey/PathCasePolicy` 给 PhotoAsset 精确配对，按 physical identity 去重。不要全仓替换 `SamePath` 改变其他既定语义。
2. **F10**：在 F11 与 S3 通过后，把实际 DeletePhotoAsset 接到既有对象绑定回收能力。先保证撤销点有效，再处理本次选定的具体对象；传给 Shell 的是已受控对象，不是再次解析的原始路径。
3. 对 JPG/RAW 多成员逐项记录实际结果。部分成功、回收失败、路径被占用、恢复失败、取消、关闭、post 失败都必须保留已承担的恢复义务，不能把全部备份一删了之。

验证：两组大小写不同的 JPG/RAW 只删除选中组；普通与敏感策略均测；回收前替换/占用原路径时新对象保留；成员中途失败、重复/过时 completion、关闭和 Undo 冲突均覆盖。先执行项目内非破坏 callback 模拟；真实 Shell 回收及目录属性操作按适用权限确认条件处理，不能以模拟冒充真实验收。

### S6：Shell/安装恢复与错误传播

| 编号 | 修改要求 | 隔离验证 |
|---|---|---|
| F16 默认程序判定 | installer 使用与 Current Authority 一致的真实 UserChoice/扩展名默认规则，Latest 不抢占 authority | UserChoice 与 Latest 不同、缺失、读取失败；备份、Apply、Reconcile、Restore 来源一致 |
| F17 TypeOverlay | 有第三方默认程序时保留非空第三方值；临时 suppression 与恢复沿用原 ownership | 直接及 SystemFileAssociations 值；空/非空/缺失；默认程序变化；A→Qiewer→B→恢复，不覆盖 B |
| F18 Dev Disable | 恢复前核对当前命令仍等于 Enable 写入值；不删除外部新增键/值；恢复失败保留必要备份 | 原键存在/不存在；外部改命令/加子键；重复 Enable/Disable；部分失败与重试 |
| F19 部分成功 | 检查并传播每个 ProgID 绑定错误，不继续宣称完整接管；恢复仅处理本次仍持有的值 | 对每个写入点注入失败，检查返回值、残余状态和可恢复性；install/app repair/restore 一致 |

worker 只做内存 registry backend/mock 与源码测试。主 Agent 复核 C++/PowerShell 的同一状态机，避免另列格式白名单。Provider 首测使用独立宿主与真实受影响样本。真实 HKCU 操作也需按根规则取得授权与再次确认；HKLM/HKCR、真实 Explorer 注入及其他禁止操作不能由计划放行。

## 6. 待核线索：先证明，再决定是否修复

这些不混入 F1–F19 的完成数量。可与无文件冲突的修复包并行调查，不能为了预期结论直接扩协议。

| 线索 | sub 调查任务 | 进入修复的证据 |
|---|---|---|
| 3D/PDF handle 交付中断 | worker duplicate 与 host adoption 之间加测试暂停，覆盖取消、截断、reset/crash；只用独立宿主 | 可重复的宿主 handle/backing 增长及具体未释放责任；再评估现有 lease 回收接口，禁止 CloseHandle 任意不可信数值 |
| 动画 ICC | 获取项目内真实 ICC 动画 WebP与单帧对照，执行实际 generic WIC 路由 | 帧像素、ICC 标志和显示变换证明确有输入转换缺失；不只看函数名或凭肉眼猜偏色 |
| PDF 最终发布/取消 | 查清提交已开始的 owner 语义，在最后检查与发布之间作受控交错 | 证明行为违反现有取消/提交承诺，再修现有 owner 仲裁，不另建调度者 |
| PSD WIC COM 生命周期 | 分别在无外层/有外层 apartment 调用三个 helper，核对现有线程可达性 | 区分 helper 独立调用崩溃与正常 GUI；若修，使用既有 RAII/作用域保障 ComPtr 先释放 |
| 自有 ProgID/CLSID 冲突 | 明确命名空间 ownership，多安装路径/版本升级卸载的隔离状态机 | 确切的被错误覆盖/删除序列；不把“Qiewer 自有命名空间中出现不同值”本身当成缺陷 |

主 Agent 对每项给出“确认并修复 / 证据不成立 / 仍待验证”及理由。需要真实样本或当前禁止操作的项目保持待验收，不伪造 PASS。

## 7. 验证入口与文档同步

验证分类和 Soak 范围仍由 `tools/validation_policy.json` 决定，`tools/run_validation.ps1` 执行。不要在本文或 worker 脚本另建一套分类表。

- 每个修改包先 G0，再构建并执行受影响的定向测试。行为回归进入现有 CTest/Python/PowerShell 入口；新文件要有实际注册与执行证据。
- 常规完整验证用 `-Mode Full`，排除 soak。主程序和受影响 helpers 要显式构建；Full 的验证 target 不代表主 EXE 已重编。
- 开发 Auto 仅快速验证并提示 Soak；相关实现与快速测试收敛后，在交付验收阶段 `-Mode Soak`。有效 PASS 仅按现有条件复用；scope 变化或无有效证据时执行。不能缩短长测或放宽资源断言。
- 真实格式验证区分像素/编码、独立宿主、受控 GUI、正式安装与 Explorer 外观。涉及 EXR/HDR/AI 不只用合成样本。
- GUI 验证使用项目规定的受控启动协议：目标、有限观察时间、隔离测试根、明确退出条件，只清理本次进程。
- 修改 owner、历史身份、提交、取消、色彩或资源语义时，同一候选更新受影响 Current Authority。文档归属按实际 scope；只更换实现细节且语义不变时说明依据，不机械重写所有架构文档。

统一入口示意（实际构建目录由主 Agent 确定）：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/run_validation.ps1 -Mode Preflight
cmake --build <BuildDir> --target Qiewer
powershell -NoProfile -ExecutionPolicy Bypass -File tools/run_validation.ps1 -Mode Full -BuildDir <BuildDir>
# 交付阶段，仅按现有策略处理适用长测：
powershell -NoProfile -ExecutionPolicy Bypass -File tools/run_validation.ps1 -Mode Soak -BuildDir <BuildDir>
```

先初始化与实际 workflow 一致的非管理员 MSVC 环境；不得直接调用尚含 F1 强杀逻辑的 release/VSCode 全流程。F1 修复后仍先核对各脚本真实副作用范围。

## 8. 每包完成与最终交付

每包完成必须同时具备：失败序列与修复后断言、实际生产接线、必要 target 构建、测试执行证据、失败/取消/过时/关闭责任、受影响文档，以及主 Agent diff 复核。只通过抽取函数 probe、静态字符串契约或 mock，不能宣称整个生产流程已修复。

最终候选再统一检查：

1. F1–F19 各有结果与证据；未修/未验收项明确列出，不改名隐藏。候选线索另列。
2. 最终主程序及相关运行依赖编译成功，完整非 Soak CTest 通过，适用 Soak 已执行或有有效可复用证据；记录实际测试数量，不固定复用审计时的 156。
3. 复核唯一状态写入方、依赖方向、真实调用者及恢复责任；没有新增第二 owner、全局调度/缓存层，也没有削弱既有安全措施。
4. 如后续任务要求人工运行验收，主 Agent 先把已验证的完整包用 `tools/dev_run.ps1 -Mode Deploy -BuildDir <BuildDir>` 部署到固定 dev 目录，再对同一目录执行 Verify；固定版正在运行或锁定时等待用户关闭，不能强杀。未完成 Deploy/Verify 不报告可人工验收。本次仅写计划，不执行部署。
5. 真实 Shell/系统集成按根权限规则单独处理。仅完成 mock、宿主或 GUI 时，真实 Explorer 外观标为待验收。
6. commit/push/PR/远端 CI 仅在后续任务包含这些动作且本地必要验证通过后，由主 Agent 执行；PR 使用既有模板，不增加第二套状态系统。

回退按阶段保留可审查的小范围变更；共享接口调整后复核全部消费者。回退代码不能用于删除已发布用户输出、覆盖用户后续编辑或清空恢复材料。当前计划执行完成后移入历史或标记 Historical，避免持续充当另一份实现 Authority。

## 9. 可直接使用的 sub 派发模板

```text
任务：执行本计划的 S<阶段> / F<编号>，当前只处理列出的范围。
模型：gpt-5.6-luna，reasoning=max。
候选依据：<主 Agent 已核实的 Branch/HEAD/工作树说明>。
允许修改：<具体文件列表>；共享 main.cpp/CMake/Authority 由主 Agent 整合。
现有 owner：<Runtime/Session/Service/helper>；必须保留的接口与语义：<列表>。
先复现：<具体操作或故障注入>；修复后断言：<用户可观察结果和文件/资源状态>。
验证：<当前真实 target/case/统一入口>；独立输出目录：<项目内路径>。
边界：只做项目内低风险修改/测试；不自行删除、不可逆覆盖、Git 写入、
下载/安装、部署/发布、系统/注册表操作、读取凭据隐私或结束用户进程。
禁止创建第二套 owner/验证规则，禁止弱化现有安全措施；不要争用其他任务文件。
返回：diff 摘要、生产调用链、命令与结果、失败/取消/过时/关闭处理、
未执行项和风险。完成后交主 Agent 复核，不自行扩大范围。
```
