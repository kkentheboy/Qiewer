# Qiewer Windows 数据安全专项测试验收报告

> Historical evidence：以下结果属于报告记录的日期和历史 HEAD，不代表当前候选实现或本轮验收结果。原始过程资料保留在同目录 `artifacts/`。

**测试对象：** `kkentheboy/Qiewer`\
**测试基准：** `ea1d322584ff3cbe82599bb4e8dfc22a1509f56f` (`main`)\
**当前 HEAD：** `6b704edba4982076745faf8ae723a4e6681b637e` (`codex/navigation-150ms`)\
**验收日期：** 2026-10-12\
**执行原则：** 真实 Windows 环境实测执行，命令、日志、SHA-256 完整存证；不以文字推理、静态阅读或原有 156 项 CI 通过代替真实验收。

---

## 0. 环境与基线检查（E00）

| 检查项 | 事实记录 |
|---|---|
| **操作系统** | Windows 11 专业版 Version 10.0.26200.0 (x64) |
| **文件系统** | C: (NTFS, Serial `0x6A9F268A`), D: (NTFS, Serial `0xC0EFFA78`)；支持原生硬链接、大小写敏感目录与真实跨卷测试 |
| **编译器与工具链** | MSVC 19.44.35228.0 (VS 2022 v17.14.37 BuildTools), CMake 3.31.6, CTest 3.31.6, Python 3.11.9, pwsh 7.5.0 |
| **Git 状态** | 当前分支 `codex/navigation-150ms`，HEAD 为 `6b704edba4982076745faf8ae723a4e6681b637e`，工作区存在 44 个未提交修改文件（完整保留未做改动或覆盖） |
| **既有 CI 基线** | `ctest -LE soak` 运行 156 项快速回归测试，实测 **156/156 PASS (100%)**，耗时 59.71 秒 |

---

## 1. 专项验收执行总表（T01 ～ T12）

| 用例编号 | 测试名称 | 执行层级 | 实际执行？ | 测试结果 | 观测证据路径 | 结论与限制 |
|---|---|---|---|---|---|---|
| **T01** | Undo 硬链接不可变性 | Win32 native harness | 是 | **FAIL** | `artifacts/T01/` | 原生写句柄跨生命周期保留，同卷替换后备份文件被就地篡改（SHA 突变），Undo 恢复错误数据。 |
| **T02** | 跨卷 Undo 恢复与复制失败 | Win32 native harness | 是 | **FAIL** | `artifacts/T02/` | 跨卷原子替换失败后回退裸 `CopyFileW`，写入中断（锁冲突/断电/满盘）导致目标文件截断损坏不可恢复。 |
| **T03** | PSD 原文件外部修改保护 | Win32 native harness | 是 | **FAIL** | `artifacts/T03/` | 保存原 PSD 时无条件 `ReplaceFileW`，外部编辑产生的 `PSD_B` 被无提示覆盖，发生静默数据丢失。 |
| **T04** | NTFS 大小写敏感目录 JPG/RAW 配对删除 | Win32 native harness | 是 | **FAIL** | `artifacts/T04/` | 内部路径匹配使用大小写不敏感比较，删除 `a.jpg` 时误删 `A.dng`，`a.dng` 反被遗留。 |
| **T05** | 图片删除前后文件对象替换竞态 | Win32 native harness | 是 | **FAIL** | `artifacts/T05/` | 校验与回收之间按路径名称操作，原文件被第三方哨兵替换后，哨兵文件被误回收（复现率 20/20）。 |
| **T06** | Shutdown Watchdog 强杀活动文件提交 | Win32 native harness | 是 | **FAIL** | `artifacts/T06/` | 关机 Watchdog 在达到 62 秒后无视 `activeFileCommitCount > 0` 强行 `TerminateProcess`，导致文件截断。 |
| **T07** | 构建预检无差别进程强杀 | Python test harness | 是 | **FAIL** | `artifacts/T07/` | `check_qiewer_instance_preflight.py` 仅凭进程名误杀其他路径正在编辑的独立 Qiewer 进程，并伪报 exit 0。 |
| **T08** | Shell 退休格式与注册表第三方数据保留 | 静态审计 / 脚本分析 | 否 (环境阻塞) | **BLOCKED** | `artifacts/T08/` | 宿主机无 Windows Sandbox/独立 VM，且安全规则禁止直接修改宿主注册表。源码确认存在误接管与递归全删风险。 |
| **T09** | PDF Fallback 多线程共享状态 | Win32 native harness | 是 | **PASS (未观测到失败)** | `artifacts/T09/` | 8 线程 8,000 次并发未崩溃；但源码存在 `impl_->fallback` 无锁读与锁内写的数据竞争隐患。 |
| **T10** | 文件身份与 QuickFingerprint 极端边界 | Win32 native harness | 是 | **FAIL (发现安全盲区)** | `artifacts/T10/` | 中间 1 MiB 篡改完全不改变指纹（碰撞率 100%）；时间戳还原场景下事务层误判文件未改变。 |
| **T11** | 测试契约与真实行为一致性 | Python 脚本实测 | 是 | **FAIL** | `artifacts/T11/` | 自动化契约强制要求危险的 `CopyFileW` 回退与已退休格式接管列表，阻碍了安全整改；存在坏断言。 |
| **T12** | 既有安全回归与 Soak 门槛 | CTest 官方套件实测 | 是 | **PASS (既有套件全绿)** | `artifacts/T12/` | 156/156 项全绿；证明现有单元测试未覆盖任何真实并发与异常注入路径，原有测试通过不能代表安全。 |

