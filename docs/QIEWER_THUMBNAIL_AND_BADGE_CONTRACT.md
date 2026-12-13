# QIEWER_THUMBNAIL_AND_BADGE_CONTRACT

## 1. 适用范围与核心定位

本文件是 Qiewer 仓库中关于 **缩略图提供者 (Thumbnail Provider)** 与 **画面内置格式小标 (Baked Badge)** 的最高子系统契约；**默认启动关联 (Default App)** 与 **系统程序角标 (TypeOverlay)** 的 ownership、写入与恢复边界必须同时服从根目录 `AGENTS.md` 的 Shell 集成规则，本文件不得扩大该权限。

### 核心定义与红线原则
1. **缩略图接管 (Thumbnail Provider Takeover)**：Qiewer 注册 COM Thumbnail Handler 为 Windows Shell 提供解码。核心诉求是色彩管理（CMYK / ICC）、高动态浮点（HDR / EXR）以及 3D / RAW 等 Windows 原生无法正确渲染的格式。
2. **画面内置格式小标 (Baked Badge)**：在缩略图像素内部（通常为左下角）绘制的带底色格式字块（如 \"EXR\"、\"HDR\"、\"PNG\"、\"NEF\" 等）。
   - **尺寸规范**：小标基准尺寸放大 15%（256px 对应基准字号为 23px）。
   - **比例锁死**：基准必须以长边 `max(width, height)`（或缩略图请求框尺寸）计算，**绝对禁止**按短边 `min(width, height)` 计算，确保全景长条图（如 2:1 或 8:1 HDR）与高瘦竖图视觉尺寸恒定，严禁变小或消失。
3. **系统程序角标 (TypeOverlay / Program Overlay)**：Windows Explorer 在缩略图右下角叠加的默认启动程序图标。
   - 🚨 **禁止由缩略图接管逻辑主动写入 Qiewer 自身的 Logo 图标作为程序角标。** Windows 当前真实默认程序的原生角标仍服从根 `AGENTS.md`，不能因为真实默认程序恰好是 Qiewer 就额外清空 `TypeOverlay`。
4. **默认启动与角标归还契约**：
   - 实际默认程序必须按根目录 `AGENTS.md` 判定：优先 `UserChoice\\ProgId`，否则使用扩展名真实默认 ProgID；`OpenWithProgids` 只能表示可选程序，绝不能当作真实默认程序。
   - Qiewer 只能按根 `AGENTS.md` 的既定条件处理自己拥有的 `TypeOverlay` suppression；**非空第三方 `TypeOverlay` 永远优先，绝不得覆盖、清空或据此宣称 Qiewer 已接管默认程序**。
   - **PSB Photoshop compatibility exception**：当真实 PSB 默认 ProgID 的 `shell\\open\\command` 解析出实际存在的绝对 `Photoshop.exe` 时，Qiewer 可仅为缺失或空的 HKCU `SystemFileAssociations\\.psb\\TypeOverlay` 写入该可执行文件的 `,1` overlay。若真实 ProgID 确切为 `Photoshop.PSBFile` 且其命令确实缺失，才可使用 PSD 真实默认 ProgID 的同样命令作为证据；错误、无效、未正确引用而有歧义或其他程序命令均不得 fallback。direct/SFA/ProgID 任意非空外部值优先，绝不修改 UserChoice、扩展名默认 ProgID 或 open command。
   - 该 PSB 值必须沿用 `thumbnail_registration` 的 HKCU ownership/backup：保存原始注册表类型及数据和实际派生字符串；默认变化、关闭接管或卸载只在当前值仍等于派生字符串时恢复。
   - **OBJ `PerceivedType=image` compatibility exception**：Windows 常在 `.obj` 上注册 `PerceivedType=Image`，导致 Explorer 继承 `SystemFileAssociations\image\TypeOverlay=""` 并屏蔽右下角默认程序角标。仅当 `.obj` 的真实默认 ProgID 为 `Qiewer.OBJ`、`.obj` 带有 `PerceivedType=image` 且 `Qiewer.OBJ\shell\open\command` 解析出实际存在的 `Qiewer.exe` 时，Qiewer 可仅在自有 ProgID `Qiewer.OBJ` 上配置非空 `TypeOverlay`（安装器写入 HKLM `Qiewer.OBJ\TypeOverlay`；运行时按同套 HKCU typed backup/guard 仅在缺失外部非空值时写入 `Qiewer.OBJ\TypeOverlay` 为 `<Qiewer.exe>,0`）。绝不修改 `.obj`、`SystemFileAssociations\.obj` 或任何第三方 ProgID；真实默认程序不再是 `Qiewer.OBJ`、关闭接管或卸载时仅在当前值仍由 Qiewer 持有时恢复。
   - **Qiewer 不通过缩略图接管强加自己的程序 Logo**。真实默认程序存在时恢复本产品仍持有的空值 suppression；关闭接管、真实默认程序变化或卸载时，只恢复 Qiewer 自己曾写入且仍由 Qiewer 持有的值，不覆盖用户或第三方后续选择。下文“无 Qiewer Logo”均指本产品不主动添加 Logo，不授权改写 Windows 依据用户真实默认选择呈现的程序角标。

