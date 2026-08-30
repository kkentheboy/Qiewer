from __future__ import annotations

from test_gui_stress import process_metrics, responsive


def metrics(pid: int, hwnd: int) -> dict[str, object]:
    working_set, peak_working_set, handles = process_metrics(pid)
    return {
        "working_set_bytes": working_set,
        "peak_working_set_bytes": peak_working_set,
        "handle_count": handles,
        "responsive": responsive(hwnd, 1200),
    }
