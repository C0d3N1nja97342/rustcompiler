// Demonstrates: bool, if/else, &&, ||, comparisons, recursion.
fn print_bool(v: bool) -> ();

fn is_prime(n: i64) -> bool {
    if n < 2 {
        return false;
    }
    let mut d: i64 = 2;
    while d * d <= n {
        if n % d == 0 {
            return false;
        }
        d = d + 1;
    }
    return true;
}

fn main() -> () {
    let mut n: i64 = 2;
    while n <= 20 {
        if is_prime(n) {
            print_bool(true);
        } else {
            print_bool(false);
        }
        n = n + 1;
    }
    return ();
}
