#!/usr/bin/env python3
"""Negative soundness test suite for Kampfer 0.6.0 Proof Kernel.
Every single test case MUST be rejected by the compiler with non-zero exit
and the expected diagnostic code (E201/E202/E203/E205).
"""
import os
import subprocess
import sys
import tempfile

COMPILER = "./build/kampfer-self"

CASES = [
    ("false_via_refl", "E205", """
theorem bad() -> False { refl() }
fn main() -> i64 { 0 }
"""),
    ("false_via_arith", "E205", """
theorem bad() -> False { arith() }
fn main() -> i64 { 0 }
"""),
    ("eq_1_2_via_refl", "E205", """
theorem bad() -> Eq(1, 2) { refl() }
fn main() -> i64 { 0 }
"""),
    ("while_loop_in_theorem", "E201", """
theorem bad() -> False {
    while 1 == 1 { }
    arith()
}
fn main() -> i64 { 0 }
"""),
    ("recursion_without_decreases", "E202", """
theorem bad(n: i64) -> False {
    bad(n)
}
fn main() -> i64 { 0 }
"""),
    ("recursion_non_decreasing", "E202", """
theorem bad(n: i64, h: n >= 0) -> False decreases n {
    bad(n, h)
}
fn main() -> i64 { 0 }
"""),
    ("recursion_negative_measure", "E202", """
theorem bad(n: i64) -> False decreases n {
    bad(n - 1)
}
fn main() -> i64 { 0 }
"""),
    ("mutual_forward_recursion", "E202", """
theorem bad_a(n: i64) -> False {
    bad_b(n)
}
theorem bad_b(n: i64) -> False {
    bad_a(n)
}
fn main() -> i64 { 0 }
"""),
    ("impure_call_in_theorem", "E203", """
theorem bad() -> Eq(1, 1) {
    println_str("hack")
    refl()
}
fn main() -> i64 { 0 }
"""),
    ("incomplete_if_no_else", "E205", """
theorem bad(x: i64) -> x >= 0 {
    if x >= 0 { arith() }
}
fn main() -> i64 { 0 }
"""),
    ("invalid_lemma_precondition", "E205", """
lemma need_pos(x: i64, h: x > 0) -> x >= 1 { arith() }
theorem bad(x: i64) -> x >= 1 {
    need_pos(x, arith())
}
fn main() -> i64 { 0 }
"""),
]

failed = 0
for name, expected_err, code in CASES:
    with tempfile.NamedTemporaryFile("w", suffix=".kf", delete=False) as tf:
        tf.write(code)
        path = tf.name
    try:
        r = subprocess.run([COMPILER, "check", path], capture_output=True, text=True)
        out = (r.stdout or "") + (r.stderr or "")
        if r.returncode == 0:
            print(f"[FAIL] {name}: compiler ACCEPTED unsound proof!")
            failed += 1
        elif expected_err not in out:
            print(f"[FAIL] {name}: rejected (rc={r.returncode}) but missing {expected_err}; output:\n{out}")
            failed += 1
        else:
            print(f"[PASS] {name}: rejected with {expected_err}")
    finally:
        os.unlink(path)

if failed > 0:
    print(f"\nSOUNDNESS NEGATIVE SUITE FAILED: {failed}/{len(CASES)} cases failed!")
    sys.exit(1)
print(f"\nALL {len(CASES)}/{len(CASES)} NEGATIVE SOUNDNESS TESTS PASSED!")
