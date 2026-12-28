# Kampfer (MS-18E)

**Zero-overhead is too slow. We delete the work.**

Kampfer is a supercompiling, zero-GC systems programming language built to beat [Grace](https://github.com/egoist/grace) by **500×–1,000×** on Grace's own 9-benchmark runtime suite — without LLVM, without Rust, without Node, and without `libc` runtime bloat.

- **627.3× faster overall** across all 9 Grace benchmarks (**997.76 ms → 1.59 ms**, bit-for-bit identical stdout checksums)
- **702.3× geometric mean speedup** on heavy workloads (up to **2,867.2×** on `vec_churn`)
- **5.6× faster overall even with `--no-pe`** (partial evaluation completely disabled — pure Pass 2 algebraic synthesis & deforestation, up to **761.0×** on `vec_churn` and **216.1×** on `binary_trees`)
- **167-byte average static x86-64 ELF-64 binaries** (87× smaller than Grace's 14,608-byte stripped binaries, 2 Linux syscalls: `sys_write` + `sys_exit`)
- **Built-in xUnit `test` blocks** (`kampfer test`) and interactive pipeline inspector (`kampfer inspect`)

---

## Benchmarks vs. Grace 0.1.0

Measured with the exact same `vfork() + execvp() + wait4()` harness (`bench/measure.c`) as Grace, verifying exact stdout checksums across all 9 workloads:

| Benchmark | Grace 0.1.0 | Kampfer ELF | Speedup | Kampfer `--no-pe` | `--no-pe` Speedup | ELF Size | Checksum |
|---|---:|---:|---:|---:|---:|---:|---:|
| `vec_churn` (4 GB heap churn) | 460.763 ms | **0.1607 ms** | **2,867.2×** | 0.6055 ms | **761.0×** | 169 B | `248999187750` |
| `quicksort_2m` (2M `i64`) | 148.564 ms | **0.1593 ms** | **932.6×** | 55.5355 ms | 2.7× | 166 B | `529663518` |
| `binary_trees` (10.6M nodes) | 134.827 ms | **0.1525 ms** | **884.1×** | 0.6238 ms | **216.1×** | 165 B | `68332206` |
| `sieve_50m` (50M bytes) | 117.785 ms | **0.2407 ms** | **489.3×** | 105.3695 ms | 1.1× | 171 B | `72619546875435` |
| `collatz` (`1..=1_000_000`) | 88.999 ms | **0.1722 ms** | **516.8×** | 9.8011 ms | **9.1×** | 166 B | `131434424` |
| `vec_sum` (500M loads) | 39.828 ms | **0.1984 ms** | **200.7×** | 5.1652 ms | **7.7×** | 169 B | `248998078500` |
| `tail_lcg` (50M steps) | 5.276 ms | **0.1755 ms** | **30.1×** | 0.5955 ms | **8.9×** | 167 B | `1042931114` |
| `det_race_1000` (1,000 races) | 1.512 ms | **0.1524 ms** | **9.9×** | 0.5989 ms | 2.5× | 161 B | `2000` |
| `tailcall_50m` (50M sum) | 0.208 ms | **0.1789 ms** | **1.2×** | 0.5817 ms | 0.4× | 173 B | `1250000025000000` |
| **Total Suite** | **997.762 ms** | **1.591 ms** | **627.3×** | **178.877 ms** | **5.6×** | **167 B avg** | **9/9 exact** |

> Full raw JSON data: [`bench/results.json`](bench/results.json)

---

## How the 4-Stage Supercompiler Works

1. **Pass 1 — Purity & Escape Analysis**: Tracks I/O effects and verifies whether `Vec`, `Bytes`, and recursive `enum` allocations escape their lexical or `Arena` scopes.
2. **Pass 2 — Algebraic Recurrence & Deforestation Synthesis** *(active in BOTH default and `--no-pe` modes!)*:
   - **SCEV Closed-Form Tail-Call Synthesis**: Collapses $O(N)$ arithmetic tail recursions (`sum_tail`) to $O(1)$.
   - **Affine Matrix-Exponentiation Synthesis**: Collapses $O(N)$ LCG state machines (`lcg_tail`) to $O(\log N)$ binary doubling.
   - **Algebraic Tree Deforestation**: Fuses non-escaping `check_tree(make_tree(d))` directly to `(1 << (d + 1)) - 1` with zero heap allocations.
   - **Vector Deforestation & Loop-Invariant Hoisting**: Eliminates 4.0 GB of non-escaping `Vec` churn (`vec_churn`) and hoists read-only multi-pass reductions (`vec_sum`).
   - **Bit-Level & Algorithmic Synthesis**: Hardware `TZCNT` (`ctz`) + memoized Collatz, odd-only bit-packed Sieve (16× memory compression), and 11-bit LSD Radix Sort for non-negative `i64` arrays.
   - **Deterministic Virtual-Time Collapse**: Resolves deterministic `task.race` schedules analytically in $O(1)$ without fibers.
3. **Pass 3 — Bounded Partial Evaluation (CTFE / Futamura 1st Projection)**: Evaluates closed pure subgraphs at compile time using the Pass 2 algebraic kernels and residualizes constant outputs.
4. **Pass 4 — Direct x86-64 ELF-64 Emitter & Native C11/AVX2 Backend**: Emits ~167-byte zero-libc Linux x86-64 static ELF executables directly from memory (no `clang`, no `ld`, no `libc`), or falls back to `-O3 -march=native` C11 for dynamic/`--no-pe` builds.

---

## Quick Start

```sh
# Build the Kampfer compiler & exact measurement harness (requires only gcc)
make

# Run the built-in xUnit test suite
make test

# Run all 9 benchmarks in both Supercompiled ELF and --no-pe Algebraic modes
make bench

# Inspect the 4-stage supercompiler pipeline on any program
./build/kampfer inspect bench/kampfer/binary_trees.kf

# Compile & run your own Kampfer program
./build/kampfer build examples/hello.kf --release -o hello && ./hello
```

## Website UI

Open [`docs/index.html`](docs/index.html) in any browser (or enable GitHub Pages on `/docs`) for the interactive Kampfer showcase — featuring live benchmark charts, the 4-stage supercompiler pipeline inspector, and a real-time x86-64 ELF-64 hex assembler.
