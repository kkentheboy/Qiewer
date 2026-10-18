# PR 3 执行计划：体验与工程完善

状态：**Historical / 本轮候选已完成内部验证与固定 dev 交付；完整人工验收待完成**。编制日期：2026-10-16；内部执行：2026-10-17；提交整理：2026-10-18。此记录保留提交前候选的内部验证证据；提交、PR 与合并状态以 Git 历史及 GitHub PR 为准，不宣称全部人工视觉验收完成。

本轮执行起点为 `30adef20bf6a0d5f70ed99318d1d1f499f422286`（已合并 PR 1 / #73、PR 2 / #74），工作分支为 `codex/pr03-ux-engineering-20261017`。用户在本轮明确要求 sub 协助执行；用户于 2026-10-18 另行明确要求提交合并；本文件自身不构成系统集成或发布授权。原有 `docs/README.md` 修改及其他未跟踪用户文件保留，不清理、不纳入本轮验证结论。

### 本轮候选与验证记录（非 Authority）

- 三个固定 `gpt-5.6-luna / max` sub 分别协助 A/F、D/E、B/C；主 Agent 复核并集成共享文件、Authority 与 workflow，真实构建、CTest、GUI 和交付由主 Agent 执行。
- A：OLE 与 WM_DROPFILES 共享路径解析；多图通过原 initial-path ticket 异步验证、按路径语义去重，不替换 RAW companion。dirty 确认后再检查原 ticket，并由 FolderBrowseRuntime 安装显式来源。普通 Open 仅在接纳后切回目录来源；文件结果刷新不扩展集合。Compare/独立格式保留原路由，额外项明确报告，不批量开窗或覆盖其他栏。
- B：保留 Compare active-pane、捕获与同步 owner；新增当前窗口最多 20 条/每条 2048 字的只读通知记录及逐项查看入口。压缩提交后摘要显示实际路径、输入/输出字节、格式、尺寸和源保留状态；未知尺寸/格式明确显示未知。
- C：设置搜索派生现有控件标签、分区、tooltip 和快捷键定义，不索引密钥/路径输入内容，不保存配置；结果定位复用原 tab/scroll/focus。保留快捷键组现有恢复默认，不复制默认值表。Quick/Advanced/OCR parent canvas 与 PSD/AI native canvas 补只读 F1 帮助，文本/IME/捕获优先。
- D：Auto 纳入已提交与 tracked 暂存/未提交修改，新文件通过 ChangedFiles 显式提供；混合分类执行并集，未登记工具报告 NOT_RUN。Full 显式构建 Qiewer 与原验证 aggregate，CTest 排除 soak。安装器从当前正式源码派生 stage 输入，缺条件失败，实际调用 Inno 编译；不执行安装器。workflow 保留 self-hosted、原失败汇总，编译前执行既有 G0。
- E：隔离测试实际复现缺 digest 放行、保留 marker 后 DLL 被替换、OpenCV 错版本占位树绕过 archive 校验。PDFium 复用上游 archive digest，在既有 REVISION 中记录安装结果派生 DLL 摘要，缓存早返/导入校验实际字节；无效缓存不被静默覆盖。该派生摘要针对已复现外部二进制身份失败：Git/版本号/主键/事务/唯一约束/类型与普通测试均不能识别运行时缓存字节被替换，未新建 manifest 或第二版本 Authority。OpenCV 复用既有 pinned archive SHA；移除 path-only tree 早返与 workflow tree seed。NASM/AdvancedPreview 来源已只读核对，未扩展为依赖升级或执行未知二进制。
- F：主 Agent 真实运行新缓存测试先得到 RED：旧 meta + 替换后的 JPEG 被错误接受；补现有 physical identity fingerprint 和跨实例命名锁后同一测试 GREEN，保留有效 pair 的缺源 fallback。用户路径状态复用 AtomicFileWriter flush/write-through；未声称测试证明断电耐久。

初始 G0 与集成 G0、FolderBrowse owner 测试、TemporaryGroup 故障测试、依赖隔离行为测试已 PASS。首轮 Full 为 155/156，唯一失败为 UI contract 仍固定旧单项入口字符串；保留落点断言并适配共享入口后定向 PASS。设置 GUI 首测暴露跨进程 Edit 通知和固定搜索栏的测试适配问题，随后实测并修正低窗口分类按钮可读性：搜索结果暂用导航栏、清空恢复原分类。最终候选已重编并通过下列验证，不以早期 EXE/PASS 代替最终证据。

本轮 BuildDir 为 `C:/Users/Ken/Desktop/Qiewer/build`；证据位于 `out/pr03/`。

