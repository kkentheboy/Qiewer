# Phase 3：共同行为标准入口

## 决定

本阶段没有再造一套新的“请求管理器”。源码里已经存在并被多条异步链使用的 `UiAsyncGate`，它本身就是正确的公共基础，因此把它正式确定为 Qiewer 的统一异步请求/结果资格标准。

统一规则：

1. `Begin(sourceIdentity)`：新请求取得当前资格，同时旧请求自动失效。
2. `Cancel()`：当前请求失效。
3. `DeliverIfCurrent()`：后台结果准备交给 UI 前先检查一次。
4. `CanCommit()`：UI 真正修改可见状态前必须再检查一次。
5. 用户切走、模式退出、窗口关闭后，旧 ticket 不能重新获得资格。

## 为什么不新建第二套接口

如果为了“架构整理”再创建一个几乎相同的 RequestManager，会立刻形成新旧两套标准，正好违反 Phase 0 的架构规则。因此 Phase 3 选择复用并强化现有成熟基础，而不是造壳。

## 本阶段新增保护

- 明确 `ui_async_gate.h` 的架构职责说明。
- 新增 `tools/test_common_async_authority_contract.py`。
- 将合同加入 CTest。
- 合同锁定 foreground load、resolution upgrade、prefetch、PDF、Compare、Edit、OCR 等主要链必须继续使用同一 authority 规则。

## Gate

- `UiAsyncGate` 原生 C++ 单元测试必须在当前环境编译并通过。
- 公共 authority 静态合同必须通过。
- Phase 1/2 合同必须继续通过。
- Windows 真实操作体感留到最终实机验收。

## Gate 结果

- `tools/tests/test_ui_async_gate.cpp`：当前 Linux 环境用 `g++ -std=c++17 -Wall -Wextra -Wpedantic -Werror` 编译并运行通过。
- `test_common_async_authority_contract.py`：PASS。
- timer ID 唯一性合同：PASS。
- dead-code 合同：PASS。

结论：Phase 3 当前环境 Gate **PASS**。
