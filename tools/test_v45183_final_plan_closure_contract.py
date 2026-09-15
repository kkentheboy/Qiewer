from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

def read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8-sig")

main = read("src/main.cpp")
image_load = read("src/image_load_runtime.h")
image_cache = read("src/image_cache_runtime.h")
acceptance = read("docs/WINDOWS_REAL_ACCEPTANCE.md")
raw_corpus = read("docs/RAW_VISUAL_CORPUS.md")
async_rules = read("docs/QIEWER_RESOURCE_AND_ASYNC_RULES.md")
version = read("version.iss")
cmake = read("CMakeLists.txt")
manifest = read("resources/app.manifest")
resource = read("resources/app.rc")

assert '#define QiewerVersion "4.5.184"' in version
assert 'set(QIEWER_VERSION "4.5.184")' in cmake
assert 'version="4.5.184.0"' in manifest
assert 'FILEVERSION 4,5,184,0' in resource

# Final lifecycle accounting closes the remaining diagnostic gaps without
# becoming a scheduler/commit authority.
for token in (
    'MarkUiResultRetired', 'ForegroundUiRetiredCount', 'UpgradeUiRetiredCount',
    'MarkForegroundTerminalRetired', 'ForegroundTerminalRetiredCount',
):
    assert token in image_load
for token in (
    'parallelThumbnail', 'PendingThumbnailPrefetchCount', 'InFlightThumbnailPrefetchCount',
):
    assert token in image_cache
for token in (
    'thumbnailQueued=', 'thumbnailInFlight=', 'decoderContextsLive=',
    'fgUiRetired=', 'fgTerminalRetired=', 'upgradeUiRetired=',
    'prefetchRetired=', 'thumbnailRetired=',
):
    assert token in main
assert 'imageLoad_.MarkUiResultRetired(result->backgroundUpgrade);' in main
assert 'imageLoad_.MarkForegroundTerminalRetired();' in main
assert 'prefetchRetiredCount_.fetch_add' in main
assert 'thumbnailRetiredCount_.fetch_add' in main

# RAW color/content closure is explicitly a Candidate-bound human/reference
# oracle. Statistics are triage only and MACHINE_PASS may not bypass it.
for token in (
    'embedded-preview CR2', 'full-developed CR2', 'second camera model',
    'abnormal/truncated-metadata CR2', 'Bayer DNG', 'Linear DNG',
    'Adobe DNG Converter output', 'matrix/profile variety',
    'RAW_VISUAL_ORACLE_RESULT.json',
):
    assert token in acceptance
for token in (
    'Embedded-preview CR2', 'Full-developed CR2', 'Second camera model',
    'Abnormal metadata / truncated CR2', 'Bayer DNG', 'Linear DNG',
    'Adobe DNG Converter output', 'Matrix/profile variety',
    'RAF provenance coverage', 'must not report `MACHINE_PASS`',
):
    assert token in raw_corpus
assert 'logical live decoder-context count' in async_rules
assert 'UI/terminal/prefetch retirement counters' in async_rules

print('PASS: Qiewer 4.5.184 final plan closure contract')