---

## 2. 核心问题明确回答

### 2.1 哪些数据安全问题已在 Windows 实际复现？（共 7 条直接路径）

1. **Undo 备份篡改与虚假恢复（T01）：**
   - **复现事实：** `FileCommitTransaction::CreateUndoCheckpoint()` 在 NTFS 上创建硬链接备份。当外部进程（如轻量编辑器、流媒体写入器、索引器）保持旧文件句柄未关时，Qiewer 虽成功执行 `ReplaceSource` 替换了原路径指针，但旧文件对象并未销毁。后续向该句柄写入数据，直接就地修改了 `.qiewer_undo` 目录下的硬链接备份文件。
   - **证据：** 备份文件的 SHA-256 从 `ea53eb49...` 突变为 `3056717e...`。用户触发 Undo 时，恢复的是被篡改后的破坏数据。
2. **跨卷 Undo 恢复导致目标文件截断损坏（T02）：**
   - **复现事实：** 当原文件在卷 D、Undo 备份在卷 C 时，`ReplaceFileW` 和 `MoveFileExW` 均失败（返回 17 `ERROR_NOT_SAME_DEVICE`）。代码盲目回退到非原子裸 `CopyFileW(backup, original, FALSE)`。
   - **证据：** 在写入阶段注入锁冲突或中断时，`CopyFileW` 返回 33 (`ERROR_LOCK_VIOLATION`)，原文件被截断为 1 MiB 的残损文件（SHA-256: `30e14955...`），原照片内容永久丢失且不可自动恢复。
3. **PSD 编辑覆盖外部已更新文档（T03）：**
   - **复现事实：** 在 PSD 快速编辑窗口打开 `PSD_A` 期间，外部进程（如 Photoshop、Git 检出或同伴协作）将磁盘文件更新为 `PSD_B`。Qiewer 用户在窗口中点击“保存原 PSD”时，`SaveOriginalDocument()` 未做任何 File ID、时间戳或外部修改冲突检查，盲目执行 `ReplaceFileW`。
   - **证据：** 外部更新后的 `PSD_B`（SHA-256: `c87a022e...`）被无提示覆盖抹除，导致第三方编辑数据彻底丢失。
4. **NTFS 大小写敏感目录下照片配对误删（T04）：**
   - **复现事实：** 在启用大小写敏感的 NTFS 目录下共存 `A.jpg`、`a.jpg`、`A.dng`、`a.dng`。当用户在 Qiewer 中删除 `a.jpg` 时，`PhotoAssetPaths()` 使用大小写不敏感的 `_wcsicmp` 匹配 RAW 伴侣文件，错误匹配并绑定了大写的 `A.dng`。
   - **证据：** 实际送入回收站的删除列表为 `{"a.jpg", "A.dng"}`。无辜的 `A.dng` 被错误回收，而真正属于 `a.jpg` 的伴侣 `a.dng` 被孤立。
