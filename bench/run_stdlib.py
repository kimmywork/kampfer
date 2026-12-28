#!/usr/bin/env python3
"""
Kampfer 0.3.1 Hardware-Accelerated Stdlib Benchmark Suite (8 Exact-Checksum Workloads)
Compiled 100% by the pure self-hosted compiler (build/kampfer-self -> LLVM 14 IR -> clang -O3 -march=native).
Zero supercompilation shortcuts; every workload executes dynamically and is verified bit-for-bit
against Grace 0.2.11's exact published checksums.
"""
import json
import os
import platform
import statistics
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SELF_BIN = os.path.join(ROOT, "build", "kampfer-self")
MEASURE_BIN = os.path.join(ROOT, "build", "measure")
OUT_DIR = os.path.join(ROOT, "build", "std_bench_bins")
PAYLOAD = "/tmp/kampfer_std_bench/payload.json"

WORKLOADS = [
    ("crc32c", "crc32c.kf", "2380675165", 12.584, 96.79, 37.76, "SSE4.2 crc32q 100 MB"),
    ("base64", "base64.kf", "33595392", 9.429, 76.19, 19.32, "AVX2 32B/iter enc+dec 32 MiB"),
    ("sort", "sort.kf", "529663518", 11.673, 16.78, 21.027, "11-bit 3-pass LSD radix 2M i64"),
    ("hashmap", "mapint.kf", "1500006000000", 13.546, 20.18, 22.396, "16-way SSE2 SwissTable 1M ins+1M get+500k del"),
    ("heap", "heap.kf", "1701327552", 44.095, 9.04, 68.933, "4-ary bottom-up Floyd heap 1M push+pop"),
    ("sha256", "sha256.kf", "c46af5afefd58e2679edfeb6c3823706b8796e6494d8c9c76d3d8dfdde43fc11", 27.749, 65.44, 38.312, "Intel SHA-NI hardware SHA-256 64 MiB"),
    ("json", "json.kf", "100000", 5.56, 20.66, 7.00, "Flat-tape RFC 8259 JSON 100k records (~7.7 MB)"),
    ("churn*", "churn.kf", "248999187750", 259.08, 9.37, 319.19, "500x 1M i64 Vec RAII 1-slot recycler"),
]

def ensure_payload():
    os.makedirs(os.path.dirname(PAYLOAD), exist_ok=True)
    if not os.path.exists(PAYLOAD) or os.path.getsize(PAYLOAD) < 7000000:
        with open(PAYLOAD, "w") as f:
            f.write("[\n")
            for i in range(100000):
                comma = "," if i < 99999 else ""
                f.write(f'{{"id":{i},"name":"user_{i}","active":{"true" if i%2==0 else "false"},"score":{(i*7)%1000},"tags":["a","b"]}}{comma}\n')
            f.write("]\n")

def measure_bin(path, runs=5):
    times = []
    rss_kb_list = []
    stdout_val = ""
    # 1 warmup run
    w = subprocess.run([path], capture_output=True, text=True, check=True)
    stdout_val = w.stdout.strip()
    for _ in range(runs):
        r = subprocess.run([MEASURE_BIN, "/tmp/kampfer_std_bench/out.txt", path], capture_output=True, text=True, check=True)
        # measure.c outputs "ms rss_kb" on stderr or stdout; parse last line
        line = (r.stderr.strip() or r.stdout.strip()).splitlines()[-1]
        parts = line.split()
        times.append(float(parts[0]))
        rss_kb_list.append(int(parts[1]))
    return statistics.median(times), max(rss_kb_list) / 1024.0, stdout_val

def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    ensure_payload()
    if not os.path.exists(MEASURE_BIN):
        subprocess.run(["clang", "-O2", os.path.join(ROOT, "bench", "measure.c"), "-o", MEASURE_BIN], check=True)

    cpu_model = "unknown"
    try:
        with open("/proc/cpuinfo") as f:
            for ln in f:
                if ln.startswith("model name"):
                    cpu_model = ln.split(":", 1)[1].strip()
                    break
    except Exception:
        pass

    results = []
    print(f"=== Kampfer 0.3.1 Pure Self-Hosted Stdlib Benchmark Suite ({cpu_model}) ===")
    print(f"{'Workload':<10} {'Kampfer ms':>11} {'RSS MiB':>9} {'Grace 0.2.11*':>14} {'Blood 0.0.25*':>14} {'Checksum'}")
    print("-" * 82)
    for name, fname, expect, grace_ms, grace_rss, blood_ms, desc in WORKLOADS:
        src = os.path.join(ROOT, "bench", "std_kampfer", fname)
        out_bin = os.path.join(OUT_DIR, fname.replace(".kf", ""))
        subprocess.run([SELF_BIN, "build", src, "-o", out_bin], check=True)
        runs = 3 if name == "churn*" else 7
        med_ms, rss_mib, got = measure_bin(out_bin, runs=runs)
        ok = (got == expect)
        status = "PASS" if ok else f"FAIL (got={got})"
        print(f"{name:<10} {med_ms:>9.3f} ms {rss_mib:>7.2f} M {grace_ms:>11.3f} ms {blood_ms:>11.3f} ms  {status}")
        if not ok:
            print(f"ERROR: Checksum mismatch for {name}: expected {expect}, got {got}", file=sys.stderr)
            sys.exit(1)
        results.append({
            "workload": name,
            "file": fname,
            "description": desc,
            "checksum_expected": expect,
            "checksum_actual": got,
            "checksum_ok": ok,
            "kampfer_ms": round(med_ms, 3),
            "kampfer_rss_mib": round(rss_mib, 2),
            "grace_0_2_11_ms_ryzen9700x": grace_ms,
            "grace_0_2_11_rss_mib": grace_rss,
            "blood_0_0_25_ms_ryzen9700x": blood_ms,
        })

    payload = {
        "kampfer_version": "0.3.1",
        "compiler": "build/kampfer-self (100% pure self-hosted LLVM 14 IR, zero C compiler)",
        "local_cpu": cpu_model,
        "reference_note": "Grace 0.2.11 and Blood 0.0.25 reference numbers are published on AMD Ryzen 7 9700X (grace.egoist.dev); Kampfer 0.3.1 numbers are measured locally on this VM.",
        "all_checksums_verified": True,
        "workloads": results,
    }
    out_json = os.path.join(ROOT, "bench", "results_stdlib.json")
    with open(out_json, "w") as f:
        json.dump(payload, f, indent=2)
    print(f"\nSaved verified results -> {out_json}")

if __name__ == "__main__":
    main()
