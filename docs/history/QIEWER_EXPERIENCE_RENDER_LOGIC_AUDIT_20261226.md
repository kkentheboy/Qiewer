# Qiewer 体验、渲染与逻辑缺陷审计及修复方案

状态：**Historical / 2026-12-26 工作区审计快照；非 Current Authority**。
下列修复任务已获用户授权，直接在当前工作区、当前分支实施，并由 sub 协助；不创建分支或 worktree。任务不包含正式发布或系统集成操作。

## 对象与结果

- 用户已确认本地工作区已经更新合并，未触及下列五项问题。直接使用当前工作区和当前分支修复，保留现有修改。
- 不要求记录、匹配或重新核对提交标识、分支名称、合并记录、版本锚点；不因工作区更新重做审计或版本对齐。以下文件行号仅供定位，行号移动时按函数名查找即可。
- 三个 sub 分别检查浏览与渲染、PSD/AI 编辑、设置与操作体验；主 Agent 局部复核源码、探针、截图与验证日志。
- 确认 **5 项产品缺陷**。仅有疑点、没有确定触发证据的项目不进入修复清单。
- 本轮只新增审计文档与项目内测试产物；未修改产品实现、现有测试、Authority 或验证政策，未部署、提交、操作注册表。
- 这是一轮有边界的审计，不能证明已经找出整个产品的所有缺陷。没有进行全格式真实样本逐像素视觉验收、完整主程序 GUI 回归或真实 Explorer 验收。

## 确认缺陷

| 编号 | 优先级 | 问题 | 执行证据 |
| --- | --- | --- | --- |
| F1 | P1 | AI 混合多选的顺序使已启用的改色按钮失效 | 生产函数原体编译执行，正反选序对照 |
| F2 | P2 | AI 图层树键盘导航被鼠标所在位置拦截 | 原生 Win32 TreeView 键盘通知和选中项对照 |
| F3 | P2 | 高 DPI、较小工作区下欢迎页正文消失、按钮压图 | 生产布局函数及生产绘制宿主截图 |
| F4 | P2 | 旧窗口普通保存使刚重置的引导状态复活 | 真实 SettingsPersistenceStore 和项目内磁盘文件 |
| F5 | P2 | 清空可选快捷键后，引导仍提示已失效的默认键 | 直接包含生产头文件调用文案构建与快捷键解析 |

### F1：AI 多选改色取色与控件启用条件不一致

定位：`external/AiElementEdit/src/ai_element_edit_window.cpp:912–916`、`958–962`、`1581–1585`；选区保序位于 `1250–1260`、`3322–3330`。

触发：在图层树先选含子项的 Group，再 Ctrl 选一个有有效填充色的叶子 Path，进入单色修改并点击颜色按钮。
实际：控件按“选区存在任意可改色元素”启用，但取色只看第一项 Group，得到无效 targetColor；ChooseTargetColor 直接返回，颜色选择器打不开。
期望：该选区已有可改色对象，应能打开选择器；选中相同对象时不应因选择顺序改变可用性。

实测输出：`[Group,Path] enabled=1 targetValid=0 pickerEntered=0`；反序得到 `enabled=1 targetValid=1 pickerEntered=1`。
该探针执行生产函数原体，Win32 控件调用为 stub，停在进入原生选择器之前；不是完整编辑器 GUI 验收。

最小修复：SyncColorControls 遍历现有选区，使用首个满足 ElementSupportsDirectFillColorEdit 的对象同步颜色；控件启用、取色与提交复用同一资格判断，仍由现有 WorkspaceState 持有状态。
回归：在现有 AI 编辑测试入口覆盖 Group→Path、Path→Group、全不可改色选区和两个可改色叶子；确认只有合格元素被修改，Undo/Redo 正常。

证据：[生成器](../../test_artifacts/bug-audit-20261226/editors/probe_ai_selection.py)、[输出](../../test_artifacts/bug-audit-20261226/editors/probe_ai_selection.log)。主 Agent 已独立重跑可执行探针。

### F2：AI 图层树把键盘选中通知当作鼠标行按钮操作

