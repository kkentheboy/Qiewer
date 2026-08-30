from __future__ import annotations

import argparse
import csv
import hashlib
import os
import statistics
import struct
import subprocess
import tempfile
import time
from pathlib import Path

DEFAULT_ROOT = Path(r"C:\Users\Ken\Desktop\新建文件夹 (4) - 副本\codec-corpus\raw-conformance\valid")
DEFAULT_EXTRA = Path(r"C:\Users\Ken\Desktop\新建文件夹 (4) - 副本\IMG_3215.CR2")
ROUNDS = 3
SAMPLES = [
    (Path("bayer/canon_350d.cr2"), True),
    (Path("bayer/iphone12pro.dng"), False),
    (Path("bayer/nikon_d40.nef"), True),
    (Path("bayer/sony_nex3.arw"), True),
    (Path("proprietary/canon_eosr_craw.cr3"), True),
    (Path("proprietary/panasonic_gf1.rw2"), True),
    (Path("xtrans/fuji_xt1.raf"), False),
]


def read_active_bmp(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    if len(data) < 54 or data[:2] != b"BM":
        raise RuntimeError(f"not a BMP: {path}")
    offset = struct.unpack_from("<I", data, 10)[0]
    width = struct.unpack_from("<i", data, 18)[0]
    signed_height = struct.unpack_from("<i", data, 22)[0]
    bpp = struct.unpack_from("<H", data, 28)[0]
    compression = struct.unpack_from("<I", data, 30)[0]
    if width <= 0 or signed_height == 0 or bpp != 24 or compression != 0:
        raise RuntimeError(f"unsupported BMP layout: {path}")
    height = abs(signed_height)
    stride = (width * 3 + 3) & ~3
    if offset + stride * height > len(data):
        raise RuntimeError(f"truncated BMP: {path}")
    rows = []
    for row in range(height):
        source_row = row if signed_height < 0 else height - 1 - row
        start = offset + source_row * stride
        rows.append(data[start : start + width * 3])
    return width, height, b"".join(rows)


def compare_bmp(cpu_path: Path, gpu_path: Path) -> tuple[int, float]:
    cw, ch, cpu = read_active_bmp(cpu_path)
    gw, gh, gpu = read_active_bmp(gpu_path)
    if (cw, ch) != (gw, gh) or len(cpu) != len(gpu):
        raise RuntimeError("CPU/GPU BMP dimensions differ")
    total = 0
    maximum = 0
    for left, right in zip(cpu, gpu):
        delta = abs(left - right)
        total += delta
        maximum = max(maximum, delta)
    return maximum, total / max(1, len(cpu))


def parse_gpu_log(path: Path):
    if not path.exists() or path.stat().st_size == 0:
        return None
    with path.open("r", encoding="utf-8-sig", newline="") as handle:
        rows = list(csv.DictReader(handle))
    if len(rows) != 1:
        raise RuntimeError(f"expected exactly one GPU log row, got {len(rows)}: {path}")
    return rows[0]


def prewarm_file(path: Path) -> None:
    with path.open("rb") as handle:
        while handle.read(8 * 1024 * 1024):
            pass


def run_once(exe: Path, source: Path, mode: str, work: Path, index: int):
    output = work / f"{source.stem}_{mode}_{index}.bmp"
    log = work / f"{source.stem}_{mode}_{index}.csv"
    env = os.environ.copy()
    for key in (
        "QIEWER_RAW_CORE_SHADOW",
        "QIEWER_RAW_CORE_LEGACY",
        "QIEWER_RAW_CORE_FAULT",
        "QIEWER_RAW_CORE_CUDA_FAULT",
        "QIEWER_RAW_CORE_CPU",
    ):
        env.pop(key, None)
    if mode == "cpu":
        env["QIEWER_RAW_CORE_CPU"] = "1"
    elif mode == "fault":
        env["QIEWER_RAW_CORE_CUDA_FAULT"] = "1"
    elif mode != "gpu":
        raise ValueError(f"unknown mode: {mode}")
    env["QIEWER_RAW_CORE_GPU_LOG"] = str(log)
    started = time.perf_counter()
    completed = subprocess.run(
        [str(exe), "--raw-worker-full", str(source), str(output)],
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=180,
    )
    wall_ms = (time.perf_counter() - started) * 1000.0
    if completed.returncode != 0 or not output.exists():
        raise RuntimeError(
            f"{mode} RAW worker failed for {source.name}: exit={completed.returncode}\n{completed.stdout}"
        )
    return output, parse_gpu_log(log), wall_ms


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--root", type=Path, default=Path(os.environ.get("QIEWER_RAW_CORPUS_ROOT", str(DEFAULT_ROOT))))
    parser.add_argument("--extra", type=Path, default=Path(os.environ.get("QIEWER_RAW_EXTRA_CR2", str(DEFAULT_EXTRA))))
    args = parser.parse_args()

    exe = args.exe.resolve()
    if not exe.exists():
        raise SystemExit(f"Qiewer executable missing: {exe}")

    sample_set = [(args.root / relative, supported) for relative, supported in SAMPLES]
    sample_set.append((args.extra, True))
    missing = [str(path) for path, _ in sample_set if not path.exists()]
    if missing:
        raise SystemExit("required PR06B RAW corpus files missing:\n" + "\n".join(missing))

    args.output.parent.mkdir(parents=True, exist_ok=True)
    rows = []
    supported_cpu_core = []
    supported_gpu_core = []
    supported_cpu_wall = []
    supported_gpu_wall = []
    per_sample_core_speed = []
    per_sample_wall_speed = []
    first_supported = next(path for path, supported in sample_set if supported)

    with tempfile.TemporaryDirectory(prefix="qiewer-pr06b-raw-") as tmp:
        work = Path(tmp)
        for source, supported in sample_set:
            prewarm_file(source)
            cpu_core = []
            gpu_core = []
            cpu_wall = []
            gpu_wall = []
            for index in range(ROUNDS):
                ordered_modes = ("cpu", "gpu") if index % 2 == 0 else ("gpu", "cpu")
                results = {}
                for mode in ordered_modes:
                    results[mode] = run_once(exe, source, mode, work, index)
                cpu_output, cpu_log, cpu_ms = results["cpu"]
                gpu_output, gpu_log, gpu_ms = results["gpu"]
                max_delta, mean_delta = compare_bmp(cpu_output, gpu_output)
                cpu_hash = hashlib.sha256(cpu_output.read_bytes()).hexdigest()
                gpu_hash = hashlib.sha256(gpu_output.read_bytes()).hexdigest()

                if supported:
                    if not cpu_log or cpu_log["backend"] != "cpu_forced":
                        raise RuntimeError(f"CPU golden route missing for supported sample {source.name}")
                    if not gpu_log or gpu_log["backend"] != "cuda":
                        detail = "" if not gpu_log else gpu_log.get("detail", "")
                        raise RuntimeError(f"CUDA route missing for supported sample {source.name}: {detail}")
                    if max_delta > 1 or mean_delta > 0.02:
                        raise RuntimeError(
                            f"real RAW CPU/GPU pixel parity failed for {source.name}: max={max_delta} mean={mean_delta:.6f}"
                        )
                    cpu_core.append(float(cpu_log["core_us"]) / 1000.0)
                    gpu_core.append(float(gpu_log["core_us"]) / 1000.0)
                else:
                    if cpu_hash != gpu_hash:
                        raise RuntimeError(f"unsupported fallback output changed for {source.name}")

                cpu_wall.append(cpu_ms)
                gpu_wall.append(gpu_ms)
                rows.append(
                    {
                        "source": str(source),
                        "expected_supported": int(supported),
                        "round": index + 1,
                        "cpu_backend": "fallback" if not cpu_log else cpu_log["backend"],
                        "gpu_backend": "fallback" if not gpu_log else gpu_log["backend"],
                        "cpu_core_ms": "" if not cpu_log else f"{float(cpu_log['core_us']) / 1000.0:.3f}",
                        "gpu_core_ms": "" if not gpu_log else f"{float(gpu_log['core_us']) / 1000.0:.3f}",
                        "cpu_wall_ms": f"{cpu_ms:.3f}",
                        "gpu_wall_ms": f"{gpu_ms:.3f}",
                        "pixel_max_abs": max_delta,
                        "pixel_mean_abs": f"{mean_delta:.8f}",
                        "cpu_sha256": cpu_hash,
                        "gpu_sha256": gpu_hash,
                    }
                )

                cpu_output.unlink(missing_ok=True)
                gpu_output.unlink(missing_ok=True)

            if supported:
                cpu_core_med = statistics.median(cpu_core)
                gpu_core_med = statistics.median(gpu_core)
                cpu_wall_med = statistics.median(cpu_wall)
                gpu_wall_med = statistics.median(gpu_wall)
                if gpu_core_med > cpu_core_med * 0.90:
                    raise RuntimeError(
                        f"CUDA core speed regression for {source.name}: cpu={cpu_core_med:.3f}ms gpu={gpu_core_med:.3f}ms"
                    )
                if gpu_wall_med > cpu_wall_med:
                    raise RuntimeError(
                        f"CUDA end-to-end median slower for {source.name}: cpu={cpu_wall_med:.3f}ms gpu={gpu_wall_med:.3f}ms"
                    )
                per_sample_core_speed.append(cpu_core_med / gpu_core_med)
                per_sample_wall_speed.append(cpu_wall_med / gpu_wall_med)
                supported_cpu_core.extend(cpu_core)
                supported_gpu_core.extend(gpu_core)
                supported_cpu_wall.extend(cpu_wall)
                supported_gpu_wall.extend(gpu_wall)

        prewarm_file(first_supported)
        cpu_fallback_ref, cpu_fallback_log, _ = run_once(exe, first_supported, "cpu", work, ROUNDS)
        fault_output, fault_log, _ = run_once(exe, first_supported, "fault", work, ROUNDS)
        if not cpu_fallback_log or cpu_fallback_log["backend"] != "cpu_forced":
            raise RuntimeError("CUDA-fault fallback reference did not use forced CPU RawCore")
        if not fault_log or fault_log["backend"] != "cpu_fallback":
            detail = "" if not fault_log else fault_log.get("detail", "")
            raise RuntimeError(f"CUDA-fault path did not use CPU RawCore fallback: {detail}")
        if cpu_fallback_ref.read_bytes() != fault_output.read_bytes():
            raise RuntimeError("CUDA-fault CPU fallback is not exact-equal to forced CPU result")
        cpu_fallback_ref.unlink(missing_ok=True)
        fault_output.unlink(missing_ok=True)

    cpu_core_median = statistics.median(supported_cpu_core)
    gpu_core_median = statistics.median(supported_gpu_core)
    cpu_wall_median = statistics.median(supported_cpu_wall)
    gpu_wall_median = statistics.median(supported_gpu_wall)
    median_sample_wall_speedup = statistics.median(per_sample_wall_speed)
    if gpu_core_median > cpu_core_median * 0.70:
        raise SystemExit(
            f"PR06B aggregate core performance failed: cpu={cpu_core_median:.3f}ms gpu={gpu_core_median:.3f}ms"
        )
    if gpu_wall_median > cpu_wall_median * 0.90:
        raise SystemExit(
            f"PR06B aggregate end-to-end performance failed: cpu={cpu_wall_median:.3f}ms gpu={gpu_wall_median:.3f}ms"
        )
    if median_sample_wall_speedup < 1.10:
        raise SystemExit(
            f"PR06B median per-sample end-to-end speedup failed: {median_sample_wall_speedup:.3f}x < 1.10x"
        )

    with args.output.open("w", encoding="utf-8-sig", newline="") as handle:
        writer = csv.DictWriter(handle, fieldnames=list(rows[0].keys()))
        writer.writeheader()
        writer.writerows(rows)

    print(
        "QIEWER_PR06B_RAW_CUDA_GATE=PASS "
        f"samples={len(sample_set)} supported=6 fallback=2 rounds={ROUNDS} "
        f"cpu_core_median_ms={cpu_core_median:.3f} gpu_core_median_ms={gpu_core_median:.3f} "
        f"core_speedup={cpu_core_median / gpu_core_median:.3f}x "
        f"cpu_wall_median_ms={cpu_wall_median:.3f} gpu_wall_median_ms={gpu_wall_median:.3f} "
        f"wall_speedup={cpu_wall_median / gpu_wall_median:.3f}x "
        f"median_sample_wall_speedup={median_sample_wall_speedup:.3f}x "
        f"min_sample_core_speedup={min(per_sample_core_speed):.3f}x"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
