# Qiewer 方案 A · 功能与交互修复执行手册

审核基点为 2026-11-14 本地 `main` 的 `fd9d3920537287a3b1ed319cb40bf548f657bdd2`。本文是执行候选，适用的实现标准见 [Current Authority](../README.md)。行号用于定位审核时的源码，开始实施前以函数名重新定位。

## 1. 工作顺序

| 顺序 | 工作项 | 开工与交付条件 |
|---|---|---|
| A1 | F-27 切割布局，F-28 输入框 | 分别保存复现和回归结果。两项合并验证 Split 工作区 |
| A2 | F-24 普通光栅滚轮 | 先记录当前缩放轨迹，再分别验证首帧、重锚和边缘钳位 |
| A3 | F-25 原位保存诊断 | 先定位失败阶段。用同样的源与暂存条件复现后才修改元数据准备 |
| A4 | F-26 普通旋转与离图保存 | 先记录覆盖范围与产品选择，再按本文步骤实现。依赖方案 B 的 recipe 完成态通路，A3 的诊断可与之独立推进 |

开始下一条独立分支前，若依赖上一项修复，确认它已进入分支起点。A1、A2、A3 不依赖方案 B 的其他工作。recipe 保活由方案 B 的 B2 实现一次，A4 复用。

## 2. A1 · Split 布局与输入框

### F-27 · 以有效切线决定布局

