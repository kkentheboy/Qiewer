#!/usr/bin/env python3
"""Run domain-grouped static source contract suites in a single Python process."""

from __future__ import annotations

import argparse
from pathlib import Path
import runpy
import sys
import traceback

ROOT = Path(__file__).resolve().parents[1]

SUITES: dict[str, tuple[str, ...]] = {
    "architecture": (
        "tools/test_architecture_ownership_contract.py",
        "tools/test_architecture_bypass_audit_contract.py",
        "tools/test_common_async_authority_contract.py",
        "tools/test_async_commit_authority_contract.py",
        "tools/test_async_lifecycle_contract.py",
        "tools/test_image_cache_ownership_contract.py",
        "tools/test_image_load_ownership_contract.py",
        "tools/test_modularization_v3_phase7_prefetch_scheduler_contract.py",
        "tools/test_viewer_app_physical_split_contract.py",
        "tools/test_timer_id_uniqueness_contract.py",
        "tools/test_operation_gate_authority_contract.py",
        "tools/test_file_commit_authority_contract.py",
        "tools/test_edit_commit_authority_contract.py",
        "tools/test_pr07_qiewer_document_contract.py",
        "tools/test_pr08_document_core_contract.py",
        "tools/test_compare_pdf_session_ownership_contract.py",
        "tools/test_sequence_edit_session_ownership_contract.py",
    ),
    "thumbnail": (
        "tools/test_all_supported_thumbnail_takeover_contract.py",
        "tools/test_installer_selected_default_associations_contract.py",
        "tools/test_cmyk_thumbnail_fix_contract.py",
        "tools/test_thumbnail_toolbar_model_isolation_contract.py",
        "tools/test_thumbnail_takeover_preview_contract.py",
        "tools/test_open_explorer_thumbnail_refresh_contract.py",
        "tools/test_thumbnail_clsid_generation_upgrade_contract.py",
        "tools/test_thumbnail_type_overlay_suppression_contract.py",
        "tools/test_thumbnail_badge_aspect_ratio_contract.py",
        "tools/test_thumbnail_browser_ui_revision_contract.py",
        "tools/test_compare_shell_registration_contract.py",
        "tools/test_desktop_explorer_order_contract.py",
    ),
    "viewer_ui": (
        "tools/test_toolbar_mode_census_contract.py",
        "tools/test_ui_interaction_contract.py",
        "tools/test_ui_state_cleanup_regression_contract.py",
        "tools/test_browse_ocr_ui_regressions.py",
        "tools/test_standalone_viewer_navigation_contract.py",
        "tools/test_async_navigation_contract.py",
        "tools/test_direct_native_benchmark_contract.py",
        "tools/test_tiled_presentation_contract.py",
        "tools/test_animated_sequence_contract.py",
        "tools/test_state_timing_race_contract.py",
        "tools/test_viewport_heavy_work_contract.py",
        "tools/test_cache_thread_deep_audit_contract.py",
        "tools/test_running_image_panel_contract.py",
        "tools/test_delete_feedback_contract.py",
        "tools/test_overscroll_runtime_contract.py",
        "tools/tests/test_p0_static_contract.py",
    ),
    "compare_split": (
        "tools/test_compare_replace_sync_contract.py",
        "tools/test_compare_version_strip_contract.py",
        "tools/test_compare_family_navigation_contract.py",
        "tools/test_compare_gesture_empty_picker_contract.py",
        "tools/test_compare_v21_ui_contract.py",
        "tools/test_compression_compare_inspection_contract.py",
        "tools/test_split_mode_contract.py",
    ),
    "edit_restore": (
        "tools/test_edit_workspace_contract.py",
        "tools/test_editor_shell_shared_contract.py",
        "tools/test_opencv_restore_v13_contract.py",
        "tools/test_restore_dependency_gate.py",
    ),
    "raw_exr": (
        "tools/test_exr_behavior_contract.py",
        "tools/test_b4_deferred_preview_2d.py",
        "tools/test_raw_core_shadow_contract.py",
        "tools/test_raw_preview_diagnostics_contract.py",
    ),
    "pdf_ai": (
        "tools/test_pdf_ocr_split_modal_contract.py",
        "tools/test_pdf_zoom_sync_contract.py",
        "tools/test_b5_pdf_short_return.py",
        "tools/test_pr13_pdf_worker_contract.py",
        "tools/test_ai_p0_viewport_export_flicker_contract.py",
        "tools/test_ai_vector_badge_refresh_contract.py",
        "external/AiElementEdit/tests/test_static_contract.py",
        "external/AiElementEdit/tests/test_pr09_neutral_contract.py",
        "external/AiElementEdit/tests/test_pr10_retained_contract.py",
    ),
    "psd": (
        "tools/test_psd_unified_edit_workspace_contract.py",
        "external/PsdQuickEdit/tests/test_static_contract.py",
    ),
    "model3d": (
        "external/QiewerAdvancedPreview/tools/validate_source.py",
        "tools/test_advanced_preview_shutdown_budget_contract.py",
    ),
}


def run_script(relative_path: str) -> tuple[bool, str]:
    script_path = (ROOT / relative_path).resolve()
    if not script_path.is_file():
        return False, f"missing contract script: {relative_path}"
    saved_argv = sys.argv[:]
    saved_path = sys.path[:]
    try:
        sys.argv = [str(script_path)]
        for extra in (str(ROOT / "tools"), str(script_path.parent)):
            if extra not in sys.path:
                sys.path.insert(0, extra)
        runpy.run_path(str(script_path), run_name="__main__")
        return True, ""
    except SystemExit as exc:
        if exc.code in (None, 0):
            return True, ""
        return False, f"exited with code {exc.code}"
    except Exception:
        return False, traceback.format_exc()
    finally:
        sys.argv = saved_argv
        sys.path = saved_path


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--suite", choices=sorted(SUITES.keys()))
    parser.add_argument("--list", action="store_true", help="List suites and scripts")
    args = parser.parse_args()

    if args.list:
        for name, scripts in SUITES.items():
            print(f"{name}: {len(scripts)}")
            for script in scripts:
                print(f"  {script}")
        return 0

    if not args.suite:
        parser.error("either --suite or --list is required")

    scripts = SUITES[args.suite]
    failures: list[tuple[str, str]] = []
    for script in scripts:
        ok, detail = run_script(script)
        if not ok:
            failures.append((script, detail))
            print(f"[FAIL] {args.suite}: {script}\n{detail}", file=sys.stderr)

    if failures:
        print(
            f"FAIL: suite {args.suite} had {len(failures)}/{len(scripts)} failures",
            file=sys.stderr,
        )
        return 1

    print(f"PASS: contract suite {args.suite} ({len(scripts)} scripts)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
