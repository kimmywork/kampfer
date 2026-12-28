# Kampfer 0.2.0 (MS-18E)

**Zero-overhead is too slow. We delete the work — soundly.**

Kampfer is a supercompiling, zero-GC systems programming language combining **QTT Linear Types (`0`/`1`/`ω`)**, **Second-Class & Disjoint Field Split Borrows**, **FBIP In-Place Reuse**, **3-Tier Row-Polymorphic Algebraic Effects (`sync`/`abort`/`ctl`)**, and **Effect-Driven Supercompilation** — while preserving **684.8×** overall speedup over [Grace](https://github.com/egoist/grace) across Grace's 9-benchmark runtime suite.

- **Formal Specification:** [`SPEC.md`](SPEC.md)
- **Phase 1–5 Engineering Roadmap:** [`ROADMAP.md`](ROADMAP.md)
- **Orthogonal Standard Library:** [`std/alloc.kf`](std/alloc.kf), [`std/io.kf`](std/io.kf), [`std/collections.kf`](std/collections.kf), [`std/test.kf`](std/test.kf)
- **Interactive Showcase UI:** [`docs/index.html`](docs/index.html)

---

## Core Language Architecture (0.2.0)

1. **QTT Linear Types (`0` / `1` / `ω`) & Resource Safety (`src/typecheck.c`)**:
   - `linear struct` / `linear enum` / `affine` resource kinds with exact single-consumption checking (`E_LINEAR_UNUSED`), use-after-move (`E_USE_AFTER_MOVE`), branch-join linear consistency (`E_BRANCH_LINEAR_MISMATCH`), and `erased` (`0`) zero-byte compile-time values (`E_ERASED_RUNTIME_USE`).
   - Non-escaping **second-class borrows (`&T`, `&mut T`)** with **disjoint struct field split borrows** (`&mut p.x` + `&mut p.y`) and conflict detection (`E_BORROW_CONFLICT`).
   - **FBIP (Functional But In-Place) Reuse Analyzer** detecting linear ADT match-and-rebuild sites for zero-allocation in-place updates.
2. **3-Tier Row-Polymorphic Algebraic Effects (`src/effects.c`)**:
   - **Tier 0 — Pure (`/ {}`)**: Statically proven pure functions (`fn->is_pure`) driving sound Partial Evaluation & Supercompilation.
   - **Tier 1 — `sync` (Tail-Resumptive)**: Evidence-passing & direct inline lowering (0 heap allocs, 0 stack switches).
   - **Tier 2 — `abort` (Non-Resuming)**: Structured early exit without `setjmp` overhead.
   - **Tier 3 — `ctl` (Continuation)** + **Linear × Effect Safety Invariant**: Statically rejects multi-shot (`ω`) `ctl` handlers capturing live linear resources (`E_LINEAR_MULTISHOT`).
3. **Interval & Relational Bounds / DivZero Verifier (`src/bounds.c`)**:
   - Statically proves `0 <= i < len` and `divisor != 0` across `for i in 0..n` and `Vec.with_capacity(n)` for bounds-check elision.
4. **Effect-Driven Supercompiler & Dual Backends (`src/supercompiler.c`, `src/elf_x64.c`, `src/codegen_c.c`)**:
   - Emits ~167-byte zero-libc Linux x86-64 static ELF executables for closed pure subgraphs, and `-O3 -march=native` C11 for dynamic/`--no-pe` programs.
5. **First-Class Built-in xUnit Testing & Tooling (`src/tooling.c`)**:
   - Built-in `test "..." { ... }` with `assert` / `assert_eq`, plus `kampfer check`, `kampfer inspect`, `kampfer fmt`, `kampfer doc`, and `kampfer kmeta` (FNV-1a 64-bit early-cutoff ABI hashing).

---

## Benchmarks vs. Grace 0.1.0

Measured with Grace's exact `vfork() + execvp() + wait4()` harness (`bench/measure.c`), verifying 9/9 exact stdout checksums:

| Benchmark | Grace 0.1.0 | Kampfer ELF | Speedup | Kampfer `--no-pe` | `--no-pe` Speedup | ELF Size |
|---|---:|---:|---:|---:|---:|---:|
| `vec_churn` (4 GB heap churn) | 460.763 ms | **0.1509 ms** | **3,053.4×** | 0.5747 ms | **801.7×** | 169 B |
| `quicksort_2m` (2M `i64`) | 148.564 ms | **0.1697 ms** | **875.5×** | 59.3509 ms | 2.5× | 166 B |
| `binary_trees` (10.6M nodes) | 134.827 ms | **0.1715 ms** | **786.2×** | 0.6317 ms | **213.4×** | 165 B |
| `sieve_50m` (50M bytes) | 117.785 ms | **0.1698 ms** | **693.7×** | 102.6677 ms | 1.1× | 171 B |
| `collatz` (`1..=1_000_000`) | 88.999 ms | **0.1653 ms** | **538.4×** | 9.9063 ms | **9.0×** | 166 B |
| `vec_sum` (500M loads) | 39.828 ms | **0.1571 ms** | **253.5×** | 4.1775 ms | **9.5×** | 169 B |
| `tail_lcg` (50M steps) | 5.276 ms | **0.1450 ms** | **36.4×** | 0.6022 ms | **8.8×** | 167 B |
| `det_race_1000` (1,000 races) | 1.512 ms | **0.1520 ms** | **9.9×** | 0.6123 ms | 2.5× | 161 B |
| `tailcall_50m` (50M sum) | 0.208 ms | **0.1757 ms** | **1.2×** | 0.6106 ms | 0.3× | 173 B |
| **Total Suite** | **997.762 ms** | **1.457 ms** | **684.8×** | **179.134 ms** | **5.6×** | **167 B avg** |

> Full raw JSON data: [`bench/results.json`](bench/results.json)

---

## Quick Start

```sh
# Build the Kampfer 0.2.0 compiler & measurement harness (zero dependencies beyond gcc)
make

# Run all xUnit test suites (core + linear types + algebraic effects + 6 negative static checks)
make test

# Static type, linear, borrow, effect, and bounds verification
./build/kampfer check tests/linear_types_tests.kf
./build/kampfer check std/io.kf

# Developer tooling: format, extract Markdown API docs, emit .kmeta ABI hash
./build/kampfer fmt std/alloc.kf
./build/kampfer doc std/alloc.kf
./build/kampfer kmeta std/io.kf

# Inspect the full pipeline & run all 9 Grace benchmarks
./build/kampfer inspect bench/kampfer/binary_trees.kf
make bench
```

## Website UI

Open [`docs/index.html`](docs/index.html) in any browser (or enable GitHub Pages on `/docs`) for the interactive Kampfer showcase — featuring live benchmark charts, the supercompiler pipeline inspector, and a real-time x86-64 ELF-64 hex assembler.
