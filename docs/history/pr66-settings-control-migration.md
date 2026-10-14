# PR66 设置控件迁移清单

状态：代码迁移清单与测试范围记录。本文不把静态检查或源码审查写成 Windows GUI/DPI 人工验收。

## 依据与范围

- 基线：`4944883b3938ae29202c39474287568707882ea3`。
- 候选提交事实：`6a17668dda1d804d935bd2f314b31f8750906f3e`。六个导航、字段/动作 ID、`WM_CREATE` 控件创建和 `WM_COMMAND` 分发均按该 Git object 的源码核对；这些事实不包含本轮未提交修复。
- 当前审查树：上述候选加本修复提交。新增的 `SettingsSectionTabIndex`、combo popup 收尾、viewport/focus 收尾、低高度导航压缩，以及持久化断言和 GUI 检查脚本均属于本次修复，不能倒写成 `6a17668` 已包含的内容。主 Agent 已复核源码、构建、测试及运行边界。
- 旧页签：基线 `src/settings.cpp` 的 `常规`、`编辑与 OCR`、`文件与缩略图`、`快捷键`、`帮助`。
- 新语义 section：`SettingsSection` 的 `General`、`Viewing`、`EditingOcr`、`FilesSystem`、`Shortcuts`、`Help`。候选已经创建六个左侧导航并按当前顺序分发；语义 section 到显示 ordinal 的显式 `SettingsSectionTabIndex` 映射属于当前工作树修复，候选原实现的 `ShowSettingsDialog` 仍直接处理初始 section ordinal。
- `ID 0` 表示标签、单位、卡片、帮助正文或遮罩等非命令控件；它们仍按创建时的 `creationTab` 归属 section，没有独立 `WM_COMMAND` 或 INI 字段。

状态标记：`代码` 表示候选源码已接线；`测试` 表示已有或本轮新增的持久化断言；`GUI待验收` 表示仍需实际窗口、尺寸和 DPI 验证。

源码定位（行号按当前工作树，提交事实仍以候选 object 为准）：ID 常量从 `src/settings.cpp:44` 开始，候选 section 创建从 `src/settings.cpp:1743` 开始，候选 `WM_COMMAND` 在约 `src/settings.cpp:2277`，OCR 直达在约 `src/settings.cpp:1260`；工作树 `SettingsSectionTabIndex` 在 `src/settings.cpp:104`，combo/focus/viewport 收尾在约 `src/settings.cpp:758`，`ShowSettingsDialog` 使用映射在约 `src/settings.cpp:2669`。工作树持久化断言位于 `tools/tests/test_settings_persistence.cpp:51`、`:209`、`:363`、`:396`；工作树 GUI 检查为 `tools/test_pr66_settings_gui.py`，尚未由本 worker 启动。

## 基线到候选的 section 变化

| 基线页签 | 候选 section | 迁移内容 |
|---|---|---|
| 常规 | 常用 | 启动、窗口行为、默认保存/删除习惯；原常规页的浏览和交互项拆到“浏览”。 |
| 常规 | 浏览 | 自动适应、缩放记忆、工具栏、右键手势、Compare、滚轮、序列和收藏夹。新增 `ShowModeHelpButton`。 |
| 编辑与 OCR | 常用 | 覆盖保存、切图自动保存、删除确认、格式转换后回收原文件。 |
| 编辑与 OCR | 编辑与 OCR | JPEG/快速压缩质量、外部编辑器、OCR 引擎与 Secret 字段。 |
| 文件与缩略图 | 文件与系统 | RAW 成片优先、文件关联、缩略图 Provider、缓存和 Windows 集成。 |
| 快捷键 | 快捷键 | 12 个 `kShortcutDefinitions` 绑定和恢复默认。 |
| 帮助 | 帮助 | 完整帮助正文与 8 个帮助章节导航。 |

## 带命令 ID 的控件

### 导航与固定操作

