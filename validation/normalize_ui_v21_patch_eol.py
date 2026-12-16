#!/usr/bin/env python3
"""Normalize unified-patch hunk line endings to the exact Git base blobs.

The uploaded patch is LF-delimited, while several tracked Windows sources are
stored with CRLF (and a few are mixed). Rewriting hunk lines to match the
corresponding base-blob line endings keeps the patch content intact and avoids
introducing mixed-EOL lines into the resulting source files.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
from pathlib import Path

EXPECTED_PATCH_SHA256 = "39622a7a95224c6cbe16721e47f02f442503c2f98f8f2bcede9f2cdff434d646"
DIFF_HEADER = re.compile(rb"^diff --git a/(.*?) b/(.*?)\r?\n?$")
HUNK_HEADER = re.compile(rb"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")
INDEX_HEADER = re.compile(rb"^index ([0-9a-f]+)\.\.([0-9a-f]+)", re.MULTILINE)


def split_eol(line: bytes) -> tuple[bytes, bytes]:
    if line.endswith(b"\r\n"):
        return line[:-2], b"\r\n"
    if line.endswith(b"\n"):
        return line[:-1], b"\n"
    if line.endswith(b"\r"):
        return line[:-1], b"\r"
    return line, b""


def git_blob(path: str) -> bytes | None:
    exists = subprocess.run(
        ["git", "cat-file", "-e", f"HEAD:{path}"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    if exists.returncode != 0:
        return None
    return subprocess.check_output(["git", "show", f"HEAD:{path}"])


def normalize_section(section: list[bytes], stats: dict[str, int]) -> list[bytes]:
    if not section:
        return section
    header = DIFF_HEADER.match(section[0])
    if not header:
        raise RuntimeError(f"invalid diff header: {section[0]!r}")
    path = header.group(1).decode("utf-8")
    source = git_blob(path)

    index = INDEX_HEADER.search(b"".join(section))
    if index:
        old_sha = index.group(1).decode("ascii")
        if old_sha == "0000000":
            if source is not None:
                raise RuntimeError(f"new-file patch target already exists at base: {path}")
        else:
            if source is None:
                raise RuntimeError(f"patch expects an existing base file: {path}")
            actual_sha = subprocess.check_output(
                ["git", "rev-parse", f"HEAD:{path}"], text=True
            ).strip()
            if not actual_sha.startswith(old_sha):
                raise RuntimeError(
                    f"base blob mismatch for {path}: patch={old_sha}, HEAD={actual_sha}"
                )
    if source is None:
        return section

    source_lines = source.splitlines(keepends=True)
    source_eols = [split_eol(line)[1] for line in source_lines]
    crlf_count = sum(eol == b"\r\n" for eol in source_eols)
    lf_count = sum(eol == b"\n" for eol in source_eols)
    default_eol = b"\r\n" if crlf_count > lf_count else b"\n"

    out: list[bytes] = []
    i = 0
    while i < len(section):
        match = HUNK_HEADER.match(split_eol(section[i])[0])
        if not match:
            out.append(section[i])
            i += 1
            continue

        out.append(section[i])
        i += 1
        old_start = int(match.group(1))
        old_count = int(match.group(2) or b"1")
        new_count = int(match.group(4) or b"1")
        old_seen = 0
        new_seen = 0
        records: list[dict[str, object]] = []

        while old_seen < old_count or new_seen < new_count:
            if i >= len(section):
                raise RuntimeError(f"truncated hunk in {path}")
            raw = section[i]
            body, patch_eol = split_eol(raw)
            if body.startswith(b"\\"):
                records.append({"raw": raw, "kind": "meta"})
                i += 1
                continue
            if not body or body[:1] not in (b" ", b"-", b"+"):
                raise RuntimeError(f"malformed hunk line in {path}: {raw!r}")

            prefix = body[:1]
            payload = body[1:]
            source_eol = None
            if prefix in (b" ", b"-"):
                source_index = old_start - 1 + old_seen
                if 0 <= source_index < len(source_lines):
                    source_body, candidate_eol = split_eol(source_lines[source_index])
                    if source_body == payload:
                        source_eol = candidate_eol
                old_seen += 1
            if prefix in (b" ", b"+"):
                new_seen += 1

            records.append({
                "body": body,
                "patch_eol": patch_eol,
                "kind": "line",
                "prefix": prefix,
                "source_eol": source_eol,
            })
            i += 1

        for pos, record in enumerate(records):
            if record["kind"] != "line":
                out.append(record["raw"])
                continue
            prefix = record["prefix"]
            chosen = record["source_eol"]
            if prefix == b"+":
                chosen = None
                for prior in reversed(records[:pos]):
                    if prior.get("kind") == "line" and prior.get("source_eol") in (b"\r\n", b"\n"):
                        chosen = prior["source_eol"]
                        break
                if chosen is None:
                    for later in records[pos + 1:]:
                        if later.get("kind") == "line" and later.get("source_eol") in (b"\r\n", b"\n"):
                            chosen = later["source_eol"]
                            break
                if chosen is None:
                    chosen = default_eol
            elif chosen not in (b"\r\n", b"\n"):
                chosen = record["patch_eol"] or b"\n"

            if chosen != record["patch_eol"]:
                stats["normalized_hunk_lines"] += 1
            out.append(record["body"] + chosen)

        stats["hunks"] += 1
    return out


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("input")
    parser.add_argument("output")
    parser.add_argument("manifest")
    args = parser.parse_args()
    source = Path(args.input).read_bytes()
    actual_sha = hashlib.sha256(source).hexdigest()
    if actual_sha != EXPECTED_PATCH_SHA256:
        raise RuntimeError(f"unexpected patch SHA256: {actual_sha}")

    lines = source.splitlines(keepends=True)
    sections: list[list[bytes]] = []
    current: list[bytes] = []
    for line in lines:
        if line.startswith(b"diff --git "):
            if current:
                sections.append(current)
            current = [line]
        else:
            current.append(line)
    if current:
        sections.append(current)
    if len(sections) != 62:
        raise RuntimeError(f"expected 62 patch sections, found {len(sections)}")

    manifest = []
    for section in sections:
        header = DIFF_HEADER.match(section[0])
        path = header.group(1).decode("utf-8") if header else ""
        index = INDEX_HEADER.search(b"".join(section))
        if index:
            manifest.append({
                "path": path,
                "old": index.group(1).decode("ascii"),
                "new": index.group(2).decode("ascii"),
            })

    stats = {"hunks": 0, "normalized_hunk_lines": 0}
    normalized = b"".join(
        b"".join(normalize_section(section, stats)) for section in sections
    )
    Path(args.output).write_bytes(normalized)
    Path(args.manifest).write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )
    print(f"patch_sha256={actual_sha}")
    print(f"patch_sections={len(sections)}")
    print(f"indexed_files={len(manifest)}")
    print(f"hunks={stats['hunks']}")
    print(f"normalized_hunk_lines={stats['normalized_hunk_lines']}")
    print(f"normalized_patch_bytes={len(normalized)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
