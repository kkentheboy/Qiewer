# T05 — 图片删除前后文件对象替换竞态测试报告

- **测试用例：** T05 (P1/P2)
- **执行层级：** Win32 Native Multithreaded Harness (采用精准事件屏障模拟高并发交错窗口)
- **实际执行：** 是 (真实运行于 Windows 11 NTFS 卷，20 次完整重复)
- **测试结果：** **FAIL** (确认存在数据安全竞态漏洞)

---

## 1. 漏洞机制与测试重现步骤

1. **测试原理：**
   - 在 `src/main.cpp:48871-48876` 的异步删除任务中：
     - 线程在调用回收前检查了 `SameFileIdentity(entry.second, QueryFileIdentity(entry.first))`。
     - 校验通过后，线程调用 `MovePathsToRecycleBinWithOwner(paths, nullptr)`。
     - `MovePathsToRecycleBinWithOwner()` 内部将路径字符串打包传给系统 Shell API `SHFileOperationW`（`FO_DELETE`）。
     - **时间窗口漏洞：** 在“身份检查结束”到“`SHFileOperationW` 开始删除”之间，存在一个无句柄锁定的时间窗口。
2. **测试过程与观察：**
   - 创建测试图片 `v1`（SHA-256 = `a1d8e952...`，File ID = `0x4600000003bbae`）。
   - 删除线程对 `v1` 完成身份验证。
   - 通过测试事件屏障将删除线程暂停。
   - 外部测试线程将 `v1` 安全移动至备份保留路径，并在原路径就地创建第三方哨兵文件 `v2`（SHA-256 = `e78ff880...`，File ID = `0x6d0000000aba5e`）。
   - 恢复删除线程执行 `MovePathsToRecycleBinWithOwner(paths)`。
   - **数据破坏观察：**
     - 系统 `SHFileOperationW` 盲目根据路径字符串将刚刚创建的第三方文件 `v2` 移入了回收站！
     - 连续执行 20 次，每次 `v2` 均被 100% 误删（20 / 20 次复现）。
     - 最初欲删除的 `v1` 存活，但无辜的外部文件 `v2` 遭到误删。

## 2. 结论与影响

- 生产代码的图片回收依赖无句柄绑定的路径字符串操作，校验与执行之间存在典型 TOCTOU (Time-of-Check to Time-of-Use) 竞态窗口。
- 在快速外部同步、脚本批处理或多进程协作场景中，可能发生**误删替换后的新文件/第三方同名文件**。
- PR #61 中虽然为 `file_commit_transaction.cpp` 引入了 `RecycleSource()`（基于排他句柄与原子重命名暂存），但 `main.cpp` 的 `DeletePhotoAsset` 尚未接入该安全通道。
- 确认为 **P1 级数据安全漏洞**。
