# AGENTS.md

## 适用范围

本文件适用于整个 Qiewer 仓库。子目录存在更具体的 `AGENTS.md` 时，同时遵守子目录规则。

## ChatGPT 接管前必读

- ChatGPT 接手任何 Qiewer 源码修改、编译、CI、架构迁移或 Gate 排错前，必须先阅读根目录 `CHATGPT_BUILD_LESSONS.md`，再阅读当前 TASK 与实际 workflow。
- `CHATGPT_BUILD_LESSONS.md` 用于累计已经发生过、以后可以避免的编译/流程错误；遇到新的可复用失败模式并确认根因后，应继续补充，避免重复踩坑。

## 缩略图视觉契约

- 以现有 3D 模型格式小标作为所有格式小标的唯一视觉基准。
- 所有格式必须复用 `src/thumbnail_badge.h`。禁止在单独 Provider 内复制小标的绘制、字体、间距、尺寸或配色逻辑。
- 新格式只允许增加格式文字和约定色，不得建立独立样式。
- 修改共享小标样式时，只修改共享实现，并同时验证模型、文档、动图、EXR 和 HDR。
- 横向、方形、竖向缩略图的小标视觉尺度必须一致；不得为宽幅 EXR/HDR 单独设计尺寸规则。
- 调整小标时，不得改变缩略图内容、宽高比、Alpha 行为或色彩管理结果。

## Shell 集成规则

- 将 Provider 像素、Explorer 缓存、文件关联、ProgID、Thumbnail Handler、Icon Handler 和 Shell 叠加层视为独立层级，分别取证。
- 未检查有效 CLSID、实际 DLL 路径与版本、ProgID 路由及 `TypeOverlay` 前，不得把 Explorer 异常归因于缓存。
- 缩略图 Provider 与程序小标必须逻辑解耦：右下角程序小标只服从 Windows 当前实际默认启动程序（优先 `UserChoice\ProgId`，无 UserChoice 时才读取扩展名真实默认 ProgID），`OpenWithProgids` 绝不能被当成默认程序。仅当两者都不存在时，允许 Qiewer 在扩展名/SystemFileAssociations 层暂时写空 `TypeOverlay` 抑制 Windows 的候选程序假小标；必须先备份原值，并在出现真实默认程序、关闭接管或卸载时恢复；非空第三方值永远优先。
- `DefaultIcon`、`IconHandler`、Thumbnail Handler、`TypeOverlay` 和 `Treatment` 职责不同，不得通过删除或挪用其他项修复叠加层问题。
- 安装、应用内修复、验证、升级迁移和卸载逻辑必须一致。只还原 Qiewer 自己写入且仍由 Qiewer 持有的值，不得覆盖后续第三方接管。
- Provider 输出发生变化时，必须按需要同步更新 Provider 标识、版本化文件名和缩略图缓存修订号，避免升级后复用旧 DLL 或旧像素。

## 必须遵循的诊断顺序

1. 使用用户的原始问题文件，在独立缩略图宿主中复现。
2. 记录 Provider HRESULT、位图尺寸、Alpha 类型、输出画面和格式小标。
3. 检查扩展名、SystemFileAssociations、ProgID、CLSID、DLL 路径与版本、`TypeOverlay` 和缓存状态。
4. 对比独立 Provider 输出与 Explorer 输出，再决定修改 Provider、注册、缓存还是关联层。
5. 独立验证通过且获得系统集成授权后，才进行真实 Explorer 验收。

## 安全边界

- 所有 Thumbnail Provider 测试必须先使用独立宿主进程。
- 禁止结束或重启 `explorer.exe`。
- 禁止在真实机器上执行 `regsvr32`、`DllRegisterServer` 或 `DllUnregisterServer`。
- 禁止把开发目录中的 Shell Extension DLL 加载进真实 Explorer。
- 未获得用户“允许系统集成测试”并再次确认具体命令、目标和影响前，禁止修改 HKLM、HKCR、Program Files 或 Windows 目录。
- 常规修改和生成物必须限制在项目目录及其构建、输出目录内。

## 验证与交付

- 共享小标、注册路由、Provider 版本或缓存修订号变化时，必须新增或更新契约测试。
- 必须使用真实 EXR、HDR、AI 及其他受影响样本执行独立宿主验证，不能只测合成样本。
- 打包前依次运行源码校验、定向契约、Provider 探针、编译和完整测试集。
- 静态检查、编译、独立宿主、受控启动、安装包生成和真实 Explorer 外观必须分开报告，禁止互相代替。
- 只有安装后的正式包在 Explorer 中完成受影响文件验收，才能报告视觉通过；未执行时必须明确标记为待验收。