1. 打开项目内真实 PNG/JPEG 样本进入切割拼图。分别输入行×列 `1×3` 与 `3×1`，点“重新识别”。记录实际切线和模式标签。接线在 [RequestSplitRedetect](../../src/split_ui.inc#L1063) → [BuildForcedGrid](../../src/split_detector.cpp#L491) → [SplitSession::Normalize](../../src/split_session.cpp#L282)。强制入口把一律等分的结果标为 Grid，Normalize 更新行列后又让 Grid 提前退出。候选方向和标签因此沿用宫格。[候选方向](../../src/split_ui.inc#L81) · [标签刷新](../../src/split_ui.inc#L719)
2. 用现有 `SplitLayoutKind` 按有效几何归类。只有横向切线对应长图，只有竖向切线对应横图，两个方向均有切线对应宫格。强制 `1×1` 的建议规则是零切线，方图或纵图按长图，横图按横图。显式选择长图或横图后自动识别得到零线时，沿用该选择。实现时让 detector 和 Session 使用同一分类逻辑或明确复用同一个计算入口，避免两者的优先级分叉。
3. 强制模式继续按输入等分。行列都空时沿用当前布局指定的自动识别路径。自动检测也会调用 [BuildForcedGrid 生成双轴结果](../../src/split_detector.cpp#L1014)，一起复核。单空、非法、超出 `1～8` 的输入维持原校验。正规化以清理、合并后有效分段为准。补小尺寸图用例，确认重复或越界切线被归整，UI 如实投影有效行列。
4. 删掉宫格最后一条竖线，自动显示长图，画布候选锁横线。要恢复双轴，用现有“宫格”命令或输入双轴段数后重新识别。横图同理。Undo 恢复之前的分段、模式与既有选择规则。若产品要求直接在画布加反向线，先确定一个明确的交互入口，再改候选逻辑。
5. 在 [检测测试](../../tools/tests/test_split_detector.cpp) 和 [几何测试](../../tools/tests/test_split_geometry.cpp) 覆盖 `1×1、1×2、2×1、1×8、8×1、2×2、3×4`，核对横竖切线、模式、矩形坐标和导出内缩。再测删最后一轴、重进宫格、Undo、拖线、保留手工调整和重新识别。现有 [Split 契约测试](../../tools/test_split_mode_contract.py) 如有相应的行为断言一并更新。在 [Viewer 受控 Split 用例 22](../../src/viewer_app_edit_session_tests.inc#L5926) 补强制行列与工具栏状态。修改 [Document Model 的 Split 条款](../QIEWER_DOCUMENT_MODEL.md#L340)。

### F-28 · 原生输入与画布反馈

1. 在 Split 中把工具栏覆盖到图像上。先悬停切线使放大镜出现，再移入行列输入框，记录工具栏内光标、候选线与放大镜。单击字内位置、拖选、点击 × 与空白、用 Tab/Shift+Tab 往返，分别记录焦点与选区。
2. 在 [WM_SETCURSOR](../../src/main.cpp#L9712) 只在父窗口客户区的 Split 画布处理自定义光标。子 EDIT 消息回到其默认处理链，让 EDIT 设置 I-beam。面板非输入区显示标准箭头。核对工具栏当前可见性和坐标转换。
3. 在 [Split 悬停和命中入口](../../src/split_ui.inc#L237) 排除覆盖图像的面板。在父窗口离开、移动到面板、直接进入子 EDIT 等实际路由调用同一段 Split 悬停清理，清除候选、hover 与 lens 位图，重绘旧区域。处理已捕获拖动时保留拖动状态、选中线与正确的鼠标抬起结算。复核 [跨工作区悬停清理](../../src/main.cpp#L18827) 和现有鼠标跟踪逻辑。
4. 在 [SplitDimensionEditSubclassProc](../../src/split_ui.inc#L737) 停止鼠标点击时全选，让默认 EDIT 自己处理定位、拖选和双击。若保留 Tab 全选，在已有键盘 Tab 路由传递一次性意图，避免把程序化或鼠标聚焦一并全选。保留 IME、Enter/Esc 和数字输入。按 [HandleLeftButtonDown](../../src/main.cpp#L48308) 的现有顺序处理运行中图片面板和选片篮，单独保护 Split 工具栏空白/× 的 EDIT 焦点。核对父画布与功能按钮正常取得焦点。
5. 从 [EnsureSplitControls](../../src/split_ui.inc#L767) 现有的 `MakeEditControlVerticallyCentered` 接线为两只 Split EDIT 传聚焦框参数。在 [共享输入框绘制](../../src/edit_control_centering.h#L95) 使用该控件级参数，目标约 2 DIP，保留其他控件当前外观。分别在可用 96/120/144/192 DPI 下检查框、caret、选区与光标，记下实际运行的 DPI。用 [输入路由测试](../../tools/test_input_routing.py) 兜住快捷键路由，用受控运行和真实鼠标分别验证 Win32 消息与实际视觉。按结果更新 [Document Model](../QIEWER_DOCUMENT_MODEL.md#L345) 的聚焦与草稿条款。

## 3. A2 · 普通光栅滚轮

1. 从 [WM_MOUSEWHEEL](../../src/main.cpp#L11132) 和 [待目标首帧滚轮应用](../../src/main.cpp#L46479) 查到 [StartSmoothZoom](../../src/main.cpp#L46483)。用现有输入意图或一个明确的参数标识本轮普通静态光栅滚轮，让普通浏览 JPEG 尚未首帧时的输入仍归目标导航序号。验证菜单/键盘、手势、PDF、Compare、Sequence、Split、编辑及 Advanced/HDR 各自原路由。保留当前目标倍率累积、细节解码与 prefetch 调度。
2. 用宽图与长图分别记录 Fit 起步、两轴均小于画布、单轴超出、双轴超出、边缘缩小再放大的 `zoom、pan、锚点、时间`。在同一坐标系按轴算位置。若本路径的钳位确实改写某轴，使用当前画布中心、钳位后的平移及实际倍率反算该轴图像锚点。计算式为 `imageSize / 2 + (anchorScreen - canvasCenter - clampedPan) / scale`。确认有效倍率大于零。自然结束与时钟失败的立即结束走同一端点规则。
3. 普通滚轮本轮采用按轴居中规则。图像尺寸小于或等于对应画布尺寸时，该轴平移归零。超出时用现有正常边界，有效的 edge-hold 解锁可在超出轴使用既有余量。共享的 [ComputeUnlockedPanBounds](../../src/main.cpp#L46737) 目前两轴都会加余量，应用新规则前先在普通滚轮范围收住，兼顾拖拽及 Overscroll 既有契约。[ClampPan](../../src/main.cpp#L46886)
4. 新滚轮动作启动成功后在同一次输入处理中用明确的名义帧步长推进一次。避免设置 QPC 后立刻用几微秒时间差推进；可沿用 `AdvanceSmoothZoom` 对零 QPC 的名义帧回退，由该函数在推进时设置时钟。若这一帧已结束，让停止路径保留 QPC 清零。活跃 retarget 保持原时钟。时钟启动失败继续使用 [FinishSmoothZoomImmediately](../../src/main.cpp#L46565)。
5. 保留 180ms 分组。建议用当前窗口 10 DIP 作为重锚阈值，从当前分组锚点比较客户区位移，超过时按当前真实变换重算两种坐标，换锚动作本身不改变已展示帧。边缘按现有 viewport 坐标约束处理。微移、同一滚轮 burst 及反向滚轮都保留倍率累积语义。
6. 在 [几何测试](../../tools/tests/test_viewport_geometry.cpp) 放可直接断言的按轴不变量，在现有 Viewer 受控入口增加实际 `WM_MOUSEWHEEL` 序列，记录同次消息的首步、活跃 retarget 无补步、分组内微移与重锚、启动失败、Fit 和边缘反向。首帧看配置下可测的名义帧推进，单看 `alpha > 0` 会放过微秒空档。实际体验用 Dev 版、鼠标和触控板核对。必要时同步 [Resource/Async](../QIEWER_RESOURCE_AND_ASYNC_RULES.md) 的导航及缩放条款。

## 4. A3 · F-25 先证明原位保存失败原因

1. 取得能复现的真实源文件时，在项目测试目录用不改变相关属性的可写副本按原入口复现。记录文件系统、原本的保存模式、失败文案和 Win32 错误。复制会改变 ACL、所有者、硬链接、部分属性或 ADS 时，把测试副本与原件差异记下来，用项目内受控条件重建相关属性。缺原样本时，用普通可写 JPEG/PNG 和已有拒绝样例验证诊断，标明原问题待复现。
2. [ReplaceSource](../../src/file_commit_transaction.cpp#L2829) 的通用消息覆盖了源 ADS 固定、基础比较、元数据保留、复制 ADS、暂存 ADS 固定、暂存 ADS flush、最终比较。将这些调用按原顺序标出失败阶段和立即取得的错误码。尤其 `FlushFileBuffers` 失败时立即取 `GetLastError()`，查询对象身份之前就保存错误。实际 source/stage 句柄打开及版本错误属于更早的独立阶段。用现有结果或日志通路携带阶段，日志只记阶段、代码及必要类别。
3. 如果拒绝符合现有规则，保持原文件与拒绝行为，报告触发条件。若证实普通可写的单链接文件因暂存准备失败，只改经过证明出错的准备点，重放原顺序与身份检查。保留原有只读、多链接、未知 ADS、重解析、安全描述符、替换竞态、恢复 journal 与提交后检查。EFS 等属性按源码与真实样例区分。
4. 跑 `QiewerFileCommitTransactionTests`、`QiewerFileCommitRaceTests` 和实际保存入口。覆盖支持的 ADS（特别是 Zone.Identifier）、正常原位成功、已存在旁路输出/占位拒绝、并发外部替换、失败保留暂存/恢复证据。安全元数据相关测试使用支持对应特性的文件系统。报告原样本复现、合成事务用例与原问题修复的各自结果。[事务测试](../../tools/tests/test_file_commit_transaction.cpp)

## 5. A4 · F-26 普通旋转与离图保存

### 先核对接线和范围

- [RotateCurrent](../../src/main.cpp#L53184) 在现有 Session 时走内存编辑，也会视 dirty 与原位保存能力先建 Session。可安全覆盖、且无现有 Session 的普通旋转可走立即 checkpoint、JPEG 无损同步替换、后台 recipe 及后备分支。以这组入口作为第一条回归，核对菜单和快捷键同路。
- [ConfirmSaveOrDiscardEdits](../../src/main.cpp#L36646) 混合了同步保存与队列提交。Session 保存已有 [QueueEditCommit](../../src/main.cpp#L56696) → `RecipeSaveRuntime`。普通编辑门禁已由 [HasQueuedSource](../../src/recipe_save_runtime.h#L382) 按当前源逻辑键判断。需实测 A→B 是否被其他全局状态挡住，尤其是 `EditCommitCoordinator`、workspace exit 和 post-action。[门禁构造](../../src/main.cpp#L19817) · [门禁判断](../../src/operation_gate.cpp#L26)
- 推荐首版覆盖普通单图静态光栅和已能交给同一 Session/recipe 保存的浏览编辑，保留 `autoSaveEdits` 与当前写入模式偏好。[设置默认值](../../src/settings.h#L210) 和无存量设置时的 [读取默认值](../../src/settings_persistence.cpp#L520) 都是关闭。按这个方案，原先即时保存的普通旋转首次离图会遵循默认的“是/否/取消”提示。若产品想让普通旋转默认静默提交，须明确是否仅调整旋转还是改变全局默认。同源视图切换继续留在当前 Session。推荐同源回访展示最新待保存预览并暂禁编辑，失败时可重试、另存、放弃。“等待旧提交时继续编辑同源”的自动重基单独确认，涉及新版本、累计旋转和冲突合并。删除、外编、压缩替换及格式变换走各自现有即时事务和授权。

### 实施步骤

1. 用一张真实 JPEG 和一张非 JPEG 静态图复现。测旋转前后源字节、mtime、checkpoint、像素方向与 Undo/Redo。让首次旋转复用 `EnsureQuickRasterEditSession`、现有方向变换与统一历史。确保内容未变或旋转回原样时按既有 dirty 语义处理，并验证显式保存与同图切换。
2. 逐一查 [Navigate](../../src/main.cpp#L44214)、[NavigateTo](../../src/main.cpp#L44709)、Open/Drop、[剪贴板源替换](../../src/main.cpp#L22508)、RAW/JPEG 成员切换、可退出当前源的 workspace 路由和 [WM_CLOSE](../../src/main.cpp#L11763)。先解析并准入不同源目标，再处理脏状态。自动保存关时遵循“是”提交后继续、“否”丢弃、“取消”原地。取消、无效目标、同源切换均保留原会话和导航状态。源路径重载按现有确认规则单独核对。
3. 保存请求由原会话复制不可变输入，包括源物理版本、Session/Recipe 状态与 revision、现有请求 generation、写模式和需要的输出设置。复用现有提交/队列 owner。快照交接、既有 wake 来源和队列入队都成功后，才允许导航重置当前 UI。准入失败时留在 A，保留编辑与 Undo。用测试阻塞 worker，证明 B 可以显示，然后再放行 A 的编码与事务。以“B 不等 A 编码/保存完成”的顺序断言替代“零耗时”。
4. 在 `RecipeSaveRuntime` 接线中区分 detached 离图提交和留在原会话的显式提交，二者共用写盘及当前性规则。保存 A 时在 B 执行普通内存编辑和导航，测试旧结果不能应用到 B 或释放 B 的 lease。按现有逻辑路径查找加稳定物理版本校验处理同源。若测试复现别名指向同一对象的写入问题，再由现有 save owner 增强冲突判断。已提交结果按事务返回的实际新身份接续缓存和 Undo，外部变更不能被升级为新写入授权。
5. 复用 [SaveRenderedRecipeResult](../../src/main.cpp#L56828) 已有的 worker checkpoint 及 `TryBeginCommit` 接线。原位替换前保持受保护版本、durable Undo checkpoint/mapping、暂存验证、journal 与发布的顺序。停留编辑时没有物理 checkpoint，已有成功结果或未明确结束的发布继续保留相应恢复责任。若是 JPEG 纯 90° 倍数旋转，抽出已有 [JPEG 无损变换接线](../../src/main.cpp#L53013) 的源路径/暂存部分到后台调用。传冻结的版本与净旋转量，核对底层变换参数能否表达 180° 及多个回合，由同一事务发布一次。组合裁剪、翻转、标注等走现有全分辨率 Session 渲染。无损变换失败沿用明确的格式与回退提示，验证输出质量和元数据。
6. 按提交前失败、提交成功、结果丢失和结果不确定分别结算。保存失败的 snapshot 须完整保留 Session 状态、原版本和用户意图，检查现有 `FailedRecipeSaveSnapshot` 能否覆盖 detached Session，不能时扩展原 owner 的记录。回到 A 时从同一 owner 取预览或失败版本，保留当前版本提示和重试/另存/放弃选择。内存 Undo 和磁盘 Undo 分别走现有各自的历史边界，A 后台完成不能将 Undo 安装到 B。覆盖提交失败后再切回、显式放弃、A 编辑到一半关窗、关闭等待/取消、已开始提交后的保留清理与安全恢复。
7. 增加或更新 [RecipeSaveRuntime 测试](../../tools/tests/test_recipe_save_runtime.cpp)、[门禁测试](../../tools/tests/test_operation_gate.cpp)、[Viewer 生产保存验证](../../src/viewer_app_edit_session_tests.inc) 和事务回归。复用 `test_other_path_production.py <exe> <产物目录> 41 <实际样本>` 的 Session 旋转入口，补首次普通旋转和 detached 保存场景。记录 JPEG 无损、非 JPEG、组合编辑、A→B→A、A 改动与 B 改动不串、切图前队列失败、外部覆盖、失败重试及关闭证据。同步 [Document Model](../QIEWER_DOCUMENT_MODEL.md)、[Ownership Matrix](../QIEWER_OWNERSHIP_MATRIX.md)、[Resource/Async](../QIEWER_RESOURCE_AND_ASYNC_RULES.md) 和其他受实际实现影响的 Authority。

## 6. 各包验证与 Dev 交付

从仓库根目录、已配置的 Release NMake 构建环境执行。审核时 `build` 是本项目的 NMake Release 缓存，实施时重新核对。以下脚本在候选变更之后运行，用实际候选基点替换示例 `$candidateBase`。每步退出码必须为零才继续。Auto 内部执行一次 G0。

```powershell
$candidateBase = 'fd9d3920537287a3b1ed319cb40bf548f657bdd2'
$buildDir = 'build'
$buildPath = (Resolve-Path -LiteralPath $buildDir).Path
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/run_validation.ps1 -Mode Auto -BaseRef $candidateBase -BuildDir $buildDir -Configuration Release
ctest.exe --test-dir $buildPath -C Release -N
```

在 Auto 日志查 `Qiewer` 是否已重编、实际命中的测试名和 Soak 提示。补跑缺失的相关 CTest 或受控场景。例子针对 A1，A2 改为 `QiewerViewportGeometryTests|QiewerViewportInteractionRouteTests`，A3 改为 `QiewerFileCommitTransactionTests|QiewerFileCommitRaceTests`，A4 另含 `QiewerRecipeSaveRuntimeTests|QiewerOperationGateTests` 与相关事务和生产回归。

```powershell
ctest.exe --test-dir $buildPath -C Release --output-on-failure --no-tests=error -R '^(QiewerSplitDetectorTests|QiewerSplitGeometryTests|QiewerSplitModeContract)$'
python.exe tools/test_other_path_production.py (Join-Path $buildPath 'Qiewer.exe') (Join-Path $PWD 'test_artifacts/plan-a-split') 22
python.exe tools/test_input_routing.py (Join-Path $buildPath 'Qiewer.exe') (Join-Path $PWD 'test_artifacts/plan-a-input')
```

按 [验证入口](../../tools/run_validation.ps1) 的实际依赖选择执行，补跑命令中的产物目录使用本次新目录。若需要运行 GUI，遵守受控启动与退出协议，收集实际输入、帧和日志。只读审核无需 Dev。实现用户可见改动后，如 Auto 未重编主程序，显式构建 `Qiewer` 与缺失运行组件并复核同一候选。按 [DEV_RUN](../DEV_RUN.md) 对这一构建部署与核对。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Deploy -BuildDir $buildPath
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/dev_run.ps1 -Mode Verify -BuildDir $buildPath
```

最终记录候选、样本、实际命中的检查、受控和人工结果、Dev 路径与 SHA256 核对。Dev 被占用时让用户关闭对应 Dev 实例后续跑。涉及 3D scope 时按统一入口处理 Soak，只有同范围的有效 PASS 才能复用。原件、Shell 与系统集成按项目现有授权边界处理。
