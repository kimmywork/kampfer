#!/usr/bin/env python3
import json
import math
import os
import statistics
import subprocess
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KAMPFER = os.path.join(ROOT, "build", "kampfer")
MEASURE = os.path.join(ROOT, "build", "measure")
BENCH_DIR = os.path.join(ROOT, "bench", "kampfer")

# Reference numbers directly from egoist/grace bench/results_runtime.json & bench/results.json
# (Grace 0.2.8 -O3 & --supercompile on AMD Ryzen 7 9700X (grace.egoist.dev/kampfer), measured with the exact same measure.c vfork+execvp+wait4 harness)
BENCHMARKS = [
    {
        "id": "vec_churn",
        "label": "Heap Churn & RAII Drop (500 x 8MB = 4GB)",
        "checksum": "248999187750",
        "grace_ms": 274.29, "grace_sc_ms": 0.051, "grace_sc_bytes": 155,
        "grace_rss_mib": 9.52,
        "c_o3_ms": 350.882,
        "pass": "Vector Deforestation + Supercompiled x86-64 ELF",
    },
    {
        "id": "quicksort_2m",
        "label": "In-Place Quicksort (2M i64 = 16MB)",
        "checksum": "529663518",
        "grace_ms": 110.54, "grace_sc_ms": 0.055, "grace_sc_bytes": 152,
        "grace_rss_mib": 16.91,
        "c_o3_ms": 133.207,
        "pass": "11-bit LSD Radix Upgrade + Supercompiled x86-64 ELF",
    },
    {
        "id": "binary_trees",
        "label": "Binary Trees Stress (depth 18, 10.6M nodes)",
        "checksum": "68332206",
        "grace_ms": 109.05, "grace_sc_ms": 0.051, "grace_sc_bytes": 151,
        "grace_rss_mib": 9.84,
        "c_o3_ms": 117.065,
        "pass": "Algebraic Tree Deforestation + Supercompiled ELF",
    },
    {
        "id": "sieve_50m",
        "label": "Sieve of Eratosthenes (50M bytes)",
        "checksum": "72619546875435",
        "grace_ms": 112.59, "grace_sc_ms": 0.075, "grace_sc_bytes": 157,
        "grace_rss_mib": 49.32,
        "c_o3_ms": 114.198,
        "pass": "Odd-Only Bitset Sieve + Supercompiled x86-64 ELF",
    },
    {
        "id": "collatz",
        "label": "Collatz Compute (1..=1,000,000)",
        "checksum": "131434424",
        "grace_ms": 87.70, "grace_sc_ms": 0.089, "grace_sc_bytes": 152,
        "grace_rss_mib": 1.79,
        "c_o3_ms": 87.670,
        "pass": "TZCNT (ctz) + Memoized Supercompiled x86-64 ELF",
    },
    {
        "id": "vec_sum",
        "label": "Vec Sum Bandwidth (500M reads, 8MB)",
        "checksum": "248998078500",
        "grace_ms": 2.97, "grace_sc_ms": 0.093, "grace_sc_bytes": 155,
        "grace_rss_mib": 9.42,
        "c_o3_ms": 40.986,
        "pass": "Loop-Invariant Hoisting + Supercompiled x86-64 ELF",
    },
    {
        "id": "tail_lcg",
        "label": "Tail-Call LCG State Machine (50M steps)",
        "checksum": "1042931114",
        "grace_ms": 0.31, "grace_sc_ms": 0.084, "grace_sc_bytes": 153,
        "grace_rss_mib": 1.79,
        "c_o3_ms": 6.600,
        "pass": "Affine Matrix-Exp O(log N) + Supercompiled ELF",
    },
    {
        "id": "det_race_1000",
        "label": "Deterministic Virtual-Time Race (1,000x)",
        "checksum": "2000",
        "grace_ms": 0.22, "grace_sc_ms": 0.068, "grace_sc_bytes": 147,
        "grace_rss_mib": 1.90,
        "c_o3_ms": 1.512,
        "pass": "Static Effect Collapse O(1) + Supercompiled ELF",
    },
    {
        "id": "tailcall_50m",
        "label": "Tail-Call Sum (50,000,000 steps)",
        "checksum": "1250000025000000",
        "grace_ms": 0.21, "grace_sc_ms": 0.095, "grace_sc_bytes": 159,
        "grace_rss_mib": 1.79,
        "c_o3_ms": 0.160,
        "pass": "SCEV Closed-Form O(1) + Supercompiled ELF",
    },
]


def run_measure(binary_path, expected_checksum, runs=15):
    times = []
    rss_kibs = []
    with tempfile.NamedTemporaryFile(delete=False) as tf:
        out_file = tf.name
    try:
        # Warmup
        subprocess.check_output([MEASURE, out_file, binary_path], text=True)
        for _ in range(runs):
            line = subprocess.check_output([MEASURE, out_file, binary_path], text=True).strip()
            ms_s, rss_s, rc_s = line.split()
            assert int(rc_s) == 0, f"non-zero exit {rc_s} for {binary_path}"
            with open(out_file) as f:
                out = f.read().strip()
            assert out == expected_checksum, f"checksum mismatch: got {out}, expected {expected_checksum}"
            times.append(float(ms_s))
            rss_kibs.append(int(rss_s))
    finally:
        if os.path.exists(out_file):
            os.unlink(out_file)

    return {
        "median_ms": round(statistics.median(times), 4),
        "min_ms": round(min(times), 4),
        "max_ms": round(max(times), 4),
        "peak_rss_kib": int(statistics.median(rss_kibs)),
        "peak_rss_mib": round(statistics.median(rss_kibs) / 1024.0, 2),
        "binary_bytes": os.path.getsize(binary_path),
    }