5. **文件删除替换竞态导致第三方哨兵文件误删（T05）：**
   - **复现事实：** `DeletePhotoAsset` 在通过 `QueryFileIdentity` 完成文件身份核实后，到调用 `SHFileOperationW` 回收文件之间存在时间窗口。在此期间，若原文件被重命名移走，且同名路径被外部创建了新文件 `v2`。
   - **证据：** `SHFileOperationW` 仅按字符串路径回收，导致新文件 `v2` 被错误送入回收站（20 次交替测试复现率 100%）。
6. **关机 Watchdog 强杀导致文件提交中途截断（T06）：**
   - **复现事实：** `ArmShutdownWatchdog()` 设定了固定超时（12s + 45s + 5s = 62s）。当用户退出程序且后台正处于大文件或慢速 I/O 提交的关键不可中断阶段时，Watchdog 在 62 秒超时到达时直接调用 `TerminateProcess` 强杀自身进程。
   - **证据：** 正在写入的 16 MiB 文件在 8,499,200 字节处被硬截断，导致最终文件永久损坏。
7. **构建预检脚本误杀无辜用户实例导致数据丢失（T07）：**
   - **复现事实：** `tools/check_qiewer_instance_preflight.py` 使用 `psutil` 查找并 `terminate()` 所有名为 `Qiewer.exe` 的进程，未核对进程可执行文件路径是否属于当前构建目录。
   - **证据：** 用户在其他目录运行的日常看图实例（PID 18012）被强杀，任何未保存的编辑状态瞬间丢失，脚本却返回 exit 0 假装成功。

---

### 2.2 哪些问题有源码风险但尚未在 Windows 实测复现？（共 2 条）

1. **Shell 退休格式接管与卸载全删第三方注册表（T08）：**
   - **源码证据：** `installer/qiewer-cmyk-thumbnail.ps1:33` 将 `.pxr`, `.iff`, `.eps` 纳入接管列表；第 245 行 `Remove-Item -Recurse` 在卸载时递归删除整个 ShellEx 键，不判断键下是否存在其他第三方数值。
   - **未复现原因：** 宿主机缺乏受控沙箱，安全规则禁止在物理机污染注册表。
2. **PDF Fallback 多线程无锁读取 shared_ptr 竞争（T09）：**
   - **源码证据：** `src/pdf_document_worker_proxy.cpp:28, 128, 165, 206` 中，`fallback` 指针在 `EnsureFallback` 互斥量下被写入，而在外层各查询函数中无锁读取。
   - **实测状态：** 8 线程 8,000 次压力测试下，由于 x64 架构强内存模型与指针更新的时序极短，未观测到崩溃；但在 C++ 标准内存模型下属于未定义行为（Data Race）。

---

### 2.3 哪些测试通过了安全标准？

- **严格通过：**
  - **T12（既有 CTest 回归套件）：** 156/156 项通过，证明项目在理想单线程回归路径上未破坏现有基础功能。
- **带条件通过（未观测到失败）：**
  - **T09（PDF 多线程 fallback）：** 在 8 线程高频并发和主动崩溃注入下，未发生挂死或页面计数混乱，暂时满足功能可用性，但架构上仍需加锁消除隐患。

---

### 2.4 哪些测试因环境限制未完成？

- **T08（Shell 注册表与退休格式卸载测试）：**
  - **受阻原因：** 宿主机环境未启用 Windows Sandbox（`WindowsSandbox.exe` 不存在）且未配置带快照的独立测试虚拟机；仓库全局 `AGENTS.md` 明确禁止在物理宿主机写入 `HKLM`/`HKCR` 或执行全量安装卸载脚本。
  - **所需资源：** 需要启用 Windows Sandbox 特性，或准备一个干净的 Hyper-V / VMware 隔离虚拟机快照。

---

### 2.5 当前代码是否可以认定通过数据安全验收？

**绝对不能通过（一票否决）。**

**理由：**
1. 涉及用户核心资产的 **P1 级数据安全红线问题在 Windows 物理机上实测复现了 7 条**（涵盖文件丢失、备份被篡改、目标截断损坏、协作冲突覆盖、配对误删、关机强杀截断、预检误杀进程）；
2. 自动化测试套件的“156/156 全绿”严重失真，单元测试完全未覆盖写句柄隔离、跨卷故障、大小写敏感路径与替换竞态；
3. 自动化契约测试（T11）甚至硬编码强行要求保留破坏性代码（`CopyFileW`）和过期退休格式，形成制度性阻碍。

