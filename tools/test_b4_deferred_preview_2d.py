#!/usr/bin/env python3
"""Regression contract for EXR/HDR/PIC/TGA/DDS PreviewCore retained CPU working set."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def fail(message: str) -> None:
    raise AssertionError(message)


def must_contain(content: str, token: str, context: str) -> None:
    if token not in content:
        fail(f"Missing '{token}' in {context}")


def check_preview_asset() -> None:
    path = ROOT / "external/QiewerAdvancedPreview/preview/include/qiewer_preview/preview_asset.h"
    content = path.read_text(encoding="utf-8-sig")
    must_contain(content, "struct Browse2DCpuPayload", str(path))
    must_contain(content, "std::shared_ptr<const HdrImageData> hdr", str(path))
    must_contain(content, "TextureImagePtr texture", str(path))
    must_contain(content, "std::size_t ByteSize() const", str(path))
    must_contain(content, "bool empty() const", str(path))


def check_asset_loaders() -> None:
    header = (ROOT / "external/QiewerAdvancedPreview/preview/include/qiewer_preview/asset_loaders.h").read_text(encoding="utf-8-sig")
    must_contain(header, "struct LoaderMetrics", "asset_loaders.h")
    must_contain(header, "std::uint64_t hdrDecodeCount", "asset_loaders.h")
    must_contain(header, "std::uint64_t textureDecodeCount", "asset_loaders.h")
    must_contain(header, "std::uint64_t totalBrowse2DDecodeCount", "asset_loaders.h")
    must_contain(header, "LoaderMetrics GetLoaderMetrics()", "asset_loaders.h")
    must_contain(header, "void ResetLoaderMetrics()", "asset_loaders.h")

    cpp = (ROOT / "external/QiewerAdvancedPreview/preview/src/asset_loaders.cpp").read_text(encoding="utf-8-sig")
    must_contain(cpp, "gHdrDecodeCount.fetch_add", "asset_loaders.cpp")
    must_contain(cpp, "gTextureDecodeCount.fetch_add", "asset_loaders.cpp")
    must_contain(cpp, "m.totalBrowse2DDecodeCount = m.hdrDecodeCount + m.textureDecodeCount", "asset_loaders.cpp")


def check_preview_session() -> None:
    header = (ROOT / "external/QiewerAdvancedPreview/preview/include/qiewer_preview/preview_session.h").read_text(encoding="utf-8-sig")
    must_contain(header, "bool DecodeBrowse2D(const std::wstring& path, Browse2DCpuPayload& outPayload", "preview_session.h")
    must_contain(header, "bool PrepareFromCpu(const Browse2DCpuPayload& payload, std::uint64_t generation", "preview_session.h")

    cpp = (ROOT / "external/QiewerAdvancedPreview/preview/src/preview_session.cpp").read_text(encoding="utf-8-sig")
    must_contain(cpp, "bool PreviewSession::DecodeBrowse2D", "preview_session.cpp")
    must_contain(cpp, "bool PreviewSession::PrepareFromCpu", "preview_session.cpp")
    must_contain(cpp, "DecodeBrowse2D(path, payload, error, cancelled)", "preview_session.cpp")
    must_contain(cpp, "PrepareFromCpu(payload, generation, path, out, error)", "preview_session.cpp")


def check_bridges() -> None:
    bridge_h = (ROOT / "external/QiewerAdvancedPreview/integration/qiewer/qiewer_preview_bridge.h").read_text(encoding="utf-8-sig")
    must_contain(bridge_h, "DecodeBrowse2DFor", "qiewer_preview_bridge.h")
    must_contain(bridge_h, "PrepareFromCpuFor", "qiewer_preview_bridge.h")

    model_bridge_h = (ROOT / "src/ipc/model_worker_preview_bridge.h").read_text(encoding="utf-8-sig")
    must_contain(model_bridge_h, "DecodeBrowse2DFor", "model_worker_preview_bridge.h")
    must_contain(model_bridge_h, "PrepareFromCpuFor", "model_worker_preview_bridge.h")


def check_advanced_preview_host() -> None:
    host_h = (ROOT / "src/advanced_preview_host.h").read_text(encoding="utf-8-sig")
    must_contain(host_h, "Browse2DRetainedRecord", "advanced_preview_host.h")
    must_contain(host_h, "retained2D_", "advanced_preview_host.h")
    must_contain(host_h, "TrimRetained2DLocked", "advanced_preview_host.h")
    must_contain(host_h, "SetIdentityResolver", "advanced_preview_host.h")
    must_contain(host_h, "SetKeyResolver", "advanced_preview_host.h")

    host_cpp = (ROOT / "src/advanced_preview_host.cpp").read_text(encoding="utf-8-sig")
    must_contain(host_cpp, "DEFERRED_2D_CPU_HIT", "advanced_preview_host.cpp")
    must_contain(host_cpp, "DEFERRED_2D_MISS", "advanced_preview_host.cpp")
    must_contain(host_cpp, "DEFERRED_2D_EVICT", "advanced_preview_host.cpp")
    must_contain(host_cpp, "DEFERRED_2D_OVERSIZE", "advanced_preview_host.cpp")
    must_contain(host_cpp, "TrimRetained2DLocked", "advanced_preview_host.cpp")

    # OnCurrentFileChanged must NOT clear retained2D_
    on_change_idx = host_cpp.find("void AdvancedPreviewHost::OnCurrentFileChanged")
    if on_change_idx < 0:
        fail("Missing AdvancedPreviewHost::OnCurrentFileChanged")
    next_func_idx = host_cpp.find("void AdvancedPreviewHost::", on_change_idx + 30)
    on_change_body = host_cpp[on_change_idx:next_func_idx]
    if "retained2D_.clear()" in on_change_body:
        fail("OnCurrentFileChanged must NOT clear retained2D_")

    # Shutdown must clear retained2D_
    shutdown_idx = host_cpp.find("void AdvancedPreviewHost::Shutdown() noexcept {")
    if shutdown_idx < 0:
        fail("Missing AdvancedPreviewHost::Shutdown")
    shutdown_end = host_cpp.find("void AdvancedPreviewHost::", shutdown_idx + 30)
    shutdown_body = host_cpp[shutdown_idx:shutdown_end]
    must_contain(shutdown_body, "ClearRetained2D();", "AdvancedPreviewHost::Shutdown")


def check_main_wiring() -> None:
    main_cpp = (ROOT / "src/main.cpp").read_text(encoding="utf-8-sig")
    must_contain(main_cpp, "advancedPreviewHost_.SetIdentityResolver", "main.cpp")
    must_contain(main_cpp, "advancedPreviewHost_.SetKeyResolver", "main.cpp")


def main() -> None:
    check_preview_asset()
    check_asset_loaders()
    check_preview_session()
    check_bridges()
    check_advanced_preview_host()
    check_main_wiring()
    print("Deferred preview 2D CPU working set contract: PASS")


if __name__ == "__main__":
    main()