| ID | 控件/字段 | 基线 section | 候选 section | INI / 默认 | 即时操作、事件与 owner | 状态 |
|---:|---|---|---|---|---|---|
| 2036 | 常用导航 `kIdSettingsTabGeneral` | 常规 | 常用 | — | `WM_COMMAND/BN_CLICKED` → `SetSettingsTab`；设置窗口 owner | 代码，GUI待验收 |
| 2085 | 浏览导航 `kIdSettingsTabViewing` | 常规（无独立页） | 浏览 | — | 同上 | 代码，GUI待验收 |
| 2037 | 编辑与 OCR 导航 `kIdSettingsTabEditing` | 编辑与 OCR | 编辑与 OCR | — | 同上 | 代码，GUI待验收 |
| 2038 | 文件与系统导航 `kIdSettingsTabFiles` | 文件与缩略图 | 文件与系统 | — | 同上 | 代码，GUI待验收 |
| 2086 | 快捷键导航 `kIdSettingsTabShortcuts` | 快捷键，基线错误复用 2083 | 快捷键 | — | 同上；与滚轮 ID 2083 分离 | 代码，静态 ID 检查，GUI待验收 |
| 2039 | 帮助导航 `kIdSettingsTabHelp` | 帮助 | 帮助 | — | 同上 | 代码，GUI待验收 |
| 2017 | 保存 `kIdSave` | 所有页 | 固定 footer | — | `WM_COMMAND/BN_CLICKED` → `ReadSettingsControls`、快捷键校验、关闭对话框；外层 `ShowSettingsDialog` caller 负责接收 draft | 代码，GUI待验收 |
| 2018 | 取消 `kIdCancel` | 所有页 | 固定 footer | — | `WM_COMMAND/BN_CLICKED` → 停止设置异步任务并销毁窗口；不提交 draft | 代码，GUI待验收 |

### 常用

| ID | 控件/字段 | 基线 section | 候选 section | INI / 默认 | 即时操作、事件与 owner | 状态 |
|---:|---|---|---|---|---|---|
| 2081 | 启动时最大化 `startMaximized` | 常规 | 常用 | `[Window] StartMaximized=1` | draft switch；Save 由设置窗口 owner 读取 | 代码，GUI待验收 |
| 2082 | 空启动时打开上次图片 `openLastSessionOnStartup` | 常规 | 常用 | `[Session] OpenLastOnStartup=0` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2077 | 界面动画 `uiAnimations` | 常规 | 常用 | `[Viewing] UiAnimations=1` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2019 | 保存时默认覆盖 `overwriteOriginal` | 编辑与 OCR | 常用 | `[Editing] OverwriteOriginal=0` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2032 | 切图自动保存 `autoSaveEdits` | 编辑与 OCR | 常用 | `[Editing] AutoSaveEdits=0` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2075 | 删除前确认 `confirmDelete` | 编辑与 OCR | 常用 | `[Interaction] ConfirmDelete=0` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2033 | 格式转换后回收原文件 `replaceSourceAfterFormatChange` | 编辑与 OCR | 常用 | `[Editing] ReplaceSourceAfterFormatChange=0` | draft switch；设置窗口 owner | 代码，GUI待验收 |

### 浏览