定位：`external/AiElementEdit/src/ai_element_edit_window.cpp:3289–3300`。

触发：鼠标停在树行的展开箭头区域，使用键盘上下键切换图层。
实际：TVN_SELCHANGINGW 不检查 action，直接按 GetMessagePos 命中鼠标行操作区域并返回 TRUE，取消键盘选中变化。
期望：键盘选中不受停留的鼠标位置影响；鼠标点击眼睛、导出、展开箭头仍保持原有行操作语义。

原生宿主输出：`TVC_BYKEYBOARD=2 cancel=1 changed=-1 stayedFirst=1`；关闭拦截的对照为 `changed action=2 movedSecond=1`。
TreeView、命中查询、WM_KEYDOWN、通知和选中项均为原生 Win32；指针坐标及箭头矩形被明确模拟，未移动系统光标，未做完整 AI 窗口 GUI 验收。

最小修复：仅在 `NMTREEVIEWW::action == TVC_BYMOUSE` 时执行鼠标按钮区域的选中拦截；键盘和程序化选中沿原路径处理。
回归：现有 AI 树测试覆盖鼠标停在三个行操作区域时键盘导航、程序化选择，以及真实鼠标行操作不误选。

证据：[原生宿主生成器](../../test_artifacts/bug-audit-20261226/editors/probe_ai_tree_win32.py)、[输出](../../test_artifacts/bug-audit-20261226/editors/probe_ai_tree_win32.log)。主 Agent 已独立重跑原生宿主。

### F3：欢迎页压缩外框但未压缩内部展示区

定位：`src/ui/onboarding_welcome_dialog.cpp:230–289` 的 ComputeLayout、`560–571` 的标题/正文绘制、`797–799` 的工作区尺寸限制。

触发：屏幕 1366×768、工作区 1366×728、175% DPI；生产开窗计算客户区为 1324×686。
实际布局：展示图底部 y=609，copyRect=[641,584]，正文=[701,584]，按钮顶部 y=598。正文矩形高度为负，按钮与展示区重叠；生产绘制图中正文确实不可见。
期望：缩小工作区时，标题、正文和主要操作均应保留可用空间。
对照：1366×768/125% 正常；1024×600、工作区高560、125% 也出现正文区域无正高度。

最小修复：在现有 ComputeLayout 内先保留底部标题/正文/按钮区域，再按剩余高度缩放展示区；图片沿原有等比绘制路径处理。极小尺寸采用可滚动正文等可达布局，不能只裁剪或隐藏正文。
回归：使用现有布局测试方式覆盖 96/120/144/168/192 DPI 及受限工作区，检查正文正高度、按钮与图不交叠、点击区在客户区内；再做受控真实窗口观察与交互。

证据：[布局输出](../../test_artifacts/bug-audit-20261226/ux/onboarding_layout_probe.log)、[生产绘制宿主](../../test_artifacts/bug-audit-20261226/ux/render_host.cpp)、[截图](../../test_artifacts/bug-audit-20261226/ux/onboarding_render_175.png)。主 Agent 已看图确认。
绘制宿主直接包含生产 .cpp，仅把 BeginPaint/EndPaint 重定向到 DIB，使用隐藏 HWND 和模拟 DPI；无系统 DPI 修改、无用户设置写入。此证据属于独立宿主生产绘制，不冒充主程序真实 GUI 验收。

### F4：引导重置被旧窗口的普通保存撤销

定位：`src/settings_persistence.cpp:718–723` 的 MergeSettings，以及 `870–900` 的显式引导写入/重置入口。

触发：A 写入已读版本1、mask33；B Load；A 执行 ResetOnboardingState；B 仅修改普通设置并 Save。
实际：A 重置后磁盘是 0/0，B 普通 Save 后磁盘恢复 1/33。根因是无条件 max/OR，把 B 的旧完整状态再次并入磁盘。
期望：B 没有新的引导确认意图时，普通保存保留磁盘上的显式重置。

主 Agent 使用真实生产对象文件和 SettingsPersistenceStore API，在项目内专用路径执行上述流程：`REAL SettingsPersistenceStore reset resurrection reproduced=YES`。

