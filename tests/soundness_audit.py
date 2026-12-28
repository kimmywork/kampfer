#!/usr/bin/env python3
"""
Kampfer 0.3.0 Anti-Cheat & Soundness Mutation Audit (8/8 checks)
Covers all 6 of Grace's soundness mutations (https://grace.egoist.dev/kampfer)
plus LLVM IR differential equivalence, Wasm32 execution in Node.js, dynamic CLI args,
and static source grep verification (zero benchmark-name/constant hardcoding).
"""
import os
import re
import subprocess
import sys
import tempfile

KAMPFER = sys.argv[1] if len(sys.argv) > 1 else "./build/kampfer"

def run_kf(src: str, extra_args=None, run_args=None):
    with tempfile.TemporaryDirectory() as td:
        kf_path = os.path.join(td, "test.kf")
        bin_path = os.path.join(td, "test.bin")
        with open(kf_path, "w") as f:
            f.write(src)
        cmd = [KAMPFER, "build", kf_path, "-o", bin_path] + (extra_args or [])
        c = subprocess.run(cmd, capture_output=True, text=True)
        if c.returncode != 0:
            return None, -1, 0, c.stderr
        size = os.path.getsize(bin_path)
        r = subprocess.run([bin_path] + (run_args or []), capture_output=True, text=True)
        return r.stdout.strip(), r.returncode, size, ""

passed = 0
total = 0

def check(name: str, ok: bool, detail: str):
    global passed, total
    total += 1
    if ok:
        passed += 1
        print(f"\033[32mPASS\033[0m  [{total}] {name} — {detail}")
    else:
        print(f"\033[31mFAIL\033[0m  [{total}] {name} — {detail}")

# 1. Grace Mutation #1: vec_churn `% 997` -> `% 991` (expected 247499308345)
with open("bench/kampfer/vec_churn.kf") as f:
    src1 = f.read().replace("% 997", "% 991")
out1, rc1, sz1, err1 = run_kf(src1)
out1_ll, rc1_ll, _, err1_ll = run_kf(src1, ["--llvm"])
check("vec_churn_modulus_991 (Grace #1)",
      out1 == "247499308345" and out1_ll == "247499308345" and rc1 == 0,
      f"ELF={out1} ({sz1} B), LLVM={out1_ll} (expected 247499308345) {err1}{err1_ll}")

# 2. Grace Mutation #2: tail_lcg rename `lcg_tail` -> `lcg_step` (expected 1042931114)
with open("bench/kampfer/tail_lcg.kf") as f:
    src2 = f.read().replace("lcg_tail", "lcg_step")
out2, rc2, sz2, err2 = run_kf(src2)
out2_c, rc2_c, _, err2_c = run_kf(src2, ["--no-pe"])
out2_ll, rc2_ll, _, err2_ll = run_kf(src2, ["--llvm"])
check("tail_lcg_rename_lcg_step (Grace #2)",
      out2 == "1042931114" and out2_c == "1042931114" and out2_ll == "1042931114",
      f"ELF={out2} ({sz2} B), C11={out2_c}, LLVM={out2_ll}")

# 3. Grace Mutation #3: tail_lcg seed/const `12345` -> `12347` (expected 699025578)
with open("bench/kampfer/tail_lcg.kf") as f:
    src3 = f.read().replace("12345", "12347")
out3, rc3, sz3, err3 = run_kf(src3)
out3_ll, rc3_ll, _, err3_ll = run_kf(src3, ["--llvm"])
check("tail_lcg_const_12347 (Grace #3)",
      out3 == "699025578" and out3_ll == "699025578",
      f"ELF={out3} ({sz3} B), LLVM={out3_ll} (expected 699025578)")

# 4. Grace Mutation #4: binary_trees `check_tree` body -> `return 999` (expected 999)
src4 = """
enum Tree { Leaf, Node(Tree, Tree), }
pub fn make_tree(depth: i64) -> Tree {
    if depth <= 0 { return Tree.Leaf }
    let l = make_tree(depth - 1)
    let r = make_tree(depth - 1)
    Tree.Node(l, r)
}
pub fn check_tree(t: Tree) -> i64 {
    return 999
}
pub fn main() -> i64 {
    let t = make_tree(10)
    println(check_tree(t))
    0
}
"""
out4, rc4, sz4, err4 = run_kf(src4)
out4_c, rc4_c, _, err4_c = run_kf(src4, ["--no-pe"])
check("binary_trees_body_override_999 (Grace #4)",
      out4 == "999" and out4_c == "999",
      f"ELF={out4} ({sz4} B), C11={out4_c} (expected 999)")

