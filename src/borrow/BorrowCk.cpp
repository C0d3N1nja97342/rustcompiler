#include "rustc/borrow/BorrowCk.h"

namespace rc::borrow {

void BorrowCk::check(const ast::Crate& crate) {
    for (auto& it : crate.items) visit_item(*it);
}

void BorrowCk::visit_item(const ast::Item& it) {
    if (it.kind == ast::ItemKind::Fn && it.body) visit_block(*it.body);
}

void BorrowCk::visit_block(const ast::Block& b) {
    for (auto& s : b.stmts) {
        if (s->expr)     visit_expr(*s->expr);
        if (s->let_init) visit_expr(*s->let_init);
    }
    if (b.trailing) visit_expr(*b.trailing);
}

void BorrowCk::visit_expr(const ast::Expr& e) {
    using K = ast::ExprKind;
    if (e.kind == K::Ref) {
        // Real rustc would track borrows here. We accept the &/&mut and
        // report no errors in this scaffold; the type checker has already
        // refused to lower &-typed values, so MIR will never see them.
    }
    if (e.lhs)         visit_expr(*e.lhs);
    if (e.rhs)         visit_expr(*e.rhs);
    if (e.cond)        visit_expr(*e.cond);
    if (e.then_branch) visit_expr(*e.then_branch);
    if (e.else_branch) visit_expr(*e.else_branch);
    if (e.callee)      visit_expr(*e.callee);
    for (auto& a : e.args)  visit_expr(*a);
    for (auto& el : e.elems) visit_expr(*el);
    if (e.value)       visit_expr(*e.value);
    if (e.block)       visit_block(*e.block);
    for (auto& arm : e.arms) {
        if (arm.guard) visit_expr(*arm.guard);
        if (arm.body)  visit_expr(*arm.body);
    }
}

} // namespace rc::borrow
