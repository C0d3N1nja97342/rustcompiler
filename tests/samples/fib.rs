// Hello-fib in the supported subset.
//
// `print_i64` is implemented by runtime/runtime.c. We declare it here without
// a body — the parser accepts that, the type checker registers its signature,
// and the MIR lowerer skips it. At link time the call resolves to the C symbol.

fn print_i64(v: i64) -> ();

fn fib(n: i64) -> i64 {
    if n < 2 {
        return n;
    }
    return fib(n - 1) + fib(n - 2);
}

fn main() -> () {
    let mut i: i64 = 0;
    while i < 10 {
        print_i64(fib(i));
        i = i + 1;
    }
    return ();
}
