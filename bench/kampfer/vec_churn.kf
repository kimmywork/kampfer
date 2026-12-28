// Heap Allocation Churn & Deterministic RAII Reclamation:
// Allocates, fills (500M pushes), sums, and immediately frees a 1,000,000-element
// Vec[i64] (8 MB) 500 times = 4.0 GB total heap traffic at ~10 MiB steady-state RSS!

pub fn main() -> i64 {
    let n: i64 = 1_000_000
    var total: i64 = 0
    for r in 0..500 {
        var v = Vec.with_capacity(n)
        for i in 0..n {
            v.push((i * 17 + r) % 997)
        }
        var s: i64 = 0
        for i in 0..v.len() {
            s += v[i]
        }
        total += s
    }
    println(total)
    0
}
