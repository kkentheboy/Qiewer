# Threading and lifecycle

PreviewCore deliberately owns **zero scheduler threads**.

Qiewer owns:
- current path/index;
- generation/latest-wins counters;
- foreground/deferred worker queues;
- UI-thread result dispatch;
- child preview surface lifetime;
- application shutdown ordering.

Recommended shutdown order:

1. increment/cancel Qiewer preview generation;
2. stop accepting new preview jobs;
3. wait for Qiewer workers that may still call PreviewCore `Prepare*`;
4. clear `PreviewSession` content;
5. destroy the host-owned child preview HWND;
6. destroy main Qiewer rendering/window resources.

The D3D11 device may be used by worker `Prepare*` calls; therefore do not destroy the PreviewSession while such work is still active.
