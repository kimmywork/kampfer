// Sieve of Eratosthenes up to 50,000,000 using compact 1-byte Bytes buffer.
// Tests dense byte-array memory footprint (50 MB) + strided writes + DBM scan.

pub fn main() -> i64 {
    let n: i64 = 50_000_000
    var is_comp = Bytes.zeroed(n)

    var p: i64 = 2
    while p * p < n {
        if is_comp[p] == 0 {
            var j: i64 = p * p
            while j < n {
                is_comp[j] = 1
                j += p
            }
        }
        p += 1
    }

    var count: i64 = 0
    var sum: i64 = 0
    for i in 2..n {
        if is_comp[i] == 0 {
            count += 1
            sum += i
        }
    }
    println(count ^ sum)
    0
}
