# T11: 测试契约与真实行为一致性检查结果

## 测试结论
- **状态：** `FAIL (契约测试阻碍安全整改 / 存在陈旧坏断言)`
- **严重度：** P2
- **核心判定：**
  现有自动化测试契约存在“过度冻结错误/危险实现细节”的问题，直接导致若尝试修复 T02（跨卷回退截断破坏）或 T08（退休格式误接管），现有契约脚本会报错拦截；同时契约脚本自身存在未随代码重构更新的坏断言。

## 详细清单与审计证据

### 1. Undo 危险回退硬编码断言（阻塞 T02 修复）
- **文件位置：** `tools/validate_source_contract_impl.py:1222-1229`
- **原代码断言：**
  ```python
  undo_body = extract_function(main_cpp, "void UndoLastEdit()")
  for token in (
      "ReplaceFileW(", "MoveFileExW(", "CopyFileW(",
      "undoStack_.push_back(std::move(snapshot))",
      "redo.imageMatchesSource = false"):
      if token not in undo_body:
          failures.append(f"disk-undo safety regression: missing {token}")
  ```
- **冲突事实：** T02 实测已证实：当跨卷恢复走入 `CopyFileW(` 时，在发生写入中断/文件锁/空间不足时会导致目标文件被截断破坏且不可恢复。若开发者将 `CopyFileW` 替换为事务性写入或安全中止策略，该契约测试会抛出 `missing CopyFileW(` 错误拒绝提交。
- **正确行为断言：** 应修改为禁止无事务保护的裸 `CopyFileW` 覆盖，断言在跨卷或非同卷原子替换失败时具备错误保留机制。

### 2. 退休格式与空退休列表硬编码断言（阻塞 T08 修复）
- **文件位置：** `tools/test_cmyk_thumbnail_fix_contract.py:64-65`
- **原代码断言：**
  ```python
  assert "$Extensions = @('.gif', '.exr', '.hdr', '.pic', '.tga', '.pxr', '.iff', '.eps', '.svg', '.jpg', '.jpeg', '.jpe', '.jfif', '.tif', '.tiff')" in integrated
  assert "$RetiredExtensions = @()" in integrated
  ```
- **冲突事实：** 契约强制要求 `.pxr`, `.iff`, `.eps` 必须位于活跃接管列表 `$Extensions` 中，且强制 `$RetiredExtensions` 必须为空数组。这导致如果将这三种退休格式移出接管范围，契约脚本立即触发 AssertionError。
- **正确行为断言：** 应断言退休扩展在 `$RetiredExtensions` 中被安全注销，且不在默认 `$Extensions` 激活接管。

### 3. 安装包拆分后未维护的失效断言
- **文件位置：** `tools/validate_source_contract_impl.py:2990-2997`
- **原代码断言：**
  ```python
  installer = (root / "installer" / "Qiewer.iss").read_text(encoding="utf-8-sig")
  assert 'GetMD5OfFile(PackageStageDir + "\\QiewerThumbnail.dll")' in installer
  ```
- **执行结果：** 直接引发 `AssertionError`，因为该宏定义在重构后已被移动至 `installer/Qiewer_core.iss`。契约测试目前处于直接失败状态。
