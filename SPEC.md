# Kampfer 0.4.1 — Language & Architecture Specification

## 1. Overview & Design Principles

Kampfer 0.4.1 is a zero-C, self-hosted systems programming language compiling directly to unified LLVM IR across `x86-64`, `arm64-apple-darwin`, `aarch64-unknown-linux-gnu`, and `wasm32-unknown-unknown`.

Core architectural invariants:

1. **Zero C compiler or C runtime dependency**: The entire compiler (`compiler/*.kf`, 7 modules) and portable runtime (`runtime/runtime.kf`) are written in Kampfer and compiled directly by Kampfer itself.
2. **No hardcoded LLVM IR runtime dumps**: `compiler/runtime_core.kf` contains only the LLVM target triple, global ABI symbols (`@kf_g_argc`, `@kf_g_argv`, `@kf_g_linmem`), constant format strings, and external `declare` signatures. All portable runtime functions (`@kf_rt_*`) live in `runtime/runtime.kf` as ordinary Kampfer functions using minimal `raw.*` pointer/libc ABI instructions.
3. **Genuine pure-Kampfer standard library**: `compiler/loader.kf` genuinely resolves and compiles `use std.<mod>` modules instead of skipping them. Algorithms (`std/html.kf`, `std/json.kf`, `std/sort.kf`, `std/enc.kf`, `std/hash.kf`, `std/str.kf`, `std/bytes.kf`, `std/collections.kf`, `std/math.kf`, `std/rand.kf`, `std/crypto.kf`) are written in Kampfer and optimized through LLVM `-O3`.
4. **Hardware-specific IR isolated to `compiler/runtime_hw.kf`**: Only CPU-specific vector/crypto instructions (SSE4.2 CRC-32C, SHA-NI SHA-256, AVX2 Base64, ARM64 Crypto/CRC, SwissTable SIMD probes) are emitted as target-specific LLVM IR kernels.
5. **Dependent & existential types with zero-cost lowering**: Preconditions (`requires`) and bounds witnesses (`dep.bounds(i, n)`) are verified statically where decidable (`DT001`/`DT002`) and lowered to `@llvm.assume(i1)` so LLVM eliminates redundant checks. Existential values use a uniform 16-byte `(value, tag)` witness cell (`exist.pack`/`exist.val`/`exist.tag`).
6. **Bit-for-bit 3-stage self-hosting**: `stage2.ll` and `stage3.ll` emitted by the compiler compiling itself must produce an identical SHA-256 digest.

---

## 2. Repository & Compiler Architecture

```text
compiler/
  main.kf           CLI entry, target dispatch, top-level item driver, auto-loading runtime/runtime.kf
  loader.kf         Topological multi-module loader for local modules & std.*
  lexer.kf          Single-pass tokenizer (keywords, identifiers, literals, operators, delimiters)
  diag.kf           Syntax & static diagnostic reporter (line:col + caret snippets)
  codegen.kf        LLVM IR code generator (expressions, control flow, TCO, raw.*, mod.fn calls)
  runtime_core.kf   Target header, globals, and libc/LLVM intrinsic declarations only (3.9 KB)
  runtime_hw.kf     x86-64 & ARM64 hardware SIMD/crypto kernels
runtime/
  runtime.kf        Standalone pure-Kampfer portable runtime (@kf_rt_*, 390 LOC)
std/
  html.kf           Structured HTML5 Builder DSL with automatic escaping
  json.kf           Pure-Kampfer RFC 8259 recursive-descent JSON reader & query library
  sort.kf           Median-of-three quicksort, insertion sort, reverse, binary search
  enc.kf            Pure-Kampfer Hex & Base64 codecs
  hash.kf           Pure-Kampfer FNV-1a, DJB2, existential hasher witnesses
  str.kf            Pure-Kampfer trim, upper, lower, repeat, count_byte, replace
  bytes.kf          Dependent-length Bytes utilities (count_byte, reverse, ct_eq)
  collections.kf    Vec reductions (sum, min, max, contains) & existential iterators
  math.kf           Dependent-typed math (abs, min, max, clamp, gcd, lcm, isqrt, pow)
  rand.kf           Xorshift64* & bounded range PRNG
  crypto.kf         Constant-time comparison & XOR stream transform
  ...               Additional ABI/interface modules (io, fs, sys, time, sync, test, etc.)
sitegen/
  gen_site.kf       100% JSON-driven dynamic site generator (uses std.html + std.json)
  style.css         4-theme stylesheet (mecha, iron, swiss, crt)
  theme.js          Client-side theme switcher
tools/gracec/
  {main,lexer,runtime_decls,dispatch,codegen}.kf   5-module heterogeneous Grace 0.2.12 compiler
bench/
  site_data.json    Unified verified benchmark & metadata source consumed by sitegen/gen_site.kf
  results_same_platform.json   Raw same-platform measurement records
docs/
  index.html        Generated dynamically by build/gen_site from bench/site_data.json
  playground.html   Interactive Wasm playground with live syntax & DT diagnostics
```

