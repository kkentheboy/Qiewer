# Phase 2：Win32 定时器编号冲突修复

## 问题

`src/main.cpp` 原来同时定义：

- `kEditorParameterPreviewTimerId = 106`
- `kBrowseSettleTimerId = 106`

它们属于同一个主窗口。`WM_TIMER` 先处理编辑参数预览，再处理浏览稳定逻辑；因此当 106 触发时，前一个分支可以提前消费消息，浏览稳定分支无法可靠收到自己的定时器事件。

## 修复

- 保留 `kBrowseSettleTimerId = 106`，避免改变已有导航合同。
- 将 `kEditorParameterPreviewTimerId` 改为未使用的 `108`。
- 新增 `tools/test_timer_id_uniqueness_contract.py`，扫描所有 `constexpr UINT_PTR *TimerId`，以后出现重复编号直接失败。
- 将该合同加入 CTest 的 Python 合同集合。

## Gate

当前环境执行：

- timer ID 全量唯一性合同。
- 导航 settle 相关现有合同。
- navigation speed feedback 合同。
- state timing/race 合同。
- v4.5.126 editor parameter scrub 合同。
- Phase 1 dead-code 合同。

Windows 实际切图、低清→高清、编辑滑杆操作体感统一留到最终 Windows 实机验收。

## Gate 结果

- 新增 timer ID 唯一性合同：PASS，当前共扫描 19 个 `UINT_PTR *TimerId`，无重复。
- `test_navigation_settle_runtimefix_contract.py`：PASS。
- `test_state_timing_race_contract.py`：PASS。
- Phase 1 dead-code 合同：PASS。
- `validate_source.py`：与未修改 v4.5.167 的既有 18 条失败逐行一致，没有新增失败。
- `test_navigation_speed_feedback_contract.py` 与 `test_v45126_audit_fix_contract.py`：原 v4.5.167 已失败，Phase 2 后保持相同失败，未作为本阶段回归。

结论：Phase 2 当前环境 Gate **PASS**。
