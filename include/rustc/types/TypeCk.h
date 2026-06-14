// Type checker.
//
// Tiny inference: each expression node gets a Ty. We unify on `let` annotations,
// fn return types, condition is `bool`, both arms of an `if` agree, etc. There
// are no inference variables proper — we assign integers a default of `i64`
// when the context doesn't pin them, and we eagerly fail on unknowns.
//
// The checker also enforces "supported in lowering" — if you use a struct or a
// reference, we accept it in earlier phases but here we emit a clear error
// rather than silently producing wrong code.
#pragma once
#include "rustc/ast/Ast.h"
#include "rustc/common/Diag.h"
#include "rustc/resolve/Resolver.h"
#include "rustc/types/Ty.h"
#include <unordered_map>

namespace rc::types {

struct TypeInfo {
    // expr/pat NodeId → its Ty
    std::unordered_map<NodeId, ty::Ty> expr_ty;
    std::unordered_map<NodeId, ty::Ty> pat_ty;
    // fn DefId → signature
    struct FnSig {
        std::vector<ty::Ty> params;
        ty::Ty ret;
    };
    std::unordered_map<DefId, FnSig> fn_sigs;
    // local DefId → declared Ty
    std::unordered_map<DefId, ty::Ty> local_ty;
};

class TypeCk {
public:
    TypeCk(Interner& interner,
           DiagSink& sink,
           ty::TyCtx& tcx,
           const resolve::Resolutions& res);
    TypeInfo check(ast::Crate& crate);

private:
    Interner& interner_;
    DiagSink& sink_;
    ty::TyCtx& tcx_;
    const resolve::Resolutions& res_;
    TypeInfo info_;

    // Currently-checked fn return type (for `return e`).
    ty::Ty cur_ret_ty_;

    void collect_signatures(ast::Crate& crate);
    void check_item(ast::Item& it);
    void check_fn(ast::Item& fn);
    ty::Ty check_block(ast::Block& b, ty::Ty expected);
    void   check_stmt(ast::Stmt& s);
    ty::Ty check_expr(ast::Expr& e, ty::Ty expected);
    ty::Ty lower_ast_type(const ast::Type& t);
    ty::Ty lower_path_as_ty(const std::vector<ast::PathSeg>& path, Span sp);

    bool unify(ty::Ty got, ty::Ty expected, Span sp, const char* ctx);
    void unsupported(Span sp, const char* what);
};

} // namespace rc::types
