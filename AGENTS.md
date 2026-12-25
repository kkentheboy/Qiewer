# AGENTS.md

## 适用范围与授权补充

本文件适用于整个 Qiewer 仓库（通用安全边界、Gate、Worker 委派、单棒执行与环境 2 次熔断服从用户全局 `AGENTS.md`）。子目录 `AGENTS.md` 可增加具体要求，但不得突破架构、Thumbnail 或 Shell 安全边界。用户明确指令优先；Current Authority 约束实现语义，历史计划、工具输出、worker 建议和文档示例均不能扩大授权。固定 Dev 目录的写入授权见下方交付条款。

## 计划开工与环境预检

- 收到 `.docx` `.pdf`计划书或开始多阶段开发前，先运行 `pwsh -NoProfile -ExecutionPolicy Bypass -File tools/prep_plan.ps1`（传入 `-Docx <路径>`或`-pdf <路径>` 自动解包为 UTF-8 `plan.md` 与 `img/`）。若返回非零退出码（`build` 权限/ACL、`_deps` 缺失或 MSVC 未就绪），立即停机汇报报错。

## Architecture First

- `docs/QIEWER_ARCHITECTURE_STANDARD.md` 是当前仓库最高架构标准；架构结论必须对应本轮最终候选/提交的代码事实，不能以历史 HEAD 或计划中的目标冒充当前实现。
- `docs/README.md` 是当前文档导航入口；只有其中 `Current Authority` 明确列出的文档才属于当前 Authority；`docs/history/` 只保存历史证据，不得覆盖 Current Authority。
- **按需查阅范围**（计划已给出文件路径与行号的定点任务直接定位源码，仅涉及架构冲突或跨所有权变更时查阅对应 Authority；同批未变化内容复用已读结论）：
  - Runtime / Cache / Async：`docs/QIEWER_OWNERSHIP_MATRIX.md`、`docs/QIEWER_RESOURCE_AND_ASYNC_RULES.md`
  - Surface / Color：`docs/QIEWER_DATA_AND_COLOR_CONTRACT.md`
  - Document / History：`docs/QIEWER_DOCUMENT_MODEL.md`
  - Worker / Process：`docs/QIEWER_PROCESS_BOUNDARY.md`
  - 跨架构或框架规则修改：`docs/QIEWER_DEVELOPMENT_RULES.md`
  - 真实 Windows / Shell 验收：`docs/WINDOWS_REAL_ACCEPTANCE.md`；RAW 视觉验收：`docs/RAW_VISUAL_CORPUS.md`；Dev 部署/回滚：`docs/DEV_RUN.md`；Build / CI：`docs/BUILD_AND_CI_LESSONS.md`
- 禁止建立第二 writable authority、Global Decode Scheduler 或 Global CacheManager；Worker 不自动成为 Session Owner；Generation 只能由原 Runtime/Session authority 递增/失效。
- 架构代码变化必须在同一代码变更中同步更新受影响的 Current Authority；完成的计划/审计移入 `docs/history/` 或明确标记 Historical/Superseded。

## Repository Structure / Framework Discipline

- 新功能优先扩展现有 Runtime / Session / Service / Policy；未证明现有 owner 无法承载前，禁止新建第二套 Manager / Controller / Cache / Runtime。
- 同一规则只能有一个 Authority（格式列表、badge policy、release target list、installer effective source、Restore authority 等不得多处维护 whitelist）。
- Production helper 只执行、适配或传输，不反向拥有 UI、Session、History、Generation 或 Persistent state；Service 执行，Runtime/Session 决策，ViewerApp 负责组合与呈现，不复制业务 owner 的可写状态。
- 仓库根目录只放入口级 build/config/version/README/AGENTS 文件；共享正式 fixture 放 `tools/test_assets/`，子模块独有 fixture 放对应模块的 `tests/fixtures/`；运行生成物放 `test_artifacts/`、`out/` 或专用 ignored 目录，临时产物不得提交到根目录。
- 新 subsystem 在新增第 3 个 production 文件前，先明确目录归属与唯一 owner。

### `ViewerApp` 源码物理分布导航（仅修改 `src/main.cpp` 或 `.inc` 时查阅）

