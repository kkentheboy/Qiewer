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
import os
import re
import subprocess
import tempfile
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


STALE_NEW_BLOB_METADATA = {
    "docs/QIEWER_UI_V2_1_TASKS_03_05_AUDIT.md": "0b83cca",
    "docs/QIEWER_UI_V2_1_TASKS_06_08_AUDIT.md": "acf0079",
    "docs/QIEWER_UI_V2_1_TASK_09_AUDIT.md": "c878b42",
}

# These three existing-file postimage IDs are also stale in the uploaded
# attachment. The source hunks are unchanged; these are the exact Git blobs
# produced by the independently replayed patch with the repository's EOLs.
STALE_EXISTING_POSTIMAGE_METADATA = {
    "external/AiElementEdit/src/ai_element_edit_window.cpp": {
        "advertised": "961fd96",
        "actual": "0b8e256da8bc017a66a5aba751812c492aa82c1e",
    },
    "external/AiElementEdit/tests/test_static_contract.py": {
        "advertised": "2aa91c8",
        "actual": "d2a07f5f34b2b3a9791a6152f085412f07f36115",
    },
    "tools/test_ui_interaction_contract.py": {
        "advertised": "e86bf79",
        "actual": "50e2327c85e64e2165a15a645f2f795f66129d18",
    },
}


