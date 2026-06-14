// Top-level driver: reads file, runs each phase, prints diagnostics, emits asm.
#pragma once
#include <string>

namespace rc::driver {

struct Args {
    std::string input;
    std::string output;             // .s output path; empty → stdout
    std::string emit = "asm";       // "tokens" | "ast" | "mir" | "asm"
    bool dump_diag = true;
};

// Returns 0 on success, non-zero if any phase reported errors.
int run(const Args& a);

} // namespace rc::driver