| ID | 控件/字段 | 基线 section | 候选 section | INI / 默认 | 即时操作、事件与 owner | 状态 |
|---:|---|---|---|---|---|---|
| 2031 | 自动适应画布 `autoFit` | 常规 | 浏览 | `[Viewing] AutoFit=1` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2074 | 切图时记住缩放模式 `rememberZoomMode` | 常规 | 浏览 | `[Viewing] RememberZoomMode=0` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2080 | 启动时显示工具栏 `toolbarShowOnStartup` | 常规 | 浏览 | `[Viewing] ToolbarShowOnStartup=0` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2069 | 自动收回工具栏 `toolbarAutoHideEnabled` | 常规 | 浏览 | `[Viewing] ToolbarAutoHideEnabled=1` | `BN_CLICKED` 即时启用/禁用同卡片的显示与秒数控件；设置窗口 owner | 代码，GUI待验收 |
| 2035 | 工具栏自动收回秒数 `toolbarAutoHideSeconds` | 常规 | 浏览 | `[Viewing] ToolbarAutoHideSeconds=0.25` | draft edit；Save 时按现有范围读取 | 代码，GUI待验收 |
| 2087 | 显示操作帮助按钮 `showModeHelpButton` | 无（新增） | 浏览 | `[Viewing] ShowModeHelpButton=1`；缺键/非法文本按现有 `GetInt` 默认 1 | draft switch；`BN_CLICKED` 只更新 draft，外层 ModeGuidance 绑定仍由后续 owner 接线 | 代码，测试，GUI待验收 |
| 2070 | 启用右键手势 `rightMouseGestures` | 常规 | 浏览 | `[Interaction] RightMouseGestures=1` | `BN_CLICKED` 即时启用/禁用手势结果提示；设置窗口 owner | 代码，GUI待验收 |
| 2071 | 显示手势结果提示 `showGestureResultHint` | 常规 | 浏览 | `[Interaction] ShowGestureResultHint=1` | draft switch；受 2070 enabled 状态约束 | 代码，GUI待验收 |
| 2073 | 对比默认同步缩放与移动 `compareDefaultSync` | 常规 | 浏览 | `[Interaction] CompareDefaultSync=1` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2083 | 鼠标滚轮 `wheelBehavior` | 常规 | 浏览 | `[Interaction] WheelBehavior=0` | combo `CBN_SELCHANGE` 在 Save 时读取；设置窗口 owner | 代码，ID静态检查，GUI待验收 |
| 2010 | 序列结束后自动循环 `sequenceAutoLoop` | 常规 | 浏览 | `[Playback] AutoLoop=1` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2072 | 退出后保留收藏夹 `preserveTemporaryGroup` | 常规 | 浏览 | `[Interaction] PreserveTemporaryGroup=1` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2079 | 清空收藏夹 `clearTemporaryGroup` | 常规 | 浏览 | — | `BN_CLICKED` 立即清理 `TemporaryGroupState` 并广播变更；设置窗口 owner，非 Cancel 可撤销动作 | 代码，GUI待验收 |

### 编辑与 OCR

| ID | 控件/字段 | 基线 section | 候选 section | INI / 默认 | 即时操作、事件与 owner | 状态 |
|---:|---|---|---|---|---|---|
| 2003 | JPEG 保存质量 `cropJpegQuality` | 编辑与 OCR | 编辑与 OCR | `[Editing] CropJpegQuality=95` | draft edit；设置窗口 owner | 代码，GUI待验收 |
| 2004 | JPG 快速压缩 `quickJpegQuality` | 编辑与 OCR | 编辑与 OCR | `[Compression] QuickJpegQuality=90` | draft edit；设置窗口 owner | 代码，GUI待验收 |
| 2005 | PNG 快速压缩 `quickPngQuality` | 编辑与 OCR | 编辑与 OCR | `[Compression] QuickPngQuality=90` | draft edit；设置窗口 owner | 代码，GUI待验收 |
| 2076 | 外部修改后自动刷新 `autoRefreshExternalChanges` | 编辑与 OCR | 编辑与 OCR | `[Interaction] AutoRefreshExternalChanges=1` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2040 | 静态编辑器显示 `staticEditorPath` | 编辑与 OCR | 编辑与 OCR | `[Editing] StaticEditorExecutable`；空 | 只读显示；picker/异步检测更新 draft | 代码，GUI待验收 |
| 2041 | 选择静态编辑器 | 编辑与 OCR | 编辑与 OCR | 写入 `staticEditorExecutable` | `BN_CLICKED` → `BrowseForExecutable`；设置窗口 owner | 代码，GUI待验收 |
| 2042 | RAW 编辑器显示 `rawEditorPath` | 编辑与 OCR | 编辑与 OCR | `[Editing] RawEditorExecutable`；空 | 只读显示；picker/异步检测更新 draft | 代码，GUI待验收 |
| 2043 | 选择 RAW 编辑器 | 编辑与 OCR | 编辑与 OCR | 写入 `rawEditorExecutable` | `BN_CLICKED` → `BrowseForExecutable`；设置窗口 owner | 代码，GUI待验收 |
| 2044 | PSD/PSB 编辑器显示 `psdEditorPath` | 编辑与 OCR | 编辑与 OCR | `[Editing] PsdEditorExecutable`；空 | 只读显示；picker/异步检测更新 draft | 代码，GUI待验收 |
| 2045 | 选择 PSD/PSB 编辑器 | 编辑与 OCR | 编辑与 OCR | 写入 `psdEditorExecutable` | `BN_CLICKED` → `BrowseForExecutable`；设置窗口 owner | 代码，GUI待验收 |
| 2046 | AI 编辑器显示 `aiEditorPath` | 编辑与 OCR | 编辑与 OCR | `[Editing] AiEditorExecutable`；空 | 只读显示；picker/异步检测更新 draft | 代码，GUI待验收 |
| 2047 | 选择 AI 编辑器 | 编辑与 OCR | 编辑与 OCR | 写入 `aiEditorExecutable` | `BN_CLICKED` → `BrowseForExecutable`；设置窗口 owner | 代码，GUI待验收 |
| 2048 | 重新检测 Adobe 编辑器 | 编辑与 OCR | 编辑与 OCR | `[Editing] EditorAutoDetectionCompleted`；0 | 启动/取消既有异步检测，完成消息回当前窗口 token；设置窗口 owner | 代码，GUI待验收 |
| 2084 | OCR 引擎 `ocrEngine` | 编辑与 OCR | 编辑与 OCR | `[OCR] Engine=0` | combo `CBN_SELCHANGE` 即时启用/禁用 SecretId/SecretKey；Save 时读取 | 代码，GUI待验收 |
| 2056 | `ocrSecretId` | 编辑与 OCR | 编辑与 OCR | `[OCR] SecretId`；空 | draft edit；目标为 SecretId 时 OCR 直达并全选；设置窗口 owner | 代码，测试外不输出值，GUI待验收 |
| 2057 | `ocrSecretKey` | 编辑与 OCR | 编辑与 OCR | `[OCR] SecretKey`；空，持久化沿用 DPAPI | draft password edit；目标为 SecretKey 时 OCR 直达并全选；设置窗口 owner | 代码，测试外不输出值，GUI待验收 |

