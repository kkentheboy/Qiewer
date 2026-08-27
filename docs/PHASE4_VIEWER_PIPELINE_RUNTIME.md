# Phase 4：主查看链控制面模块化

## 本阶段实际移动的职责

普通看图主链原来在 `ViewerApp` 里分别直接持有三套 gate：前台加载、高清升级、预加载。三者规则相同，却由主类分别管理。

本阶段新增真正参与正式构建的 `ViewerPipelineRuntime`：

- `Foreground`：当前图片前台加载。
- `Upgrade`：当前图片高清/细节升级。
- `Prefetch`：邻图和后台提前准备。

它统一拥有三条链的请求资格、取消、后台交付检查和窗口生命周期传播。

## 明确没有做的事情

- 没有改变解码算法。
- 没有改变缓存内容。
- 没有改变预加载候选策略。
- 没有改变 UI / 快捷键 / 浏览行为。
- 没有把 Windows 解码线程或 D2D 绘制硬搬进纯逻辑模块。

也就是说，本阶段先把“谁还有资格提交结果”的控制权从 `ViewerApp` 收走；后续再继续把 Compare/PDF/Edit 各自的控制权收进自己的模块。

## Gate

- 新 runtime 必须在当前环境以严格 warning 编译并运行单元测试。
- 三条 lane 必须互相独立：取消 Prefetch 不能误杀 Foreground。
- 窗口关闭必须统一让三条 lane 失效。
- `ViewerApp` 不再存在旧 `loadAsyncGate_ / upgradeAsyncGate_ / prefetchAsyncGate_` 三个成员。
- 公共 authority 合同、Phase 1/2 合同继续通过。

## Gate 结果

- `ViewerPipelineRuntime` C++ 单元测试：严格 warning 编译并运行 PASS。
- common async authority 合同：PASS。
- timer/dead-code/navigation-settle/state-timing 合同：PASS。
- `test_async_navigation_contract.py`：PASS。
- `test_full_round_audit_contract.py`：PASS。
- 两个既有旧合同 `test_cache_thread_deep_audit_contract.py`、`test_viewport_heavy_work_contract.py` 在原 v4.5.167 已失败，Phase 4 后失败状态未变化。

结论：Phase 4 当前环境 Gate **PASS**。