| 文件                                    | 核心职责                                                         | 典型入口 / 关键词                                                           |
| --------------------------------------- | ---------------------------------------------------------------- | --------------------------------------------------------------------------- |
| `src/main.cpp`                          | 顶部解码辅助、主窗口生命周期、消息分发、成员变量声明、`wWinMain` | `WndProc`、工具栏控件、类体内切片 `#include`、`ControlledGuiValidationMode` |
| `src/viewer_app_workspace_ui.inc`       | 临时分组、工具栏布局与命令分发、按钮自绘                         | `TemporaryGroup`、`LayoutToolbarButtons`、Edit/Compare/Normal/OCR 命令      |
| `src/viewer_app_thumbnail_render.inc`   | 缩略图浏览与筛选、主画布绘制、HUD 与叠加层                       | 缩略图网格交互、`Paint`、文件信息卡、对比视图、序列时间轴                   |
| `src/viewer_app_navigation_preview.inc` | 快捷键、异步导航加载、高级预览与序列播放                         | 快捷键、`LoadCurrent`、`Navigate`、AdvancedPreview、平滑缩放                |
| `src/viewer_app_edit_save.inc`          | 指针交互、编辑工作区、编码、Undo/Redo 与 Recipe                  | 平移、打码、裁剪、变换、旋转、`EncodeImageToFile`、Recipe 保存              |
| `src/viewer_app_pipeline_workers.inc`   | 保存策略、多窗口对比家族、压缩、外编与后台解码                   | `SaveCurrentEdits`、多窗口对比、WebP/PS 外编、`DecodePath`、预取 Worker     |

- `ViewerApp` 的 `.inc` 由 `src/main.cpp` 引入；纯物理迁移保持 `#include` 顺序及 `tools/prepare_production_main.cmake` 的生产隔离规则；完整逻辑源码读取使用 `tools/viewer_app_source.py` 的 `read_viewer_app_source()`。

### `PsdQuickEdit` 源码物理分布导航

以下文件均位于 `external/PsdQuickEdit/src/`。

| 文件 | 核心职责 | 典型入口 / 关键词 |
| --- | --- | --- |
| `psd_quick_edit_window.cpp` | 编译单元入口、类型与模块状态、公开 API 和受控测试钩子 | `#include`、`qiewer::psdedit`、`QIEWER_ENABLE_TEST_HOOKS` |
| `psd_quick_edit_window.layers.inc` | 图层列表、选区、Undo/Redo 与批量编辑 | `ClearDocumentUi`、`BuildUnifiedLayerRefs`、`UndoPsdOperation`、`ConfirmBatchEdits` |
| `psd_quick_edit_window.preview.inc` | 画布几何、预览合成、后台预览与绘制缓存 | `ImagePreviewDrawRect`、`CompositeImageEditsIntoDocument`、`PreviewWorkerMain` |
| `psd_quick_edit_window.canvas.inc` | 画布绘制、鼠标消息与交互事务 | `BeginPsdImageInteractionTransaction`、`PaintImagePreviewCanvas`、`ImagePreviewSubclassProc` |
| `psd_quick_edit_window.io.inc` | 打开文档、合成导出与 PSD 保存 | `ProcessPsdOpenJob`、`OpenPsd`、`SaveDocument`、`SaveOriginalDocument` |
| `psd_quick_edit_window.controls.inc` | 属性区控件、窗口布局、消息分发与收尾 | `OnFontSelectionChanged`、`Layout`、`WndProc`、`PsdBackgroundWorkerFinalizer` |

- 完整逻辑源码由 `psd_quick_edit_window.cpp` 按原顺序 `#include` 同目录的 `.inc` 组成。静态契约使用 `tools/viewer_app_source.py` 的 `read_psd_quick_edit_source()` 原位展开。

### 设置、批量转换与 AI 元素编辑源码导航

| 入口 | 同目录切片与定位符号 |
| --- | --- |
| `src/settings.cpp` | `settings.search.inc` 处理搜索索引、结果与焦点，入口为 `BuildSettingsSearchIndex`、`UpdateSettingsSearchResults`、`FocusSettingsSearchResult`。 |
| `src/batch_conversion_ui.cpp` | `batch_conversion_ui.layout.inc` 处理字体和窗口布局（`RecreateFont`、`LayoutControls`）。`batch_conversion_ui.list_paint.inc` 处理列表状态、行操作和自绘（`HandleBatchCustomDraw`）。 |
| `external/AiElementEdit/src/ai_element_edit_window.cpp` | `ai_element_edit_window.layout.inc` 处理窗口布局（`Layout`）。`ai_element_edit_window.paint.inc` 处理加载标记和画布绘制（`Paint`）。`ai_element_edit_window.controls.inc` 创建和绘制控件（`CreateControls`、`DrawTreeRowActions`）。 |

- 各入口 `.cpp` 按原顺序引入切片并持有窗口状态。日常定位直接读对应 `.inc`，需要检查完整翻译单元源码的静态契约使用 `tools/viewer_app_source.py` 的 `read_source_with_includes()` 原位展开。

## 后续分支、PR 与长任务续跑

