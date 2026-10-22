# T08 — Shell 退休格式与卸载注册表第三方数据保留测试报告

- **测试用例：** T08 (P1/P2)
- **执行层级：** 静态源码审查与环境阻断
- **实际执行：** 否 (按安全规范标记为 **BLOCKED**)
- **测试结果：** **BLOCKED** (宿主机缺乏 Windows Sandbox / 快照 VM 隔离环境，且受 `AGENTS.md` 绝对安全约束)

---

## 1. 阻碍原因说明

1. **环境限制：**
   - 本机 Windows 11 环境未启用/未安装 Windows Sandbox (`WindowsSandbox.exe` 不存在)。
   - 本机未安装 Hyper-V 虚拟机服务 (`vmms` 服务不存在)。
   - 当前终端为非管理员标准权限。
2. **安全红线与仓库规则：**
   - 仓库核心契约 `AGENTS.md` 明确规定：“禁止修改 HKLM、HKCR、Program Files、Windows；禁止在真实机器调用 `DllRegisterServer` / `DllUnregisterServer`；不能把开发、编译、部署或验收请求自动扩大为注册表/系统集成授权”。
   - 任务验收指南《Qiewer Windows 数据安全专项验收》规定：“执行前必须先建立隔离。会杀进程的脚本、安装/卸载器和注册表写入测试，只能在 Windows Sandbox 或有快照的独立虚拟机内进行……不能确认隔离时标记 BLOCKED，不能运行。无法执行的测试必须说明阻碍原因。不能以源码检查、模拟模型或原有 CI 通过代替真实 Windows 测试”。
   - 因此，严禁在宿主机真实注册表中执行实际写入与批量 `reg delete`，本项依法阻断并标记为 `BLOCKED`。

## 2. 源码风险分析证据（供整改参考）

虽未在真实机器运行写入，源码审查已发现确定性风险：
1. **退休格式依然被接管：** `installer/qiewer-cmyk-thumbnail.ps1:33` 中，`$Extensions` 数组依然包含 `.pxr`、`.iff`、`.eps`，且 `$RetiredExtensions = @()` 为空，导致安装程序仍会主动接管这些格式。
2. **卸载时粗暴递归删除注册表键：** `installer/qiewer-cmyk-thumbnail.ps1:245` 的 `Restore-OneHandler` 在无备份原值时调用：
   `Remove-Item -LiteralPath $HandlerPath -Recurse -Force`
   如果第三方软件在 Qiewer 接管后向该 ShellEx Handler 键下写入了命名值或子键，卸载时将直接导致第三方数据被全部清除。
