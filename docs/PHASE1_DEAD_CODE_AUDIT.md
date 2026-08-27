# Phase 1：废弃 Controller / Trace 残留审计

结论：以下 16 个 `src/` 文件属于曾经准备接入、但没有进入正式运行链的 adapter/trace 残留，可以安全删除；同时删除 7 个只测试这些残留、且没有进入 CMake/CTest 的孤立单元测试。

## 审计方法

对每一组候选执行以下检查：

1. `CMakeLists.txt` 是否把该 `.cpp/.h` 加入任何正式目标或测试目标。
2. 排除文件自身后，全仓库是否存在 header 文件名引用。
3. 排除文件自身后，全仓库是否存在类名、callbacks、结果枚举或 trace API 的生产调用。
4. `tools/`、测试、配置、脚本是否有实际运行依赖。
5. 项目自己的 `tools/test_dead_code_cleanup_contract.py` 对这些路径的预期是什么。

## 结果

| 组 | 文件 | 正式构建引用 | 生产调用 | 测试状态 | 结论 |
|---|---|---:|---:|---|---|
| Cache adapter | `viewer_cache_controller.cpp/.h` | 无 | 无 | 仅有未接入 CMake 的孤立测试 | 删除 |
| Compare adapter | `viewer_compare_controller.cpp/.h` | 无 | 无 | 仅有未接入 CMake 的孤立测试 | 删除 |
| Edit adapter | `viewer_edit_controller.cpp/.h` | 无 | 无 | 仅有未接入 CMake 的孤立测试 | 删除 |
| Navigation adapter | `viewer_navigation_controller.cpp/.h` | 无 | 无 | 仅有未接入 CMake 的孤立测试 | 删除 |
| OCR adapter | `viewer_ocr_controller.cpp/.h` | 无 | 无 | 仅有未接入 CMake 的孤立测试 | 删除；OCR 正式功能不受影响 |
| PDF adapter | `viewer_pdf_controller.cpp/.h` | 无 | 无 | 仅有未接入 CMake 的孤立测试 | 删除；PDF 正式功能不受影响 |
| Sequence adapter | `viewer_sequence_controller.cpp/.h` | 无 | 无 | 仅有未接入 CMake 的孤立测试 | 删除；动画/序列正式功能不受影响 |
| Window trace | `window_trace.cpp/.h` | 无 | 无 | 现有 v4.5.97 窗口合同直接检查 `main.cpp/settings`，不依赖本文件 | 删除 |

## 孤立测试

以下文件只 include 上述废弃 controller，且 `CMakeLists.txt` 没有创建对应测试目标，因此与废弃实现一起删除：

- `tools/tests/test_viewer_cache_controller.cpp`
- `tools/tests/test_viewer_compare_controller.cpp`
- `tools/tests/test_viewer_edit_controller.cpp`
- `tools/tests/test_viewer_navigation_controller.cpp`
- `tools/tests/test_viewer_ocr_controller.cpp`
- `tools/tests/test_viewer_pdf_controller.cpp`
- `tools/tests/test_viewer_sequence_controller.cpp`

## 反向证据

项目已有 `tools/test_dead_code_cleanup_contract.py` 明确要求这 16 个 `src/` 路径必须不存在，并将它们描述为“abandoned before integration / zombie source”。当前 v4.5.167 重新带回这些文件会导致该合同失败。

## 不删除的内容

本阶段没有删除真实业务模块，例如：

- `pdf_document.*`
- `sequence_runtime.*`
- `animated_image_decode.*`
- `compare_family.*`
- `edit_session.*`
- OCR 正式实现/测试链
- 任何仅因名字带 legacy/compat 就看起来“旧”的代码

删除判断只基于实际调用链证据，不基于命名。

## Gate 验证结果

- `tools/test_dead_code_cleanup_contract.py`：PASS。
- 删除后全仓库再次搜索：没有生产/CMake/有效测试引用残留。
- 7 个孤立 controller 测试已一起删除，避免留下无法编译且从未纳入 CTest 的假测试。
- `tools/validate_source.py` 在 v4.5.167 原包本身已有 18 条旧基线失败；Phase 1 后输出与原包逐行一致，没有新增失败。
- `tools/test_v492_window_trace_rootfix_contract.py` 在 v4.5.167 原包本身已因 `window_state.bin` 旧断言失败；该测试不引用 `window_trace.cpp/.h`，因此不属于本次删除回归。

结论：Phase 1 对当前环境可验证的调用链与静态合同 **PASS**；Windows 实机行为按架构标准统一留到最终阶段。
