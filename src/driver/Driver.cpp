#include "rustc/driver/Driver.h"

#include "rustc/borrow/BorrowCk.h"
#include "rustc/codegen/X64.h"
#include "rustc/common/Diag.h"
#include "rustc/common/Symbol.h"
#include "rustc/lex/Lexer.h"
#include "rustc/lex/Token.h"
#include "rustc/mir/Lower.h"
#include "rustc/mir/Mir.h"
#include "rustc/parse/Parser.h"
#include "rustc/resolve/Resolver.h"
#include "rustc/types/TypeCk.h"
#include "rustc/types/Ty.h"

#include <fstream>
#include <iostream>
#include <sstream>

namespace rc::driver {

static std::string read_file(const std::string& path, bool& ok) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { ok = false; return {}; }
    std::ostringstream ss; ss << f.rdbuf();
    ok = true;
    return ss.str();
}

int run(const Args& a) {
    bool ok = false;
    std::string src = read_file(a.input, ok);
    if (!ok) {
        std::cerr << "rustc: cannot open '" << a.input << "'\n";
        return 2;
    }

    Interner interner;
    DiagSink sink;

    auto report_and_finish = [&](int rc) {
        if (a.dump_diag) sink.render(std::cerr, a.input, src);
        return rc;
    };

    Lexer lex(src, interner, sink);
    auto tokens = lex.tokenize();
    if (a.emit == "tokens") {
        std::ostream& os = a.output.empty()
            ? std::cout
            : *(new std::ofstream(a.output)); // tiny leak, fine for a debug tool
        for (auto& t : tokens) {
            os << t.span.lo << ".." << t.span.hi << " " << tok_name(t.kind);
            if (t.kind == Tok::Ident || t.kind == Tok::Lifetime) {
                os << " " << interner.str(t.ident);
            } else if (t.kind == Tok::IntLit) {
                os << " " << t.int_val;
            }
            os << "\n";
        }
        return report_and_finish(sink.has_errors() ? 1 : 0);
    }

    Parser parser(std::move(tokens), interner, sink);
    auto crate = parser.parse_crate();
    if (sink.has_errors()) return report_and_finish(1);

    if (a.emit == "ast") {
        std::cerr << "(ast emit not implemented; rerun with --emit=mir)\n";
        return report_and_finish(0);
    }

    resolve::Resolver resolver(interner, sink);
    auto resolutions = resolver.resolve(*crate);
    if (sink.has_errors()) return report_and_finish(1);

    ty::TyCtx tcx;
    types::TypeCk tc(interner, sink, tcx, resolutions);
    auto type_info = tc.check(*crate);
    if (sink.has_errors()) return report_and_finish(1);

    borrow::BorrowCk bc(sink);
    bc.check(*crate);
    if (sink.has_errors()) return report_and_finish(1);

    mir::Lowerer lowerer(interner, sink, tcx, resolutions, type_info);
    auto program = lowerer.lower(*crate);
    if (sink.has_errors()) return report_and_finish(1);

    if (a.emit == "mir") {
        std::ostream* os = &std::cout;
        std::ofstream of;
        if (!a.output.empty()) { of.open(a.output); os = &of; }
        *os << mir::dump(program, interner, tcx);
        return report_and_finish(0);
    }

    // Codegen.
    codegen::Options opts;
    opts.abi = codegen::Options::Abi::WindowsX64;
    codegen::register_callee_names(program, interner);
    // Body-less fns (extern declarations) won't appear in the MIR program,
    // but their DefIds are still emitted as call targets. Register them as
    // external symbols so the assembler/linker resolves them.
    for (auto& it : crate->items) {
        if (it->kind == ast::ItemKind::Fn && !it->body) {
            DefId def = DEF_NONE;
            for (auto& d : resolutions.defs)
                if (d.node == it->id) { def = d.id; break; }
            if (def != DEF_NONE)
                codegen::register_extern_fn(def, interner.str(it->name));
        }
    }
    codegen::X64 x64(interner, sink, tcx, opts);

    std::ostream* os = &std::cout;
    std::ofstream of;
    if (!a.output.empty()) { of.open(a.output); os = &of; }
    x64.emit(program, *os);

    return report_and_finish(sink.has_errors() ? 1 : 0);
}

} // namespace rc::driver
