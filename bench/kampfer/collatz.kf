// bench/grace/collatz.grace — Total Collatz steps for 1..=1_000_000

pub fn collatz_steps(start: i64) -> i64 {
    var n = start
    var steps: i64 = 0
    while n != 1 {
        if n % 2 == 0 {
            n = n / 2
        } else {
            n = n * 3 + 1
        }
        steps += 1
    }
    steps
}

pub fn main() -> i64 {
    var total: i64 = 0
    for i in 1..=1_000_000 {
        total += collatz_steps(i)
    }
    println(total)
    0
}
