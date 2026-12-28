# Kampfer 0.2.0 — Formal Language Specification

## 1. Design Philosophy

Kampfer 0.2.0 is a minimal, orthogonal systems programming language built around four pillars:

1. **Zero-implicit-runtime core**: No GC, no hidden heap allocator, no baked-in `Map`, web, or GUI DSLs. Allocation (`Alloc`/`Arena`), operating system interaction (`IO`), concurrency (`task.Async`, `Clock`), and test failure (`TestFail`) are explicit algebraic effects defined in `std/`.
2. **Quantitative Type Theory (QTT) linearity (`0`/`1`/`ω`)** paired with second-class/split borrows and Functional But In-Place (FBIP) reuse.
3. **3-tier row-polymorphic algebraic effects** (`sync`, `abort`, `ctl`) lowered via evidence-passing translation, with a statically checked Linear × Effect multi-shot safety boundary.
4. **First-class built-in `test` blocks** (`kampfer test`), dual-backend code generation (Zero-Libc Static x86-64 ELF-64 and Native C11/AVX2), and sound effect-driven supercompilation.

### 1.1 Backend Monomorphization vs. Language-Level Specialization

- **Backend Monomorphization / Instantiation** (semantics-preserving): Instantiates generic type/effect parameters (`Vec<T>`, `fn f<T, row E>`) and evidence vectors per concrete call site. Program observable behavior is strictly invariant.
- **Effect-Driven Supercompilation** (`--pe`, default on; disabled with `--no-pe`): Partial evaluation folds pure (`/ {}`) subgraphs, synthesizes closed-form recurrences, deforests non-escaping allocations, and inlines statically known `sync` handler evidence vectors. Soundness is guaranteed by effect-row purity proofs (Section 4.4).

---

## 2. Formal EBNF Grammar

```ebnf
program         = { use_decl | item_decl } ;

use_decl        = "use" module_path [ "::" ( ident | "{" ident_list "}" ) ] [ ";" ] ;
module_path     = ident { "." ident } ;
ident_list      = ident { "," ident } ;

item_decl       = [ "pub" ] ( struct_decl | enum_decl | effect_decl
                            | fn_decl | test_decl ) ;

struct_decl     = [ "linear" | "affine" ] "struct" ident [ generic_params ]
                  "{" { field_decl [ "," ] } "}" ;
field_decl      = [ mult ] ident ":" type_expr ;

enum_decl       = [ "linear" | "affine" ] "enum" ident [ generic_params ]
                  "{" { variant_decl [ "," ] } "}" ;
variant_decl    = ident [ "(" type_list ")" ] ;

effect_decl     = "effect" ident [ generic_params ]
                  "{" { op_decl [ ";" ] } "}" ;
op_decl         = effect_tier ident "(" [ param_list ] ")" [ "->" type_expr ] ;
effect_tier     = "sync" | "abort" | "ctl" ;

fn_decl         = "fn" ident [ generic_params ] "(" [ param_list ] ")"
                  [ "->" type_expr ] [ "with" effect_row ] block ;

test_decl       = "test" string_lit [ "with" effect_row ] block ;

generic_params  = "<" generic_param { "," generic_param } ">" ;
generic_param   = [ "row" ] ident ;

param_list      = param { "," param } ;
param           = [ mult ] [ "mut" ] ident ":" type_expr ;
mult            = "erased" | "linear" | "0" | "1" ;

effect_row      = effect_atom { "+" effect_atom } ;
effect_atom     = qual_ident [ "<" type_list ">" ] | ".." ident ;

type_expr       = "&" [ "mut" ] type_expr
                | "[" type_expr "]"
                | qual_ident [ "[" type_list "]" | "<" type_list ">" ] ;
type_list       = type_expr { "," type_expr } ;
qual_ident      = ident { "." ident } ;

block           = "{" { stmt } [ expr ] "}" ;
stmt            = let_stmt
                | assign_stmt
                | if_stmt
                | while_stmt
                | for_stmt
                | return_stmt
                | become_stmt
                | with_stmt
                | handle_stmt
                | assert_stmt
                | expr_stmt ;

let_stmt        = ( "let" | "var" ) [ mult ] [ "mut" ] ident [ ":" type_expr ] "=" expr [ ";" ] ;
become_stmt     = "become" ident "(" [ arg_list ] ")" [ ";" ] ;
with_stmt       = "with" expr block ;
handle_stmt     = "handle" block "with" "{" { handler_arm } "}" ;
handler_arm     = effect_tier qual_ident "." ident "(" [ ident_list ] ")" "=>" ( expr | block ) [ "," ] ;
assert_stmt     = "assert" expr [ ";" ]
                | "assert_eq" "(" expr "," expr ")" [ ";" ] ;

expr            = perform_expr | resume_expr | borrow_expr | struct_lit | match_expr | binary_expr ;
perform_expr    = "perform" qual_ident "." ident "(" [ arg_list ] ")" ;
resume_expr     = "resume" "(" [ expr ] ")" ;
borrow_expr     = "&" [ "mut" ] expr ;
struct_lit      = ident "{" { ident ":" expr [ "," ] } "}" ;
```

