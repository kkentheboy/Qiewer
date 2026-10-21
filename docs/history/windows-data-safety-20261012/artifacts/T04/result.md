# T04 — NTFS 大小写敏感目录 JPG/RAW 配对删除测试报告

- **测试用例：** T04 (P1)
- **执行层级：** Win32 Native Harness (直接测试大小写敏感 NTFS 卷与生产关联删除逻辑)
- **实际执行：** 是 (真实运行于 Windows 11 NTFS 启用大小写敏感的目录)
- **测试结果：** **FAIL** (确认存在数据安全漏洞)

---

## 1. 漏洞机制与测试重现步骤

1. **测试原理：**
   - NTFS 支持基于目录启用大小写敏感性（`FILE_CS_FLAG_CASE_SENSITIVE_DIR`）。在启用该特性的目录下，`A.jpg` 与 `a.jpg`、`A.dng` 与 `a.dng` 能够共存作为两个完全独立的图片资产。
   - `file_scan.cpp` 尽管正确感知了 `PathCasePolicy::Sensitive` 并建立了正确的配对映射（`A.jpg` <-> `A.dng`，`a.jpg` <-> `a.dng`）。
   - **致命漏洞点：** 在 `src/main.cpp:48661-48671` 的 `PhotoAssetPaths()` 中，查找关联资产路径时直接调用了 `SamePath(asset.displayPath, displayPath)`。而 `SamePath()` (`src/path_utils.cpp:155`) 使用了大小写无关的 `_wcsicmp` 比较！
2. **测试过程与观察：**
   - 在 NTFS 临时目录开启大小写敏感，成功同时创建：
     - `A.jpg` (SHA-256 = `7edace13...`)
     - `a.jpg` (SHA-256 = `2ce62152...`)
     - `A.dng` (SHA-256 = `f77230be...`)
     - `a.dng` (SHA-256 = `19c72b38...`)
   - 目录扫描后，资产列表中包含两组独立的 PhotoAsset。
   - 用户在 UI 中选中小写 `a.jpg` 并触发删除。
   - `PhotoAssetPaths(photoAssets, "a.jpg")` 被调用：
     - 在循环中首先遇到 `Asset[0]`（`A.jpg`）。
     - 由于 `_wcsicmp("A.jpg", "a.jpg") == 0`，`SamePath` 返回 true！
     - 循环直接将 `Asset[0]` 的 `rawPath`（即大写 `A.dng`）压入删除列表并 `break`。
     - 返回的删除列表为：`{"a.jpg", "A.dng"}`！
   - 调用生产回收站删除函数 `MovePathsToRecycleBinWithOwner` 执行删除。
   - **数据破坏观察：**
     - 小写 `a.jpg` 被删除，大写 `A.dng` 被**误删除**！
     - 大写 `A.jpg` 的相机原始 RAW 底片（`A.dng`）被无辜移入回收站/销毁！
     - 小写 `a.jpg` 对应的 `a.dng` 却被孤立遗留在磁盘上！

## 2. 结论与影响

- `PhotoAssetPaths` 使用大小写不敏感比较，导致在任何大小写敏感目录（如开发环境、WSL 共享目录、特定相机卡格式）中，选择删除某一大小写的 JPG 会直接**误杀同名不同大小写照片的 RAW 原片**。
- 这构成了极其严重的**静默误删第三方未选定数据**行为。
- 确认为 **P1 级数据安全漏洞**。