最小修复：普通 Save 区分相对现有 baseline 的本地新增状态与旧快照；显式 PersistOnboarding* 入口按本次确认意图合并，不能重新提交无关的旧 mask。保留现有互斥锁、唯一写入 owner、文件身份检查与 FileCommitTransaction 发布/失败收尾；不新增第二状态存储或全局 epoch。
回归：扩展现有设置持久化测试，覆盖 A reset→旧 B 普通保存、两个窗口分别新增不同位、reset 后显式新增一个新位、低版本写入不降级、事务失败不污染内存状态。

证据：[真实存储复现代码](../../test_artifacts/bug-audit-20261226/settings_store_repro.cpp)、[构建运行脚本](../../test_artifacts/bug-audit-20261226/run_settings_store_repro.cmd)、[输出](../../test_artifacts/bug-audit-20261226/settings_store_repro.log)。

### F5：可选快捷键清空后引导文案回退默认键

定位：`src/ui/onboarding_tips.h:150–166`、`379–405`；真实快捷键资格/解析位于 `src/settings.h` 的定义表、ResolveConfiguredShortcut、FixedShortcutFallback。

触发：在设置页用 Backspace 清空快速裁剪快捷键，查看普通工具栏引导末页。
实际：文案仍显示 `C：裁剪图片`，但实际配置和固定回退均把 C 解析为 None。按提示操作无效。
期望：提示与实际绑定保持一致；未绑定时显示“未绑定”或引导去设置，而不是给出不存在的快捷键。

主 Agent 直接包含生产头文件调用 BuildOnboardingTipContent/ResolveConfiguredShortcut/FixedShortcutFallback，三项输出分别为 `tip says C=crop YES / configured C=None YES / fallback C=None YES`。

最小修复：OnboardingKeyLabel 明确表达未绑定状态，调用方为未绑定功能生成合适文案；仍使用现有快捷键定义与格式化函数，不复制另一套默认键表。对确实存在固定回退的动作按实际解析语义显示。
回归：覆盖默认绑定、自定义绑定、清空绑定及固定回退动作，确保文案对应当前上下文的有效动作。

证据：[生产 API 复现代码](../../test_artifacts/bug-audit-20261226/shortcut_repro.cpp)、[运行脚本](../../test_artifacts/bug-audit-20261226/run_shortcut_repro.cmd)、[输出](../../test_artifacts/bug-audit-20261226/shortcut_repro.log)。

## 修复执行顺序与验收

1. **AI 交互修复（F1+F2）。** 同一编辑器内修正资格判断和 TreeView 通知来源判断，补现有回归并做受控编辑器交互。
2. **欢迎页布局（F3）。** 先几何验证，再生产绘制图对照，再真实 GUI 的阅读、翻页、关闭和 DPI/工作区检查。
3. **设置持久化（F4）。** 使用真实双 store/磁盘用例验证显式意图和普通保存，不增加新的持久化 authority。
4. **快捷键提示（F5）。** 对照现有配置解析验证文案，检查相关模式页。
5. **集成与验证。** 使用原验证入口；仅在实际仍遇到下列测试配置/范围阻塞时做必要的最小修复。保持正式构建的测试钩子关闭；需要钩子的检查保留在开启钩子的验证构建。不得通过放宽安全措施或删除断言制造通过。

必须用 sub 协助实施：sub A 负责 AI 编辑器 F1/F2 及对应现有测试；sub B 负责欢迎页 F3、快捷键提示 F5 及对应现有测试；sub C 负责设置持久化 F4 及对应现有测试。明确独占文件，避免多个 sub 同改一文件；主 Agent 局部复核修改、复现证据和风险判断，统一执行集成构建及交付验证。按仓库 Worker 模型和权限规则执行，不扩大修改范围。
这五项局部修复按上述顺序协调，执行窗口从修复开始，不重新审计或增加版本检查前置步骤；确有大型多阶段任务时仍遵循仓库单棒规则。
所有用户可见修复最终交付时，按原 Dev Deploy→Verify 流程验收。任何真实 Shell 验收另按现有授权边界执行。
若修复改变架构语义，同步更新受影响的 Current Authority；单纯局部判断/布局修复不另建 Authority、hash、baseline 或 gate。

