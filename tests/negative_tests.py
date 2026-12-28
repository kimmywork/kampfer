#!/usr/bin/env python3
"""Negative compile-time safety checks for Kampfer 0.2.0."""
import os
import subprocess
import sys
import tempfile

bin_path = sys.argv[1] if len(sys.argv) > 1 else "./build/kampfer"
cases = [
    ("E_LINEAR_UNUSED", "linear struct H { fd: i64 }\nfn f() { let h = H { fd: 1 } }\n"),
    ("E_USE_AFTER_MOVE", "linear struct H { fd: i64 }\nfn drop_h(h: H) { let _ = h }\nfn f() { let h = H { fd: 1 }; drop_h(h); drop_h(h) }\n"),
    ("E_BRANCH_LINEAR_MISMATCH", "linear struct H { fd: i64 }\nfn drop_h(h: H) { let _ = h }\nfn f(c: bool) { let h = H { fd: 1 }; if c { drop_h(h) } }\n"),
    ("E_BORROW_CONFLICT", "struct P { x: i64 }\nfn f() { var p = P { x: 1 }; let a = &mut p; let b = &p; let _ = a; let _ = b }\n"),
    ("E_UNHANDLED_EFFECT", "effect E { sync op() -> i64 }\nfn f() -> i64 { perform E.op() }\n"),
    ("E_LINEAR_MULTISHOT", "linear struct H { fd: i64 }\neffect Choice { ctl flip() -> bool }\nfn f() { let h = H { fd: 1 }; handle { let _ = perform Choice.flip() } with { ctl Choice.flip() => { resume(true); resume(false) } }; let _ = h }\n"),
]

for code, src in cases:
    with tempfile.NamedTemporaryFile("w", suffix=".kf", delete=False) as tf:
        tf.write(src)
        path = tf.name
    try:
        r = subprocess.run([bin_path, "check", path], capture_output=True, text=True)
        ok = (r.returncode != 0) and (code in r.stderr)
        if not ok:
            print(f"FAIL  {code}: rc={r.returncode} stderr={r.stderr}", file=sys.stderr)
            sys.exit(1)
        print(f"\033[32mPASS\033[0m  rejects {code}")
    finally:
        if os.path.exists(path):
            os.unlink(path)

print(f"\n{len(cases)} negative compile-time checks passed, 0 failed")
