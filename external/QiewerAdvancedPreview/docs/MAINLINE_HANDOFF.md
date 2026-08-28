# Qiewer AdvancedPreview 主干接入交接说明

这份包的目标不是把 `ModelPeek.exe` 嵌入 Qiewer，而是把已经验证过的 3D / HDR / PBR 能力拆成可长期维护的模块。主干版本变化时，只重接 `integration/qiewer` 这一层，`preview` 核心原则上不重新移植。

## 已确认的产品行为

- 左右切图的统一文件序列允许穿过 JPG、FBX、EXR、PBR 图片等不同内容。
- 快速切图期间只做扩展名路由。模型绝不因为“经过当前项”就解析；EXR/HDR/TGA/DDS 在快速浏览阶段也不完整解码。
- 普通工具栏“序列帧”右侧增加一个高级预览按钮。按钮一直占位，识别到 Model3D / HDR360 / PBR 后才激活并改变 Tooltip。
- 点击按钮才进入高级模式。PBR BaseColor/Normal 等图片默认仍是普通二维图片；EXR/HDR 默认也是二维预览，不自动抢进 360。
- HDR/EXR 第一版只查看，不进入裁剪、优化、打码、颜色编辑或覆盖保存。
- Qiewer 原有 TinyEXR Explorer 缩略图链保持原样；AdvancedPreview 单独使用 OpenEXR。
- 高级模式使用自己的工具栏 Profile，不复用普通图片编辑工具。

## 主干更新后应该怎么接

1. 先把本目录放到 `external/QiewerAdvancedPreview`，不要把 cpp 复制进 `src/main.cpp`。
2. 对照 `docs/QIEWER_HOOK_POINTS.md` 在新主干重新找符号，不按 4.5.91 的行号硬套。
3. Qiewer 继续拥有 `loadGeneration_`、当前路径、后台队列、UI-thread commit、文件导航、窗口关闭顺序。
4. 文件切换立即调用 `QiewerPreviewBridge::OnCurrentFileChanged(path, generation)`；快速导航只使用 `ProbeExtensionOnly()` / `DecideBrowseRoute()`。
5. 停留后再把 `ProbeCurrentLightweight()` 投到 Qiewer 现有 worker。结果回来必须再次核对 generation + path 后 `ApplyProbe()`。
6. 高级按钮点击后，根据 `ButtonState().preferredMode` 排队 `PrepareAdvanced()`；成功后 UI 线程 `Commit()`，再显示 Host 创建的 preview child HWND。
7. Model/PBR 先显示模型，再单独排队 `PrepareEnvironment()`，HDRI 加载失败不能让模型失败。
8. 进入高级模式后用 `ToolbarActions()` 生成专用工具栏；Open/Prev/Next/Exit 返回的是 Host intent，由 Qiewer 自己执行。
9. 普通相邻预取/缩略条预取必须过滤 `ModelPlaceholder` 和 `DeferredPreview2D`，不能让原来的 raster worker 去解 FBX/EXR。
10. 退出/快速切换/关闭程序时，由 Qiewer 先使 generation 失效并等待自己提交的 Preview worker，再销毁 preview surface / Bridge。

## 当前主干集成状态

AdvancedPreview 已接入当前 Qiewer 主干。后续主干更新应按 `QIEWER_HOOK_POINTS.md` 重新核对符号，并只调整 Bridge/Host 层；不要重新从 ModelPeek 拆代码，也不要依赖旧版本行号。

## 合并验收底线

普通 JPG/PNG/TIFF/RAW/CMYK 路径不得回退；快速连续切图不得触发模型解析风暴；PBR 图片默认二维；EXR/HDR默认二维；高级按钮只在确认/候选能力存在时激活；模型/PBR/HDR360进入和退出后普通 Qiewer 状态必须恢复；重型任务进行中直接关闭程序不能崩溃或访问已销毁 D3D/窗口对象。
