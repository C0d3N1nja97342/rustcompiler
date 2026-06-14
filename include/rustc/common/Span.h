// Span — half-open byte range [lo, hi) into the source file.
// Every AST/MIR node carries one so diagnostics can quote source.
#pragma once
#include <cstdint>

namespace rc {

struct Span {
    uint32_t lo = 0;
    uint32_t hi = 0;
    constexpr Span() = default;
    constexpr Span(uint32_t l, uint32_t h) : lo(l), hi(h) {}
    constexpr bool valid() const { return hi >= lo; }
    static constexpr Span join(Span a, Span b) {
        return { a.lo < b.lo ? a.lo : b.lo, a.hi > b.hi ? a.hi : b.hi };
    }
};

} // namespace rc