### 文件与系统

| ID | 控件/字段 | 基线 section | 候选 section | INI / 默认 | 即时操作、事件与 owner | 状态 |
|---:|---|---|---|---|---|---|
| 2011 | RAW 有同名成片时优先显示 `preferRasterCompanion` | 文件与缩略图 | 文件与系统 | `[General] PreferRasterCompanion=1` | draft switch；设置窗口 owner | 代码，GUI待验收 |
| 2100–2104 | 五个文件关联组 `associationGroupChecks` | 文件与缩略图 | 文件与系统 | `[General] AssociationExtensionMask`；沿用 `AppSettings` mask 默认 | draft group switches；Save 读取组 mask；设置窗口 owner | 代码，GUI待验收 |
| 2013 | 注册到“打开方式” | 文件与缩略图 | 文件与系统 | 更新 `associationExtensionMask` | `BN_CLICKED` 立即调用现有注册 owner 并保存当前 live mask；非 Cancel 可撤销动作 | 代码，GUI待验收，系统集成另需授权 |
| 2053 | 缩略图状态 `thumbnailStatus` | 文件与缩略图 | 文件与系统 | — | Provider 状态只读投影；检测异步回当前窗口 token | 代码，GUI待验收 |
| 2054 | 重新接管全部缩略图 | 文件与缩略图 | 文件与系统 | — | `BN_CLICKED` → 既有接管函数并重新启动状态检查；设置窗口 owner | 代码，GUI待验收，系统集成另需授权 |
| 2055 | 刷新资源管理器 | 文件与缩略图 | 文件与系统 | — | `BN_CLICKED` → 既有缓存刷新；设置窗口 owner | 代码，GUI待验收，系统集成另需授权 |
| 2014 | 移除打开方式 | 文件与缩略图 | 文件与系统 | — | `BN_CLICKED` → 既有 unregister owner；即时动作 | 代码，GUI待验收，系统集成另需授权 |
| 2015 | 设置默认应用 | 文件与缩略图 | 文件与系统 | — | `BN_CLICKED` 打开 Windows 默认应用设置；即时动作 | 代码，GUI待验收 |
| 2016 | 清空浏览缓存 | 文件与缩略图 | 文件与系统 | — | `BN_CLICKED` → owner 异步清理请求；关闭时取消/收尾 | 代码，GUI待验收 |

