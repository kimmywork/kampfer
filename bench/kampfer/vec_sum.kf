// bench/grace/vec_sum.grace — 500,000,000 indexed loads with DBM bounds-check elision

pub fn sum_passes(v: [i64], passes: i64) -> i64 {
    var acc: i64 = 0
    var p: i64 = 0
    while p < passes {
        for i in 0..v.len() {
            acc += v[i]
        }
        p += 1
    }
    acc
}

pub fn main() -> i64 {
    var v = Vec.new()
    for i in 0..1_000_000 {
        v.push((i * 17 + 3) % 997)
    }
    let total = sum_passes(v, 500)
    println(total)
    0
}
