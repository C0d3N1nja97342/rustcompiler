// Lowering AST → MIR.
#pragma once
#include "rustc/ast/Ast.h"
#include "rustc/common/Diag.h"
#include "rustc/mir/Mir.h"
#include "rustc/resolve/Resolver.h"
#include "rustc/types/TypeCk.h"

namespace rc::mir {

class Lowerer {
public:
    Lowerer(Interner& interner,
            DiagSink& sink,
            ty::TyCtx& tcx,
            const resolve::Resolutions& res,
            const types::TypeInfo& info);
    Program lower(const ast::Crate& crate);

private:
    Interner& interner_;
    DiagSink& sink_;
    ty::TyCtx& tcx_;
    const resolve::Resolutions& res_;
    const types::TypeInfo& info_;
    Program prog_;

    // Per-fn lowering state.
    Function* fn_ = nullptr;
    BBId cur_bb_ = BB_INVALID;
    // local DefId → LocalId in current fn.
    std::unordered_map<DefId, LocalId> local_map_;
    // loop stack: (continue_bb, break_bb)
    std::vector<std::pair<BBId, BBId>> loops_;

    void lower_fn(const ast::Item& fn_item);
    Operand lower_block(const ast::Block& b, LocalId dst);
    void    lower_stmt(const ast::Stmt& s);
    Operand lower_expr_into(const ast::Expr& e, LocalId dst);
    Operand lower_expr_to_operand(const ast::Expr& e);
    Place   lower_lvalue(const ast::Expr& e);

    LocalId tmp(ty::Ty t);
    void    emit_assign(LocalId dst, Rvalue rv, Span sp);
    void    emit_use(LocalId dst, Operand op, Span sp);
    Operand op_copy(LocalId l) {
        Operand o; o.kind = OperandKind::Copy; o.place.local = l; return o;
    }
    Operand op_int(long long v, ty::Ty t) {
        Operand o; o.kind = OperandKind::Const; o.cknd = Operand::CInt;
        o.c_int.v = v; o.c_int.ty = t; return o;
    }
    Operand op_bool(bool v) {
        Operand o; o.kind = OperandKind::Const; o.cknd = Operand::CBool;
        o.c_bool.v = v; return o;
    }
    Operand op_unit() {
        Operand o; o.kind = OperandKind::Const; o.cknd = Operand::CUnit;
        return o;
    }
};

} // namespace rc::mir
