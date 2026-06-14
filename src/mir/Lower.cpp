#include "rustc/mir/Lower.h"
#include <sstream>

namespace rc::mir {
using namespace ast;

Lowerer::Lowerer(Interner& it, DiagSink& s, ty::TyCtx& tcx,
                 const resolve::Resolutions& res, const types::TypeInfo& info)
    : interner_(it), sink_(s), tcx_(tcx), res_(res), info_(info) {}

LocalId Lowerer::tmp(ty::Ty t) {
    return fn_->new_local(t, Symbol{}, false);
}

void Lowerer::emit_assign(LocalId dst, Rvalue rv, Span sp) {
    Stmt s; s.kind = StmtKind::Assign; s.dst.local = dst;
    s.rv = std::move(rv); s.span = sp;
    fn_->blocks[cur_bb_].stmts.push_back(std::move(s));
}

void Lowerer::emit_use(LocalId dst, Operand op, Span sp) {
    Rvalue rv; rv.kind = RvalueKind::Use; rv.a = std::move(op);
    rv.ty = fn_->locals[dst].ty;
    emit_assign(dst, std::move(rv), sp);
}

Program Lowerer::lower(const ast::Crate& crate) {
    for (auto& it : crate.items) {
        if (it->kind == ItemKind::Fn && it->body) lower_fn(*it);
    }
    return std::move(prog_);
}

static BinOp ast2mir(ast::BinOp op) {
    using A = ast::BinOp;
    using M = mir::BinOp;
    switch (op) {
        case A::Add: return M::Add; case A::Sub: return M::Sub;
        case A::Mul: return M::Mul; case A::Div: return M::Div;
        case A::Rem: return M::Rem;
        case A::BitAnd: return M::BitAnd; case A::BitOr: return M::BitOr;
        case A::BitXor: return M::BitXor;
        case A::Shl: return M::Shl; case A::Shr: return M::Shr;
        case A::Eq: return M::Eq; case A::Ne: return M::Ne;
        case A::Lt: return M::Lt; case A::Le: return M::Le;
        case A::Gt: return M::Gt; case A::Ge: return M::Ge;
        case A::And: case A::Or: return M::BitAnd; // handled separately
    }
    return M::Add;
}

void Lowerer::lower_fn(const ast::Item& fn_item) {
    auto f = std::make_unique<Function>();
    fn_ = f.get();
    fn_->name = fn_item.name;

    // Find DefId.
    DefId def = DEF_NONE;
    for (auto& d : res_.defs) if (d.node == fn_item.id) { def = d.id; break; }
    fn_->def_id = def;

    auto sig_it = info_.fn_sigs.find(def);
    if (sig_it == info_.fn_sigs.end()) return;
    fn_->ret_ty = sig_it->second.ret;
    for (auto t : sig_it->second.params) fn_->param_tys.push_back(t);

    // local 0 = return slot
    fn_->new_local(fn_->ret_ty, Symbol{}, true);
    // params
    for (size_t i = 0; i < fn_item.params.size(); ++i) {
        const auto& p = fn_item.params[i];
        ty::Ty pt = sig_it->second.params[i];
        LocalId l = fn_->new_local(pt, Symbol{}, true);
        if (p.pat && p.pat->kind == PatKind::Binding) {
            auto pl = res_.pat_local.find(p.pat->id);
            if (pl != res_.pat_local.end()) local_map_[pl->second] = l;
        }
    }

    BBId entry = fn_->new_block();
    cur_bb_ = entry;

    // Lower the body into local 0 (return slot).
    lower_block(*fn_item.body, /*dst*/ 0);

    // Terminate the current block with Return if not already terminated.
    if (cur_bb_ != BB_INVALID) {
        auto& term = fn_->blocks[cur_bb_].term;
        if (term.kind == TermKind::Return && term.target == BB_INVALID &&
            fn_->blocks[cur_bb_].stmts.empty()) {
            // already a fresh Return — fine
        }
        term.kind = TermKind::Return;
    }

    DefId fid = fn_->def_id;
    prog_.by_def[fid] = prog_.fns.size();
    prog_.fns.push_back(std::move(f));
    fn_ = nullptr;
    local_map_.clear();
}

Operand Lowerer::lower_block(const ast::Block& b, LocalId dst) {
    for (auto& s : b.stmts) lower_stmt(*s);
    if (b.trailing) {
        return lower_expr_into(*b.trailing, dst);
    }
    // No trailing → unit. Write unit into dst (if dst is unit).
    Operand u = op_unit();
    if (fn_->locals[dst].ty.id == tcx_.unit.id) emit_use(dst, u, b.span);
    return u;
}

void Lowerer::lower_stmt(const ast::Stmt& s) {
    switch (s.kind) {
        case ast::StmtKind::Let: {
            // Allocate a local for the binding.
            if (!s.let_pat || s.let_pat->kind != PatKind::Binding) {
                if (s.let_pat) sink_.error(s.let_pat->span,
                    "only plain `let name` patterns are lowered");
                return;
            }
            auto pl = res_.pat_local.find(s.let_pat->id);
            if (pl == res_.pat_local.end()) return;
            DefId def = pl->second;
            ty::Ty t = info_.local_ty.count(def) ? info_.local_ty.at(def) : tcx_.error;
            LocalId l = fn_->new_local(t, s.let_pat->bind_name, s.let_pat->bind_mut);
            local_map_[def] = l;
            if (s.let_init) lower_expr_into(*s.let_init, l);
            break;
        }
        case ast::StmtKind::Expr: case ast::StmtKind::ExprSemi: {
            // Discard result.
            if (!s.expr) return;
            ty::Ty t = info_.expr_ty.count(s.expr->id) ?
                       info_.expr_ty.at(s.expr->id) : tcx_.unit;
            LocalId discard = tmp(t);
            lower_expr_into(*s.expr, discard);
            break;
        }
        case ast::StmtKind::Item: break;
    }
}

Operand Lowerer::lower_expr_to_operand(const ast::Expr& e) {
    using K = ExprKind;
    if (e.kind == K::LitInt) {
        ty::Ty t = info_.expr_ty.count(e.id) ? info_.expr_ty.at(e.id) : tcx_.i64;
        return op_int(e.int_val, t);
    }
    if (e.kind == K::LitBool) return op_bool(e.bool_val);
    if (e.kind == K::LitUnit) return op_unit();
    if (e.kind == K::Path) {
        auto it = res_.expr_res.find(e.id);
        if (it != res_.expr_res.end()) {
            auto lm = local_map_.find(it->second);
            if (lm != local_map_.end()) return op_copy(lm->second);
        }
    }
    // Otherwise lower into a fresh temp first.
    ty::Ty t = info_.expr_ty.count(e.id) ? info_.expr_ty.at(e.id) : tcx_.error;
    LocalId l = tmp(t);
    return lower_expr_into(e, l);
}

Operand Lowerer::lower_expr_into(const ast::Expr& e, LocalId dst) {
    using K = ExprKind;
    Span sp = e.span;
    switch (e.kind) {
        case K::LitInt: {
            ty::Ty t = info_.expr_ty.count(e.id) ? info_.expr_ty.at(e.id) : tcx_.i64;
            emit_use(dst, op_int(e.int_val, t), sp);
            return op_copy(dst);
        }
        case K::LitBool:
            emit_use(dst, op_bool(e.bool_val), sp);
            return op_copy(dst);
        case K::LitUnit:
            emit_use(dst, op_unit(), sp);
            return op_copy(dst);
        case K::Path: {
            auto op = lower_expr_to_operand(e);
            emit_use(dst, op, sp);
            return op_copy(dst);
        }
        case K::Binary: {
            // Short-circuit && / ||
            if (e.bin_op == ast::BinOp::And || e.bin_op == ast::BinOp::Or) {
                BBId rhs_bb = fn_->new_block();
                BBId end_bb = fn_->new_block();
                Operand lhs = lower_expr_to_operand(*e.lhs);
                emit_use(dst, lhs, sp);
                Terminator& t = fn_->blocks[cur_bb_].term;
                t.kind = TermKind::If;
                t.cond = op_copy(dst);
                t.span = sp;
                if (e.bin_op == ast::BinOp::And) {
                    t.then_bb = rhs_bb;
                    t.else_bb = end_bb;
                } else {
                    t.then_bb = end_bb;
                    t.else_bb = rhs_bb;
                }
                cur_bb_ = rhs_bb;
                Operand rhs = lower_expr_to_operand(*e.rhs);
                emit_use(dst, rhs, sp);
                fn_->blocks[cur_bb_].term.kind = TermKind::Goto;
                fn_->blocks[cur_bb_].term.target = end_bb;
                cur_bb_ = end_bb;
                return op_copy(dst);
            }
            Operand a = lower_expr_to_operand(*e.lhs);
            Operand b = lower_expr_to_operand(*e.rhs);
            Rvalue rv;
            rv.kind = RvalueKind::Bin;
            rv.a = std::move(a); rv.b = std::move(b);
            rv.bin = ast2mir(e.bin_op);
            rv.ty = fn_->locals[dst].ty;
            emit_assign(dst, std::move(rv), sp);
            return op_copy(dst);
        }
        case K::Unary: {
            Operand a = lower_expr_to_operand(*e.lhs);
            Rvalue rv;
            rv.kind = RvalueKind::Un;
            rv.a = std::move(a);
            rv.un = e.un_op == ast::UnOp::Neg ? UnOp::Neg : UnOp::Not;
            rv.ty = fn_->locals[dst].ty;
            emit_assign(dst, std::move(rv), sp);
            return op_copy(dst);
        }
        case K::Cast: {
            // Integer width changes are no-ops here (we always use 64-bit slots).
            Operand a = lower_expr_to_operand(*e.lhs);
            emit_use(dst, a, sp);
            return op_copy(dst);
        }
        case K::Assign: {
            // Only direct local writes are supported.
            Place p = lower_lvalue(*e.lhs);
            Operand rhs = lower_expr_to_operand(*e.rhs);
            emit_use(p.local, rhs, sp);
            emit_use(dst, op_unit(), sp);
            return op_copy(dst);
        }
        case K::AssignOp: {
            Place p = lower_lvalue(*e.lhs);
            Operand rhs = lower_expr_to_operand(*e.rhs);
            Rvalue rv;
            rv.kind = RvalueKind::Bin;
            rv.a = op_copy(p.local);
            rv.b = std::move(rhs);
            rv.bin = ast2mir(e.bin_op);
            rv.ty = fn_->locals[p.local].ty;
            emit_assign(p.local, std::move(rv), sp);
            emit_use(dst, op_unit(), sp);
            return op_copy(dst);
        }
        case K::Block:
            return lower_block(*e.block, dst);
        case K::If: {
            Operand cond = lower_expr_to_operand(*e.cond);
            BBId then_bb = fn_->new_block();
            BBId else_bb = fn_->new_block();
            BBId end_bb  = fn_->new_block();
            auto& t = fn_->blocks[cur_bb_].term;
            t.kind = TermKind::If; t.cond = cond;
            t.then_bb = then_bb; t.else_bb = else_bb; t.span = sp;
            // then
            cur_bb_ = then_bb;
            lower_expr_into(*e.then_branch, dst);
            fn_->blocks[cur_bb_].term.kind = TermKind::Goto;
            fn_->blocks[cur_bb_].term.target = end_bb;
            // else
            cur_bb_ = else_bb;
            if (e.else_branch) lower_expr_into(*e.else_branch, dst);
            else               emit_use(dst, op_unit(), sp);
            fn_->blocks[cur_bb_].term.kind = TermKind::Goto;
            fn_->blocks[cur_bb_].term.target = end_bb;
            cur_bb_ = end_bb;
            return op_copy(dst);
        }
        case K::While: {
            BBId head_bb = fn_->new_block();
            BBId body_bb = fn_->new_block();
            BBId end_bb  = fn_->new_block();
            fn_->blocks[cur_bb_].term.kind = TermKind::Goto;
            fn_->blocks[cur_bb_].term.target = head_bb;
            cur_bb_ = head_bb;
            Operand cond = lower_expr_to_operand(*e.cond);
            auto& t = fn_->blocks[cur_bb_].term;
            t.kind = TermKind::If; t.cond = cond;
            t.then_bb = body_bb; t.else_bb = end_bb; t.span = sp;

            loops_.push_back({head_bb, end_bb});
            cur_bb_ = body_bb;
            lower_expr_into(*e.then_branch, /*dst*/ tmp(tcx_.unit));
            fn_->blocks[cur_bb_].term.kind = TermKind::Goto;
            fn_->blocks[cur_bb_].term.target = head_bb;
            loops_.pop_back();

            cur_bb_ = end_bb;
            emit_use(dst, op_unit(), sp);
            return op_copy(dst);
        }
        case K::Loop: {
            BBId body_bb = fn_->new_block();
            BBId end_bb  = fn_->new_block();
            fn_->blocks[cur_bb_].term.kind = TermKind::Goto;
            fn_->blocks[cur_bb_].term.target = body_bb;
            loops_.push_back({body_bb, end_bb});
            cur_bb_ = body_bb;
            lower_expr_into(*e.then_branch, /*dst*/ tmp(tcx_.unit));
            fn_->blocks[cur_bb_].term.kind = TermKind::Goto;
            fn_->blocks[cur_bb_].term.target = body_bb;
            loops_.pop_back();
            cur_bb_ = end_bb;
            emit_use(dst, op_unit(), sp);
            return op_copy(dst);
        }
        case K::Break: {
            if (loops_.empty()) {
                sink_.error(sp, "`break` outside of a loop");
                return op_unit();
            }
            fn_->blocks[cur_bb_].term.kind = TermKind::Goto;
            fn_->blocks[cur_bb_].term.target = loops_.back().second;
            // Allocate a dead block to continue lowering into, so subsequent
            // statements after `break` don't trip over a terminated block.
            cur_bb_ = fn_->new_block();
            return op_unit();
        }
        case K::Continue: {
            if (loops_.empty()) {
                sink_.error(sp, "`continue` outside of a loop");
                return op_unit();
            }
            fn_->blocks[cur_bb_].term.kind = TermKind::Goto;
            fn_->blocks[cur_bb_].term.target = loops_.back().first;
            cur_bb_ = fn_->new_block();
            return op_unit();
        }
        case K::Return: {
            if (e.value) lower_expr_into(*e.value, /*dst=*/0);
            else         emit_use(0, op_unit(), sp);
            fn_->blocks[cur_bb_].term.kind = TermKind::Return;
            cur_bb_ = fn_->new_block();
            return op_unit();
        }
        case K::Call: {
            // Only direct calls to a known fn DefId are supported.
            DefId callee_def = DEF_NONE;
            if (e.callee->kind == K::Path) {
                auto it = res_.expr_res.find(e.callee->id);
                if (it != res_.expr_res.end()) callee_def = it->second;
            }
            if (callee_def == DEF_NONE) {
                sink_.error(sp, "indirect calls are not supported");
                emit_use(dst, op_unit(), sp);
                return op_copy(dst);
            }
            Rvalue rv;
            rv.kind = RvalueKind::Call;
            rv.callee = callee_def;
            rv.ty = fn_->locals[dst].ty;
            for (auto& a : e.args) rv.args.push_back(lower_expr_to_operand(*a));
            emit_assign(dst, std::move(rv), sp);
            return op_copy(dst);
        }
        default:
            sink_.error(sp, "expression form not supported in MIR lowering");
            emit_use(dst, op_unit(), sp);
            return op_copy(dst);
    }
}

Place Lowerer::lower_lvalue(const ast::Expr& e) {
    Place p;
    if (e.kind == ast::ExprKind::Path) {
        auto it = res_.expr_res.find(e.id);
        if (it != res_.expr_res.end()) {
            auto lm = local_map_.find(it->second);
            if (lm != local_map_.end()) {
                p.local = lm->second;
                return p;
            }
        }
    }
    sink_.error(e.span, "this is not a supported assignment target");
    return p;
}

// ---- Pretty printer ------------------------------------------------------

static const char* binop_str(BinOp o) {
    switch (o) {
        case BinOp::Add: return "Add"; case BinOp::Sub: return "Sub";
        case BinOp::Mul: return "Mul"; case BinOp::Div: return "Div";
        case BinOp::Rem: return "Rem";
        case BinOp::BitAnd: return "BitAnd"; case BinOp::BitOr: return "BitOr";
        case BinOp::BitXor: return "BitXor";
        case BinOp::Shl: return "Shl"; case BinOp::Shr: return "Shr";
        case BinOp::Eq: return "Eq"; case BinOp::Ne: return "Ne";
        case BinOp::Lt: return "Lt"; case BinOp::Le: return "Le";
        case BinOp::Gt: return "Gt"; case BinOp::Ge: return "Ge";
    }
    return "?";
}

static void dump_operand(std::ostream& os, const Operand& o, const ty::TyCtx&,
                         const Interner&) {
    if (o.kind == OperandKind::Copy) os << "_" << o.place.local;
    else if (o.cknd == Operand::CInt) os << "const " << o.c_int.v;
    else if (o.cknd == Operand::CBool) os << (o.c_bool.v ? "const true" : "const false");
    else os << "const ()";
}

std::string dump(const Program& p, const Interner& interner, const ty::TyCtx& tcx) {
    std::ostringstream os;
    for (auto& fp : p.fns) {
        const auto& f = *fp;
        os << "fn " << interner.str(f.name) << "(";
        for (size_t i = 0; i < f.param_tys.size(); ++i) {
            if (i) os << ", ";
            os << "_" << (i + 1) << ": " << tcx.to_string(f.param_tys[i], interner);
        }
        os << ") -> " << tcx.to_string(f.ret_ty, interner) << " {\n";
        for (size_t i = 0; i < f.locals.size(); ++i) {
            os << "  let _" << i;
            if (f.locals[i].name.id) os << " /* " << interner.str(f.locals[i].name) << " */";
            os << ": " << tcx.to_string(f.locals[i].ty, interner) << ";\n";
        }
        for (size_t bi = 0; bi < f.blocks.size(); ++bi) {
            const auto& b = f.blocks[bi];
            os << "  bb" << bi << ": {\n";
            for (auto& s : b.stmts) {
                os << "    _" << s.dst.local << " = ";
                if (s.rv.kind == RvalueKind::Use) {
                    dump_operand(os, s.rv.a, tcx, interner);
                } else if (s.rv.kind == RvalueKind::Bin) {
                    os << binop_str(s.rv.bin) << "(";
                    dump_operand(os, s.rv.a, tcx, interner); os << ", ";
                    dump_operand(os, s.rv.b, tcx, interner); os << ")";
                } else if (s.rv.kind == RvalueKind::Un) {
                    os << (s.rv.un == UnOp::Neg ? "Neg(" : "Not(");
                    dump_operand(os, s.rv.a, tcx, interner); os << ")";
                } else if (s.rv.kind == RvalueKind::Call) {
                    os << "Call(def#" << s.rv.callee << ", [";
                    for (size_t i = 0; i < s.rv.args.size(); ++i) {
                        if (i) os << ", ";
                        dump_operand(os, s.rv.args[i], tcx, interner);
                    }
                    os << "])";
                }
                os << ";\n";
            }
            os << "    ";
            switch (b.term.kind) {
                case TermKind::Goto: os << "goto -> bb" << b.term.target; break;
                case TermKind::If:
                    os << "if ";
                    dump_operand(os, b.term.cond, tcx, interner);
                    os << " -> [bb" << b.term.then_bb << ", bb" << b.term.else_bb << "]";
                    break;
                case TermKind::Return: os << "return"; break;
                case TermKind::Unreachable: os << "unreachable"; break;
            }
            os << ";\n  }\n";
        }
        os << "}\n";
    }
    return os.str();
}

} // namespace rc::mir