## 实际验证结果与阻塞

- `tools/prep_plan.ps1`：PASS。
- `run_validation.ps1 -Mode Auto -Compact`：NOT_RUN。完整日志中未分类路径是 `.gitignore`、`switch_qiewer_dev.cmd` 和工作区原有 `settings_persistence_store_test/*` 产物；不是工具栏测试未归类。应确认脚本/配置的实际验证归属，将运行产物按原目录规范放置；不得删除用户现存文件或用宽泛排除规则掩盖改动。
- `run_validation.ps1 -Mode Full -Compact`：未通过。首次缺 MSVC 进程环境，加载 vcvars64 后该环境问题消除；随后实际编译在 PSD 测试处失败。
- Full 的代码阻塞：`external/PsdQuickEdit/tests/core_selftest.cpp:6066–6067` 无条件使用仅在 `QIEWER_ENABLE_TEST_HOOKS` 下声明的 ControlledCanvasMeasurement / ReadControlledCanvasMeasurement。应把依赖该 API 的完整 text-gap 场景限定到相同钩子配置，并确保在开启钩子的 GUI 验证中实际执行该场景，保留普通 S4 测试。
- 主程序目标 `Qiewer`：当前构建检查通过（`ninja: no work to do`）；这不等于完整验证通过或 GUI 验收通过。
- 选定当前源码目标构建后执行 21 项 CTest：项目内可写临时目录下 **20 PASS / 1 FAIL**。失败为 SettingsPersistenceTests 的 controlled-root 断言（test_settings_persistence.cpp:457），该断言在测试钩子关闭的构建下仍无条件执行。
- 复用 `out/build-psd-hooks`（钩子 ON），重新构建并执行相同 SettingsPersistenceTests：**1/1 PASS**。应让钩子专用断言与构建配置一致，同时保留两种配置各自需要的生产测试；不能把此结果写成关闭钩子配置的 PASS。
- 首轮定向测试另外三项临时文件失败，在将子进程 TEMP/TMP 放入项目内专用可写目录后均通过；它们不是本轮确认的 PNG/JPEG/PDF 产品缺陷。没有修改 ACL、系统环境或系统文件。
- 核心栅格、PNG、颜色/UI、图片解码、JPEG EXIF、Compare/PDF/Sequence Runtime、工具栏/视口/输入路由、AI core 等在上述定向范围通过；不能据此推导所有真实文件或所有渲染路径正确。

日志：[定向测试](../../test_artifacts/bug-audit-20261226/targeted_ctest.log)、[开启钩子的设置测试](../../test_artifacts/bug-audit-20261226/settings_hooks_ctest.log)、[Full](../../out/validation/validation-compact-20261226-022623-868-11088-601dd1488de64171b87a5949b21ec42b.log)、[Auto](../../out/validation/validation-compact-20261226-022511-129-5760-8f215ce7a6c4468f8f7f93f3c3ea95f8.log)。

## 排除的疑点

- “CMYK 隐藏信息卡后引导透明锁死”：复核发现无 steps 的提示走居中显示，不满足所猜测的隐藏条件，撤回。
- “常规工具栏进入 Compare/Split 后，引导键被按钮焦点吞掉”：虽然按钮/主窗口分支有差异，常规 HandleCommand 会把焦点交还主窗口，未获得实际入口复现，不列缺陷。
- “第七张引导资源 ID 为零”：审计时资源表已为301–307，缺陷不再存在，不列本轮修复项。
- 关闭批量引导是否算已读、HSL 失焦是否提交：没有足够的确定行为验收依据，不作为本轮确认缺陷。

## 下一执行点

在当前工作区、当前分支直接启动上述 sub 分工并实施 F1–F5，保留本地已有修改。用户已确认更新合并没有影响这些问题，不再做提交、版本或合并对齐，不重做审计。使用现有证据定位，补充与修复直接相关的回归验证，最后由主 Agent 汇总实际构建、测试与 Dev 验收结果。
