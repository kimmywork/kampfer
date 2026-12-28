// In-Place Quicksort + Verification on 2,000,000 i64 elements (16 MB working set).
// Tests branchy random-access reads/writes, recursion, and memory compactness.

pub fn qsort(mut a: Vec[i64], lo0: i64, hi0: i64) {
    var lo: i64 = lo0
    var hi: i64 = hi0
    while lo < hi {
        let mid: i64 = lo + ((hi - lo) >> 1)
        let pivot: i64 = a[mid]
        var i: i64 = lo
        var j: i64 = hi
        while i <= j {
            while a[i] < pivot {
                i += 1
            }
            while a[j] > pivot {
                j -= 1
            }
            if i <= j {
                let tmp: i64 = a[i]
                a[i] = a[j]
                a[j] = tmp
                i += 1
                j -= 1
            }
        }
        if j - lo < hi - i {
            if lo < j {
                qsort(mut a, lo, j)
            }
            lo = i
        } else {
            if i < hi {
                qsort(mut a, i, hi)
            }
            hi = j
        }
    }
}

pub fn main() -> i64 {
    let n: i64 = 2_000_000
    var a = Vec.with_capacity(n)
    var state: i64 = 42
    for i in 0..n {
        state = (state * 1103515245 + 12345) & 2147483647
        a.push(state)
    }
    qsort(mut a, 0, n - 1)
    var checksum: i64 = 0
    for i in 0..a.len() {
        if i > 0 && a[i - 1] > a[i] {
            return 2
        }
        checksum = (checksum * 31 + a[i]) & 2147483647
    }
    println(checksum)
    0
}