### 快捷键

| ID | 控件/字段 | 基线 section | 候选 section | INI / 默认 | 即时操作、事件与 owner | 状态 |
|---:|---|---|---|---|---|---|
| 2200 | `shortcutOpen` | 快捷键 | 快捷键 | `[Shortcuts] Open`；Ctrl+O | native hotkey edit；Save 时按既有 shortcut group 校验 | 代码，测试，GUI待验收 |
| 2201 | `shortcutSave` | 快捷键 | 快捷键 | `[Shortcuts] Save`；Ctrl+S | 同上 | 代码，测试，GUI待验收 |
| 2202 | `shortcutCopy` | 快捷键 | 快捷键 | `[Shortcuts] Copy`；Ctrl+C | 同上 | 代码，测试，GUI待验收 |
| 2203 | `shortcutInvert` | 快捷键 | 快捷键 | `[Shortcuts] Invert`；Ctrl+I | 同上 | 代码，测试，GUI待验收 |
| 2204 | `shortcutUndo` | 快捷键 | 快捷键 | `[Shortcuts] Undo`；Ctrl+Z | 同上 | 代码，测试，GUI待验收 |
| 2205 | `shortcutRedo` | 快捷键 | 快捷键 | `[Shortcuts] Redo`；Ctrl+Shift+Z | 同上 | 代码，测试，GUI待验收 |
| 2206 | `shortcutFit` | 快捷键 | 快捷键 | `[Shortcuts] Fit`；0 | 同上 | 代码，测试，GUI待验收 |
| 2207 | `shortcutActual` | 快捷键 | 快捷键 | `[Shortcuts] Actual`；1 | 同上 | 代码，测试，GUI待验收 |
| 2208 | `shortcutFullscreen` | 快捷键 | 快捷键 | `[Shortcuts] Fullscreen`；F11 | 同上 | 代码，测试，GUI待验收 |
| 2209 | `shortcutColorSampler` | 快捷键 | 快捷键 | `[Shortcuts] ColorSampler`；I | 同上 | 代码，测试，GUI待验收 |
| 2210 | `shortcutPrevious` | 快捷键 | 快捷键 | `[Shortcuts] Previous`；← | 同上 | 代码，测试，GUI待验收 |
| 2211 | `shortcutNext` | 快捷键 | 快捷键 | `[Shortcuts] Next`；→ | 同上 | 代码，测试，GUI待验收 |
| 2215 | 恢复默认快捷键 `kIdShortcutReset` | 快捷键 | 快捷键 | — | `BN_CLICKED` 只恢复当前 draft 控件；Save 才提交 | 代码，GUI待验收 |

### 帮助

| ID | 控件/字段 | 基线 section | 候选 section | INI / 默认 | 即时操作、事件与 owner | 状态 |
|---:|---|---|---|---|---|---|
| 2060–2067 | 8 个帮助章节导航 `helpNavButtons` | 帮助 | 帮助 | — | `BN_CLICKED` → `JumpHelpSection`；设置窗口 owner | 代码，GUI待验收 |

## ID 0 和非命令控件

`AddSectionCard` 只登记绘制卡片，不创建 HWND；下面先逐项列出当前 `WM_CREATE` 中的 17 个卡片标题，再逐项列出实际以 ID 0 创建的窗口。ID 0 控件不参与 `WM_COMMAND`，归属由创建时的 `creationTab` 记录。`目标 section` 是候选六分类；“工作树可见性”一栏只记录本轮工作树的 viewport 行为，不能倒写成候选提交事实。

### Section card（无 HWND、无命令 ID）

