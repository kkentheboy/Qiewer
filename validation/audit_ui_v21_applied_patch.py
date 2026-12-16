#!/usr/bin/env python3
"""Independent replay of the original UI v2.1 patch and audit of corrected metadata."""
import hashlib
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path, PurePosixPath

BASE = "89d975796ebec5262aa534913a4aedc69a25d4ee"
ORIGINAL_PATCH_SHA = "39622a7a95224c6cbe16721e47f02f442503c2f98f8f2bcede9f2cdff434d646"


def git(*args, cwd=None):
    return subprocess.check_output(["git", *args], cwd=cwd)


def lf(data):
    return data.replace(b"\r\n", b"\n")


def blob(data):
    return hashlib.sha1(b"blob " + str(len(data)).encode() + b"\0" + data).hexdigest()


def parse_entries(data):
    entries = {}
    for section in filter(None, re.split(rb"(?m)(?=^diff --git )", data)):
        header = re.match(rb"diff --git a/(.*?) b/(.*?)\r?\n", section)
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
    return entries


def main():
    if len(sys.argv) != 4:
        raise RuntimeError(
            "usage: audit_ui_v21_applied_patch.py ORIGINAL_PATCH REPORT NORMALIZED_PATCH"
        )
    original_patch = Path(sys.argv[1]).resolve()
    report = Path(sys.argv[2]).resolve()
    normalized_patch = Path(sys.argv[3]).resolve()
    original_data = original_patch.read_bytes()
    original_sha = hashlib.sha256(original_data).hexdigest()
    if original_sha != ORIGINAL_PATCH_SHA:
        raise RuntimeError("original attachment hash mismatch")
    normalized_data = normalized_patch.read_bytes()

    original_entries = parse_entries(original_data)
    corrected_entries = parse_entries(normalized_data)
    if len(original_entries) != 62 or sum(
        bool(e["advertised"]) for e in original_entries.values()
    ) != 58:
        raise RuntimeError("unexpected original patch inventory")
    if set(corrected_entries) != set(original_entries):
        raise RuntimeError("corrected patch path inventory differs from original")
    for name, original in original_entries.items():
        corrected = corrected_entries[name]
        if corrected["old"] != original["old"] or corrected["new"] != original["new"]:
            raise RuntimeError("corrected patch changed a preimage or file mode: " + name)

    staged = {
        x.decode("utf-8")
        for x in git("diff", "--cached", "--name-only", "-z").split(b"\0")
        if x
    }
    if staged != set(original_entries):
        raise RuntimeError("staged path set mismatch: " + repr(staged ^ set(original_entries)))

    rows = []
    with tempfile.TemporaryDirectory(prefix="qiewer-reference-") as directory:
        ref = Path(directory)
        git("init", "-q", cwd=ref)
        for name, entry in original_entries.items():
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

        # Replay the immutable original attachment, not the normalized patch.
        # This proves that the correction changed metadata/EOL handling only.
        for args in (("--check",), ()):
            subprocess.run(
                [
                    "git", "-c", "core.autocrlf=false", "apply", *args,
                    "--whitespace=nowarn", "--", str(original_patch),
                ],
                cwd=ref,
                check=True,
            )

        for name, original_entry in original_entries.items():
            reference = (ref / name).read_bytes()
            actual = git("show", f":{name}")
            digest = blob(actual)
            original_advertised = original_entry["advertised"]
            corrected_advertised = corrected_entries[name]["advertised"]
            original_match = (
                digest.startswith(original_advertised) if original_advertised else None
            )
            corrected_match = (
                digest.startswith(corrected_advertised) if corrected_advertised else None
            )
            row = {
                "path": name,
                "original_advertised": original_advertised,
                "corrected_advertised": corrected_advertised,
                "actual": digest,
                "reference_lf": blob(lf(reference)),
                "actual_lf": blob(lf(actual)),
                "text_equal": lf(actual) == lf(reference),
                "original_advertised_match": original_match,
                "corrected_advertised_match": corrected_match,
            }
            rows.append(row)
            print("UI_V21_BLOB_AUDIT " + json.dumps(row, ensure_ascii=True), flush=True)

    failures = [r["path"] for r in rows if not r["text_equal"]]
    original_mismatches = [
        r for r in rows if r["original_advertised_match"] is False
    ]
    corrected_mismatches = [
        r for r in rows if r["corrected_advertised_match"] is False
    ]
    summary = {
        "original_sha256": original_sha,
        "corrected_patch_sha256": hashlib.sha256(normalized_data).hexdigest(),
        "reference_text_pass": not failures,
        "path_count": len(rows),
        "original_hash_match_count": sum(
            r["original_advertised_match"] is True for r in rows
        ),
        "original_hash_mismatch_count": len(original_mismatches),
        "original_exact_advertised_blob_pass": not original_mismatches,
        "corrected_hash_match_count": sum(
            r["corrected_advertised_match"] is True for r in rows
        ),
        "corrected_hash_mismatch_count": len(corrected_mismatches),
        "unindexed_count": sum(
            r["corrected_advertised"] is None for r in rows
        ),
        "exact_advertised_blob_pass": not corrected_mismatches,
        "text_failures": failures,
        "files": rows,
    }
    report.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print("UI_V21_REFERENCE_TEXT_PASS=" + str(not failures), flush=True)
    print("UI_V21_ORIGINAL_HASH_MISMATCH_COUNT=" + str(len(original_mismatches)), flush=True)
    print("UI_V21_CORRECTED_HASH_MISMATCH_COUNT=" + str(len(corrected_mismatches)), flush=True)
    if failures:
        raise RuntimeError("independent patch replay content mismatch: " + ", ".join(failures))
    reconstructed = report.with_name("ui-v21-reconstructed.patch")
    reconstructed.write_bytes(
        git("diff", "--cached", "--binary", "--full-index", "--no-ext-diff")
    )
    print(
        "UI_V21_RECONSTRUCTED_PATCH_SHA256="
        + hashlib.sha256(reconstructed.read_bytes()).hexdigest(),
        flush=True,
    )
    if original_mismatches and not corrected_mismatches:
        print(
            "::notice::The immutable source attachment has six stale postimage IDs; "
            "the normalized candidate corrects those IDs and independently matches all file blobs.",
            flush=True,
        )
    if corrected_mismatches:
        print(
            "::warning::Corrected candidate postimage hashes still do not all match.",
            flush=True,
        )


if __name__ == "__main__":
    main()