---

## 3. Lexical Structure

- **Comments**: Line comments start with `//` and extend to `\n`.
- **Identifiers**: `[A-Za-z_][A-Za-z0-9_]*`.
- **Integer literals**: Signed/unsigned decimal 64-bit integers (`i64`).
- **String literals**: Double-quoted `"..."` with escape sequences (`\n`, `\r`, `\t`, `\"`, `\\`). Unterminated strings emit `E001`.
- **Keywords**: `pub`, `fn`, `use`, `type`, `let`, `var`, `if`, `else`, `while`, `return`, `break`, `continue`, `requires`, `with`.
- **Operators**:
  - Arithmetic: `+`, `-`, `*`, `/`, `%`
  - Bitwise: `&`, `|`, `^`, `<<`, `>>`
  - Comparison: `==`, `!=`, `<`, `<=`, `>`, `>=`
  - Logical: `&&`, `||`
  - Assignment: `=`, `+=`, `-=`, `*=`
- **Delimiters**: `(`, `)`, `{`, `}`, `[`, `]`, `,`, `:`, `;`, `.`, `->`.

---

## 4. Formal EBNF Grammar

```ebnf
program         = { use_decl | type_decl | fn_decl } ;

use_decl        = "use" mod_path [ "." "{" ident_list "}" ] [ ";" ] ;
mod_path        = ident { "." ident } ;
ident_list      = ident { "," ident } ;

type_decl       = "type" ident ... [ ";" ] ;

fn_decl         = [ "pub" ] "fn" ident "(" [ param_list ] ")"
                  [ "->" type_expr ] [ "with" effect_row ] [ "requires" expr ] block ;
param_list      = param { "," param } ;
param           = [ "mut" ] ident [ ":" type_expr ] ;

block           = "{" { stmt } [ expr ] "}" ;
stmt            = let_stmt | var_stmt | if_stmt | while_stmt
                | return_stmt | "break" | "continue"
                | assign_stmt | expr_stmt ;

let_stmt        = "let" ident [ ":" type_expr ] "=" expr [ ";" ] ;
var_stmt        = "var" ident [ ":" type_expr ] "=" expr [ ";" ] ;
if_stmt         = "if" expr block [ "else" ( if_stmt | block ) ] ;
while_stmt      = "while" expr block ;
return_stmt     = "return" [ expr ] [ ";" ] ;
assign_stmt     = ( ident | index_expr ) ( "=" | "+=" | "-=" | "*=" ) expr [ ";" ] ;

expr            = binary_expr | unary_expr | call_expr | method_call
                | index_expr | literal | ident | "(" expr ")" ;
call_expr       = ( ident | ident "." ident ) "(" [ arg_list ] ")" ;
method_call     = expr "." ident "(" [ arg_list ] ")" ;
index_expr      = expr "[" expr "]" ;
arg_list        = expr { "," expr } ;
```

---

## 5. Memory Model & Data Representations

All scalar values and object handles use a uniform 64-bit word (`i64`) at the IR boundary, enabling seamless interop with WebAssembly and zero-overhead lowering:

| Type | Layout | Ownership / Notes |
|---|---|---|
| `i64` | Immediate 64-bit two's-complement integer | Copy |
| `str` | Pointer (as `i64`) to NUL-terminated UTF-8 byte sequence | Immutable view / heap-allocated on concat or slice |
| `Vec` | 24-byte header: `[data_ptr, len, cap]` of `i64` elements | Exponential growth; QTT linear drop at scope exit |
| `StrBuf` | 24-byte header: `[data_ptr, len, cap]` of `u8` bytes (NUL-terminated) | Growable string builder |
| `Bytes` | 16-byte header: `[data_ptr, len]` of `u8` bytes | THP-hinted zeroed allocation; QTT linear drop |
| `Exist` | 16-byte heap cell: `[value, tag]` | Created by `exist.pack(v, tag)`, inspected by `exist.val`/`exist.tag` |
| `LinearMem` | Static 64 KiB aligned byte array `@kf_g_linmem` | Accessed via `mem.load`/`mem.store`/`mem.load8`/`mem.store8` |

---

## 6. Dependent Types, Existential Types & Tail Call Optimization

- **Preconditions (`requires`)**: Attached to function signatures (`pub fn clamp(x: i64, lo: i64, hi: i64) -> i64 requires lo <= hi`). Emits `@llvm.assume(i1)` at function entry.
- **Bounds witnesses (`dep.bounds(i, n)`)**: Asserts `0 <= i < n` via `@llvm.assume(i1)` and returns `i`, enabling LLVM to hoist or eliminate redundant bounds checks inside loops.
- **Existential witnesses**: `exist.pack(val, tag)` packs a runtime value and integer tag into a 16-byte witness cell; `exist.val(h)` and `exist.tag(h)` project them.
- **Tail Call Optimization (TCO)**:
  - Direct self-recursive tail calls jump directly to `%tco_entry` after updating parameter slots (`br label %tco_entry`), guaranteeing $O(1)$ stack space.
  - Mutual/indirect tail calls emit LLVM `musttail call` followed immediately by `ret`.

