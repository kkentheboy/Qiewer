# T01 — Undo 硬链接不可变性测试报告

- **测试用例：** T01 (P1)
- **执行层级：** Win32 Native Harness (直接链接生产 `src/file_commit_transaction.cpp` + `src/file_identity.cpp` + `src/path_utils.cpp`)
- **实际执行：** 是 (真实运行于 Windows 11 NTFS 卷)
- **测试结果：** **FAIL** (确认存在数据安全漏洞)

---

## 1. 漏洞机制与测试重现步骤

1. **测试原理：** `FileCommitTransaction::CreateUndoCheckpoint()` 在同卷目录下默认使用 `CreateHardLinkW` 创建备份文件（位于 `.qiewer_undo`）。在 NTFS 中，硬链接与源文件指向同一个底层 MFT 文件对象（File ID 相同，`nNumberOfLinks` 增至 2）。
2. **测试过程：**
   - 创建 1 MiB 初始二进制文件 `t01_source.bin`，SHA-256 = `ea53eb498f9b7dc054aae73924bf25c569604d2c20aa9016f0b8714a1c180c7b`，FileID = `0x6a000000033c37`。
   - 使用 Win32 `CreateFileW` 以 `GENERIC_READ | GENERIC_WRITE` 且共享 `FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE` 打开并保持该写句柄。
   - 调用 `CreateUndoCheckpoint()`，备份创建成功，路径为 `.qiewer_undo\qiewer_undo_38300_10357484_0.bak`，其 FileID 同为 `0x6a000000033c37`，`nNumberOfLinks` 变为 2。
   - 调用 `FileCommitTransaction::ReplaceSource()` 将新内容发布到源路径。`ReplaceFileW` 成功，源路径被赋予新的文件对象（FileID 变为 `0x2d000000034548`）。
   - **故障注入验证：** 通过先保持打开的旧文件写句柄向文件对象写入 1024 字节受损数据（0xEE）并 `FlushFileBuffers`。
   - **数据破坏观察：** 由于备份文件是旧文件对象的硬链接，其内容被就地破坏，备份 SHA-256 从 `ea53...` 突变为 `3056717e951a89c604c756439c2a862b42ccdcbb2062db138f2f4896e70a6924`！

## 2. 结论与影响

- 备份文件**并非不可变快照**。
- 若外部程序持有旧文件的写句柄（例如某些编辑器、扫描工具或第三方同步程序），即使 Qiewer 已成功将新文件替换到原路径，原备份文件仍会被外部进程的写操作篡改。
- 当用户随后在 Qiewer 中触发 Undo（撤销）时，恢复的文件不再是初始文件 H0，而是被污染损坏的文件。
- 此问题在真实 Windows 11 NTFS 卷上完全可复现，确认为 **P1 级数据安全漏洞**。