---

## 2. 特殊格式具体契约

1. **专业设计 (PSD / PSB / AI)**：
   - 画面小标：**无**。画面保持纯净渲染。
   - 默认启动：**否**（安装时不默认勾选）。
   - 右下角角标：**放行 Photoshop / Illustrator 原生角标**，绝不抹去；PSB 缺失或空 Adobe overlay 时仅按上面的真实命令证明规则补齐 Photoshop 原生值。
2. **高动态特种 (HDR / EXR)**：
   - **HDR**：
     - 画面小标：**有（青蓝 HDR 标）**。
     - 默认启动：**是**（默认关联为 Qiewer 查看）。
     - 右下角角标：**遵循根 `AGENTS.md` Shell policy**；仅处理 Qiewer-owned suppression，非空第三方 `TypeOverlay` 保留，绝无 Qiewer Logo。
   - **EXR**（归入 PSD 一类，作为专业影像流程）：
     - 画面小标：**有（青蓝 EXR 标）**。
     - 默认启动：**否**（归为 PSD 一类，交由 Photoshop 等专业软件处理）。
     - 右下角角标：**放行 Photoshop 原生角标**（若关联 PS 则显示 Ps 角标，绝无 Qiewer Logo）。
3. **普通位图与特种位图 (.bmp / .tif / .tiff / .heic / .avif / .jxr)**：
   - 画面小标：**新增蓝色格式小标**。
   - 默认启动：**是**。
   - 右下角角标：**遵循根 `AGENTS.md` Shell policy**；仅处理 Qiewer-owned suppression，非空第三方 `TypeOverlay` 保留，绝无 Qiewer Logo。
   - **PNG 专属契约（绝对无小标）**：`.png` 作为通用位图、UI 资产、透明贴图及 Windows 系统快捷方式 / PWA / Web App 软件图标的最主要格式，**坚决取消画面小标，保持 100% 纯净直出**。若给 PNG 加内置格式小标，会导致 Windows 任务栏（如 ChatGPT PWA 应用图标）、开始菜单、Alt+Tab 任务切换器中的软件原生 Logo 像素被严重污染印上 "PNG" 蓝标。
4. **文档 (PDF)**：
   - 画面小标：**有（红色 PDF 标）**。
   - 默认启动：**否**。
   - 右下角角标：**放行系统原生 PDF 阅读器角标**（如 Acrobat / Edge）。
5. **相机 RAW (25 种)**：
   - 画面小标：**有（对应大写品牌/格式标）**，必须通过流魔数 + 文件名双重嗅探，彻底解决匿名流丢标问题。
   - 默认启动：**否**。
   - 右下角角标：**放行系统原生软件角标**。

---

## 3. 全量格式四列表格（最新契约）

