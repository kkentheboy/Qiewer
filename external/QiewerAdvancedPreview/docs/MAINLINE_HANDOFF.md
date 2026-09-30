# Qiewer AdvancedPreview 主干接入交接说明

Status: **Current maintenance handoff**. AdvancedPreview 已在 Final HEAD 集成；本文件不再描述 4.5.91 的首次移植步骤。

## 当前 Authority

- Qiewer `AdvancedPreviewHost` 是 Host 集成 authority：当前 path/generation、mode intent、pending request policy、UI child surface 和最终 presentation/commit。
- `ModelWorkerPreviewBridge` / `ModelWorkerClient` 负责跨进程重型 3D 执行与共享 surface transport，不拥有当前文件或 generation。
- `external/QiewerAdvancedPreview` PreviewCore 保持平台/业务 authority 无关；不要把它变成新的导航/Session owner。

## 当前主链

```text
ViewerApp/navigation intent
  -> AdvancedPreviewHost(path + generation)
  -> extension/lightweight route or host request
  -> ModelWorkerPreviewBridge / QiewerModelWorker for heavy 3D work
  -> shared DXGI surface + ResourceLease
  -> Host current path/generation check
  -> presentation
```

快速切图仍应避免模型解析风暴。普通 raster 路径不因 AdvancedPreview 可浏览格式而被重定向到重型模型解析。

## 维护规则

1. 文件切换先由 Qiewer/Host 使旧 generation/path 失效；worker 只接收该值。
2. 新模型/环境请求使用 `AdvancedPreviewHost` 现有单 pending/serial/currentness 规则，不再建立第二队列 authority。
3. 重型 3D parse/render 放 worker；Host 保留 mode/input/navigation/presentation decision。
4. 共享 surface 必须通过 `ResourceLease` 生命周期释放；worker crash/reset 后旧 lease 不可复用。
5. Model/PBR/HDR360 进入退出后普通 Viewer 状态必须恢复；普通 JPG/PNG/TIFF/RAW/CMYK fast path 不得回退。
6. 关闭程序时 Host 先停止/失效请求，再关闭 worker/lease/surface；禁止 late completion 回流。
7. 需要改 hook 时以当前 `AdvancedPreviewHost`、IPC bridge 和 ViewerApp 符号为准，不使用历史行号。

## 文档入口

当前主架构以仓库 `docs/QIEWER_ARCHITECTURE_STANDARD.md` 与 `docs/QIEWER_PROCESS_BOUNDARY.md` 为准；本模块文档只补充 AdvancedPreview 细节。
