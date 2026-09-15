#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
read = lambda rel: (ROOT / rel).read_text(encoding="utf-8-sig")

version = read("version.iss")
cmake = read("CMakeLists.txt")
manifest = read("resources/app.manifest")
revision = read("SOURCE_REVISION.txt")
acceptance = read("docs/WINDOWS_REAL_ACCEPTANCE.md")

assert '#define QiewerVersion "4.5.184"' in version
assert 'set(QIEWER_VERSION "4.5.184")' in cmake
assert 'version="4.5.184.0"' in manifest
assert 'QIEWER_VERSION=4.5.184' in revision
assert 'QIEWER_SOURCE_BASE=6fb83949fc76889ed8a7b9aa7e61add963cfea1c' in revision
assert 'Qiewer 4.5.184' in acceptance and '4.5.184 Candidate' in acceptance

# Installed acceptance v26 is a frozen handoff Harness authority, not a product
# source delta. Source-level closure only asserts exact product/base identity.

print("PASS: Qiewer 4.5.184 handoff/frozen-v26 closure contract")