---

## 7. Runtime ABI Contract (`runtime/runtime.kf` + `raw.*`)

Functions whose names begin with `kf_rt_` are emitted as `define internal i64 @kf_rt_<name>(...)` (without the `@kf_fn_` user-function prefix). When compiling for native targets (`target_arch != 3`), `compiler/main.kf` automatically prepends `runtime/runtime.kf` unless the source already defines `pub fn kf_rt_vec_new` (preventing double inclusion during self-hosting).

The compiler provides a minimal set of low-level `raw.*` instructions lowered directly in `compiler/codegen.kf`:

- **Memory**: `raw.load64`, `raw.store64`, `raw.load8`, `raw.store8`, `raw.linmem_ptr`, `raw.malloc`, `raw.calloc`, `raw.realloc`, `raw.free`, `raw.memcpy`, `raw.memcmp`, `raw.memset`, `raw.memchr`
- **Bits & Atomics**: `raw.lshr`, `raw.atomic_load`, `raw.atomic_store`, `raw.atomic_fetch_add`, `raw.atomic_cas`
- **Strings / Formatting**: `raw.strlen`, `raw.strcmp`, `raw.strncmp`, `raw.strstr`, `raw.strtoll`, `raw.snprintf_i64`, `raw.empty_str`, `raw.hex_tbl`, `raw.str_os`, `raw.str_arch`
- **I/O / FS / OS**: `raw.puts`, `raw.printf_i64`, `raw.printf_i64_no_nl`, `raw.printf_str_no_nl`, `raw.fflush`, `raw.fopen_rb`, `raw.fopen_wb`, `raw.fopen_ab`, `raw.fseek`, `raw.ftell`, `raw.fread`, `raw.fwrite`, `raw.fclose`, `raw.system`, `raw.access`, `raw.remove`, `raw.mkdir`, `raw.getenv`, `raw.getcwd`, `raw.getpid`, `raw.exit`, `raw.time`, `raw.usleep`, `raw.isatty`, `raw.clock_gettime_ns`, `raw.argc`, `raw.argv`
- **Compiler/HW bridges**: `raw.hint_thp`, `raw.vec_new_rec`, `raw.sort_asc_call`, `raw.regexec_match`

---

## 8. Diagnostics Specification

Both the CLI compiler (`compiler/diag.kf`) and the browser playground (`docs/playground.html`) report structured diagnostics with `line:col` coordinates and caret highlights:

| Code | Category | Meaning |
|---|---|---|
| `E001` | Lexer | Unterminated string literal |
| `E002` | Syntax | Unclosed delimiter (`{`, `(`, `[`) or unexpected closing delimiter |
| `E007` | Semantic | Undefined identifier or call target (Playground validator) |
| `E008` | Semantic | Argument count mismatch (Playground validator) |
| `E009` | Semantic | Missing `return` or unreachable / malformed statement (Playground validator) |
| `DT001` | Dependent Type | Out-of-bounds static index on dependent-length buffer |
| `DT002` | Dependent Type | Violated refinement / `requires` precondition (e.g., `lo > hi`) |

---

## 9. CLI Specification

```sh
kampfer --version
kampfer emit-llvm <entry.kf> -o <out.ll> [--target <triple>]
kampfer build     <entry.kf> -o <out>    [--target <triple>]
```

Supported `--target` values:
- `x86_64-pc-linux-gnu` (default)
- `arm64-apple-darwin` / `arm64-apple-macosx14.0.0` / `arm64`
- `aarch64-unknown-linux-gnu` / `aarch64`
- `wasm32` / `wasm32-unknown-unknown`

Module resolution order for `use a.b` (`a/b.kf`):
1. `<dir_of_importer>/a/b.kf`
2. `./a/b.kf`
3. `../a/b.kf`
4. `../../a/b.kf`

---

## 10. Dynamic Site Generation & Benchmark Integrity

`sitegen/gen_site.kf` is prohibited from hardcoding benchmark values, compiler versions, or comparison targets. All published numbers are read at runtime via `std.json` from `bench/site_data.json` and rendered via the `std.html` Builder DSL:

```sh
./build/kampfer build sitegen/gen_site.kf -o build/gen_site
./build/gen_site bench/site_data.json docs/index.html
```

Invalid or missing competitor runs (such as a 0-byte binary) must be recorded explicitly as `N/A` rather than reported as timings.

---

## 11. Heterogeneous Self-Hosting (`tools/gracec`)

`tools/gracec/{main,lexer,runtime_decls,dispatch,codegen}.kf` is a 5-module Kampfer implementation of the Grace 0.2.12 compiler. It compiles upstream `egoist/grace` (17 files, 24,770 LOC) into a native binary whose Stage-2 LLVM IR output (`9,931,887 B`) matches official Grace 0.2.12 bit-for-bit (`SHA-256: 2210dcd3347547c25f8a725fce2bf58a436dd8d5d27ee386b4d8bedaf61e54ed`).