---

## 3. QTT Linear Types, Second-Class & Split Borrows, and FBIP Reuse

### 3.1 Multiplicities (QTT Semiring)

Every binding carries a usage multiplicity `π ∈ {0, 1, ω}`:

| Multiplicity | Syntax | Runtime Representation | Rules |
| :--- | :--- | :--- | :--- |
| `0` (`MULT_ZERO`) | `erased` / `0` | Zero bytes emitted | Allowed only in compile-time / type / proof contexts (`E_ERASED_RUNTIME_USE`). |
| `1` (`MULT_ONE`) | `linear` / `1` | Owned value | Must be consumed **exactly once** on every control-flow path (`E_LINEAR_UNUSED`, `E_USE_AFTER_MOVE`). |
| `ω` (`MULT_OMEGA`) | default | Standard value | May be used 0, 1, or many times. |

Branch-join invariant: across `if`/`else` and `match` arms, every outer linear variable must have the exact same consumption state at join (`E_BRANCH_LINEAR_MISMATCH`).

### 3.2 Second-Class & Split Borrows

To manipulate linear resources ergonomically without cloning or reference counting, Kampfer provides non-escaping second-class borrows (`&T`, `&mut T`):

1. **Non-escaping**: Borrows cannot escape their owning lexical scope or be returned from a function (`E_BORROW_ESCAPE`).
2. **Scoped exclusivity**: Active `&mut x` forbids overlapping `&x` or `&mut x` (`E_BORROW_CONFLICT`).
3. **Disjoint field split borrows**: `&mut s.a` and `&mut s.b` may coexist simultaneously when field paths are statically disjoint.

### 3.3 Functional But In-Place (FBIP) Reuse

When a `match` arm destructures a uniquely owned (`linear` or `affine`) `enum` or `struct` constructor `C(...)` and reconstructs a constructor `D(...)` of compatible payload size in the same branch, the compiler marks the site for **in-place memory slot reuse** (zero heap allocations, zero RC word overhead).

---

## 4. 3-Tier Row-Polymorphic Algebraic Effects

### 4.1 Effect Tiers

| Tier | Keyword | Continuation Shape | Lowering Strategy |
| :--- | :--- | :--- | :--- |
| Tier 0 | *(empty row)* | Pure (`/ {}`) | Eligible for Sound Partial Evaluation / CTFE / SCEV / ELF folding |
| Tier 1 | `sync` | Tail-resumptive (never captures stack) | Evidence-passing pointer + direct inlining (0 alloc, 0 stack switch) |
| Tier 2 | `abort` | Non-resuming (never invokes `resume`) | Zero-cost tagged return / structured early exit |
| Tier 3 | `ctl` | General delimited continuation (`resume`) | One-shot linear state machine / lightweight fiber |

### 4.2 Linear × Effect Multi-Shot Safety Theorem

**Theorem (Multi-Shot Linearity Preservation).**
*In a well-typed Kampfer 0.2.0 program, no live `linear` (`π = 1`) resource may be captured across a multi-shot (`resume: ω`) `ctl` continuation boundary.*

- `sync` handlers resume once in tail position on the caller stack -> always linear-safe.
- `abort` handlers resume zero times -> linear resources in scope are deterministically cleaned up along the abort edge.
- `ctl` handlers default to **one-shot linear continuations (`resume: 1`)** -> linear-safe without stack copying.
- Any `ctl` handler proven to invoke `resume` more than once (e.g., inside a loop or multiple sequential calls) is statically rejected if `linear_depth > 0` (`E_LINEAR_MULTISHOT`).

### 4.3 Effect-Driven Sound Partial Evaluation

`fn->is_pure` is computed strictly from verified effect rows (`declared_effects.count == 0 && inferred_effects.count == 0`). Only provably pure subgraphs and closed deterministic handlers are folded at compile time, replacing ad-hoc heuristics with a sound type-level guarantee.

---

## 5. Dual Backend ABI Contract

| Property | Zero-Libc Static x86-64 ELF-64 (`--target elf64`) | Native C11 / AVX2 Backend (`--target c11`) |
| :--- | :--- | :--- |
| Runtime Dependency | None (direct Linux x86-64 `syscall`: `sys_write`, `sys_exit`) | Portable ISO C11 (`-O3 -march=native -flto`) |
| Typical Size | ~167 bytes for supercompiled pure programs | Stripped native binary |
| Tail Calls (`become`) | Mandatory constant-stack loop / `jmp` | Constant-stack loop lowering |
| Effect Lowering | Pure & closed handlers folded completely | Evidence structs (`sync`), tagged exit (`abort`), state machine (`ctl`) |
| Bounds Checks | Statically elided when proved by `bounds.c` | Statically elided when proved by `bounds.c` |
