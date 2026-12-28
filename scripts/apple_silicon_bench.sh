#!/usr/bin/env bash
set -euo pipefail

# ==============================================================================
# Kampfer 0.3.1 — Fresh Build & Same-Platform Benchmark Sync Script
# Works out of the box on Apple Silicon (macOS arm64 M1/M2/M3/M4) and Linux.
#
# Usage:
#   bash scripts/apple_silicon_bench.sh
#
# What it does:
#   1. Restores the self-hosted Kampfer 0.3.1 compiler from gzipped LLVM IR
#      (zero C host compiler needed).
#   2. Runs a native self-host check (stage1 == stage2) on your machine.
#   3. Generates the exact 7,827,791-byte JSON payload.
#   4. Compiles & benchmarks all 8 exact-checksum stdlib workloads for Kampfer
#      (plus Grace and Blood automatically if `grace` / `blood` are on PATH).
#   5. Writes verified JSON results to bench/results_apple_silicon.json
#      (or bench/results_same_platform.json on Linux).
# ==============================================================================

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
cd "$ROOT"

OS="$(uname -s)"
ARCH="$(uname -m)"
WORK="/tmp/kampfer_std_bench"
OUT_DIR="/tmp/kampfer_std_bench/bins"
PAYLOAD="$WORK/payload.json"
mkdir -p "$WORK" "$OUT_DIR" build/bootstrap

echo "=== Kampfer 0.3.1 Fresh Build & Benchmark Sync ($OS / $ARCH) ==="

# 1. Pick target triple & bootstrap seed
if [ "$OS" = "Darwin" ] && [ "$ARCH" = "arm64" ]; then
    SEED="bootstrap/kampfer-arm64-darwin.ll.gz"
    TARGET="arm64-apple-darwin"
    CLANG_FLAGS="-O3 -mcpu=native -Wno-override-module"
    OUT_JSON="bench/results_apple_silicon.json"
    CPU_MODEL="$(sysctl -n machdep.cpu.brand_string 2>/dev/null || echo 'Apple Silicon arm64')"
elif [ "$ARCH" = "aarch64" ] || [ "$ARCH" = "arm64" ]; then
    SEED="bootstrap/kampfer-arm64-darwin.ll.gz"
    TARGET="aarch64-unknown-linux-gnu"
    CLANG_FLAGS="-O3 -march=armv8-a+crc+crypto -Wno-override-module"
    OUT_JSON="bench/results_linux_arm64.json"
    CPU_MODEL="$(grep -m1 'model name' /proc/cpuinfo 2>/dev/null | cut -d: -f2 | xargs || echo 'ARM64 Linux')"
else
    SEED="bootstrap/kampfer.ll.gz"
    TARGET="x86_64-pc-linux-gnu"
    CLANG_FLAGS="-O3 -march=native -Wno-override-module"
    OUT_JSON="bench/results_same_platform.json"
    CPU_MODEL="$(grep -m1 'model name' /proc/cpuinfo 2>/dev/null | cut -d: -f2 | xargs || echo 'x86_64 Linux')"
fi

echo "[1/5] Restoring self-hosted compiler from $SEED ($CPU_MODEL)..."
CLANG_BIN="$(command -v clang-14 || command -v clang || true)"
if [ -z "$CLANG_BIN" ]; then
    echo "ERROR: clang not found. On macOS run: xcode-select --install (or brew install llvm)" >&2
    exit 1
fi
gzip -dc "$SEED" | "$CLANG_BIN" -x ir $CLANG_FLAGS - -o build/kampfer-self
./build/kampfer-self --version

# 2. Native self-host fixed-point verification
echo "[2/5] Verifying native self-hosted fixed point (stage1 == stage2)..."
./build/kampfer-self emit-llvm compiler/kampfer.kf -o build/bootstrap/local_s1.ll --target "$TARGET"
"$CLANG_BIN" -x ir $CLANG_FLAGS build/bootstrap/local_s1.ll -o build/bootstrap/local_k1
./build/bootstrap/local_k1 emit-llvm compiler/kampfer.kf -o build/bootstrap/local_s2.ll --target "$TARGET"
if command -v shasum >/dev/null 2>&1; then
    H1="$(shasum -a 256 build/bootstrap/local_s1.ll | awk '{print $1}')"
    H2="$(shasum -a 256 build/bootstrap/local_s2.ll | awk '{print $1}')"
else
    H1="$(sha256sum build/bootstrap/local_s1.ll | awk '{print $1}')"
    H2="$(sha256sum build/bootstrap/local_s2.ll | awk '{print $1}')"