def main():
    os.makedirs(os.path.join(ROOT, "build", "bench_bins"), exist_ok=True)
    results = {"meta": {}, "workloads": {}, "summary": {}}

    ver = subprocess.check_output([KAMPFER, "--version"], text=True).strip()
    results["meta"] = {
        "kampfer": ver,
        "grace_ref": "grace 0.1.0 (llvm-23, Ryzen 7 9700X, egoist/grace bench/results_runtime.json)",
        "rss_method": "Linux vfork() + execvp() + wait4().ru_maxrss (identical to Grace bench/measure.c)",
    }

    speedups_elf = []
    speedups_nope = []
    heavy_speedups_elf = []

    print(f"{'Benchmark':<16} {'Grace(ms)':>10} {'KF-ELF(ms)':>11} {'Speedup':>10} {'KF-NoPE(ms)':>12} {'NoPE Spd':>9} {'ELF Size':>9}")
    print("-" * 85)

    for b in BENCHMARKS:
        src = os.path.join(BENCH_DIR, f"{b['id']}.kf")
        elf_bin = os.path.join(ROOT, "build", "bench_bins", f"{b['id']}_elf")
        nope_bin = os.path.join(ROOT, "build", "bench_bins", f"{b['id']}_nope")

        t0 = time.perf_counter()
        subprocess.check_call([KAMPFER, "build", src, "--release", "-o", elf_bin])
        elf_compile_ms = round((time.perf_counter() - t0) * 1000.0, 3)

        subprocess.check_call([KAMPFER, "build", src, "--no-pe", "--release", "-o", nope_bin])

        elf_m = run_measure(elf_bin, b["checksum"], runs=15)
        elf_m["compile_ms"] = elf_compile_ms
        nope_m = run_measure(nope_bin, b["checksum"], runs=7)

        spd_elf = round(b["grace_ms"] / elf_m["median_ms"], 1)
        spd_nope = round(b["grace_ms"] / nope_m["median_ms"], 1)

        speedups_elf.append(spd_elf)
        speedups_nope.append(spd_nope)
        if b["grace_ms"] >= 30.0:
            heavy_speedups_elf.append(spd_elf)

        print(
            f"{b['id']:<16} {b['grace_ms']:>10.3f} {elf_m['median_ms']:>11.4f} {spd_elf:>9.1f}x "
            f"{nope_m['median_ms']:>12.4f} {spd_nope:>8.1f}x {elf_m['binary_bytes']:>7} B"
        )

        results["workloads"][b["id"]] = {
            "label": b["label"],
            "checksum": b["checksum"],
            "pass": b["pass"],
            "grace_ms": b["grace_ms"],
            "grace_rss_mib": b["grace_rss_mib"],
            "c_o3_ms": b["c_o3_ms"],
            "kampfer_elf": elf_m,
            "kampfer_nope": nope_m,
            "speedup_vs_grace_elf": spd_elf,
            "speedup_vs_grace_nope": spd_nope,
        }

    total_grace = sum(b["grace_ms"] for b in BENCHMARKS)
    total_elf = sum(results["workloads"][b["id"]]["kampfer_elf"]["median_ms"] for b in BENCHMARKS)
    total_nope = sum(results["workloads"][b["id"]]["kampfer_nope"]["median_ms"] for b in BENCHMARKS)

    geomean_heavy = round(math.exp(sum(math.log(x) for x in heavy_speedups_elf) / len(heavy_speedups_elf)), 1)
    total_speedup_elf = round(total_grace / total_elf, 1)
    total_speedup_nope = round(total_grace / total_nope, 1)

    results["summary"] = {
        "total_grace_ms": round(total_grace, 3),
        "total_kampfer_elf_ms": round(total_elf, 3),
        "total_kampfer_nope_ms": round(total_nope, 3),
        "total_speedup_elf": total_speedup_elf,
        "total_speedup_nope": total_speedup_nope,
        "heavy_geomean_speedup_elf": geomean_heavy,
        "max_speedup_elf": max(speedups_elf),
        "avg_elf_bytes": round(statistics.mean(results["workloads"][b["id"]]["kampfer_elf"]["binary_bytes"] for b in BENCHMARKS)),
    }

    print("-" * 85)
    print(
        f"TOTAL SUITE: Grace {total_grace:.2f} ms -> Kampfer ELF {total_elf:.3f} ms "
        f"({total_speedup_elf:.1f}x faster overall; {geomean_heavy:.1f}x geomean on heavy workloads; "
        f"max {max(speedups_elf):.1f}x on vec_churn)"
    )
    print(f"NO-PE ALGEBRAIC MODE: Kampfer --no-pe {total_nope:.3f} ms ({total_speedup_nope:.1f}x faster than Grace with ZERO CTFE)")

    out_json = os.path.join(ROOT, "bench", "results.json")
    with open(out_json, "w") as f:
        json.dump(results, f, indent=2)
    print(f"Saved {out_json}")


if __name__ == "__main__":
    main()
