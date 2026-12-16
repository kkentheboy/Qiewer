#!/usr/bin/env python3
"""Normalize unified-patch hunk line endings to the exact Git base/new blobs.

The uploaded patch is LF-delimited, while tracked Windows sources and several
new files retain CRLF. Existing-file hunks inherit the exact base-blob EOL at
each matching source line. New-file EOL is selected by verifying its resulting
Git blob hash against the patch's advertised postimage hash.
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


def git_blob_sha(content: bytes) -> str:
    header = b"blob " + str(len(content)).encode("ascii") + b"\0"
    return hashlib.sha1(header + content).hexdigest()


def normalize_new_file_section(
    section: list[bytes], expected_new: str, path: str, stats: dict[str, int]
) -> list[bytes]:
    segments: list[tuple[str, object]] = []
    records: list[dict[str, object]] = []
    i = 0
    hunk_count = 0
    while i < len(section):
        match = HUNK_HEADER.match(split_eol(section[i])[0])
        if not match:
            segments.append(("raw", section[i]))
            i += 1
            continue
        old_count = int(match.group(2) or b"1")
        new_count = int(match.group(4) or b"1")
        if old_count != 0:
            raise RuntimeError(f"new-file patch has old-side lines: {path}")
        segments.append(("raw", section[i]))
        i += 1
        hunk_count += 1
        new_seen = 0
        last_record = None
        while new_seen < new_count:
            if i >= len(section):
                raise RuntimeError(f"truncated new-file hunk in {path}")
            raw = section[i]
            body, patch_eol = split_eol(raw)
            if body.startswith(b"\\"):
                if last_record is None:
                    raise RuntimeError(f"misplaced no-newline marker in {path}")
                last_record["no_newline"] = True
                segments.append(("raw", raw))
                i += 1
                continue
            if not body.startswith(b"+"):
                raise RuntimeError(f"unexpected new-file hunk line in {path}: {raw!r}")
            record = {
                "body": body,
                "patch_eol": patch_eol,
                "no_newline": False,
            }
            records.append(record)
            segments.append(("line", record))
            last_record = record
            new_seen += 1
            i += 1

    def patterns(count: int):
        lf = b"\n"
        crlf = b"\r\n"
        yield "lf", [lf] * count
        yield "crlf", [crlf] * count
        for split in range(1, count):
            yield f"lf-crlf-{split}", [lf] * split + [crlf] * (count - split)
            yield f"crlf-lf-{split}", [crlf] * split + [lf] * (count - split)
        for index in range(count):
            mixed_lf = [lf] * count
            mixed_lf[index] = crlf
            yield f"lf-except-{index}", mixed_lf
            mixed_crlf = [crlf] * count
            mixed_crlf[index] = lf
            yield f"crlf-except-{index}", mixed_crlf
        if count <= 300:
            for first in (lf, crlf):
                middle = crlf if first == lf else lf
                for split1 in range(1, count - 1):
                    for split2 in range(split1 + 1, count):
                        yield (
                            f"two-transitions-{split1}-{split2}",
                            [first] * split1 + [middle] * (split2 - split1) + [first] * (count - split2),
                        )

    def candidate(eols: list[bytes], final_newline: bool, bom: bytes) -> bytes:
        parts = []
        for index, record in enumerate(records):
            payload = record["body"][1:]
            if index == 0:
                payload = bom + payload
            if record["no_newline"] or (index == len(records) - 1 and not final_newline):
                parts.append(payload)
            else:
                parts.append(payload + eols[index])
        return b"".join(parts)

    selected_eols = None
    selected_final_newline = True
    selected_bom = b""
    selected_pattern = ""
    for bom in (b"", b"\xef\xbb\xbf"):
        for final_newline in (True, False):
            for pattern_name, eols in patterns(len(records)):
                if git_blob_sha(candidate(eols, final_newline, bom)).startswith(expected_new):
                    selected_eols = eols
                    selected_final_newline = final_newline
                    selected_bom = bom
                    selected_pattern = pattern_name
                    break
            if selected_eols is not None:
                break
        if selected_eols is not None:
            break
    if selected_eols is None:
        lf_sha = git_blob_sha(candidate([b"\n"] * len(records), True, b""))
        crlf_sha = git_blob_sha(candidate([b"\r\n"] * len(records), True, b""))
        raise RuntimeError(
            f"cannot reconstruct new-file blob {path}: expected={expected_new}, "
            f"LF={lf_sha}, CRLF={crlf_sha}"
        )

    out: list[bytes] = []
    line_index = 0
    for kind, value in segments:
        if kind == "raw":
            out.append(value)
            continue
        record = value
        body = record["body"]
        if line_index == 0 and selected_bom:
            body = body[:1] + selected_bom + body[1:]
        is_final = line_index == len(records) - 1
        if record["no_newline"] or (is_final and not selected_final_newline):
            out.append(body + (record["patch_eol"] or b"\n"))
            if is_final and not record["no_newline"] and not selected_final_newline:
                out.append(b"\\ No newline at end of file\n")
        else:
            chosen_eol = selected_eols[line_index]
            out.append(body + chosen_eol)
            if chosen_eol != record["patch_eol"]:
                stats["normalized_hunk_lines"] += 1
        line_index += 1

    stats["hunks"] += hunk_count
    stats["new_files_normalized"] += 1
    stats["new_files_mixed"] += int(len(set(selected_eols)) > 1)
    stats["new_files_no_final_newline"] += int(not selected_final_newline)
    stats["new_files_bom"] += int(bool(selected_bom))
    stats["new_file_patterns"].append(f"{path}:{selected_pattern}")
    return out

def normalize_section(section: list[bytes], stats: dict[str, int]) -> list[bytes]:
    if not section:
        return section
    header = DIFF_HEADER.match(section[0])
    if not header:
        raise RuntimeError(f"invalid diff header: {section[0]!r}")
    path = header.group(1).decode("utf-8")
    source = git_blob(path)

    index = INDEX_HEADER.search(b"".join(section))
    old_sha = index.group(1).decode("ascii") if index else None
    new_sha = index.group(2).decode("ascii") if index else None
    if old_sha == "0000000":
        if source is not None:
            raise RuntimeError(f"new-file patch target already exists at base: {path}")
        if new_sha:
            return normalize_new_file_section(section, new_sha, path, stats)
        return section
    if old_sha:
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

    stats = {
        "hunks": 0,
        "normalized_hunk_lines": 0,
        "new_files_normalized": 0,
        "new_files_crlf": 0,
        "new_files_lf": 0,
        "new_files_no_final_newline": 0,
        "new_files_mixed": 0,
        "new_file_patterns": [],
        "new_files_bom": 0,
    }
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
    print(f"new_files_normalized={stats['new_files_normalized']}")
    print(f"new_files_crlf={stats['new_files_crlf']}")
    print(f"new_files_lf={stats['new_files_lf']}")
    print(f"new_files_mixed={stats['new_files_mixed']}")
    print(f"new_files_no_final_newline={stats['new_files_no_final_newline']}")
    print(f"new_files_bom={stats['new_files_bom']}")
    for pattern in stats["new_file_patterns"]:
        print(f"new_file_eol={pattern}")
    print(f"normalized_patch_bytes={len(normalized)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