| 序号 | 格式分类 | 格式扩展名 | 是否有小标 (画面内置) | 是否默认启动 (全新安装默认) | TypeOverlay policy (右下角角标) |
| :---: | :--- | :--- | :--- | :--- | :--- |
| 1 | **专业设计** | `.psd` / `.psb` | **无** (纯净画面) | **否** (安装不默认勾选) | **保留真实默认程序的非空第三方 TypeOverlay；PSB 缺失/为空且已证明 Photoshop 默认时补齐 Photoshop 原生值；无 Qiewer Logo** |
| 2 | 专业设计 | `.ai` | **无** (纯净画面) | **否** (安装不默认勾选) | **保留真实默认程序的非空第三方 TypeOverlay；无 Qiewer Logo** |
| 3 | **高动态图像** | `.exr` | **有 (青蓝 EXR 标)** | **否** (归入 PSD 类，不默认接管) | **保留真实默认程序的非空第三方 TypeOverlay；无 Qiewer Logo** |
| 4 | 高动态图像 | `.hdr` | **有 (青蓝 HDR 标)** | **是** (默认勾选) | **遵循根 `AGENTS.md`：仅处理 Qiewer-owned suppression；非空第三方值保留；无 Qiewer Logo** |
| 5 | 高动态图像 | `.pic` | **有 (青蓝 PIC 标)** | **是** (默认勾选) | **遵循根 `AGENTS.md`：仅处理 Qiewer-owned suppression；非空第三方值保留；无 Qiewer Logo** |
| 6 | **文档** | `.pdf` | **有 (红色 PDF 标)** | **否** (安装不默认勾选) | **保留真实默认程序的非空第三方 TypeOverlay；无 Qiewer Logo** |
| 7 | **动图与矢量** | `.gif` / `.webp` | **有 (橙黄动图标)** | **是** (默认勾选) | **遵循根 `AGENTS.md`：仅处理 Qiewer-owned suppression；非空第三方值保留；无 Qiewer Logo** |
| 8 | 动图与矢量 | `.svg` / `.ico` | **有 (蓝色标)** | **是** (默认勾选) | **遵循根 `AGENTS.md`：仅处理 Qiewer-owned suppression；非空第三方值保留；无 Qiewer Logo** |
| 9 | **3D 模型** | `.fbx` / `.obj` / `.stl` / `.glb` / `.gltf` | **有 (深灰 3D 标)** | **是** (默认勾选) | **遵循根 `AGENTS.md`：仅处理 Qiewer-owned suppression；非空第三方值保留；当 `.obj` 真实默认是 `Qiewer.OBJ` 且 `.obj` 存在 `PerceivedType=image` 时仅在自有 `Qiewer.OBJ` 上设置 `TypeOverlay`；不主动加 Qiewer Logo 到其他格式或第三方 ProgID** |
| 10 | **相机 RAW** | `.cr2` / `.cr3` / `.crw` (佳能) | **有 (大写格式标)** | **否** (安装不默认勾选) | **保留真实默认程序的非空第三方 TypeOverlay；无 Qiewer Logo** |
| 11 | 相机 RAW | `.nef` / `.nrw` (尼康) | **有 (大写格式标)** | **否** (安装不默认勾选) | **保留真实默认程序的非空第三方 TypeOverlay；无 Qiewer Logo** |
| 12 | 相机 RAW | `.arw` / `.srf` / `.sr2` (索尼) | **有 (大写格式标)** | **否** (安装不默认勾选) | **保留真实默认程序的非空第三方 TypeOverlay；无 Qiewer Logo** |
| 13 | 相机 RAW | `.dng` (数码负片) | **有 (大写格式标)** | **否** (安装不默认勾选) | **保留真实默认程序的非空第三方 TypeOverlay；无 Qiewer Logo** |
| 14 | 相机 RAW | 其余 21 种 RAW | **有 (大写格式标)** | **否** (安装不默认勾选) | **保留真实默认程序的非空第三方 TypeOverlay；无 Qiewer Logo** |
| 15 | **静态位图** | `.png` | **无** (纯净画面，免任务栏/PWA应用图标污染) | **是** (默认勾选) | **遵循根 `AGENTS.md`：仅处理 Qiewer-owned suppression；非空第三方值保留；无 Qiewer Logo** |
| 16 | 静态位图 | `.bmp` / `.dib` / `.rle` | **有 (蓝色 BMP 标)** | **是** (默认勾选) | **遵循根 `AGENTS.md`：仅处理 Qiewer-owned suppression；非空第三方值保留；无 Qiewer Logo** |
| 17 | 静态位图 | `.tif` / `.tiff` | **有 (蓝色 TIF 标)** | **是** (默认勾选) | **遵循根 `AGENTS.md`：仅处理 Qiewer-owned suppression；非空第三方值保留；无 Qiewer Logo** |
| 18 | 静态位图 | `.heic` / `.heif` | **有 (蓝色 HEIC 标)** | **是** (默认勾选) | **遵循根 `AGENTS.md`：仅处理 Qiewer-owned suppression；非空第三方值保留；无 Qiewer Logo** |
| 19 | 静态位图 | `.avif` | **有 (蓝色 AVIF 标)** | **是** (默认勾选) | **遵循根 `AGENTS.md`：仅处理 Qiewer-owned suppression；非空第三方值保留；无 Qiewer Logo** |
| 20 | 静态位图 | `.jxr` / `.wdp` / `.hdp` | **有 (蓝色 JXR 标)** | **是** (默认勾选) | **遵循根 `AGENTS.md`：仅处理 Qiewer-owned suppression；非空第三方值保留；无 Qiewer Logo** |
| 21 | 静态位图 | `.jpg` / `.jpeg` / `.jpe` / `.jfif` | **无** (纯净画面) | **是** (默认勾选) | **遵循根 `AGENTS.md`：仅处理 Qiewer-owned suppression；非空第三方值保留；无 Qiewer Logo** |