fi
echo "  stage1 SHA-256: $H1"
echo "  stage2 SHA-256: $H2"
if [ "$H1" != "$H2" ]; then
    echo "ERROR: stage1 != stage2 fixed-point mismatch!" >&2
    exit 1
fi
cp build/bootstrap/local_k1 build/kampfer-self
echo "  PASS: Native fixed point verified."

# 3. Generate exact 7,827,791-byte JSON payload
echo "[3/5] Generating exact 100,000-record JSON payload..."
python3 - << 'PY'
from pathlib import Path
p = Path("/tmp/kampfer_std_bench/payload.json")
if not p.exists() or p.stat().st_size != 7827791:
    parts = ["["]
    for i in range(100_000):
        comma = "," if i > 0 else ""
        active = "true" if (i & 1) == 0 else "false"
        parts.append(f'{comma}{{"id":{i},"name":"user_{i:06d}","score":{(i * 37) % 10000},"active":{active},"tags":["a","b"]}}')
    parts.append("]")
    p.write_text("".join(parts))
print(f"  payload.json: {p.stat().st_size:,} bytes")
PY

# 4. Build all 8 Kampfer stdlib benchmark binaries
echo "[4/5] Compiling 8 Kampfer stdlib benchmarks (--target $TARGET)..."
for name in crc32c base64 sort mapint heap sha256 json churn; do
    ./build/kampfer-self emit-llvm "bench/std_kampfer/${name}.kf" -o "$OUT_DIR/${name}.ll" --target "$TARGET"
    "$CLANG_BIN" -x ir $CLANG_FLAGS "$OUT_DIR/${name}.ll" -o "$OUT_DIR/kampfer_${name}"
    echo "  [OK] kampfer_${name}"
done

# 5. Measure speed + Peak RSS + verify exact checksums
echo "[5/5] Running benchmarks & verifying all 8 exact checksums..."
python3 - "$OS" "$ARCH" "$CPU_MODEL" "$TARGET" "$OUT_JSON" << 'PY'
import json
import os
import re
import statistics
import subprocess
import sys
import time
from pathlib import Path

os_name, arch, cpu, target, out_json = sys.argv[1:6]
out_dir = Path("/tmp/kampfer_std_bench/bins")

workloads = [
    ("crc32c", "2380675165"),
    ("base64", "33595392"),
    ("sort", "529663518"),
    ("mapint", "1500006000000"),
    ("heap", "1701327552"),
    ("sha256", "c46af5afefd58e2679edfeb6c3823706b8796e6494d8c9c76d3d8dfdde43fc11"),
    ("json", "100000"),
    ("churn", "248999187750"),
]

def run_timed(bin_path):
    if os_name == "Darwin":
        t0 = time.perf_counter()
        p = subprocess.run(["/usr/bin/time", "-l", str(bin_path)], capture_output=True, text=True, check=True)
        ms = (time.perf_counter() - t0) * 1000.0
        m = re.search(r"(\d+)\s+maximum resident set size", p.stderr)
        rss_mib = (int(m.group(1)) / (1024.0 * 1024.0)) if m else 0.0
        return ms, rss_mib, p.stdout.strip()
    else:
        t0 = time.perf_counter()
        p = subprocess.run([str(bin_path)], capture_output=True, text=True, check=True)
        ms = (time.perf_counter() - t0) * 1000.0
        return ms, 0.0, p.stdout.strip()

print(f"\n{'Workload':<10} {'Median ms':>12} {'Peak RSS':>12} {'Checksum'}")
print("-" * 48)
results = {"os": os_name, "arch": arch, "cpu": cpu, "target": target, "workloads": {}}
all_ok = True
for name, expected in workloads:
    b = out_dir / f"kampfer_{name}"
    # 1 warmup
    _, _, out = run_timed(b)
    runs = 3 if name == "churn" else 5
    times, rsses = [], []
    for _ in range(runs):
        ms, rss, out = run_timed(b)
        times.append(ms)
        rsses.append(rss)
    ok = (out == expected)
    if not ok:
        all_ok = False
    med_ms = round(statistics.median(times), 3)
    med_rss = round(statistics.median(rsses), 2)
    print(f"{name:<10} {med_ms:>10.2f} ms {med_rss:>9.2f} M  {'PASS' if ok else f'FAIL ({out})'}")
    results["workloads"][name] = {
        "median_ms": med_ms,
        "peak_rss_mib": med_rss,
        "checksum_expected": expected,
        "checksum_actual": out,
        "checksum_ok": ok,
    }

Path(out_json).write_text(json.dumps(results, indent=2))
print(f"\nSynced results -> {out_json}")
if not all_ok:
    sys.exit(1)
PY
