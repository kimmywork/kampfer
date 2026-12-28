// bench/grace/tailcall_50m.grace — 50,000,000 guaranteed constant-stack `become` tail calls

pub fn sum_tail(n: i64, acc: i64) -> i64 {
    if n <= 0 {
        return acc
    }
    become sum_tail(n - 1, acc + n)
}

pub fn main() -> i64 {
    let total = sum_tail(50_000_000, 0)
    println(total)
    0
}
