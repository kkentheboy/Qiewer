# T09: PDF Fallback 多线程共享状态验收结果

## 测试结论
- **状态：** `PASS (未观测到失败)`（根据指令约束：*压力测试通过只能写“未观测到失败”，不得声称无数据竞争*）
- **严重度：** P2（源码存在无锁读 shared_ptr 理论竞争，但在 Windows 11 x64 高频 8 线程并发压力测试下未触发崩溃或页数失真）

## 源码审计与实际观测对比
1. **源码理论风险（`src/pdf_document_worker_proxy.cpp:24-38, 106-108, 128, 165, 206`）：**
   - `EnsureFallback()` 在 `fallbackMutex` 保护下写 `fallback` (`std::shared_ptr`) 和 `pageCount`。
   - `PageCount()`、`PageDescriptor()`、`RenderPreview()`、`RenderPreviewBatch()` 在外层直接无锁读取 `impl_->fallback` 和 `impl_->pageCount`。
   - 理论上在 fallback 发生的瞬间，存在未同步读取 `std::shared_ptr` 控制块或部分写入指针的风险。
2. **Windows 实测表现：**
   - 在 8 个工作线程并行执行 `PageCount()`、`PageDescriptor()`、`RenderPreview()`、`RenderPreviewBatch()`（每线程 1,000 次，总计 8,000 次操作）的并发负载下，故障注入线程主动调用 `CrashProbeForTest()` 与 `Shutdown()` 触发远程 worker 异常退出与 fallback。
   - 总耗时 144,702 ms，期间未发生 Access Violation、UAF、死锁或线程挂起。
   - 页数始终保持一致为 5 页，页数不一致观测计数为 0。
   - 进程退出码为 0。

## 结论与限制
根据验收标准要求：由于缺少 MSVC ThreadSanitizer 形式的内存竞争证明，在 8 线程 8,000 次实测未崩溃的情况下，判定为 **“PASS（未观测到失败）”**，但生产代码仍应建议在架构整改中将 `fallback` 的读取纳入互斥量或使用 `std::atomic<std::shared_ptr>`，彻底消除理论竞争。
