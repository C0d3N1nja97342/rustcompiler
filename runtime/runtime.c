// Tiny C runtime linked alongside the compiled Rust program.
//
// The compiler emits straight calls to these symbols when a Rust program
// invokes a function with the matching name (e.g. `print_i64(42)`). This
// stands in for std::println! until we have a real string/format story.
#include <stdio.h>
#include <stdint.h>

void print_i64(int64_t v) {
    printf("%lld\n", (long long)v);
}

void print_bool(int64_t v) {
    printf("%s\n", v ? "true" : "false");
}
