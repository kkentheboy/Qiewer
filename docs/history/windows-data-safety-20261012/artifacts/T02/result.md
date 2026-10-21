# T02 — 跨卷 Undo 恢复与复制失败测试报告

- **测试用例：** T02 (P1)
- **执行层级：** Win32 Native Harness (真实跨卷操作：Volume B 为 D:\，Volume A 为 C:\)
- **实际执行：** 是 (真实运行于 Windows 11 双独立 NTFS 卷)
- **测试结果：** **FAIL** (确认存在数据安全漏洞)

---

## 1. 漏洞机制与测试重现步骤

1. **测试原理：**
   - 当源文件所在卷（如 D:，Volume Serial `0xC0EFFA78`）无法创建同卷 `.qiewer_undo` 目录时，`CreateUndoBackup()` 会回退到基于设置目录的备份路径 `SettingsFilePath().parent_path() / "Undo"`（位于系统盘 C:，Volume Serial `0x6A9F268A`）。
   - 用户编辑保存后，在 `UndoLastEdit()` 中执行撤销恢复。生产代码依次尝试：
     - `ReplaceFileW(original, backup, ...)`
     - `MoveFileExW(backup, original, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`
     - `CopyFileW(backup, original, FALSE)`
   - 由于源路径与备份路径位于不同卷，前两个原子替换 API 均失败（返回 Win32 错误 1176 / 17 `ERROR_NOT_SAME_DEVICE`）。
   - 生产代码直接降级调用 `CopyFileW(backup, original, FALSE)`，直接向目标文件原地写入数据覆盖，**未先复制到目标卷同卷临时文件校验后原子替换**。
2. **故障注入与测试观察：**
   - 源文件在 D: 盘，初始内容 H0（SHA-256 = `b489293a...`）。备份被存入 C: 盘（SHA-256 = `b489293a...`）。
   - 源文件在 D: 盘被编辑更新为 `vCurrent`（SHA-256 = `eaff5dfd...`）。
   - 在触发 Undo 恢复调用 `CopyFileW` 期间，通过 Win32 `LockFileEx` 注入中间偏移量（512 KiB）处写入受阻故障。
   - `CopyFileW` 在覆盖写入 512 KiB 后发生 `ERROR_LOCK_VIOLATION` (33) 失败中止。
   - **数据破坏观察：**
     - D: 盘上的源文件已被 `CopyFileW` 原地截断并部分覆写，其 SHA-256 变为 `30e14955ebf1352266dc2ff8067e68104607e750abb9d3b36582b8af909fcb58`！
     - 用户在撤销前的有效版本 `vCurrent` 已被彻底破坏，且未能成功恢复 H0，磁盘上残留的是 512 KiB 半截断坏文件。
     - Qiewer 在 `CopyFileW` 失败后仅弹框提示，未做任何就地回滚或保护措施。

## 2. 结论与影响

- 跨卷 Undo 恢复缺乏原子事务保证。
- 一旦跨卷复制过程中遇到磁盘满、写锁、I/O 错误或断电/强杀，用户原路径上的图像文件将遭受**不可逆的原地截断与数据损坏**。
- 确认为 **P1 级数据安全漏洞**。
