# ModelPeek -> AdvancedPreview source mapping

This file exists so a future mainline update does not trigger another manual re-port from the standalone prototype.

| Standalone responsibility | PR module destination | Ownership after merge |
|---|---|---|
| Model/texture/HDR decode | `preview/src/asset_loaders.cpp` | PreviewCore |
| File capability/header probe | `preview/src/preview_probe.cpp` | PreviewCore |
| D3D11 3D/HDR/PBR rendering | `preview/src/preview_renderer.cpp` | PreviewCore; host owns surface/lifetime |
| Current preview mode/state | `preview/src/preview_session.cpp` | PreviewCore |
| Folder route policy | `integration/qiewer/qiewer_preview_route.cpp` | Qiewer integration layer |
| Generation/path guard + host adapter | `integration/qiewer/qiewer_preview_bridge.cpp` | Qiewer integration layer |
| Standalone Win32 window/message loop | `demo/main.cpp` only | Harness only; never merge into Qiewer |
| Standalone file dialog/drop/navigation | `demo/main.cpp` only | Qiewer owns in production |
| Standalone worker scheduler | `demo/main.cpp` only | Qiewer owns in production |

The production merge should therefore touch the `preview/` directory only for renderer/format bugs or new preview features. Normal Qiewer mainline churn should be absorbed in `integration/qiewer/` and host hook code.
