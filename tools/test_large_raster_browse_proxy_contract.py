"""
Contract: Large raster browse proxy routing (Qiewer 4.5.184+)

Verifies that:
1. LargeFileNeedsBrowseProxy is defined with the correct threshold guard (4 MB).
2. LoadCurrent QueueCurrentDecode call incorporates largeFile in both the
   maximumEdge expression and the foregroundPreview flag.
3. LargeFileNeedsBrowseProxy correctly excludes RAW/PSD/editable/HEIC formats.
4. The helper uses std::filesystem::file_size with a 4 MB threshold.
"""

import re, sys
from pathlib import Path

MAIN_CPP = Path(__file__).resolve().parents[1] / "src" / "main.cpp"

def load_source():
    with MAIN_CPP.open(encoding="utf-8", errors="replace") as f:
        return f.read()

def test_helper_exists(src):
    assert "bool LargeFileNeedsBrowseProxy" in src, "LargeFileNeedsBrowseProxy not found"

def test_threshold_4mb(src):
    assert "4ull * 1024ull * 1024ull" in src, "4 MB threshold not found"

def test_excludes_raw_psd(src):
    m = re.search(r'bool LargeFileNeedsBrowseProxy.*?(?=\n    bool |\n    void |\n    UINT )', src, re.DOTALL)
    assert m, "Could not extract LargeFileNeedsBrowseProxy body"
    body = m.group(0)
    assert "IsRawExtension" in body, "Must exclude RAW"
    assert "IsPsdExtension" in body, "Must exclude PSD"
    assert "ShouldUseForegroundRasterPreview" in body, "Must check existing bounded formats"

def test_large_file_local(src):
    assert "const bool largeFile = LargeFileNeedsBrowseProxy(path);" in src, \
        "LoadCurrent missing largeFile local"

def test_edge_arg(src):
    assert re.search(r'\(quickPreview \|\| rawPath \|\| largeFile\)\s*\?\s*ForegroundPreviewEdgeForPath', src), \
        "maximumEdge arg missing largeFile"

def test_foreground_preview_flag(src):
    assert re.search(r'fastBrowsePreview \|\| \(\(quickPreview \|\| rawPath \|\| largeFile\) && !allowSequenceProxy\)', src), \
        "foregroundPreview flag missing largeFile"

def test_filesystem(src):
    assert "filesystem::file_size" in src, "Must use std::filesystem::file_size"

def main():
    src = load_source()
    tests = [test_helper_exists, test_threshold_4mb, test_excludes_raw_psd,
             test_large_file_local, test_edge_arg, test_foreground_preview_flag, test_filesystem]
    failures = []
    for t in tests:
        try:
            t(src)
        except AssertionError as e:
            failures.append(f"  FAIL [{t.__name__}]: {e}")
    if failures:
        print("FAIL: large raster browse proxy contract:")
        for f in failures: print(f)
        sys.exit(1)
    print("PASS: large raster browse proxy routing contract (Qiewer 4.5.184+)")

if __name__ == "__main__":
    main()
