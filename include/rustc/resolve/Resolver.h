// Resolver — walks the AST and resolves every name use to a DefId.
//
// Two passes:
//   1. Item collection: every top-level item (fn/struct/enum/...) gets a DefId.
//   2. Body walk: each fn body resolves identifiers against a stack of scopes.
//      Locals are introduced by `let` patterns and fn params.
//
// The result is a Resolutions side-table keyed by NodeId.
#pragma once
#include "rustc/ast/Ast.h"
#include "rustc/common/Diag.h"
#include "rustc/common/Symbol.h"
#include <unordered_map>

namespace rc::resolve {

enum class DefKind {
    Fn, Struct, Enum, Trait, Const, Static, TypeAlias, Local, Param, BuiltinTy,
};

struct Def {
    DefId id = 0;
    DefKind kind;
    Symbol name;
    NodeId node;       // 0 for builtins
    Span span;
};

struct Resolutions {
    // Path/Ident expression NodeId  → resolved DefId.
    std::unordered_map<NodeId, DefId> expr_res;
    // Path inside a Type → DefId  (struct/enum/builtin/type-alias).
    std::unordered_map<NodeId, DefId> ty_res;
    // Pattern binding NodeId  → its local DefId.
    std::unordered_map<NodeId, DefId> pat_local;

    // The def table itself.
    std::vector<Def> defs;
    DefId fresh(DefKind k, Symbol name, NodeId n, Span sp) {
        // defs[0] is reserved as the DEF_NONE sentinel (filled by Resolver ctor).
        DefId id = static_cast<DefId>(defs.size());
        defs.push_back({id, k, name, n, sp});
        return id;
    }
};

class Resolver {
public:
    Resolver(Interner& interner, DiagSink& sink);
    Resolutions resolve(ast::Crate& crate);

private:
    Interner& interner_;
    DiagSink& sink_;
    Resolutions res_;

    // Top-level items, keyed by name.
    std::unordered_map<Symbol, DefId> top_;
    // Builtin type names (i64, bool, ...)
    std::unordered_map<Symbol, DefId> builtins_;

    // Per-fn scope stack.
    struct Scope { std::unordered_map<Symbol, DefId> bindings; };
    std::vector<Scope> scopes_;

    void collect_items(ast::Crate& crate);
    void resolve_item(ast::Item& item);
    void resolve_fn(ast::Item& fn);
    void resolve_block(ast::Block& b);
    void resolve_stmt(ast::Stmt& s);
    void resolve_expr(ast::Expr& e);
    void resolve_type(ast::Type& t);
    void resolve_pat_introducing(ast::Pat& p);

    void push_scope() { scopes_.emplace_back(); }
    void pop_scope()  { scopes_.pop_back(); }
    void introduce(Symbol name, DefId def);
    DefId lookup_value(Symbol name) const;
    DefId lookup_type(Symbol name) const;

    void register_builtins();
};

} // namespace rc::resolve