| 序 | 标题 | `creationTab` / 目标 section |
|---:|---|---|
| 1 | 启动与窗口 | 常用 / General |
| 2 | 保存与删除习惯 | 常用 / General |
| 3 | 浏览与显示 | 浏览 / Viewing |
| 4 | 工具栏 | 浏览 / Viewing |
| 5 | 交互与对比 | 浏览 / Viewing |
| 6 | 播放与序列 | 浏览 / Viewing |
| 7 | 收藏夹 | 浏览 / Viewing |
| 8 | 保存与压缩质量 | 编辑与 OCR / EditingOcr |
| 9 | 外部编辑 | 编辑与 OCR / EditingOcr |
| 10 | OCR | 编辑与 OCR / EditingOcr |
| 11 | 打开与 RAW | 文件与系统 / FilesSystem |
| 12 | 文件关联格式 — PSD / AI 默认不关联 | 文件与系统 / FilesSystem |
| 13 | 资源管理器缩略图 — 与文件关联完全独立 | 文件与系统 / FilesSystem |
| 14 | 系统 | 文件与系统 / FilesSystem |
| 15 | 普通浏览快捷键 — 点击输入新的组合 | 快捷键 / Shortcuts |
| 16 | 模式内安全键 | 快捷键 / Shortcuts |
| 17 | 使用帮助 · Qiewer 版本标题 | 帮助 / Help |

### 实际 ID 0 HWND

列中的“TAB”表示是否带 `WS_TABSTOP`；“可见性”表示当前工作树布局策略；ID 0 标签和背景均没有独立即时动作。

| 序 | 创建项（源码表达式） | `creationTab` / 目标 section | TAB | 可见性 | tooltip | 异步 owner / 事件 owner |
|---:|---|---|---|---|---|---|
| 1 | `tabSeparator`：`STATIC/SS_OWNERDRAW` | -2 / 固定导航壳 | 否 | 固定可见 | 无 | Settings 窗口 UI 绘制 |
| 2 | `STATIC "秒"` | 浏览 / Viewing | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 3 | `STATIC "鼠标滚轮"` | 浏览 / Viewing | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 4 | `STATIC "JPEG 保存质量"` | 编辑与 OCR / EditingOcr | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 5 | `STATIC "JPG 快速压缩"` | 编辑与 OCR / EditingOcr | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 6 | `STATIC "PNG 快速压缩"` | 编辑与 OCR / EditingOcr | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 7 | `AddLabel("静态图片")` | 编辑与 OCR / EditingOcr | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 8 | `AddLabel("RAW")` | 编辑与 OCR / EditingOcr | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 9 | `AddLabel("PSD / PSB")` | 编辑与 OCR / EditingOcr | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 10 | `AddLabel("AI")` | 编辑与 OCR / EditingOcr | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 11 | `STATIC "识别引擎"` | 编辑与 OCR / EditingOcr | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 12 | `STATIC "SecretId"` | 编辑与 OCR / EditingOcr | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI；不读取值 |
| 13 | `STATIC "SecretKey"` | 编辑与 OCR / EditingOcr | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI；不读取值 |
| 14 | `STATIC "Windows 本地模式…"` | 编辑与 OCR / EditingOcr | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 15 | `AddLabel("接管范围：…14 种格式…")` | 文件与系统 / FilesSystem | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 16 | `thumbnailDetail`：空 `STATIC` | 文件与系统 / FilesSystem | 否 | 当前页且与 viewport 相交 | 无 | `SettingsAsyncState.thumbnailCheck*` 完成消息回 Settings HWND |
| 17 | `STATIC kShortcutLabels[0]` | 快捷键 / Shortcuts | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 18 | `STATIC kShortcutLabels[1]` | 快捷键 / Shortcuts | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 19 | `STATIC kShortcutLabels[2]` | 快捷键 / Shortcuts | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 20 | `STATIC kShortcutLabels[3]` | 快捷键 / Shortcuts | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 21 | `STATIC kShortcutLabels[4]` | 快捷键 / Shortcuts | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 22 | `STATIC kShortcutLabels[5]` | 快捷键 / Shortcuts | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 23 | `STATIC kShortcutLabels[6]` | 快捷键 / Shortcuts | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 24 | `STATIC kShortcutLabels[7]` | 快捷键 / Shortcuts | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 25 | `STATIC kShortcutLabels[8]` | 快捷键 / Shortcuts | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 26 | `STATIC kShortcutLabels[9]` | 快捷键 / Shortcuts | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 27 | `STATIC kShortcutLabels[10]` | 快捷键 / Shortcuts | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 28 | `STATIC kShortcutLabels[11]` | 快捷键 / Shortcuts | 否 | 当前页且与 viewport 相交 | 无 | Settings 窗口 UI |
| 29 | `helpText`：RichEdit/EDIT | 帮助 / Help | 否 | 当前页且与 viewport 相交 | 无 | Settings UI；`EN_VSCROLL` 更新帮助导航 |
| 30 | `headerBackdrop`：固定 `STATIC` | -4 / 固定 header | 否 | 固定可见 | 无 | Settings 窗口 UI 绘制 |
| 31 | `footerBackdrop`：固定 `STATIC` | -4 / 固定 footer | 否 | 固定可见 | 无 | Settings 窗口 UI 绘制 |

