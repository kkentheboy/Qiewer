# UI behavior

## Normal toolbar

Insert one Advanced Preview button immediately to the right of Sequence.

Dynamic state:
- Model capability -> tooltip `3D 模型预览`
- HDR360 capability -> tooltip `360° HDR 预览`
- PBR capability -> tooltip `PBR 材质预览`
- no capability -> disabled, tooltip explains no available advanced preview

The button is capability-driven, like Sequence availability. It must not force mode entry merely because a capable file is selected.

## Dedicated Advanced toolbars

### Model
`退出 | 打开 | ← | → | Fit | 复位 | 环境 | 线框 | − | +`

Input: left orbit; Shift+left main light; right pan; wheel zoom; double-click focus; F fit; R reset.

### PBR
`退出 | 打开 | ← | → | 球 | 平 | 方 | Fit | 复位 | 环境 | − | +`

Keys 1/2/3 remain valid for sphere/plane/cube.

### HDR360
`退出 | 打开 | ← | → | 2D/360 | 复位 | − | +`

## Tool visibility

While Advanced mode is active, hide/disable ordinary image editing tools (crop, optimize, OCR, redact, split, save-overwrite). Keep only generic navigation/open/status plus the dedicated preview controls.

Returning to an ordinary image restores the normal toolbar immediately.
