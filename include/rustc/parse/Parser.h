// Parser — recursive descent + Pratt expression parsing.
// Produces an ast::Crate. Recovers on errors by skipping to a sync point
// (semicolon or matching brace) so the rest of the file still parses.
#pragma once
#include "rustc/ast/Ast.h"
#include "rustc/common/Diag.h"
#include "rustc/common/Symbol.h"
#include "rustc/lex/Token.h"
#include <memory>
#include <vector>

namespace rc {

class Parser {
public:
    Parser(std::vector<Token> tokens, Interner& interner, DiagSink& sink);
    std::unique_ptr<ast::Crate> parse_crate();

private:
    std::vector<Token> toks_;
    std::size_t pos_ = 0;
    Interner& interner_;
    DiagSink& sink_;
    ast::Crate* crate_ = nullptr;

    // Token stream helpers.
    const Token& peek(std::size_t off = 0) const;
    const Token& cur() const { return peek(0); }
    bool at(Tok k) const { return cur().kind == k; }
    bool eat(Tok k);
    Token consume();
    bool expect(Tok k, const char* what);
    void error_here(const std::string& msg);
    void sync_to_item();
    void sync_to_stmt_end();

    // Items
    ast::ItemPtr parse_item();
    ast::ItemPtr parse_fn(bool is_pub, bool is_unsafe);
    ast::ItemPtr parse_struct(bool is_pub);
    ast::ItemPtr parse_enum(bool is_pub);
    ast::ItemPtr parse_trait(bool is_pub);
    ast::ItemPtr parse_impl();
    ast::ItemPtr parse_use(bool is_pub);
    ast::ItemPtr parse_mod(bool is_pub);
    ast::ItemPtr parse_const_or_static(bool is_pub, bool is_static);
    ast::ItemPtr parse_type_alias(bool is_pub);

    void parse_generics(std::vector<ast::GenericParam>& out);
    void parse_where(std::vector<ast::WhereClause>& out);
    std::vector<ast::Param> parse_fn_params();

    // Types
    ast::TypePtr parse_type();
    std::vector<ast::PathSeg> parse_path(bool in_type);

    // Patterns
    ast::PatPtr parse_pat();

    // Statements
    std::unique_ptr<ast::Block> parse_block();
    ast::StmtPtr parse_stmt();

    // Expressions (Pratt)
    ast::ExprPtr parse_expr();
    ast::ExprPtr parse_expr_bp(int min_bp);
    ast::ExprPtr parse_unary();
    ast::ExprPtr parse_postfix(ast::ExprPtr lhs);
    ast::ExprPtr parse_atom();
    ast::ExprPtr parse_if();
    ast::ExprPtr parse_while();
    ast::ExprPtr parse_loop();
    ast::ExprPtr parse_for();
    ast::ExprPtr parse_match();
    ast::ExprPtr parse_block_expr();
    ast::ExprPtr parse_return();

    // Helpers
    NodeId fresh() { return crate_->fresh_id(); }
};

} // namespace rc
