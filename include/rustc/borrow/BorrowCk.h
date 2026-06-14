// Borrow checker — placeholder.
// In real rustc this is the most subtle phase; here we only scaffold the
// interface so the driver pipeline matches the architecture diagram. The
// implementation rejects any use of `&` / `&mut` and otherwise returns clean.
#pragma once
#include "rustc/ast/Ast.h"
#include "rustc/common/Diag.h"

namespace rc::borrow {

class BorrowCk {
public:
    explicit BorrowCk(DiagSink& sink) : sink_(sink) {}
    void check(const ast::Crate& crate);

private:
    DiagSink& sink_;
    void visit_expr(const ast::Expr& e);
    void visit_block(const ast::Block& b);
    void visit_item(const ast::Item& it);
};

} // namespace rc::borrow