### tooltip、TAB、可见性和异步 owner 的统一规则

| 属性 | 实际范围与证据 |
|---|---|
| tooltip | `SetSettingsTooltip` 明确覆盖 `preferRaster(2011)`、`overwriteOriginal(2019)`、`autoSaveEdits(2032)`、`jpegQuality(2003)`、`replaceSourceAfterFormatChange(2033)`、编辑器路径显示 `2040/2042/2044/2046`、编辑器检测 `2048`、关联注册 `2013`、Photoshop/Illustrator 关联组、清缓存 `2016`、启动最大化 `2081`、空启动上次图片 `2082`、启动工具栏 `2080`、自动收回 `2069` 和 `showModeHelpButton(2087)`；其余控件没有 tooltip 接线。候选有这些显式调用；工作树没有把 tooltip 状态写入持久化。 |
| TAB | 导航按钮、switch、EDIT、combo、push button、HOTKEY 和帮助章节按钮带 `WS_TABSTOP`；静态标签、卡片、分隔线、帮助正文和 header/footer backdrop 不带。工作树 `LayoutSettingsControls` 在控件 inactive 或完全离开 viewport 时隐藏它，`SetSettingsTab`/focus 收尾把焦点移回当前导航。 |
| 可见性 | 候选按 active tab 和纵向 content 区域切换控件；工作树修复把条件收紧为 `inActiveTab && intersectsViewport`，因此横向完全滚出也隐藏。固定导航、footer 与 backdrop 不受滚动隐藏。GUI脚本会扫描当前 native HWND；没有跑过的 DPI/跨屏行为继续标为 GUI待验收。 |
| 异步 owner | 外部编辑器检测由 `SettingsAsyncState.editorDetection*` 持有取消、generation、结果 mailbox，worker 只向带 `windowToken` 的 Settings HWND 投递完成消息；Thumbnail Provider 检测由 `thumbnailCheck*` 同样回投；清缓存请求由 Settings HWND 投递给 main owner 的 `StartClearCachesAsync`，完成消息回 Settings 控件；Save/Cancel 均停止设置窗口异步任务。OCR 直达只做 section/焦点/选区定位，不由 worker 持有设置状态。 |

## 事件、焦点与验证状态

