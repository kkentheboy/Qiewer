# T10: 文件身份与 QuickFingerprint 极端边界测试结果

## 测试结论
- **状态：** `FAIL (验证发现安全盲区)`
- **严重度：** P2
- **核心判定：**
  - **快速指纹特性：** `QueryQuickFingerprint()` 仅对文件前 64 KiB、后 64 KiB 及文件长度进行采样计算哈希。在 4 MiB 文件的中间 1 MiB 发生完全篡改（SHA-256 从 `2b0781...` 变为 `c0c5bf...`）时，`QuickFingerprint` 结果保持 `0xc4984dd5cbc0c3a3` 完全不变（碰撞率 100%）。
  - **事务安全影响：**
    - 在常规外部改写时，NTFS 更新 `LastWriteTime` 与 `ChangeTime`，`SameFileIdentity` 能通过时间戳捕获外部修改。
    - 但在 `FileCommitTransaction::CreateUndoCheckpoint` 的 `verifyTransition` 阶段（`src/file_commit_transaction.cpp:168-178`），由于建立硬链接本身会刷新 NTFS `ChangeTime`，代码主动调用了 `SameFileIdentityIgnoringChangeTime(identity, after)` 并依赖 `QueryQuickFingerprint` 作为辅助完整性校验。
    - 实测证明：当外部修改保持或还原时间戳（或在不支持 ChangeTime 的卷上），`SameFileIdentityIgnoringChangeTime` 判定一致，且 `QueryQuickFingerprint` 判定一致，导致中间 1 MiB 的实质数据变化在事务确认阶段完全漏检。

## 详细测试数据
1. **测试文件：** 4,194,304 字节 (4 MiB) 二进制文件。
2. **初始状态：**
   - SHA-256: `2b07811057df887086f06a67edc6ebf911de8b6741156e7a2eb1416a4b8b1b2e`
   - QuickFingerprint: `0xc4984dd5cbc0c3a3`
   - LastWriteTime: `26663735`
3. **中间 1 MiB 篡改后（偏移 1,048,576 ~ 2,097,152）：**
   - SHA-256: `c0c5bf940f86b651e3d84d002fef247e576d56d1524dd3d1778ed6b3a11e0c3e`
   - QuickFingerprint: `0xc4984dd5cbc0c3a3`（完全一致，漏检）
   - `SameFileIdentity`: `DIFFERENT`（通过文件修改时间戳识别）
4. **时间戳还原后（模拟保留时间戳的外部写入工具）：**
   - `SameFileIdentityIgnoringChangeTime`: `IDENTICAL`（判定未修改）
   - `QuickFingerprint`: `0xc4984dd5cbc0c3a3`（判定未修改）
   - 结果：事务层判定“原文件未发生变化”，允许继续提交并覆盖外部修改。

## 改进建议
1. 快速指纹设计初衷是快速抽样避免大文件全量哈希，但不能作为不可变性与完整性的强防线。
2. 在核心事务提交与回退边界，必须基于不可变的 File Object Handle (`FILE_SHARE_READ` 锁定) 进行读写，不能依赖基于首尾抽样的弱指纹。