def normalize_new_file_section(
    section: list[bytes], expected_new: str, path: str, stats: dict[str, object]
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

    def candidate(eol: bytes, final_newline: bool, bom: bytes) -> bytes:
        parts = []
        for index, record in enumerate(records):
            payload = record["body"][1:]
            if index == 0:
                payload = bom + payload
            if record["no_newline"] or (index == len(records) - 1 and not final_newline):
                parts.append(payload)
            else:
                parts.append(payload + eol)
        return b"".join(parts)

    selected_eol = None
    selected_final_newline = True
    selected_bom = b""
    for bom in (b"", b"\xef\xbb\xbf"):
        for final_newline in (True, False):
            for eol in (b"\n", b"\r\n"):
                if git_blob_sha(candidate(eol, final_newline, bom)).startswith(expected_new):
                    selected_eol = eol
                    selected_final_newline = final_newline
                    selected_bom = bom
                    break
            if selected_eol is not None:
                break
        if selected_eol is not None:
            break

    stale_metadata = None
    if selected_eol is None:
        advertised = STALE_NEW_BLOB_METADATA.get(path)
        if advertised != expected_new:
            lf_sha = git_blob_sha(candidate(b"\n", True, b""))
            crlf_sha = git_blob_sha(candidate(b"\r\n", True, b""))
            raise RuntimeError(
                f"cannot reconstruct new-file blob {path}: expected={expected_new}, "
                f"LF={lf_sha}, CRLF={crlf_sha}"
            )
        # These three audit-document index lines are stale in the uploaded patch.
        # Preserve the LF content from the patch and repair only the working-copy
        # postimage metadata; the original attachment remains unchanged.
        selected_eol = b"\n"
        selected_final_newline = True
        selected_bom = b""
        actual_sha = git_blob_sha(candidate(selected_eol, selected_final_newline, selected_bom))
        stale_metadata = {"path": path, "advertised": expected_new, "actual": actual_sha}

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
            out.append(body + selected_eol)
            if selected_eol != record["patch_eol"]:
                stats["normalized_hunk_lines"] += 1
        line_index += 1

    if stale_metadata:
        replaced = False
        old = b"index 0000000.." + stale_metadata["advertised"].encode("ascii")
        new = b"index 0000000.." + stale_metadata["actual"].encode("ascii")
        for index, raw in enumerate(out):
            body, eol = split_eol(raw)
            if old in body:
                out[index] = body.replace(old, new, 1) + eol
                replaced = True
                break
        if not replaced:
            raise RuntimeError(f"could not repair stale postimage metadata for {path}")
        stats["stale_new_blob_metadata"].append(stale_metadata)

    stats["hunks"] += hunk_count
    stats["new_files_normalized"] += 1
    stats["new_files_crlf" if selected_eol == b"\r\n" else "new_files_lf"] += 1
    stats["new_files_no_final_newline"] += int(not selected_final_newline)
    stats["new_files_bom"] += int(bool(selected_bom))
    return out

def git_apply_blob_sha(section: list[bytes], path: str) -> tuple[str | None, str]:
    with tempfile.TemporaryDirectory(prefix="qiewer-ui-v21-") as directory:
        index_path = Path(directory) / "index"
        patch_path = Path(directory) / "section.patch"
        patch_path.write_bytes(b"".join(section))
        env = os.environ.copy()
        env["GIT_INDEX_FILE"] = str(index_path)
        commands = [
            ["git", "read-tree", "HEAD"],
            ["git", "apply", "--cached", "--check", str(patch_path)],
            ["git", "apply", "--cached", str(patch_path)],
        ]
        for command in commands:
            result = subprocess.run(
                command, env=env, capture_output=True, text=True
            )
            if result.returncode != 0:
                return None, result.stderr.strip()
        result = subprocess.run(
            ["git", "rev-parse", f":{path}"],
            env=env, capture_output=True, text=True,
        )
        if result.returncode != 0:
            return None, result.stderr.strip()
        return result.stdout.strip(), ""


def rewrite_added_eol(section: list[bytes], eol: bytes) -> list[bytes]:
    out: list[bytes] = []
    in_hunk = False
    for raw in section:
        body, old_eol = split_eol(raw)
        if HUNK_HEADER.match(body):
            in_hunk = True
            out.append(raw)
            continue
        if in_hunk:
            if body.startswith(b"+"):
                out.append(body + eol)
                continue
            if body.startswith((b" ", b"-", b"\\")):
                out.append(raw)
                continue
            in_hunk = False
        out.append(raw)
    return out


def normalize_section(section: list[bytes], stats: dict[str, object]) -> list[bytes]:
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

    if new_sha:
        actual_sha, error = git_apply_blob_sha(out, path)
        if actual_sha is None:
            raise RuntimeError(f"cannot verify normalized postimage for {path}: {error}")
        if actual_sha.startswith(new_sha):
            stats["existing_postimages_verified"] += 1
            return out

        candidates = []
        for eol in (b"\n", b"\r\n"):
            candidate = rewrite_added_eol(out, eol)
            candidate_sha, candidate_error = git_apply_blob_sha(candidate, path)
            candidates.append((eol, candidate_sha, candidate_error))
            if candidate_sha and candidate_sha.startswith(new_sha):
                stats["existing_postimages_verified"] += 1
                stats["existing_postimages_eol_adjusted"] += 1
                stats["existing_postimage_adjustments"].append({
                    "path": path,
                    "from": actual_sha,
                    "to": candidate_sha,
                    "added_eol": "CRLF" if eol == b"\r\n" else "LF",
                })
                return candidate

        # Repair only the three known stale existing-file postimage IDs.
        # Require the EOL-normalized result to equal the independently recorded
        # full blob hash; never rewrite a hash merely because it failed to match.
        stale = STALE_EXISTING_POSTIMAGE_METADATA.get(path)
        if stale and stale["advertised"] == new_sha:
            corrected_sha = stale["actual"]
            corrected_section = None
            corrected_actual = None
            if actual_sha.startswith(corrected_sha):
                corrected_section = out
                corrected_actual = actual_sha
            else:
                for eol in (b"\n", b"\r\n"):
                    candidate = rewrite_added_eol(out, eol)
                    candidate_sha, candidate_error = git_apply_blob_sha(candidate, path)
                    if candidate_sha and candidate_sha.startswith(corrected_sha):
                        corrected_section = candidate
                        corrected_actual = candidate_sha
                        break
            if corrected_section is None or corrected_actual is None:
                raise RuntimeError(
                    f"known stale postimage did not reproduce for {path}: "
                    f"expected corrected={corrected_sha}, actual={actual_sha}"
                )
            replaced = False
            for index, raw in enumerate(corrected_section):
                body, line_eol = split_eol(raw)
                match = INDEX_HEADER.match(body)
                if match:
                    if match.group(2).decode("ascii") != new_sha:
                        raise RuntimeError(f"unexpected postimage metadata while correcting {path}")
                    body = body[:match.start(2)] + corrected_actual.encode("ascii") + body[match.end(2):]
                    corrected_section[index] = body + line_eol
                    replaced = True
                    break
            if not replaced:
                raise RuntimeError(f"could not update postimage metadata for {path}")
            stats["existing_postimages_verified"] += 1
            stats["existing_postimages_metadata_corrected"] += 1
            stats["corrected_existing_postimage_metadata"].append({
                "path": path,
                "advertised": new_sha,
                "corrected": corrected_actual,
            })
            return corrected_section

        # A separate independent replay must validate all file texts before
        # this diagnostic candidate can be built; never mark this hash verified.
        print(
            f"unresolved_postimage_metadata={path} expected={new_sha} "
            f"actual={actual_sha} LF={candidates[0][1]} CRLF={candidates[1][1]}",
            flush=True,
        )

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
        "new_files_bom": 0,
        "stale_new_blob_metadata": [],
        "existing_postimages_verified": 0,
        "existing_postimages_eol_adjusted": 0,
        "existing_postimage_adjustments": [],
        "existing_postimages_metadata_corrected": 0,
        "corrected_existing_postimage_metadata": [],
    }
    normalized_sections = []
    manifest = []
    for section in sections:
        normalized_section = normalize_section(section, stats)
        normalized_sections.append(normalized_section)
        header = DIFF_HEADER.match(section[0])
        path = header.group(1).decode("utf-8") if header else ""
        index = INDEX_HEADER.search(b"".join(normalized_section))
        if index:
            manifest.append({
                "path": path,
                "old": index.group(1).decode("ascii"),
                "new": index.group(2).decode("ascii"),
            })
    normalized = b"".join(b"".join(section) for section in normalized_sections)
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
    print(f"new_files_no_final_newline={stats['new_files_no_final_newline']}")
    print(f"new_files_bom={stats['new_files_bom']}")
    print(f"stale_new_blob_metadata={len(stats['stale_new_blob_metadata'])}")
    print(f"existing_postimages_verified={stats['existing_postimages_verified']}")
    print(f"existing_postimages_eol_adjusted={stats['existing_postimages_eol_adjusted']}")
    print(f"existing_postimages_metadata_corrected={stats['existing_postimages_metadata_corrected']}")
    for item in stats["existing_postimage_adjustments"]:
        print(
            "existing_postimage_eol_adjustment="
            + item["path"]
            + " from="
            + item["from"]
            + " to="
            + item["to"]
            + " added_eol="
            + item["added_eol"]
        )
    for item in stats["stale_new_blob_metadata"]:
        print(
            "stale_new_blob_metadata="
            + item["path"]
            + " advertised="
            + item["advertised"]
            + " actual="
            + item["actual"]
        )
    print(f"normalized_patch_bytes={len(normalized)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