---

## 4. CMYK 色彩管理专章深度说明

### 4.1 为什么 CMYK 是 Windows 缩略图重灾区
Windows 内置的 Shell Thumbnail 提供者（基于 GDI / WIC 基础实现）存在根本缺陷：
1. **通道颠倒与反白**：CMYK 为减色模式（青品黄黑），而屏幕显示基于加色 RGB。Windows 原生若误按 RGB 解释，会出现严重的底片反色或通道颠倒。
2. **色域与 Profile 丢失**：印刷 CMYK（如 US Web Coated SWOP、Japan Color 2001）色域与 sRGB 存在显著差异。无色彩管理的粗暴线性反向（如 `R = 1 - C`）会导致高光发灰、暗部死黑、荧光溢出。
3. **白屏或黑块**：许多原生 WIC Codec 遇到 CMYK JPEG 或 Separated TIFF 时直接返回失败，导致缩略图呈现白纸或全黑。

### 4.2 Qiewer CMYK 处理架构
1. **智能分流拦截**：
   - 普通 RGB 的 JPEG / TIFF：直接交由系统零拷贝处理，不损耗性能。
   - 4 通道 CMYK / YCCK JPEG 与 Separated TIFF：强制拦截进入 Qiewer CMYK 色彩流水线。
2. **内嵌 Profile 优先**：
   - 提取文件内部嵌入的 ICC Profile（TIFF Tag 34675、JPEG APP2、PSD 颜色管理块）。
   - 结合目标 sRGB 色彩空间，使用 WIC / LittleCMS 色彩引擎进行感知意图（Perceptual）色彩转换。
3. **工业安全回退 (Safe Fallback)**：
   - 若图像未嵌入 ICC，优先探测系统安装的标准印刷 ICC 文件，无则使用内建的标准 SWOP 工业曲线转换，确保预览效果与 Photoshop 保持一致。

---

## 5. 缩略图缓存失效与视图刷新契约

1. **历史小标缓存失效权威 (`ParticipatesInBadgeRefresh`)**：
   - 当某一格式由“有小标”变更为“取消小标”（如历史上的 PSD、PSB，以及最新的 PNG）时，**必须依然保留在 `ParticipatesInBadgeRefresh` 集合中**。
   - `.ai` 的新缩略图仍不得绘制 baked `Ai` label，但 `.ai` 必须参与该刷新集合，以淘汰旧 Provider 留下的 baked `Ai` 缓存位图；这不改变 AI native/PDF-compatible 解码权威，也不改变 PSD/PSB/PNG 的历史缓存清理职责。
   - 否则，更新或安装程序在执行视图刷新时会跳过这些无标格式，导致 Windows Explorer 本地持久化数据库 (`thumbcache_*.db`) 中残留的老版本小标位图永远无法被淘汰重绘。
