// Classic Binary Trees Stress Benchmark (depth = 18, ~10.6M nodes allocated & freed).
// Uses Grace's niche-optimized recursive enum Tree (Leaf = 0, Node = 16B headerless)
// with scoped `with Arena.new()` 3-instruction inline bump allocation & O(slabs) bulk free!

enum Tree {
    Leaf,
    Node(Tree, Tree),
}

pub fn make_tree(depth: i64) -> Tree {
    if depth <= 0 {
        return Tree.Leaf
    }
    let l = make_tree(depth - 1)
    let r = make_tree(depth - 1)
    Tree.Node(l, r)
}

pub fn check_tree(t: Tree) -> i64 {
    match t {
        .Leaf => 1,
        .Node(l, r) => 1 + check_tree(l) + check_tree(r),
    }
}

pub fn main() -> i64 {
    let min_depth: i64 = 4
    let max_depth: i64 = 18
    var total: i64 = 0

    with Arena.new() {
        let stretch = make_tree(max_depth + 1)
        total += check_tree(stretch)
    }

    with Arena.new() {
        let long_lived = make_tree(max_depth)

        var depth: i64 = min_depth
        while depth <= max_depth {
            let iters: i64 = 1 << (max_depth - depth + min_depth)
            var sum: i64 = 0
            for i in 0..iters {
                with Arena.new() {
                    let t = make_tree(depth)
                    sum += check_tree(t)
                }
            }
            total += sum
            depth += 2
        }

        total += check_tree(long_lived)
    }

    println(total)
    0
}