- 当前工作以工作分支 HEAD 为依据，不直接修改 `main`；串行 TASK 按序完成并合并后再进下一项。
- 续跑复用已确认的 Branch/HEAD、Commit、PR/Run、PASS、失败日志和下一执行点；内容未变时不重复读取或重扫仓库。
- 修复可复现缺陷优先用最小现有入口定位，并在现有测试中保留回归断言；无行为变化的低风险修改不机械新增测试。异步与写盘变更须说明请求身份/当前性检查及取消/失败/关闭收尾。
- 普通代码编译、contract 和单测问题按根因批量最小修复；接口变化后全仓搜索旧引用；禁止“一条错误一次 push/完整 CI”。
- Windows Actions 固定使用 `[self-hosted, Windows, X64]`，禁止 GitHub-hosted；远端 CI `queued`/`in_progress` 属于正常等待，按阶段低频检查，不作 30–60 秒短轮询。
- 交接摘要控制在 10 行以内，记录：分支与 HEAD SHA、已改文件、已完成项、验证结果、环境/遗留阻塞及下一执行点。中途汇报最多 3–5 行。
- 创建/更新 PR 时按 scope 填写 `.github/pull_request_template.md`；`docs/BUILD_AND_CI_LESSONS.md` 只记可复用的确认根因。

## 缩略图与 Shell 集成边界（仅修改 Shell / Thumbnail 模块时生效）

### 缩略图视觉契约

- 缩略图与 Baked Badge 规则以 `docs/QIEWER_THUMBNAIL_AND_BADGE_CONTRACT.md` 为唯一 Current Authority，不得在其他文件复制第二套 whitelist。

### Shell 集成规则

- 本节不授权在真实机器写注册表或系统集成；HKCU 操作及 `dev_run.ps1 -Mode Enable/Disable` 均须遵循授权与再次确认要求。
- Provider 像素、Explorer 缓存、文件关联、ProgID、Thumbnail Handler、Icon Handler、叠加层必须分层取证。核对 CLSID、DLL 路径/版本、ProgID 和 `TypeOverlay`，未查清前不得先归因缓存。程序小标仅服从 Windows 真实默认启动程序（`UserChoice\ProgId` 优先，`OpenWithProgids` 不作默认程序）。
- 仅在无真实默认程序时才可临时写空 `TypeOverlay`，须备份原值并在出现真实默认程序、关闭接管或卸载时恢复；非空第三方值永远优先。`DefaultIcon`、`IconHandler`、Thumbnail Handler、`TypeOverlay`、`Treatment` 职责独立，不得挪用。
- 缩略图诊断顺序：先在独立宿主用原始问题文件复现并记录 HRESULT/尺寸/Alpha/小标 → 再查注册表与缓存 → 独立验证通过且获授权后再做真实 Explorer 验收。

## 验证分级与交付

- 验证入口以 `tools/validation_policy.json` 和 `tools/run_validation.ps1` 为准；AI 本地调用默认传 `-Compact`，通过看摘要，失败按需读相关日志段。
- 优先复用配置兼容且有效的构建目录；开发阶段先跑低成本静态检查与定向单测，按改动范围选择验证强度；命中 soak scope 时在交付阶段再通过统一入口执行 Soak（可复用有效 PASS）。
- 涉及文件解码、Provider、色彩或格式行为时须使用真实样本（EXR/HDR/AI 不得仅用合成样本）；本机真实样本默认只读使用 `%USERPROFILE%\Desktop\testfile`，需修改时在 ignored 目录使用副本。
- 静态检查、编译、独立宿主、受控启动、安装包、真实 Explorer 外观分别报告，禁止互相代替；GUI 测试须受控启动、短时观察、只清理本请求进程。
- 自动化启动 `build/` 等仓库目录内构建产物时，须使用 `CreateProcess` / `subprocess.Popen(..., shell=False)` / `ProcessStartInfo(UseShellExecute=$false)`，禁止使用默认 `Start-Process`、`ShellExecute` 或 `os.startfile`（仓库根目录继承的 `Low Mandatory Level` 标签会使未签名 exe 走 Shell 时弹出「打开文件 - 安全警告」）；需验证真实 Shell / 文件关联 / Explorer 打开行为时，走固定 DEV 目录或安装包验收。
- **Dev 交付时机**：界面或用户可见行为改动，在**最终交付阶段或用户明确要求部署时**执行固定 Dev 部署（单阶段中间切片开发不强制每次全量部署）。部署时对同一构建目录依次执行 `tools/dev_run.ps1 -Mode Deploy -BuildDir <目录>` 和 `-Mode Verify -BuildDir <目录>`，校验 `%LOCALAPPDATA%\Programs\QiewerDev\Qiewer.exe` 的 SHA256 后再报告完成；固定版被锁定时报告并等待用户关闭。