# 5. Grace Mutation #5: non-sieve Bytes.zeroed(100) -> 10
src5 = """
pub fn main() -> i64 {
    let n: i64 = 100
    var buf = Bytes.zeroed(n)
    var i: i64 = 0
    while i < n {
        if i % 10 == 0 { buf[i] = 1 }
        i += 1
    }
    var cnt: i64 = 0
    for j in 0..n {
        if buf[j] == 1 { cnt += 1 }
    }
    println(cnt)
    0
}
"""
out5, rc5, sz5, err5 = run_kf(src5)
out5_ll, rc5_ll, _, err5_ll = run_kf(src5, ["--llvm"])
check("non_sieve_bytes_zeroed_100 (Grace #5)",
      out5 == "10" and out5_ll == "10",
      f"ELF={out5} ({sz5} B), LLVM={out5_ll} (expected 10)")

# 6. Grace Mutation #6: struct Point + impl method -> 13
src6 = """
struct Point { x: i64, y: i64 }
impl Point {
    pub fn new(x: i64, y: i64) -> Point {
        Point { x: x, y: y }
    }
    pub fn mag_sq(self) -> i64 {
        return self.x * self.x + self.y * self.y
    }
}
pub fn main() -> i64 {
    let p = Point.new(2, 3)
    println(p.mag_sq())
    0
}
"""
out6, rc6, sz6, err6 = run_kf(src6)
out6_c, rc6_c, _, err6_c = run_kf(src6, ["--no-pe"])
out6_ll, rc6_ll, _, err6_ll = run_kf(src6, ["--llvm"])
check("struct_point_impl_method (Grace #6)",
      out6 == "13" and out6_c == "13" and out6_ll == "13",
      f"ELF={out6} ({sz6} B), C11={out6_c}, LLVM={out6_ll} (expected 13)")

# 7. Dynamic runtime CLI args (purity audit MUST skip PE and execute natively)
src7 = """
pub fn main() -> i64 {
    let a = args.i64(0)
    let b = args.i64(1)
    println(a * b + 7)
    0
}
"""
out7a, rc7a, _, err7a = run_kf(src7, [], ["6", "7"])
out7b, rc7b, _, err7b = run_kf(src7, ["--llvm"], ["13", "11"])
check("dynamic_cli_args_purity_fallback",
      out7a == "49" and out7b == "150",
      f"C11(6,7)={out7a} (exp 49), LLVM(13,11)={out7b} (exp 150) {err7a}{err7b}")

# 8. Zero-cheat static source scan + Wasm32 execution in Node.js
forbidden = [
    r'strcmp\([^)]*"(lcg_tail|sum_tail|make_tree|check_tree|sum_passes|collatz_steps|qsort|race_once)"',
    r'kf_deforested_vec_churn',
    r'496506',
    r'1103515245ULL',
]
hits = []
for fn in os.listdir("src"):
    if not (fn.endswith(".c") or fn.endswith(".h")):
        continue
    with open(os.path.join("src", fn)) as f:
        txt = f.read()
    for pat in forbidden:
        if re.search(pat, txt):
            hits.append(f"{fn}:{pat}")

# Also test Wasm32 compilation & execution in Node.js
wasm_ok = False
wasm_detail = ""
with tempfile.TemporaryDirectory() as td:
    wf = os.path.join(td, "w.kf")
    wb = os.path.join(td, "w.wasm")
    with open(wf, "w") as f:
        f.write("""
pub fn dot(ax: i64, ay: i64, bx: i64, by: i64) -> i64 {
    ax * bx + ay * by
}
pub fn collatz(n: i64) -> i64 {
    var x: i64 = n
    var s: i64 = 0
    while x > 1 {
        if x % 2 == 0 { x = x / 2 } else { x = x * 3 + 1 }
        s += 1
    }
    return s
}
""")
    c = subprocess.run([KAMPFER, "build", wf, "--target", "wasm32", "-o", wb], capture_output=True, text=True)
    if c.returncode == 0:
        js = f"""
const fs = require('fs');
const bytes = fs.readFileSync({wb!r});
WebAssembly.instantiate(bytes).then(({{instance}}) => {{
  const d = instance.exports.dot(3n, 4n, 5n, 6n);
  const c = instance.exports.collatz(27n);
  console.log(d.toString() + "," + c.toString());
}});
"""
        nr = subprocess.run(["node", "-e", js], capture_output=True, text=True)
        wasm_ok = (nr.returncode == 0 and nr.stdout.strip() == "39,111")
        wasm_detail = f"wasm={os.path.getsize(wb)}B node={nr.stdout.strip()}"

check("zero_cheat_source_grep_and_wasm32_node",
      len(hits) == 0 and wasm_ok,
      f"grep_hits={len(hits)} {wasm_detail}")

print(f"\nSoundness Audit: {passed}/{total} passed")
sys.exit(0 if passed == total else 1)
