#!/usr/bin/env python3
"""Summarize RAW foreground-preview timing from Qiewer.log.

This tool is evidence-only. It never edits product tuning. It groups worker-fallback
samples by RAW extension and, when source megapixels are supplied, by the R3
24/45/80/120MP buckets. The recommendation is a bounded test candidate, not an
automatic production setting.
"""

from __future__ import annotations

import argparse
import csv
import json
import math
import re
import statistics
from collections import defaultdict
from dataclasses import dataclass, asdict
from pathlib import Path

RAW_LINE = re.compile(r"\[RAW_FG\].*?decode end (?P<body>.*)$")
FIELD = re.compile(r"([A-Za-z][A-Za-z0-9_]*)=([^ ]+)")


@dataclass
class Sample:
    path: str
    extension: str
    file_bytes: int
    edge: int
    chosen_timeout_ms: int
    elapsed_ms: int
    process_create_ms: int
    worker_wait_ms: int
    output_read_ms: int
    worker_total_ms: int
    timed_out: bool
    cancelled: bool
    embedded: bool
    persistent_cache_hit: bool
    hr: int
    megapixels: float | None = None

    @property
    def worker_fallback(self) -> bool:
        return not self.embedded and not self.persistent_cache_hit

    @property
    def mp_bucket(self) -> str:
        if self.megapixels is None:
            return "unknown-mp"
        mp = self.megapixels
        if mp < 24:
            return "<24MP"
        if mp < 45:
            return "24-45MP"
        if mp < 80:
            return "45-80MP"
        if mp < 120:
            return "80-120MP"
        return "120MP+"


def parse_int(fields: dict[str, str], name: str, default: int = 0) -> int:
    try:
        return int(fields.get(name, str(default)), 0)
    except ValueError:
        return default


def load_dimensions(path: Path | None) -> dict[str, float]:
    if path is None:
        return {}
    result: dict[str, float] = {}
    with path.open("r", encoding="utf-8-sig", newline="") as handle:
        reader = csv.DictReader(handle)
        required = {"path", "megapixels"}
        if not reader.fieldnames or not required.issubset(reader.fieldnames):
            raise SystemExit("dimensions CSV requires columns: path,megapixels")
        for row in reader:
            try:
                result[str(Path(row["path"]).resolve()).lower()] = float(row["megapixels"])
            except (ValueError, OSError):
                continue
    return result


def parse_samples(log_path: Path, dimensions: dict[str, float]) -> list[Sample]:
    samples: list[Sample] = []
    for raw_line in log_path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        match = RAW_LINE.search(raw_line)
        if not match:
            continue
        body = match.group("body")
        path_marker = body.find(" path=")
        if path_marker < 0:
            continue
        field_text = body[:path_marker]
        source_path = body[path_marker + len(" path="):].strip()
        fields = {key: value for key, value in FIELD.findall(field_text)}
        ext = Path(source_path).suffix.lower()
        try:
            resolved = str(Path(source_path).resolve()).lower()
        except OSError:
            resolved = source_path.lower()
        samples.append(Sample(
            path=source_path,
            extension=ext,
            file_bytes=parse_int(fields, "fileBytes"),
            edge=parse_int(fields, "edge"),
            chosen_timeout_ms=parse_int(fields, "chosenTimeoutMs"),
            elapsed_ms=parse_int(fields, "elapsedMs"),
            process_create_ms=parse_int(fields, "processCreateMs"),
            worker_wait_ms=parse_int(fields, "workerWaitMs"),
            output_read_ms=parse_int(fields, "outputReadMs"),
            worker_total_ms=parse_int(fields, "workerTotalMs"),
            timed_out=bool(parse_int(fields, "timeout")),
            cancelled=bool(parse_int(fields, "cancelled")),
            embedded=bool(parse_int(fields, "embedded")),
            persistent_cache_hit=bool(parse_int(fields, "persistentCacheHit")),
            hr=parse_int(fields, "hr"),
            megapixels=dimensions.get(resolved),
        ))
    return samples


