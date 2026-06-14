// Demonstrates: mut, while, arithmetic, function calls.
fn print_i64(v: i64) -> ();

fn sum_to(n: i64) -> i64 {
    let mut acc: i64 = 0;
    let mut i: i64 = 1;
    while i <= n {
        acc = acc + i;
        i = i + 1;
    }
    return acc;
}

fn main() -> () {
    print_i64(sum_to(100));      // 5050
    print_i64(sum_to(1000));     // 500500
    return ();
}
