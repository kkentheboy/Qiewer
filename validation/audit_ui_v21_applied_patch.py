#!/usr/bin/env python3
"""Independent replay and complete audit of the pinned UI v2.1 attachment."""
import hashlib
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path, PurePosixPath

BASE = "89d975796ebec5262aa534913a4aedc69a25d4ee"
PATCH_SHA = "39622a7a95224c6cbe16721e47f02f442503c2f98f8f2bcede9f2cdff434d646"

def git(*args, cwd=None):
    return subprocess.check_output(["git", *args], cwd=cwd)

def lf(data):
    return data.replace(b"\r\n", b"\n")

def blob(data):
    return hashlib.sha1(b"blob " + str(len(data)).encode() + b"\0" + data).hexdigest()

def main():
    patch = Path(sys.argv[1]).resolve()
    report = Path(sys.argv[2]).resolve()
    data = patch.read_bytes()
    if hashlib.sha256(data).hexdigest() != PATCH_SHA:
        raise RuntimeError("original attachment hash mismatch")
    entries = {}
    for section in filter(None, re.split(rb"(?m)(?=^diff --git )", data)):
        header = re.match(rb"diff --git a/(.*?) b/(.*?)\n", section)
        if not header or header[1] != header[2]:
            raise RuntimeError("unsupported patch path")
        name = header[1].decode("utf-8")
        p = PurePosixPath(name)
        if p.is_absolute() or ".." in p.parts or "\\" in name or name in entries:
            raise RuntimeError("unexpected patch path: " + name)
        idx = re.search(rb"(?m)^index ([0-9a-f]+)\.\.([0-9a-f]+)", section)
        entries[name] = {
            "old": idx[1].decode() if idx else None,
            "advertised": idx[2].decode() if idx else None,
            "new": bool(re.search(rb"(?m)^new file mode ", section)),
        }
    if len(entries) != 62 or sum(bool(e["advertised"]) for e in entries.values()) != 58:
        raise RuntimeError("unexpected original patch inventory")
    staged = {x.decode("utf-8") for x in git("diff", "--cached", "--name-only", "-z").split(b"\0") if x}
    if staged != set(entries):
        raise RuntimeError("staged path set mismatch: " + repr(staged ^ set(entries)))

    rows = []
    with tempfile.TemporaryDirectory(prefix="qiewer-reference-") as directory:
        ref = Path(directory)
        git("init", "-q", cwd=ref)
        for name, entry in entries.items():
            if entry["new"]:
                continue
            original = git("show", f"{BASE}:{name}")
            current = git("show", f"HEAD:{name}")
            if original != current:
                raise RuntimeError("baseline file changed: " + name)
            if entry["old"] and not blob(original).startswith(entry["old"]):
                raise RuntimeError("original preimage hash mismatch: " + name)
            target = ref / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(lf(original))
        # Independent replay: no repaired metadata, inferred EOL or staged
        # postimage is used as the reference.
        for args in (("--check",), ()):
            subprocess.run(
                ["git", "-c", "core.autocrlf=false", "apply", *args,
                 "--whitespace=nowarn", "--", str(patch)],
                cwd=ref, check=True,
            )
        for name, entry in entries.items():
            reference = (ref / name).read_bytes()
            actual = git("show", f":{name}")
            digest = blob(actual)
            advertised = entry["advertised"]
            row = {
                "path": name,
                "advertised": advertised,
                "actual": digest,
                "reference_lf": blob(lf(reference)),
                "actual_lf": blob(lf(actual)),
                "text_equal": lf(actual) == lf(reference),
                "advertised_match": digest.startswith(advertised) if advertised else None,
            }
            rows.append(row)
            print("UI_V21_BLOB_AUDIT " + json.dumps(row, ensure_ascii=True), flush=True)
    failures = [r["path"] for r in rows if not r["text_equal"]]
    mismatches = [r for r in rows if r["advertised_match"] is False]
    summary = {
        "original_sha256": PATCH_SHA,
        "reference_text_pass": not failures,
        "path_count": len(rows),
        "original_hash_match_count": sum(r["advertised_match"] is True for r in rows),
        "original_hash_mismatch_count": len(mismatches),
        "unindexed_count": sum(r["advertised"] is None for r in rows),
        "exact_advertised_blob_pass": not mismatches,
        "text_failures": failures,
        "files": rows,
    }
    report.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print("UI_V21_REFERENCE_TEXT_PASS=" + str(not failures), flush=True)
    print("UI_V21_ORIGINAL_HASH_MISMATCH_COUNT=" + str(len(mismatches)), flush=True)
    if failures:
        raise RuntimeError("independent patch replay content mismatch: " + ", ".join(failures))
    corrected = report.with_name("ui-v21-reconstructed.patch")
    corrected.write_bytes(git("diff", "--cached", "--binary", "--full-index", "--no-ext-diff"))
    print("UI_V21_RECONSTRUCTED_PATCH_SHA256=" + hashlib.sha256(corrected.read_bytes()).hexdigest(), flush=True)
    if mismatches:
        print("::warning::Original advertised postimage hashes do not all match. Diagnostic build only; exact-original integrity remains failed.", flush=True)

if __name__ == "__main__":
    main()