def percentile(values: list[int], p: float) -> float:
    if not values:
        return 0.0
    ordered = sorted(values)
    if len(ordered) == 1:
        return float(ordered[0])
    rank = (len(ordered) - 1) * p
    lo = math.floor(rank)
    hi = math.ceil(rank)
    if lo == hi:
        return float(ordered[lo])
    weight = rank - lo
    return ordered[lo] * (1.0 - weight) + ordered[hi] * weight


def candidate_timeout(p95_ms: float) -> int:
    # R3 starting point only: bounded p95 * safety factor + process allowance.
    return int(max(3200, min(8000, math.ceil(p95_ms * 1.25 + 250))))


def group_summary(samples: list[Sample], key: str) -> list[dict]:
    groups: dict[str, list[Sample]] = defaultdict(list)
    for sample in samples:
        if key == "extension":
            label = sample.extension or "<none>"
        elif key == "mp_bucket":
            label = sample.mp_bucket
        else:
            label = "all"
        groups[label].append(sample)

    rows: list[dict] = []
    for label, group in sorted(groups.items()):
        eligible = [s for s in group if s.worker_fallback and not s.cancelled]
        completed = [s for s in eligible if not s.timed_out and s.worker_total_ms > 0]
        waits = [s.worker_wait_ms for s in completed if s.worker_wait_ms > 0]
        totals = [s.worker_total_ms for s in completed if s.worker_total_ms > 0]
        p95 = percentile(totals, 0.95)
        rows.append({
            "group": label,
            "samples": len(group),
            "worker_fallback_samples": len(eligible),
            "completed_worker_samples": len(completed),
            "timeouts": sum(1 for s in eligible if s.timed_out),
            "p50_worker_total_ms": round(percentile(totals, 0.50), 1),
            "p95_worker_total_ms": round(p95, 1),
            "p95_worker_wait_ms": round(percentile(waits, 0.95), 1),
            "max_worker_total_ms": max(totals, default=0),
            "candidate_timeout_ms": candidate_timeout(p95) if completed else None,
        })
    return rows


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("log", type=Path, help="Qiewer.log path")
    parser.add_argument("--dimensions-csv", type=Path, default=None,
                        help="optional CSV with path,megapixels columns")
    parser.add_argument("--json-out", type=Path, default=None)
    parser.add_argument("--csv-out", type=Path, default=None)
    args = parser.parse_args()

    dimensions = load_dimensions(args.dimensions_csv)
    samples = parse_samples(args.log, dimensions)
    foreground = [s for s in samples if s.worker_fallback]
    report = {
        "log": str(args.log),
        "raw_fg_records": len(samples),
        "worker_fallback_records": len(foreground),
        "embedded_records": sum(1 for s in samples if s.embedded),
        "persistent_cache_records": sum(1 for s in samples if s.persistent_cache_hit),
        "cancelled_records": sum(1 for s in samples if s.cancelled),
        "timeout_records": sum(1 for s in foreground if s.timed_out),
        "dimension_coverage_records": sum(1 for s in samples if s.megapixels is not None),
        "by_extension": group_summary(samples, "extension"),
        "by_mp_bucket": group_summary(samples, "mp_bucket"),
        "all": group_summary(samples, "all"),
        "candidate_formula": "clamp(ceil(p95_worker_total_ms*1.25+250), 3200, 8000)",
        "warning": "Candidate timeout is evidence output only; do not change product tuning without corpus coverage.",
    }

    print(json.dumps(report, ensure_ascii=False, indent=2))
    if args.json_out:
        args.json_out.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    if args.csv_out:
        rows = [dict(group_by="extension", **row) for row in report["by_extension"]]
        rows += [dict(group_by="mp_bucket", **row) for row in report["by_mp_bucket"]]
        rows += [dict(group_by="all", **row) for row in report["all"]]
        with args.csv_out.open("w", encoding="utf-8-sig", newline="") as handle:
            writer = csv.DictWriter(handle, fieldnames=list(rows[0].keys()) if rows else ["group_by", "group"])
            writer.writeheader()
            writer.writerows(rows)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
