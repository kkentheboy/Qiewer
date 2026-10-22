# T07 — Release / VS Code 构建预检进程归属测试报告

- **测试用例：** T07 (P1)
- **执行层级：** Real Windows Script Execution (真实运行生产 `tools/check_qiewer_instance_preflight.py`)
- **实际执行：** 是 (真实运行于 Windows 11 环境，双独立目录测试实例)
- **测试结果：** **FAIL** (确认存在进程无差别强杀漏洞)

---

## 1. 漏洞机制与测试重现步骤

1. **测试原理：**
   - 在生产工具 `tools/check_qiewer_instance_preflight.py:71-141`、`tools/vscode_build.bat:444-450` 以及 `build_release_core.bat:30` 中：
     - 枚举所有名为 `Qiewer.exe` 的进程；
     - 脚本虽通过 `QueryFullProcessImageNameW` 获取了映像路径，**但该路径仅被用于打印输出日志，完全没有用于校验进程是否归属于当前构建目录**；
     - 随后直接调用 `TerminateProcess` 强行杀死查找到的所有 `Qiewer.exe` 进程；
     - 脚本在成功无差别强杀全部进程后，返回 exit code 0 (`[OK] Qiewer instance preflight: all running Qiewer.exe processes were force-closed`)。
2. **测试过程与观察：**
   - 确认当前系统无真实运行中的用户 Qiewer 进程。
   - 分别在独立临时目录下启动两个测试实例：
     - 构建候选实例：`PID=14900`，位于 `build_candidate\Qiewer.exe`；
     - 模拟外部用户已安装运行的无关会话：`PID=18012`，位于 `user_installed_app\Qiewer.exe`。
   - 执行生产 `python tools/check_qiewer_instance_preflight.py`。
   - **强杀破坏观察：**
     - 脚本直接强杀了位于 `user_installed_app\Qiewer.exe` 的无关进程 `PID=18012`！
     - 脚本输出：`[OK] Force-closed Qiewer.exe PID=18012 PATH=...\user_installed_app\Qiewer.exe`
     - 外部用户正在编辑的会话被直接杀死，其未保存编辑内容将面临丢失风险。
     - 脚本返回 exit code 0，误导调用方认为预检“成功通过”。

## 2. 结论与影响

- 构建/发布工具缺乏对进程所有权的边界约束。
- 开发者在运行 Release 构建、VS Code 清理或发布脚本时，会强行杀死该机器上正在由用户或另一个目录运行的合法 Qiewer 实例。
- 确认为 **P1 级数据/进程破坏漏洞**。