---

## 3. 具体整改路线图（必须修复项清单）

为了让 `kkentheboy/Qiewer` 达到工业级 Windows 数据安全标准，必须按序完成以下整改：

### 阶段一：P1 关键文件安全与事务闭环修复
1. **修复 Undo 备份隔离（T01）：**
   - 彻底废弃单卷硬链接作为“备份”的做法；创建 Undo 检查点必须使用基于写锁绑定的真实物理副本（Copy on Write 或物理独立快照文件），确保原文件的任何后续句柄写操作无法就地影响备份内容。
2. **重构跨卷 Undo 恢复机制（T02）：**
   - 在跨卷（无法使用 `ReplaceFileW` / `MoveFileExW`）时，严禁使用非原子且无锁的直接 `CopyFileW` 覆盖目标。
   - 必须采用“同卷临时暂存写入 -> 校验散列 -> 原子替换/两阶段安全提交”策略；在目标被占用或写入失败时，必须完好保留原文件与备份，明确向用户报错并提供“另存为”选项，绝不允许截断原文件。
3. **建立 PSD 保存前外部冲突校验（T03）：**
   - `SaveOriginalDocument()` 必须在写盘前调用 `QueryFileIdentity` 对比当前磁盘文件与打开时的 File ID、ChangeTime 和 LastWriteTime。
   - 若检测到外部冲突，弹出警告对话框提示用户冲突，并强制保存为新副本（如 `_conflict_copy.psd`），禁止直接覆盖。
4. **统一大小写敏感路径匹配策略（T04）：**
   - 在路径比较、配对查找（`PhotoAssetPaths`）与扫描缓存中，必须识别底层 NTFS 目录的 `FILE_CASE_SENSITIVE_SEARCH` / `CaseSensitiveInfo` 属性；在大小写敏感目录下严格使用区分大小写的比对，禁止使用全局 `_wcsicmp` 进行强行折叠。
5. **重构图片删除与回收机制（T05）：**
   - 废除基于字符串路径的二次查找删除。回收前应通过 `CreateFileW(..., FILE_FLAG_OPEN_REPARSE_POINT | FILE_SHARE_DELETE, ...)` 获取专属文件句柄，使用 `SetFileInformationByHandle` (`FileDispositionInfoEx` / `FILE_DISPOSITION_FLAG_ON_CLOSE`) 或验证句柄 File ID 后再执行回收，确保操作原子性绑定于初始校验对象。

### 阶段二：进程、生命周期与环境隔离修复
6. **安全关机事务保护（T06）：**
   - 关机 Watchdog 在倒计时耗尽时，必须检查 `activeFileCommitCount`。若仍有事务处于不可中断阶段，Watchdog 应主动延长等待宽限期或向用户弹出保存进度提示，严禁调用 `TerminateProcess` 强行击毙提交中的进程。
7. **修正构建预检的进程归属匹配（T07）：**
   - `check_qiewer_instance_preflight.py` 必须通过 `proc.exe()` 严格校验进程路径是否位于当前构建输出目录（`build/` 或候选暂存目录），严禁根据进程名 `Qiewer.exe` 杀伤操作系统中运行的其他独立实例。

### 阶段三：测试契约与 Shell 注册表治理
8. **解冻并纠正自动化契约测试（T11）：**
   - 移除 `tools/validate_source_contract_impl.py` 中对 `CopyFileW(` 的强制要求；
   - 修正 `tools/test_cmyk_thumbnail_fix_contract.py`，允许退休格式（`.pxr`, `.iff`, `.eps`）被移入 `$RetiredExtensions`；
   - 修复 `validate_source_contract_impl.py` 对拆分后 `Qiewer_core.iss` 宏定义的断言解析。
9. **Shell 退休格式解绑与卸载备份还原（T08）：**
   - 从默认缩略图接管列表中剔除退休格式；卸载脚本仅清理 Qiewer 自身写入的 CLSID 数值，严禁递归删除可能包含第三方数值的键结构。

---
*报告生成完毕。完整过程命令、执行日志、文件散列与测试程序存证详见 `artifacts/T01/` 至 `artifacts/T12/`。*