| 实际验证 / 交付 | 结果与证据 |
| --- | --- |
| `tools/run_validation.ps1 -Mode Full -BuildDir build` | PASS，主 Qiewer + 原验证 targets；非 soak CTest **156/156**。`out/pr03/full-validation.log`。 |
| 现有统一入口的真实 `Invoke-ToolingValidation` | PASS，实际运行语法、依赖输入、策略行为、UI contract、source validator、原生拖入和设置 GUI；不是只断言分类 JSON。`out/pr03/tooling-final.log`。 |
| 原生 OLE `IDataObject` / `WM_DROPFILES` 生产 case 34 | PASS，2/4/20/100 项、顺序/去重、混合拒绝原因、集合导航、dirty 取消、过时/重复请求、普通 Open 切源和通知容量；真实 OpenCV JPG 受控副本及生产编码的 PNG。日志在 `out/validation/tool-*/0/Logs/Qiewer.log`，准确路径见 `tooling-final.log`。 |
| 设置原生 GUI | PASS，实际 DPI **144 / 150%**，宽/低窗口搜索、无结果、清空、定位、只读 draft/INI、焦点/下拉/滚动、原 Save/Cancel/重开回归。`out/pr03/settings-gui-03.log` 及 `tooling-final.log`；截图含 `out/pr03/settings-gui-03/pr66-settings-gui-44480/settings-search-472x338.png`。 |
| PR 1/2 生产回归 | PASS：case 23 文件安全 **59**、case 33 后置身份 **14**、case 22 Split **42**、case 26 真实 RAW/JPG 配对 **55**、真实输入路由 **148** 项；测试创建的 Viewer 均退出。见 `out/pr03/regressions.log` 与 `regression-case-*.log` / `regression-input.log`。 |
| F 缓存故障试验 | 先 RED 后 GREEN；旧 meta/替换 image、空 fingerprint、有效缺源 fallback、meta 发布失败及双 writer。`out/pr03/cache-baseline-red.log`（原首次输出的保留副本）、`out/pr03/cache-green.log`；同一最终实现亦在 Full CTest 通过。 |
| E 依赖控制流与实际来源核对 | 隔离 mock PASS：`out/pr03/dependency-inputs.log`。另实际获取并校验 chromium/8009 上游包，现存 PDFium DLL 与包内字节一致，只迁移既有 REVISION 证据，DLL 未替换；随后真实 `-Offline` 复用 PASS：`out/pr03/pdfium-live-verification.log`。现存 OpenCV archive 与既有 pinned SHA 一致：`out/pr03/opencv-archive-verification.log`；未重新执行 OpenCV 自解包/完整 bootstrap。 |
| 正式安装器实际编译 | PASS，从本轮 BuildDir 派生 stage、原 registry cleanup generator、实际 Inno `/Q installer/Qiewer.iss`。`out/pr03/installer-validation.log`，产物 `dist/Qiewer_Setup_4.5.201.exe`；没有运行安装器。 |
| `tools/run_validation.ps1 -Mode Soak -BuildDir build` | 统一入口确认 scope 未变化，复用既有有效 PASS；未重复运行长测。`out/pr03/soak-validation.log`。 |
| `tools/dev_run.ps1 -Mode Deploy`，随后同一 BuildDir `-Mode Verify` | PASS，完整包交付 `C:/Users/Ken/AppData/Local/Programs/QiewerDev/Qiewer.exe`，build/fixed SHA256 相同：`BB7C618B46F7B7CE41501F9A0C8DEC5491881DC970B6A54B3DF8F1BB647F5796`。`out/pr03/dev-deploy.log`、`out/pr03/dev-verify.log`。未执行 Enable/Disable。 |

**HUMAN_REVIEW_REQUIRED / NOT_RUN：**从固定 QiewerDev 运行包完成完整 A2/B1/C1/U1 人工交互与视觉矩阵，包括专业混合格式、Compare 各落点/同步/捕获、各专业模式 F1/IME、100%/200% 和跨显示器；本轮自动 GUI 只有实际 150% 的证据。OCR 直接配置/认证入口未触发。真实系统/注册表、安装/卸载、Explorer 视觉、T05/T08 未执行且未开放。依赖 mock 不冒充完整 bootstrap 或 OpenCV 实际解包；已有完整 fingerprint 的缺源缓存仍 fallback，旧的无 image identity 元数据按 cache miss 重建。

本轮代码与受影响 Current Authority 同批保留。后续只能基于本轮最终候选/提交继续；未提交候选不能作为后续独立分支已继承的证明。人工复核应运行上述固定 dev EXE，不能换用早期 Candidate/build EXE。

提交阶段补充：PR #75 初始提交 `f17b1c6` 的 Run `39086107849` 在 OpenCV SFX 图形解包入口 20 分钟超时，未编译。修复为既有 7-Zip console 解包，archive SHA 校验不变；同一真实 archive 解出 8,131 文件并核对 header/runtime，native success/failure 行为测试 PASS。证据 `out/pr03/opencv-console-extract.log`、`out/pr03/dependency-inputs-ci-fix.log`。该修复只影响依赖准备，不改变已交付主 EXE；最终远端结果以 PR 检查记录为准。