2. **桌面视图强制覆盖**：
   - `RefreshOpenExplorerThumbnails` 在遍历打开的资源管理器窗口之外，**必须显式探测并纳入用户桌面目录 (`FOLDERID_Desktop`)**，并以真实桌面图标规格强制执行 `WTS_FORCEEXTRACTION` 刷新。
3. **版本化与缓存修订递增**：
   - Provider 输出内容（如小标移除、色彩管理演进）变动时，必须同步提升 `CmykThumbnailProviderVersion` 与 `CmykThumbnailCacheRevision`，迫使 Shell 重新向新版本 Provider 请求解码。


## 6. Handler 恢复对象保护

格式转换右键使用同一 DLL 内独立的 `QiewerFormatConversionDropTarget`，
与既有 Open/Compare DropTarget 分别注册；它只传递文件选择到 Qiewer，
不参与缩略图像素、badge 或缓存修订决策。显示名称为“使用 Qiewer 格式转换”，
单选保留直接处理，多选交由独立批量面板。新增 COM class 和 verb 的安装、
验证与逐值 owned 清理必须随同更新；开发期只允许独立宿主测试。

缩略图 handler 备份保存值是否存在、原注册表类型及原始数据；历史字符串
备份保持可读。恢复仍遵守原有 ownership 判定，只改变 Qiewer 仍持有的值。
共享 handler 容器不能因默认值属于 Qiewer 就递归删除；第三方命名值和子键
保留，共享空容器也可保留，避免删除与第三方新增内容之间的竞态。
安装/迁移/关闭接管/卸载使用同一类型与 ownership 约束。无注册表副作用的
模拟结果不能替代隔离 VM 中的正式安装、升级与重复卸载验收。
COM class 清理先确认 InprocServer32 仍指向本次 Qiewer 模块，再逐项匹配清理
本模块写入的字段，DLL 默认值最后解除；第三方 DLL 接管时保留整个 class。
Class、legacy verb 和私有 backup/state 也保留未知命名值、子键及空容器，
不能用递归删除释放这些共享内容。无副作用行为测试执行生产 PowerShell
helper 的原函数体与内存 registry backend；它不执行安装/卸载主体逻辑。

正式安装器的 `[Registry]` 表仍是注册表声明来源；打包时由
`tools/generate_installer_registry_cleanup.py` 派生逐值卸载数据，安装器调用
同一 owned-value PowerShell helper，不另维护 ProgID/格式清理列表。
卸载先保留 command/DropTarget owner，确认仍属于当前安装包后逐值匹配，
最后解除 owner 值；禁止使用表项的递归卸载 flag 删除共享容器。模型
handler 的安装、恢复复用同一类型化备份 adapter，历史字符串备份可读。
正式安装器的缩略图绑定和 owned-value 清理使用显式可写的注册表句柄。
创建或重开键时保留现有值和子键，复用已有备份，并继续按原始类型写入和读回验证。

Capabilities FileAssociations 的已知名称与目标同样从安装器现有
`RegisterCapability` 调用派生；未知名称即使数据恰好指向 Qiewer 也保留，
已知名称被第三方接管时也不能删除。安装升级保留未勾选格式已有的
Capabilities 值，卸载按上述逐值规则清理仍由 Qiewer 持有的值。

Shared badge policy derives RAW participation from the format catalogue and is used
by both providers. Anonymous raster streams retain content-classification fallback.
PSD composite source samples remain straight until source ICC conversion completes;
RGB/gray no-ICC and failed-ICC paths, and CMYK fallback, premultiply exactly once
before returning PBGRA. Raster COM class cleanup independently verifies its exact
module ownership and removes only matching fields, preserving third-party values.
