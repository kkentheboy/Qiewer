# Phase 5：Compare 异步控制权独立

Compare 原来由 `ViewerApp` 直接持有 4 个加载 gate + 4 个高清升级 gate。主窗口因此必须知道每个 Compare role 的异步生命周期。

本阶段新增正式模块 `CompareAsyncRuntime`：

- 固定管理 4 个 Compare role。
- 每个 role 独立拥有 Load / Upgrade 两条 lane。
- 可取消单个 role、整条 lane，或统一传播窗口关闭。
- Compare 的图片内容、pane 布局、版本家族规则仍由原有 Compare 业务代码负责，不被这个 runtime 混入。

`ViewerApp` 不再直接持有 8 个 Compare `UiAsyncGate`。

## Gate

- Compare runtime 严格 warning 编译并通过单元测试。
- role A 的取消不能误杀 role B。
- Load 取消不能误杀同 role 的 Upgrade。
- 关闭窗口必须统一失效全部 Compare 请求。
- 旧 `compareLoadAsyncGates_ / compareUpgradeAsyncGates_` 不得残留。
- Compare 现有静态合同保持无新增回归。

## Gate 结果

- `CompareAsyncRuntime` C++ 单元测试：严格 warning 编译并运行 PASS。
- common async authority 合同：PASS。
- `test_compare_replace_sync_contract.py`：PASS。
- `test_compare_gesture_empty_picker_contract.py`：PASS。
- `test_full_round_audit_contract.py`：PASS。
- `test_compare_family_navigation_contract.py`、`test_compare_version_strip_contract.py` 在原 v4.5.167 已失败，Phase 5 后保持完全相同失败，没有新增。
- 旧 `compareLoadAsyncGates_ / compareUpgradeAsyncGates_`：0 残留。

结论：Phase 5 当前环境 Gate **PASS**。
