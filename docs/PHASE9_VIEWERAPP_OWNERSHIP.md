# Phase 9：收紧 ViewerApp ownership

## 本阶段处理的重复状态

普通浏览已经有 `BrowseNavigationState`，但 `ViewerApp` 仍另外保存：

- `navigationBurstCount_`
- `lastNavigationDirection_`
- `fastNavigationMode_`

这相当于同一件事情记两份，任何一处漏同步都可能让“实际切图状态”和“预加载/反馈认为的状态”不一致。

现在这三个重复成员全部删除，统一只读写：

- `navigationState_.burstCount`
- `navigationState_.lastDirection`
- `navigationState_.fast`

直接跳转时只清 burst/fast/timestamp，不误删最后方向提示，保持原来预加载方向行为。

## 防回退

新增 `test_architecture_ownership_contract.py`，持续检查：

- 三个重复 browse 成员不能回来。
- Viewer/Compare/PDF/Edit 四类 async ownership 仍在各自 runtime。
- 新 runtime 必须真的进入正式 CMake，而不是再次成为“写了但没用”。
- Phase 1 删除的 zombie controller/trace 不能回来。
- 主窗口关闭继续使用统一 async lifecycle。

## Gate 结果

- PASS：BrowseNavigationState 专项单元测试严格 warning 编译并通过。
- PASS：架构 ownership 合同通过。
- PASS：state timing、navigation settle、async navigation 合同通过。
- PASS：`validate_source.py` 与原始 v4.5.167 的既有失败集合完全一致，没有新增失败。
- `test_navigation_speed_feedback_contract.py` 仍只失败于原始 v4.5.167 已存在的 Selection overlay 旧合同，修改前后原因一致。

Windows 真实切图体感、预加载命中和画面反馈统一留到最终 Windows 实机验收。