- 候选已分离 2083 滚轮 combo 与快捷键导航的 ID，`WM_COMMAND` 的 OCR combo、工具栏开关、收藏夹动作和 Save/Cancel 分支按控件 ID 分发。该句描述的是候选提交事实。
- 本次修复在 `LayoutSettingsControls` 关闭 OCR/滚轮原生 popup，并把控件可见性收紧为 active tab 且与 content viewport 相交；焦点控件离开 viewport 或被隐藏时回当前 section 导航按钮。六导航间距和按钮高度按底栏上方实际可用高度收缩，保留 Save/Cancel。这些修复不是 `6a17668` 的提交内容。
- OCR 直达继续使用 `SettingsSection::EditingOcr`、目标控件测量位置、滚动后 `SetFocus`/`EM_SETSEL`；候选源码和静态 contract 已检查，实际已有内容、短窗口、跨 DPI 的焦点可见性仍为 GUI待验收。
- `showModeHelpButton` 的 Decode/Encode/Merge、真实 store Save/Load、缺键默认、非法文本按现有 `GetInt` 回退规则、以及与无关字段并发保存的断言位于本轮工作树 `tools/tests/test_settings_persistence.cpp`。没有把 popup 展开状态写入 INI，也没有在本清单中声称 Settings GUI 的 Cancel 已人工验收。
- `tools/test_pr66_settings_gui.py` 从源码解析控件 ID，向测试进程主窗口投递设置命令，枚举同 PID 且 owner 为主窗口的设置 HWND。它执行六导航、固定底栏、窄窗口、隐藏焦点、ComboBox、横向 viewport 及帮助开关 Save/Cancel/重开的检查。Save 只发布到隔离的项目内 INI，并等待既有 debounce；最终通过 WM_CLOSE/Cancel 和原受控 harness 关闭自建进程。它不执行系统集成、清缓存、编辑器 picker 或 OCR 请求。
- 主 Agent 在 2026-10-13 对当前修复程序实际执行上述脚本：原生 DPI 144（150%），六导航、520×420 和 300×360 外窗尺寸、导航/底栏分离、隐藏 OCR 控件焦点退回导航、两类原生 dropdown 收尾、横向滚动范围及开关 Cancel/Save/Load 均 PASS。测试线程使用 per-monitor DPI awareness，避免把虚拟化坐标与原生 DPI 混用；没有模拟跨屏 DPI。日志：`out/editor_ui_plan/pr66-settings-final.log`；截图/隔离 INI：`test_artifacts/pr66-settings-visual-20261013/`。本脚本已登记于既有测试可达性清单，要求交互式 Windows 桌面和 Pillow。
- 本清单不替代 G0、CTest、生产输入、DPI、跨屏消息和 Windows 人工验收；未执行项保持 `GUI待验收`。脚本若在当前 DPI/尺寸没有水平滚动范围，也只报告 `PENDING`，不把静态或模拟消息当成跨屏 GUI PASS。

## 2026-10-13 布局与滚动反馈修复

- 用户截图复现了窄布局把八个帮助主题逐行铺开、正文被挤到下方的问题。帮助主题现在按可用宽度排列为紧凑网格，正文接在网格下方并使用底栏上方的剩余高度；极窄窗口保留既有滚动与隐藏焦点收尾。
- 实际滚动路径复用 SettingsWindowState 的派生测量描述符，仅移动当前页；resize/DPI 强制重新测量，异步编辑器名称及缩略图状态/详情更新也使派生布局失效并在 UI 线程重排。固定只读帮助文本的标题位置在创建时计算，RichEdit 滚动和主题跳转不再每次复制、查找全文。控件/草稿/保存/异步 owner 与上表一致。
- 工具栏帮助与 Settings 使用相同尺寸、表面与描边，圆圈问号保留原生可访问名称和 Enter/Space。普通浏览与 Sequence 中帮助紧邻 Settings 左侧，实际可见主行整体居中；移除已退役强度按钮的空占位，Crop Open 纳入同一主行。生产输入专项新增实际 HWND 几何断言，并先完成前序模式的真实工具栏动画，131 项检查均 PASS。
- 使用同一脚本、DPI 144、300×360 外窗、隔离 INI 和每类 12 个实际移动样本比较生产消息到同步原生绘制完成的时间：旧包 WM_VSCROLL P50/P95 为 42.490/83.535 ms、WM_MOUSEWHEEL 为 38.090/63.373 ms；最终候选为 8.033/10.721 ms 与 6.804/10.685 ms。原始样本分别在隔离工作树 `test_artifacts/pr66-before-measure-final/` 与 `test_artifacts/pr66-delivery-final/`。这不是显示刷新率或 FPS 证明；截图专用完整重绘在计时之外。最终帮助正文占内容区 72.4%，八个主题定位均 PASS。
- 帮助页实际 RichEdit 正文绘制、八个主题定位、Save/Cancel、原生 dropdown、隐藏焦点和横向滚动均由既有 bounded GUI 入口执行；实际截图已复核。所有运行资料位于 ignored 输出目录，没有建立新 gate 或冻结基线。

