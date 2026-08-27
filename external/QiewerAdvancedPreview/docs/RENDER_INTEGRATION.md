# Rendering integration

Qiewer 4.5.91 uses a Direct2D HWND render target for the normal viewer. PreviewCore uses D3D11 for model/PBR/HDR rendering.

For the first merge, the least invasive boundary is a host-owned **child HWND** positioned exactly over Qiewer's image viewport:

- Qiewer creates/destroys the child.
- PreviewCore receives the HWND as `NativeSurfaceHandle` and creates its D3D11 swap chain.
- Qiewer shows the child only when PreviewCore owns the visible content.
- The child never becomes a second top-level application/window.
- Qiewer's existing toolbar/HUD remains in the parent. If a HUD must visually overlay the D3D child, either keep it outside the child rectangle or later move to shared-DXGI composition.

This backend intentionally keeps the loader/session API independent from the surface implementation. A later renderer adapter can target an offscreen/shared DXGI texture after Qiewer's D2D backend is modernized, without changing capability routing or loader code.
