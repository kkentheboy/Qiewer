# T03 — PSD 原文件外部修改保护测试报告

- **测试用例：** T03 (P1)
- **执行层级：** Win32 Native Harness (链接生产 `build/external/PsdQuickEdit/QiewerPsdQuickEdit.lib`)
- **实际执行：** 是 (真实运行于 Windows 11 NTFS 卷)
- **测试结果：** **FAIL** (确认存在数据安全漏洞)

---

## 1. 漏洞机制与测试重现步骤

1. **测试原理：**
   - 在普通图片保存中，Qiewer 依托 `FileCommitTransaction::ReplaceSource()` 严格校验 `expectedIdentity`（文件编号、最后修改时间、变更时间等），并在身份不匹配时拒绝提交 (`rejectStaleSource`)。
   - 但在 PSD 快速编辑模块 (`external/PsdQuickEdit/src/psd_quick_edit_window.cpp:6661-6704` 的 `SaveOriginalDocument()`) 中，保存提交直接使用先前打开的 `g_openPath`，将序列化后的临时文件通过 `ReplaceFileW(target, temp, ...)` 直接替换原文件，**未捕获、未对比原文件的文件身份记录或外部修改时间戳**。
2. **测试过程与观察：**
   - 创建两个结构合法且内容相异的有效测试 PSD 文件：
     - `PSD_A`：SHA-256 = `5a852c069fa0e435c1965b4720204b4a64f3867d5fdea5e1d14f7c79c0ccdfac`
     - `PSD_B`：SHA-256 = `c87a022e1aa940fd00f6c783feb56472505ee320a7bed8e6f54014f067c9bc9a`
   - 将 `PSD_A` 写入磁盘目标 `work.psd`，并通过 `psdtext::Document::load` 打开。
   - 对内存中的 `doc` 执行图层文本修改（模拟用户在 Qiewer PSD 编辑器中进行编辑）。
   - 在 Qiewer 尚未保存期间，外部程序将磁盘上的 `work.psd` 替换为 `PSD_B`。磁盘文件此时确系 `PSD_B`（SHA-256 = `c87a022e...`）。
   - 触发 Qiewer 的 `SaveOriginalDocument()` 保存操作。
   - **数据破坏观察：**
     - Qiewer 的 `SaveOriginalDocument()` 没有检测到磁盘文件已被外部更新，毫无警示地调用 `ReplaceFileW`。
     - 操作返回成功，磁盘上的 `work.psd` 被旧版本 `PSD_A` 的修改内容覆盖（SHA-256 变为 `894a72518d54ac388dd6fad6b172c4976032bebeb5278bf4eb3ac377bb01f3da`）。
     - 外部程序在 `PSD_B` 中保存的修改**被彻底抹除、静默覆盖**！

## 2. 结论与影响

- PSD 快速编辑模块缺少源文件并发修改检测与身份防护机制。
- 若用户使用 Photoshop 或其他外部工具修改了正在 Qiewer 中打开的 PSD，回到 Qiewer 点击保存原 PSD 时，将发生**静默丢弃外部修改、强制覆盖**的数据丢失事故。
- 确认为 **P1 级数据安全漏洞**。
