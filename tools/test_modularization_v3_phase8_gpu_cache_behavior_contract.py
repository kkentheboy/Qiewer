from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
CACHE = (ROOT / "src/image_cache_runtime.h").read_text(encoding="utf-8")


def section(begin: str, end: str) -> str:
    start = MAIN.find(begin)
    assert start >= 0, f"missing {begin}"
    finish = MAIN.find(end, start + len(begin))
    assert finish >= 0, f"missing {end}"
    return MAIN[start:finish]

# GPU cache bookkeeping and mutation now belong to ImageCacheRuntime.
for token in (
    "PeekGpuFrame", "TouchGpuFrame", "StoreGpuFrame", "EraseGpuFrame",
    "EraseGpuFramesIf", "ClearGpuFrames", "TrimGpuFrames",
    "GpuCacheBytesSnapshot", "HasGpuFrameEntry", "HasAnyGpuFrames",
    "std::size_t gpuCacheBytes_", "std::uint64_t gpuUseCounter_",
):
    assert token in CACHE, token

# Phase 8 retires the raw mutable GPU container/counter surface.
for forbidden in (
    "GpuFrames() noexcept", "GpuCacheBytes() noexcept", "GpuUseCounter() noexcept",
):
    assert forbidden not in CACHE, forbidden
for forbidden in (
    "imageCache_.GpuFrames()", "imageCache_.GpuCacheBytes()", "imageCache_.GpuUseCounter()",
):
    assert forbidden not in MAIN, forbidden

clear_gpu = section("void ClearGpuFrameCache()", "void RemoveGpuFrameCacheEntry(")
assert "imageCache_.ClearGpuFrames(" in clear_gpu
remove_gpu = section("void RemoveGpuFrameCacheEntry(", "bool SelectNormalGpuBitmap(")
assert "imageCache_.EraseGpuFrame(" in remove_gpu
select_normal = section("bool SelectNormalGpuBitmap(", "bool CacheNormalGpuBitmap(")
assert "imageCache_.PeekGpuFrame(" in select_normal
assert "imageCache_.TouchGpuFrame(" in select_normal
cache_normal = section("bool CacheNormalGpuBitmap(", "HRESULT CreateBitmapForImage(")
assert "imageCache_.StoreGpuFrame(" in cache_normal
trim_gpu = section("void TrimGpuFrameCache()", "bool UploadSequenceFrameToGpu(")
assert "imageCache_.TrimGpuFrames(" in trim_gpu
upload_sequence = section("bool UploadSequenceFrameToGpu(", "size_t UploadSequenceFramesToGpu(")
for token in ("imageCache_.PeekGpuFrame(", "imageCache_.TouchGpuFrame(", "imageCache_.StoreGpuFrame("):
    assert token in upload_sequence, token

invalidate = section("void InvalidateCachedPaths(", "void QueueFolderScan(")
assert "imageCache_.EraseGpuFramesIf(" in invalidate

gpu_only = section("bool DisplayGpuOnlySequenceFrame(", "bool TryShowSequenceFrame(")
assert "imageCache_.PeekGpuFrame(" in gpu_only

# D2D resource creation and COM retain/release remain presentation-owned. Runtime
# only owns storage/bookkeeping and invokes caller-supplied release callbacks.
assert "HRESULT CreateBitmapForImage(" in MAIN
assert "bitmap->AddRef()" in MAIN
assert "->Release()" not in CACHE
assert "ID2D1Bitmap* bitmap" in CACHE

print("PASS: Phase 8 GPU cache behavior is encapsulated without moving D2D lifetime into the runtime")
