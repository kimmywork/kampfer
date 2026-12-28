// bench/grace/det_race_1000.grace — 1,000 deterministic virtual-time `race` rounds compiled natively

pub fn race_once() -> i64 with task.Async + Clock {
    task.race(
        { task.sleep(40.ms); 1 },
        { task.sleep(10.ms); 2 },
    )
}

pub fn main() -> i64 {
    with task.deterministic(seed: 0) {
        var wins: i64 = 0
        for _ in 0..1000 {
            wins += race_once()
        }
        assert wins == 2000
        assert Clock.now() == 10_000.ms
        println(wins)
        0
    }
}

test "1000 deterministic virtual-time races" {
    with task.deterministic(seed: 0) {
        var wins: i64 = 0
        for _ in 0..1000 {
            wins += race_once()
        }
        assert wins == 2000
        assert Clock.now() == 10_000.ms
    }
}
