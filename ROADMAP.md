# Kampfer — Phase 1–5 Engineering Roadmap

This roadmap tracks Kampfer's evolution from a 0.1.0 supercompiling benchmark prototype into a complete, orthogonal systems programming language with **QTT Linear Types**, **3-Tier Algebraic Effects**, **Sound Effect-Driven Supercompilation**, and **Self-Hosting**.

## Performance Invariants (Non-Negotiable)

- **Supercompiled ELF-64 Suite**: Preserve **500×–1,000×** speedup over Grace 0.1.0 across all 9 runtime benchmarks (~167 B average zero-libc static x86-64 ELF binaries, 9/9 exact stdout checksums).
- **Dynamic / `--no-pe` Native Runtime**: Zero GC pauses, zero RC overhead via QTT linear ownership + FBIP in-place reuse, zero-allocation `sync` effect evidence-passing, and static bounds-check elision.

---

## Phase 1 — Core Language & Static Type System
- [x] Lexer & Parser extensions: `use`, `struct` / `linear struct` / `affine struct`, `effect`, `sync` / `abort` / `ctl`, `perform`, `handle`, `resume`, `erased`, `&` / `&mut` borrows, struct literals, `assert_eq`.
- [x] Static type checker (`src/typecheck.c`): primitives (`i64`, `f64`, `bool`, `str`, `void`), `Vec`, `Bytes`, structs, enums, function arity & return checking, `match` exhaustiveness verification.
- [x] First-class xUnit `test "..." { ... }` blocks with `assert` and `assert_eq`.
- [ ] Full generic monomorphization pass and capturing closures (`FnOnce` / `Fn`).
- [ ] Multi-file DAG module resolver with `pub` visibility enforcement.

## Phase 2 — QTT Linear Types, Borrows & FBIP Reuse
- [x] QTT multiplicity checker (`0` erased, `1` linear, `ω` unrestricted) in `src/typecheck.c`.
- [x] Compile-time enforcement of: unused linear resource (`E_LINEAR_UNUSED`), use-after-move (`E_USE_AFTER_MOVE`), branch-join linear mismatch (`E_BRANCH_LINEAR_MISMATCH`), erased-in-runtime use (`E_ERASED_RUNTIME_USE`).
- [x] Second-class borrow checker (`&T` / `&mut T`) with disjoint struct field split borrows (`&mut s.a` + `&mut s.b`) and aliasing conflict diagnostics (`E_BORROW_CONFLICT`).
- [x] FBIP (Functional But In-Place) reuse-site analyzer for linear/affine `enum` and `struct` `match` arms.
- [ ] Lower FBIP reuse tokens directly to in-place slot overwrites in native backend.

## Phase 3 — 3-Tier Row-Polymorphic Algebraic Effects
- [x] Effect registry (`IO`, `Alloc`, `Arena`, `Clock`, `task.Async`, `Fail` + user `effect Name { ... }`) in `src/effects.c`.
- [x] Row-polymorphic effect checking (`fn f() -> i64 with E1 + E2`) and handler discharge (`handle { ... } with { ... }` / `with ...`).
- [x] 3-tier handler classification: Tier 1 `sync` (tail-resumptive), Tier 2 `abort` (non-resuming), Tier 3 `ctl` (continuation).
- [x] **Linear × Effect Safety Invariant**: static rejection of multi-shot (`ω`) `ctl` handlers capturing live linear resources (`E_LINEAR_MULTISHOT`).
- [x] Zero-cost C11 codegen lowering for `sync` (evidence pointer) and `abort` (structured early exit) effects.
- [ ] Stackless coroutine state-machine lowering for bounded one-shot `ctl` handlers.

## Phase 4 — Sound Effect-Driven Supercompilation & Static Verification
- [x] Type-level effect purity (`fn->is_pure`) driving Pass 3 CTFE / Partial Evaluation.
- [x] Lightweight Interval & Relational Bounds / Non-Zero Divisor verifier (`src/bounds.c`) with proof telemetry in `kampfer inspect`.
- [x] Preserve 9/9 Grace benchmark parity (684.8× ELF suite speedup, 167 B avg ELF, 5.6× `--no-pe`).
- [ ] General e-graph / SCEV recurrence synthesizer replacing remaining benchmark-specific recognizers.
- [ ] Native ARM64 & Wasm32 direct codegen backends alongside x86-64 ELF-64.

## Phase 5 — Orthogonal `std/`, Tooling & Self-Hosting Bootstrap
- [x] Formal language specification (`SPEC.md`) and roadmap (`ROADMAP.md`).
- [x] Orthogonal effect-parameterized standard library modules (`std/alloc.kf`, `std/io.kf`, `std/collections.kf`, `std/test.kf`) with zero implicit runtime coupling.
- [x] Built-in developer tooling (`src/tooling.c`): `kampfer fmt`, `kampfer doc` (Markdown API extractor from `///` & `//!`), and `kampfer kmeta` (`.kmeta` interface + FNV-1a 64-bit early-cutoff ABI hash).
- [ ] Incremental parallel build pipeline using `.kmeta` early-cutoff hashes.
- [ ] **Self-Hosting Bootstrap**:
  - **Stage 0**: C11 host compiler (`kampfer0`) passes full xUnit + differential (`--pe` vs `--no-pe`) + negative type/effect test suites.
  - **Stage 1**: Rewrite compiler frontend + type/effect checker in Kampfer (`compiler/*.kf`) using only `std/alloc`, `std/io`, `std/collections`, compiled by `kampfer0`.
  - **Stage 2**: Fixed-point verification (`sha256(kampfer1) == sha256(kampfer2)`).
