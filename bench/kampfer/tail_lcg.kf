// bench/grace/tail_lcg.grace — Non-foldable 50,000,000-step tail-recursive LCG state machine (`become`)

pub fn lcg_tail(n: i64, state: i64) -> i64 {
    if n <= 0 {
        return state
    }
    let next = (state * 1103515245 + 12345) & 2147483647
    become lcg_tail(n - 1, next)
}

pub fn main() -> i64 {
    let out = lcg_tail(50_000_000, 42)
    println(out)
    0
}
