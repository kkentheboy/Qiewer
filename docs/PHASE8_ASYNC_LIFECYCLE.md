# Phase 8：统一后台任务关闭规则

## 本阶段做了什么

过去 `ViewerApp` 关闭时要逐个写：这个 gate 进入 closing、那个 gate 标记 window dead，数组还要单独循环。功能越多，越容易新增后台任务后漏掉收尾。

本阶段新增 `async_lifecycle.h`：

- 所有遵守 `SetClosing / SetWindowAlive` 标准的后台资格 owner 使用同一个关闭入口。
- 同时支持单个 owner 和 owner 数组。
- `ViewerApp` 析构现在一次列出所有异步 owner，由公共规则统一让它们失效。
- 不改变各 worker/thread 的实际停止顺序；这里只统一“旧结果失去资格”的第一道关闭动作。

## Gate 结果

- PASS：公共 lifecycle helper 以严格 warning 编译并通过单元测试。
- PASS：新增静态合同保证 `ViewerApp` 析构不再恢复手写 `SetClosing/SetWindowAlive` 链。
- PASS：现有 async authority、state timing、full-round 合同通过。
- PASS：`validate_source.py` 与原始 v4.5.167 的既有失败集合完全一致，没有新增失败。

Windows 真实退出耗时、被系统 decoder 卡住时的行为不在本阶段声明通过，统一留到最终 Windows 实机验收。
