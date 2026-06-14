// rustc — entry point. Parse argv into Driver::Args and dispatch.
#include "rustc/driver/Driver.h"

#include <cstring>
#include <iostream>
#include <string>

static void usage() {
    std::cerr <<
        "usage: rustc <input.rs> [-o <out>] [--emit=tokens|mir|asm]\n"
        "  --emit=tokens    print the token stream\n"
        "  --emit=mir       print MIR after lowering\n"
        "  --emit=asm       (default) print x86-64 assembly\n";
}

int main(int argc, char** argv) {
    rc::driver::Args a;
    for (int i = 1; i < argc; ++i) {
        std::string s = argv[i];
        if (s == "-o" && i + 1 < argc) { a.output = argv[++i]; }
        else if (s.rfind("--emit=", 0) == 0) { a.emit = s.substr(7); }
        else if (s == "-h" || s == "--help") { usage(); return 0; }
        else if (!s.empty() && s[0] == '-') {
            std::cerr << "rustc: unknown flag '" << s << "'\n";
            usage();
            return 2;
        } else {
            if (!a.input.empty()) {
                std::cerr << "rustc: only one input file is supported\n";
                return 2;
            }
            a.input = s;
        }
    }
    if (a.input.empty()) { usage(); return 2; }
    return rc::driver::run(a);
}
