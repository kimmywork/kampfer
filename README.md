# Kampfer 0.4.1

Zero-C, self-hosted LLVM IR systems programming language with dependent & existential types, a standalone pure-Kampfer runtime (`runtime/runtime.kf`), a pure-Kampfer standard library (`std/*.kf`), a JSON-driven HTML5 site generator (`sitegen/gen_site.kf`), an interactive diagnostic playground (`docs/playground.html`), and a 5-module Grace 0.2.12 compiler (`tools/gracec/`).

See [`SPEC.md`](SPEC.md) for the complete language, runtime ABI, and diagnostics specification.

## Highlights (Verified on Xeon 8481C, `clang-19.1.7`)

- **Standalone Pure-Kampfer Runtime (`runtime/runtime.kf`)**: All portable `@kf_rt_*` kernels (`Vec`, `StrBuf`, `Bytes`, `Str`, `FS`, `Sys`, `Time`, `Atomics`, `Existential`, `SplitMix64`, `FNV-1a`, `ct_eq`, `hex_encode`, sort helpers) are written in Kampfer and compiled by Kampfer itself. `compiler/runtime_core.kf` holds only LLVM ABI declarations (**3.9 KB**, zero hardcoded `@kf_rt_*` IR function bodies).
- **7-Module Self-Hosted Compiler (`compiler/*.kf`)**: `main`, `loader`, `lexer`, `diag`, `codegen`, `runtime_core`, `runtime_hw`. Binary size: **483 KB**. 3-stage bit-for-bit identical LLVM IR SHA-256: `300419a1139309b7e355538837d8c93a5b3cc22eeb7e92570b0f94895993aeb9`.
- **Genuine Pure-Kampfer Stdlib (`std/*.kf`)**: Loaded and compiled via `use std.<mod>`. Includes `std/html.kf` (structured HTML5 Builder DSL with auto-escaping), `std/json.kf` (RFC 8259 recursive-descent parser & query library), `std/sort.kf`, `std/enc.kf`, `std/hash.kf`, `std/str.kf`, `std/bytes.kf`, `std/collections.kf`, `std/math.kf`, `std/rand.kf`, and `std/crypto.kf`.
- **100% JSON-Driven Website (`sitegen/gen_site.kf`)**: Built with `std.html` + `std.json`, reading all versions, targets, and benchmark metrics dynamically from `bench/site_data.json` (zero hardcoded numbers; stale Grace 0.2.8 / Kampfer 0.3.x files purged).
- **Playground Diagnostics (`docs/playground.html`)**: Synced line-number gutter, syntax/semantic/DT validator (`E001–E010`, `DT001–DT002`), clickable `line:col` jump-to-source cards, and `Diagnostics Demo` preset.
- **Heterogeneous Grace 0.2.12 Compiler (`tools/gracec/*.kf`)**: Compiles upstream `egoist/grace 0.2.12` (17 files, 24,770 LOC) into a genuinely self-bootstrapping native binary whose Stage-2 LLVM IR (`9,931,887 B`) matches official Grace bit-for-bit (`2210dcd3347547c25f8a725fce2bf58a436dd8d5d27ee386b4d8bedaf61e54ed`).

## Heterogeneous Self-Hosting (`gracec` vs Grace 0.2.12)

5-run median, `GRACE_NO_CACHE=1`, target `egoist/grace 0.2.12` (`compiler/main.grace`, 24,770 LOC):

| Stage | `gracec` (Kampfer 0.4.1) | Grace 0.2.12 | Comparison |
|---|---:|---:|---|
| `--emit-ir` | **99.7 ms** / **46.2 MiB** / 6.3 MB IR | 592.3 ms / 178.7 MiB / 9.5 MB IR | **5.94x faster**, **3.87x lower RSS** |
| Full `-O0` build | **805.2 ms** / **120.8 MiB** / 1.8 MB ELF | 1,390.0 ms / 170.6 MiB / 1.9 MB ELF | **1.73x faster**, **1.41x lower RSS** |

## Same-Platform Stdlib Benchmarks (`bench/site_data.json`)

Measured on `Intel(R) Xeon(R) Platinum 8481C` (2 vCPUs) with `clang-19.1.7`. Every checksum verified exact; invalid 0-byte Grace `json` binary is marked `N/A`.

| Workload | Kampfer 0.4.1 | Grace 0.2.12 | Blood 0.0.25 | Notes |
|---|---:|---:|---:|---|
| `crc32c` | **23.543 ms** / 96.66 MiB / 14,488 B | 28.399 ms / 21,008 B | 64.744 ms | Kampfer 1.21x vs Grace |
| `base64` | 28.684 ms / 75.95 MiB / 14,512 B | **27.775 ms** / 25,320 B | 41.866 ms | Kampfer 1.74x smaller bin |
| `sort` | 30.186 ms / 16.79 MiB / 18,616 B | **26.953 ms** / 33,608 B | 40.750 ms | Kampfer 1.81x smaller bin |
| `mapint` | **28.196 ms** / 19.93 MiB / 14,504 B | 32.435 ms / 20,992 B | 57.580 ms | Kampfer 1.15x vs Grace |
| `heap` | 68.057 ms / 8.82 MiB / 14,496 B | **61.831 ms** / 20,784 B | 121.863 ms | Kampfer 1.43x smaller bin |
| `sha256` | **53.265 ms** / 65.14 MiB / 14,496 B | 55.682 ms / 37,656 B | 70.295 ms | Kampfer 1.05x vs Grace, 2.60x smaller bin |
| `json` | **10.162 ms** / 8.79 MiB / 14,520 B | N/A (0 B bin) | 15.018 ms | Kampfer 1.48x vs Blood |
| `churn` | 578.791 ms / 9.00 MiB / 14,504 B | 599.524 ms / 20,816 B | **521.357 ms** | Kampfer 1.04x vs Grace |

## Quickstart

```sh
# Check compiler version
./build/kampfer --version

# 3-stage self-hosting bootstrap
./build/kampfer emit-llvm compiler/main.kf -o build/stage2.ll
clang-19 -O3 -march=native -x ir build/stage2.ll -o build/stage2 -lm
./build/stage2 emit-llvm compiler/main.kf -o build/stage3.ll
sha256sum build/stage2.ll build/stage3.ll

# Pure-Kampfer stdlib verification suite
./build/kampfer build tests/pure_stdlib_test.kf -o /tmp/pure_stdlib_test && /tmp/pure_stdlib_test

# Regenerate docs/index.html dynamically from bench/site_data.json
./build/kampfer build sitegen/gen_site.kf -o build/gen_site
./build/gen_site bench/site_data.json docs/index.html

# Cross-target IR emission (arm64-apple-darwin / aarch64 / wasm32)
./build/kampfer emit-llvm compiler/main.kf -o out_arm64.ll --target arm64-apple-darwin
./build/kampfer emit-llvm compiler/main.kf -o out_wasm.ll  --target wasm32

# Build heterogeneous Grace 0.2.12 compiler
./build/kampfer build tools/gracec/main.kf -o build/gracec
```
