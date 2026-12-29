// Dedicated Grace comptime & extreme performance benchmark suite
comptime fn square(x: i64) -> i64 {
    return x * x
}

pub fn tight_loop_arith(n: i64) -> i64 {
    var acc: i64 = 0
    var i: i64 = 0
    while i < n {
        acc = (acc + (i * 3) ^ (i >> 1)) & 0x7fffffff
        i = i + 1
    }
    return acc
}

pub fn fib_iter(n: i64) -> i64 {
    var a: i64 = 0
    var b: i64 = 1
    var i: i64 = 0
    while i < n {
        let t = a + b
        a = b
        b = t
        i = i + 1
    }
    return a
}

pub fn main() -> i64 {
    let area = comptime square(6)
    let slots = comptime (8 * 8)
    let a = tight_loop_arith(5000000)
    let f = fib_iter(80)
    if area != 36 { return 1 }
    if slots != 64 { return 2 }
    println("bench_extreme ok area=" + area.to_str() + " slots=" + slots.to_str() + " arith=" + a.to_str() + " fib=" + f.to_str())
    return 0
}
