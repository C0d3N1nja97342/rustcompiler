// Recursive-descent parser with a Pratt expression core.
//
// Conventions in this file:
//   - peek()/cur() never advance. consume() always advances. eat(t) consumes
//     iff the next token has kind t and returns whether it did.
//   - On error we report once via error_here() and try to sync to a sensible
//     boundary. We never throw — a partial AST with diagnostics is fine, the
//     resolver will refuse to run if has_errors().
#include "rustc/parse/Parser.h"
#include <utility>

namespace rc {
using namespace ast;

Parser::Parser(std::vector<Token> tokens, Interner& it, DiagSink& s)
    : toks_(std::move(tokens)), interner_(it), sink_(s) {}

const Token& Parser::peek(std::size_t off) const {
    static Token eof = []{ Token t; t.kind = Tok::Eof; return t; }();
    if (pos_ + off >= toks_.size()) return eof;
    return toks_[pos_ + off];
}
bool Parser::eat(Tok k) {
    if (cur().kind == k) { ++pos_; return true; }
    return false;
}
Token Parser::consume() { return toks_[pos_++]; }
bool Parser::expect(Tok k, const char* what) {
    if (eat(k)) return true;
    error_here(std::string("expected ") + what);
    return false;
}
void Parser::error_here(const std::string& msg) {
    sink_.error(cur().span, msg);
}

void Parser::sync_to_item() {
    // Advance until we hit a token that can start an item, or EOF.
    while (!at(Tok::Eof)) {
        switch (cur().kind) {
            case Tok::KwFn: case Tok::KwStruct: case Tok::KwEnum:
            case Tok::KwTrait: case Tok::KwImpl: case Tok::KwUse:
            case Tok::KwMod: case Tok::KwConst: case Tok::KwStatic:
            case Tok::KwPub: case Tok::KwType: case Tok::KwUnsafe:
                return;
            default: ++pos_;
        }
    }
}
void Parser::sync_to_stmt_end() {
    int depth = 0;
    while (!at(Tok::Eof)) {
        if (at(Tok::LBrace)) ++depth;
        else if (at(Tok::RBrace)) {
            if (depth == 0) return;
            --depth;
        } else if (at(Tok::Semi) && depth == 0) { ++pos_; return; }
        ++pos_;
    }
}

// ---- Crate entry ---------------------------------------------------------

std::unique_ptr<Crate> Parser::parse_crate() {
    auto crate = std::make_unique<Crate>();
    crate_ = crate.get();
    while (!at(Tok::Eof)) {
        if (auto it = parse_item()) {
            crate->items.push_back(std::move(it));
        } else {
            sync_to_item();
        }
    }
    return crate;
}

// ---- Items ---------------------------------------------------------------

ItemPtr Parser::parse_item() {
    // Skip outer attributes #[...] — recorded as no-op for now.
    while (at(Tok::Pound)) {
        consume();
        if (eat(Tok::Bang)) { /* inner attr */ }
        if (!eat(Tok::LBracket)) { error_here("expected `[` in attribute"); return nullptr; }
        int depth = 1;
        while (!at(Tok::Eof) && depth > 0) {
            if (at(Tok::LBracket)) ++depth;
            else if (at(Tok::RBracket)) --depth;
            consume();
        }
    }

    bool is_pub = eat(Tok::KwPub);
    if (is_pub && at(Tok::LParen)) {
        // pub(crate) / pub(super) / pub(in path) — eat to matching )
        consume();
        int d = 1;
        while (!at(Tok::Eof) && d > 0) {
            if (at(Tok::LParen)) ++d;
            else if (at(Tok::RParen)) --d;
            consume();
        }
    }
    bool is_unsafe = eat(Tok::KwUnsafe);

    switch (cur().kind) {
        case Tok::KwFn:     return parse_fn(is_pub, is_unsafe);
        case Tok::KwStruct: return parse_struct(is_pub);
        case Tok::KwEnum:   return parse_enum(is_pub);
        case Tok::KwTrait:  return parse_trait(is_pub);
        case Tok::KwImpl:   return parse_impl();
        case Tok::KwUse:    return parse_use(is_pub);
        case Tok::KwMod:    return parse_mod(is_pub);
        case Tok::KwConst:  return parse_const_or_static(is_pub, false);
        case Tok::KwStatic: return parse_const_or_static(is_pub, true);
        case Tok::KwType:   return parse_type_alias(is_pub);
        default:
            error_here("expected an item (fn, struct, enum, ...)");
            return nullptr;
    }
}

void Parser::parse_generics(std::vector<GenericParam>& out) {
    if (!at(Tok::Lt)) return;
    consume();
    while (!at(Tok::Gt) && !at(Tok::Eof)) {
        GenericParam gp;
        if (at(Tok::Lifetime)) {
            gp.kind = GenericParam::Lifetime;
            gp.name = consume().ident;
        } else if (eat(Tok::KwConst)) {
            gp.kind = GenericParam::Const;
            if (at(Tok::Ident)) gp.name = consume().ident;
            expect(Tok::Colon, "`:`");
            gp.const_ty = parse_type();
        } else if (at(Tok::Ident)) {
            gp.kind = GenericParam::Type;
            gp.name = consume().ident;
            if (eat(Tok::Colon)) {
                while (!at(Tok::Comma) && !at(Tok::Gt) && !at(Tok::Eof)) {
                    gp.bounds.push_back(parse_type());
                    if (!eat(Tok::Plus)) break;
                }
            }
        } else {
            error_here("expected generic parameter");
            ++pos_;
        }
        out.push_back(std::move(gp));
        if (!eat(Tok::Comma)) break;
    }
    expect(Tok::Gt, "`>`");
}

void Parser::parse_where(std::vector<WhereClause>& out) {
    if (!eat(Tok::KwWhere)) return;
    while (!at(Tok::LBrace) && !at(Tok::Semi) && !at(Tok::Eof)) {
        WhereClause w;
        w.ty = parse_type();
        if (eat(Tok::Colon)) {
            while (!at(Tok::Comma) && !at(Tok::LBrace) && !at(Tok::Semi)) {
                w.bounds.push_back(parse_type());
                if (!eat(Tok::Plus)) break;
            }
        }
        out.push_back(std::move(w));
        if (!eat(Tok::Comma)) break;
    }
}

std::vector<Param> Parser::parse_fn_params() {
    std::vector<Param> params;
    expect(Tok::LParen, "`(`");
    while (!at(Tok::RParen) && !at(Tok::Eof)) {
        Param p;
        // self / &self / &mut self
        if (at(Tok::KwSelf) || (at(Tok::Amp) &&
            (peek(1).kind == Tok::KwSelf ||
             (peek(1).kind == Tok::KwMut && peek(2).kind == Tok::KwSelf) ||
             (peek(1).kind == Tok::Lifetime && peek(2).kind == Tok::KwSelf) ||
             (peek(1).kind == Tok::Lifetime && peek(2).kind == Tok::KwMut &&
              peek(3).kind == Tok::KwSelf)))) {
            p.is_self = true;
            if (eat(Tok::Amp)) {
                p.self_ref = true;
                if (at(Tok::Lifetime)) consume();
                if (eat(Tok::KwMut)) p.self_mut = true;
            }
            expect(Tok::KwSelf, "`self`");
            params.push_back(std::move(p));
            if (!eat(Tok::Comma)) break;
            continue;
        }
        p.pat = parse_pat();
        expect(Tok::Colon, "`:`");
        p.ty = parse_type();
        params.push_back(std::move(p));
        if (!eat(Tok::Comma)) break;
    }
    expect(Tok::RParen, "`)`");
    return params;
}

ItemPtr Parser::parse_fn(bool is_pub, bool is_unsafe) {
    auto it = std::make_unique<Item>();
    it->id = fresh();
    it->kind = ItemKind::Fn;
    it->is_pub = is_pub;
    it->is_unsafe = is_unsafe;
    Span lo = cur().span;
    expect(Tok::KwFn, "`fn`");
    if (!at(Tok::Ident)) {
        error_here("expected function name");
        sync_to_item();
        return nullptr;
    }
    it->name = consume().ident;
    parse_generics(it->generics);
    it->params = parse_fn_params();
    if (eat(Tok::Arrow)) it->ret_ty = parse_type();
    parse_where(it->where_clauses);
    if (at(Tok::LBrace)) {
        it->body = parse_block();
    } else {
        expect(Tok::Semi, "`;` or `{`");
    }
    it->span = Span::join(lo, cur().span);
    return it;
}

ItemPtr Parser::parse_struct(bool is_pub) {
    auto it = std::make_unique<Item>();
    it->id = fresh();
    it->kind = ItemKind::Struct;
    it->is_pub = is_pub;
    expect(Tok::KwStruct, "`struct`");
    if (!at(Tok::Ident)) { error_here("expected struct name"); return nullptr; }
    it->name = consume().ident;
    parse_generics(it->generics);
    if (eat(Tok::Semi)) {
        it->struct_shape = Item::Unit;
        return it;
    }
    if (eat(Tok::LParen)) {
        it->struct_shape = Item::Tuple;
        while (!at(Tok::RParen) && !at(Tok::Eof)) {
            StructField f;
            f.is_pub = eat(Tok::KwPub);
            f.ty = parse_type();
            it->fields.push_back(std::move(f));
            if (!eat(Tok::Comma)) break;
        }
        expect(Tok::RParen, "`)`");
        parse_where(it->where_clauses);
        expect(Tok::Semi, "`;`");
        return it;
    }
    parse_where(it->where_clauses);
    expect(Tok::LBrace, "`{`");
    it->struct_shape = Item::Braced;
    while (!at(Tok::RBrace) && !at(Tok::Eof)) {
        StructField f;
        f.is_pub = eat(Tok::KwPub);
        if (!at(Tok::Ident)) { error_here("expected field name"); break; }
        f.name = consume().ident;
        expect(Tok::Colon, "`:`");
        f.ty = parse_type();
        it->fields.push_back(std::move(f));
        if (!eat(Tok::Comma)) break;
    }
    expect(Tok::RBrace, "`}`");
    return it;
}

ItemPtr Parser::parse_enum(bool is_pub) {
    auto it = std::make_unique<Item>();
    it->id = fresh();
    it->kind = ItemKind::Enum;
    it->is_pub = is_pub;
    expect(Tok::KwEnum, "`enum`");
    if (!at(Tok::Ident)) { error_here("expected enum name"); return nullptr; }
    it->name = consume().ident;
    parse_generics(it->generics);
    parse_where(it->where_clauses);
    expect(Tok::LBrace, "`{`");
    while (!at(Tok::RBrace) && !at(Tok::Eof)) {
        EnumVariant v;
        if (!at(Tok::Ident)) { error_here("expected variant name"); break; }
        v.name = consume().ident;
        if (eat(Tok::LParen)) {
            v.shape = EnumVariant::Tuple;
            while (!at(Tok::RParen) && !at(Tok::Eof)) {
                StructField f; f.ty = parse_type();
                v.fields.push_back(std::move(f));
                if (!eat(Tok::Comma)) break;
            }
            expect(Tok::RParen, "`)`");
        } else if (eat(Tok::LBrace)) {
            v.shape = EnumVariant::Struct;
            while (!at(Tok::RBrace) && !at(Tok::Eof)) {
                StructField f;
                if (!at(Tok::Ident)) break;
                f.name = consume().ident;
                expect(Tok::Colon, "`:`");
                f.ty = parse_type();
                v.fields.push_back(std::move(f));
                if (!eat(Tok::Comma)) break;
            }
            expect(Tok::RBrace, "`}`");
        } else if (eat(Tok::Eq)) {
            v.discriminant = parse_expr();
        }
        it->variants.push_back(std::move(v));
        if (!eat(Tok::Comma)) break;
    }
    expect(Tok::RBrace, "`}`");
    return it;
}

ItemPtr Parser::parse_trait(bool is_pub) {
    auto it = std::make_unique<Item>();
    it->id = fresh();
    it->kind = ItemKind::Trait;
    it->is_pub = is_pub;
    expect(Tok::KwTrait, "`trait`");
    if (at(Tok::Ident)) it->name = consume().ident;
    parse_generics(it->generics);
    if (eat(Tok::Colon)) {
        // supertraits — discarded
        while (!at(Tok::LBrace) && !at(Tok::KwWhere) && !at(Tok::Eof)) {
            parse_type();
            if (!eat(Tok::Plus)) break;
        }
    }
    parse_where(it->where_clauses);
    expect(Tok::LBrace, "`{`");
    while (!at(Tok::RBrace) && !at(Tok::Eof)) {
        if (auto inner = parse_item()) it->trait_items.push_back(std::move(inner));
        else sync_to_stmt_end();
    }
    expect(Tok::RBrace, "`}`");
    return it;
}

ItemPtr Parser::parse_impl() {
    auto it = std::make_unique<Item>();
    it->id = fresh();
    it->kind = ItemKind::Impl;
    expect(Tok::KwImpl, "`impl`");
    parse_generics(it->generics);
    auto first_ty = parse_type();
    if (eat(Tok::KwFor)) {
        it->impl_trait = std::move(first_ty->path);   // path of the trait
        it->impl_self_ty = parse_type();
    } else {
        it->impl_self_ty = std::move(first_ty);
    }
    parse_where(it->where_clauses);
    expect(Tok::LBrace, "`{`");
    while (!at(Tok::RBrace) && !at(Tok::Eof)) {
        if (auto inner = parse_item()) it->impl_items.push_back(std::move(inner));
        else sync_to_stmt_end();
    }
    expect(Tok::RBrace, "`}`");
    return it;
}

ItemPtr Parser::parse_use(bool is_pub) {
    auto it = std::make_unique<Item>();
    it->id = fresh();
    it->kind = ItemKind::Use;
    it->is_pub = is_pub;
    expect(Tok::KwUse, "`use`");
    it->use_path = parse_path(false);
    if (eat(Tok::KwAs)) {
        if (at(Tok::Ident)) it->use_alias = consume().ident;
    } else if (eat(Tok::Star)) {
        it->use_glob = true;
    }
    expect(Tok::Semi, "`;`");
    return it;
}

ItemPtr Parser::parse_mod(bool is_pub) {
    auto it = std::make_unique<Item>();
    it->id = fresh();
    it->kind = ItemKind::Mod;
    it->is_pub = is_pub;
    expect(Tok::KwMod, "`mod`");
    if (at(Tok::Ident)) it->name = consume().ident;
    if (eat(Tok::Semi)) {
        it->mod_inline = false;
    } else {
        expect(Tok::LBrace, "`{`");
        while (!at(Tok::RBrace) && !at(Tok::Eof)) {
            if (auto child = parse_item()) it->mod_items.push_back(std::move(child));
            else sync_to_item();
        }
        expect(Tok::RBrace, "`}`");
    }
    return it;
}

ItemPtr Parser::parse_const_or_static(bool is_pub, bool is_static) {
    auto it = std::make_unique<Item>();
    it->id = fresh();
    it->kind = is_static ? ItemKind::Static : ItemKind::Const;
    it->is_pub = is_pub;
    consume(); // const / static
    if (is_static && eat(Tok::KwMut)) it->static_mut = true;
    if (!at(Tok::Ident)) { error_here("expected name"); return nullptr; }
    it->name = consume().ident;
    expect(Tok::Colon, "`:`");
    it->ty = parse_type();
    expect(Tok::Eq, "`=`");
    it->value = parse_expr();
    expect(Tok::Semi, "`;`");
    return it;
}

ItemPtr Parser::parse_type_alias(bool is_pub) {
    auto it = std::make_unique<Item>();
    it->id = fresh();
    it->kind = ItemKind::TypeAlias;
    it->is_pub = is_pub;
    consume(); // type
    if (!at(Tok::Ident)) { error_here("expected type name"); return nullptr; }
    it->name = consume().ident;
    parse_generics(it->generics);
    expect(Tok::Eq, "`=`");
    it->ty = parse_type();
    expect(Tok::Semi, "`;`");
    return it;
}

// ---- Types ---------------------------------------------------------------

std::vector<PathSeg> Parser::parse_path(bool /*in_type*/) {
    std::vector<PathSeg> segs;
    eat(Tok::ColonColon); // optional leading ::
    while (true) {
        PathSeg seg;
        if (at(Tok::Ident)) seg.name = consume().ident;
        else if (at(Tok::KwSelf)) { seg.name = consume().ident; }
        else if (at(Tok::KwSelfTy)) { seg.name = consume().ident; }
        else if (at(Tok::KwSuper)) { seg.name = consume().ident; }
        else if (at(Tok::KwCrate)) { seg.name = consume().ident; }
        else { error_here("expected path segment"); break; }

        // Optional turbofish ::<...>  or in type position bare <...>
        if (eat(Tok::ColonColon)) {
            if (eat(Tok::Lt)) {
                while (!at(Tok::Gt) && !at(Tok::Eof)) {
                    if (at(Tok::Lifetime)) consume();
                    else seg.generic_args.push_back(parse_type());
                    if (!eat(Tok::Comma)) break;
                }
                expect(Tok::Gt, "`>`");
                segs.push_back(std::move(seg));
                if (!eat(Tok::ColonColon)) break;
                continue;
            }
            segs.push_back(std::move(seg));
            continue;
        }
        segs.push_back(std::move(seg));
        break;
    }
    return segs;
}

TypePtr Parser::parse_type() {
    auto t = std::make_unique<Type>();
    t->id = fresh();
    Span lo = cur().span;

    if (eat(Tok::Underscore)) {
        t->kind = TypeKind::Infer;
    } else if (eat(Tok::LParen)) {
        if (eat(Tok::RParen)) {
            t->kind = TypeKind::Unit;
        } else {
            std::vector<TypePtr> elems;
            elems.push_back(parse_type());
            bool is_tuple = false;
            while (eat(Tok::Comma)) {
                is_tuple = true;
                if (at(Tok::RParen)) break;
                elems.push_back(parse_type());
            }
            expect(Tok::RParen, "`)`");
            if (!is_tuple && elems.size() == 1) {
                t = std::move(elems[0]);
            } else {
                t->kind = TypeKind::Tuple;
                t->elems = std::move(elems);
            }
        }
    } else if (eat(Tok::Bang)) {
        t->kind = TypeKind::Never;
    } else if (eat(Tok::Amp)) {
        t->kind = TypeKind::Ref;
        if (at(Tok::Lifetime)) { t->ref_lifetime = consume().ident; }
        if (eat(Tok::KwMut)) t->ref_mut = true;
        t->inner = parse_type();
    } else if (eat(Tok::Star)) {
        // *const T / *mut T  — accept and treat as ref-like for parsing only
        t->kind = TypeKind::Ref;
        if (eat(Tok::KwMut)) t->ref_mut = true;
        else eat(Tok::KwConst);
        t->inner = parse_type();
    } else if (eat(Tok::LBracket)) {
        auto inner = parse_type();
        if (eat(Tok::Semi)) {
            t->kind = TypeKind::Array;
            t->inner = std::move(inner);
            t->array_len = parse_expr();
        } else {
            t->kind = TypeKind::Slice;
            t->inner = std::move(inner);
        }
        expect(Tok::RBracket, "`]`");
    } else if (eat(Tok::KwFn)) {
        t->kind = TypeKind::Fn;
        expect(Tok::LParen, "`(`");
        while (!at(Tok::RParen) && !at(Tok::Eof)) {
            t->elems.push_back(parse_type());
            if (!eat(Tok::Comma)) break;
        }
        expect(Tok::RParen, "`)`");
        if (eat(Tok::Arrow)) t->ret = parse_type();
    } else if (eat(Tok::KwDyn) || eat(Tok::KwImpl)) {
        // dyn Trait / impl Trait — represented as a Path type for now
        t->kind = TypeKind::Path;
        t->path = parse_path(true);
        while (eat(Tok::Plus)) parse_type(); // bounds — discarded
    } else if (at(Tok::Ident) || at(Tok::KwSelfTy) || at(Tok::ColonColon) ||
               at(Tok::KwCrate) || at(Tok::KwSuper) || at(Tok::KwSelf)) {
        t->kind = TypeKind::Path;
        t->path = parse_path(true);
    } else {
        error_here("expected a type");
        t->kind = TypeKind::Infer;
    }
    t->span = Span::join(lo, cur().span);
    return t;
}

// ---- Patterns ------------------------------------------------------------

PatPtr Parser::parse_pat() {
    auto p = std::make_unique<Pat>();
    p->id = fresh();
    Span lo = cur().span;

    if (eat(Tok::Underscore)) {
        p->kind = PatKind::Wild;
    } else if (eat(Tok::Amp)) {
        p->kind = PatKind::Ref;
        if (eat(Tok::KwMut)) p->bind_mut = true;
        p->sub = parse_pat();
    } else if (at(Tok::IntLit) || at(Tok::KwTrue) || at(Tok::KwFalse) ||
               at(Tok::StrLit) || at(Tok::CharLit) ||
               (at(Tok::Minus) && peek(1).kind == Tok::IntLit)) {
        p->kind = PatKind::Lit;
        p->lit = parse_expr();
    } else if (eat(Tok::LParen)) {
        p->kind = PatKind::Tuple;
        while (!at(Tok::RParen) && !at(Tok::Eof)) {
            p->fields.push_back(parse_pat());
            if (!eat(Tok::Comma)) break;
        }
        expect(Tok::RParen, "`)`");
    } else if (at(Tok::Ident) || at(Tok::KwRef) || at(Tok::KwMut) ||
               at(Tok::KwSelfTy) || at(Tok::ColonColon)) {
        bool is_ref = eat(Tok::KwRef);
        bool is_mut = eat(Tok::KwMut);
        // Could be a binding, a path pattern, a tuple-struct, or a struct.
        // Lookahead: identifier followed by '(' or '{' or '::' is a path-pat.
        std::size_t save = pos_;
        std::vector<PathSeg> path = parse_path(false);
        if (path.size() == 1 && !at(Tok::LParen) && !at(Tok::LBrace) &&
            !at(Tok::At)) {
            // Plain binding
            p->kind = PatKind::Binding;
            p->bind_ref = is_ref;
            p->bind_mut = is_mut;
            p->bind_name = path[0].name;
        } else if (eat(Tok::LParen)) {
            p->kind = PatKind::TupleStruct;
            p->path = std::move(path);
            while (!at(Tok::RParen) && !at(Tok::Eof)) {
                p->fields.push_back(parse_pat());
                if (!eat(Tok::Comma)) break;
            }
            expect(Tok::RParen, "`)`");
        } else if (eat(Tok::LBrace)) {
            p->kind = PatKind::Struct;
            p->path = std::move(path);
            while (!at(Tok::RBrace) && !at(Tok::Eof)) {
                if (eat(Tok::DotDot)) break;
                if (!at(Tok::Ident)) break;
                Symbol fname = consume().ident;
                p->field_names.push_back(fname);
                if (eat(Tok::Colon)) p->fields.push_back(parse_pat());
                else {
                    auto sub = std::make_unique<Pat>();
                    sub->id = fresh();
                    sub->kind = PatKind::Binding;
                    sub->bind_name = fname;
                    p->fields.push_back(std::move(sub));
                }
                if (!eat(Tok::Comma)) break;
            }
            expect(Tok::RBrace, "`}`");
        } else if (eat(Tok::At)) {
            p->kind = PatKind::Binding;
            p->bind_ref = is_ref;
            p->bind_mut = is_mut;
            p->bind_name = path[0].name;
            p->sub = parse_pat();
        } else {
            (void)save;
            p->kind = PatKind::Path;
            p->path = std::move(path);
        }
    } else {
        error_here("expected a pattern");
        p->kind = PatKind::Wild;
    }

    // Range pattern  a..=b
    if (eat(Tok::DotDotEq) || eat(Tok::DotDot)) {
        // Convert prior pattern's literal into the lo end. We only support
        // ranges between literals; otherwise we discard.
        // Simplification: drop the range.
        parse_expr();
    }
    p->span = Span::join(lo, cur().span);
    return p;
}

// ---- Statements / Blocks -------------------------------------------------

std::unique_ptr<Block> Parser::parse_block() {
    auto b = std::make_unique<Block>();
    b->id = fresh();
    Span lo = cur().span;
    expect(Tok::LBrace, "`{`");
    while (!at(Tok::RBrace) && !at(Tok::Eof)) {
        // A trailing expression has no semicolon and is the last thing in
        // the block. We detect it after the fact: parse a statement, and if
        // the *next* statement turns out to be missing-semi-but-block-ending,
        // promote it.
        if (auto s = parse_stmt()) {
            if (s->kind == StmtKind::Expr && at(Tok::RBrace)) {
                b->trailing = std::move(s->expr);
            } else {
                b->stmts.push_back(std::move(s));
            }
        } else {
            sync_to_stmt_end();
        }
    }
    expect(Tok::RBrace, "`}`");
    b->span = Span::join(lo, cur().span);
    return b;
}

ast::StmtPtr Parser::parse_stmt() {
    auto s = std::make_unique<Stmt>();
    s->id = fresh();
    Span lo = cur().span;

    // Nested item statements
    switch (cur().kind) {
        case Tok::KwFn: case Tok::KwStruct: case Tok::KwEnum:
        case Tok::KwTrait: case Tok::KwImpl: case Tok::KwUse:
        case Tok::KwMod: case Tok::KwConst: case Tok::KwStatic:
        case Tok::KwType: {
            s->kind = StmtKind::Item;
            s->item = parse_item();
            s->span = Span::join(lo, cur().span);
            return s;
        }
        default: break;
    }

    if (eat(Tok::KwLet)) {
        s->kind = StmtKind::Let;
        s->let_pat = parse_pat();
        if (eat(Tok::Colon)) s->let_ty = parse_type();
        if (eat(Tok::Eq))    s->let_init = parse_expr();
        expect(Tok::Semi, "`;`");
        s->span = Span::join(lo, cur().span);
        return s;
    }

    // Expression statement.
    auto e = parse_expr();
    if (!e) return nullptr;
    if (eat(Tok::Semi)) {
        s->kind = StmtKind::ExprSemi;
    } else {
        s->kind = StmtKind::Expr;
    }
    s->expr = std::move(e);
    s->span = Span::join(lo, cur().span);
    return s;
}

// ---- Expressions (Pratt) -------------------------------------------------

namespace {
struct BPInfo { int lbp; int rbp; BinOp op; };
// Returns (lbp, rbp). Higher = tighter. We use rbp = lbp + 1 for left-assoc.
BPInfo binop_info(Tok t) {
    switch (t) {
        case Tok::PipePipe: return {2, 3, BinOp::Or};
        case Tok::AmpAmp:   return {4, 5, BinOp::And};
        case Tok::EqEq:     return {6, 7, BinOp::Eq};
        case Tok::Ne:       return {6, 7, BinOp::Ne};
        case Tok::Lt:       return {8, 9, BinOp::Lt};
        case Tok::Le:       return {8, 9, BinOp::Le};
        case Tok::Gt:       return {8, 9, BinOp::Gt};
        case Tok::Ge:       return {8, 9, BinOp::Ge};
        case Tok::Pipe:     return {10, 11, BinOp::BitOr};
        case Tok::Caret:    return {12, 13, BinOp::BitXor};
        case Tok::Amp:      return {14, 15, BinOp::BitAnd};
        case Tok::Shl:      return {16, 17, BinOp::Shl};
        case Tok::Shr:      return {16, 17, BinOp::Shr};
        case Tok::Plus:     return {18, 19, BinOp::Add};
        case Tok::Minus:    return {18, 19, BinOp::Sub};
        case Tok::Star:     return {20, 21, BinOp::Mul};
        case Tok::Slash:    return {20, 21, BinOp::Div};
        case Tok::Percent:  return {20, 21, BinOp::Rem};
        default:            return {0, 0, BinOp::Add};
    }
}
} // namespace

ast::ExprPtr Parser::parse_expr() { return parse_expr_bp(0); }

ast::ExprPtr Parser::parse_expr_bp(int min_bp) {
    auto lhs = parse_unary();
    if (!lhs) return nullptr;

    while (true) {
        // Assignment is right-associative and lowest precedence (bp 1).
        if (at(Tok::Eq) || at(Tok::PlusEq) || at(Tok::MinusEq) ||
            at(Tok::StarEq) || at(Tok::SlashEq) || at(Tok::PercentEq) ||
            at(Tok::AmpEq) || at(Tok::PipeEq) || at(Tok::CaretEq) ||
            at(Tok::ShlEq) || at(Tok::ShrEq)) {
            if (min_bp > 1) break;
            Tok op_tok = cur().kind;
            consume();
            auto rhs = parse_expr_bp(1);
            auto e = std::make_unique<Expr>();
            e->id = fresh();
            e->span = Span::join(lhs->span, rhs ? rhs->span : lhs->span);
            if (op_tok == Tok::Eq) {
                e->kind = ExprKind::Assign;
            } else {
                e->kind = ExprKind::AssignOp;
                switch (op_tok) {
                    case Tok::PlusEq:    e->bin_op = BinOp::Add; break;
                    case Tok::MinusEq:   e->bin_op = BinOp::Sub; break;
                    case Tok::StarEq:    e->bin_op = BinOp::Mul; break;
                    case Tok::SlashEq:   e->bin_op = BinOp::Div; break;
                    case Tok::PercentEq: e->bin_op = BinOp::Rem; break;
                    case Tok::AmpEq:     e->bin_op = BinOp::BitAnd; break;
                    case Tok::PipeEq:    e->bin_op = BinOp::BitOr; break;
                    case Tok::CaretEq:   e->bin_op = BinOp::BitXor; break;
                    case Tok::ShlEq:     e->bin_op = BinOp::Shl; break;
                    case Tok::ShrEq:     e->bin_op = BinOp::Shr; break;
                    default: break;
                }
            }
            e->lhs = std::move(lhs);
            e->rhs = std::move(rhs);
            lhs = std::move(e);
            continue;
        }
        // Cast: expr as Type (bp ~22)
        if (at(Tok::KwAs)) {
            if (min_bp > 22) break;
            consume();
            auto ty = parse_type();
            auto e = std::make_unique<Expr>();
            e->id = fresh();
            e->kind = ExprKind::Cast;
            e->span = Span::join(lhs->span, ty->span);
            e->lhs = std::move(lhs);
            e->cast_ty = std::move(ty);
            lhs = std::move(e);
            continue;
        }

        BPInfo info = binop_info(cur().kind);
        if (info.lbp == 0 || info.lbp < min_bp) break;
        consume();
        auto rhs = parse_expr_bp(info.rbp);
        auto e = std::make_unique<Expr>();
        e->id = fresh();
        e->kind = ExprKind::Binary;
        e->bin_op = info.op;
        e->span = Span::join(lhs->span, rhs ? rhs->span : lhs->span);
        e->lhs = std::move(lhs);
        e->rhs = std::move(rhs);
        lhs = std::move(e);
    }
    return lhs;
}

ast::ExprPtr Parser::parse_unary() {
    Span lo = cur().span;
    if (eat(Tok::Minus)) {
        auto e = std::make_unique<Expr>();
        e->id = fresh();
        e->kind = ExprKind::Unary;
        e->un_op = UnOp::Neg;
        e->lhs = parse_unary();
        e->span = Span::join(lo, e->lhs ? e->lhs->span : lo);
        return e;
    }
    if (eat(Tok::Bang)) {
        auto e = std::make_unique<Expr>();
        e->id = fresh();
        e->kind = ExprKind::Unary;
        e->un_op = UnOp::Not;
        e->lhs = parse_unary();
        e->span = Span::join(lo, e->lhs ? e->lhs->span : lo);
        return e;
    }
    if (eat(Tok::Star)) {
        auto e = std::make_unique<Expr>();
        e->id = fresh();
        e->kind = ExprKind::Unary;
        e->un_op = UnOp::Deref;
        e->lhs = parse_unary();
        e->span = Span::join(lo, e->lhs ? e->lhs->span : lo);
        return e;
    }
    if (eat(Tok::Amp)) {
        auto e = std::make_unique<Expr>();
        e->id = fresh();
        e->kind = ExprKind::Ref;
        e->ref_mut = eat(Tok::KwMut);
        e->lhs = parse_unary();
        e->span = Span::join(lo, e->lhs ? e->lhs->span : lo);
        return e;
    }
    auto a = parse_atom();
    if (!a) return nullptr;
    return parse_postfix(std::move(a));
}

ast::ExprPtr Parser::parse_postfix(ast::ExprPtr lhs) {
    while (true) {
        if (eat(Tok::LParen)) {
            auto e = std::make_unique<Expr>();
            e->id = fresh();
            e->kind = ExprKind::Call;
            e->callee = std::move(lhs);
            while (!at(Tok::RParen) && !at(Tok::Eof)) {
                e->args.push_back(parse_expr());
                if (!eat(Tok::Comma)) break;
            }
            expect(Tok::RParen, "`)`");
            e->span = Span::join(e->callee->span, cur().span);
            lhs = std::move(e);
        } else if (eat(Tok::Dot)) {
            // .ident, .ident(args), .0
            if (at(Tok::IntLit)) {
                auto e = std::make_unique<Expr>();
                e->id = fresh();
                e->kind = ExprKind::Field;
                e->lhs = std::move(lhs);
                e->tuple_index = static_cast<unsigned>(consume().int_val);
                e->span = Span::join(e->lhs->span, cur().span);
                lhs = std::move(e);
            } else if (at(Tok::Ident)) {
                Symbol name = consume().ident;
                if (eat(Tok::LParen)) {
                    auto e = std::make_unique<Expr>();
                    e->id = fresh();
                    e->kind = ExprKind::MethodCall;
                    e->callee = std::move(lhs);
                    e->method_name = name;
                    while (!at(Tok::RParen) && !at(Tok::Eof)) {
                        e->args.push_back(parse_expr());
                        if (!eat(Tok::Comma)) break;
                    }
                    expect(Tok::RParen, "`)`");
                    e->span = Span::join(e->callee->span, cur().span);
                    lhs = std::move(e);
                } else {
                    auto e = std::make_unique<Expr>();
                    e->id = fresh();
                    e->kind = ExprKind::Field;
                    e->lhs = std::move(lhs);
                    e->field_name = name;
                    e->span = Span::join(e->lhs->span, cur().span);
                    lhs = std::move(e);
                }
            } else {
                error_here("expected field name");
                break;
            }
        } else if (eat(Tok::LBracket)) {
            auto e = std::make_unique<Expr>();
            e->id = fresh();
            e->kind = ExprKind::Index;
            e->lhs = std::move(lhs);
            e->rhs = parse_expr();
            expect(Tok::RBracket, "`]`");
            e->span = Span::join(e->lhs->span, cur().span);
            lhs = std::move(e);
        } else if (at(Tok::Question)) {
            consume();
            auto e = std::make_unique<Expr>();
            e->id = fresh();
            e->kind = ExprKind::Unary;
            e->un_op = UnOp::Not;          // placeholder — `?` not lowered
            e->lhs = std::move(lhs);
            lhs = std::move(e);
        } else {
            break;
        }
    }
    return lhs;
}

ast::ExprPtr Parser::parse_atom() {
    Span lo = cur().span;
    auto e = std::make_unique<Expr>();
    e->id = fresh();

    switch (cur().kind) {
        case Tok::IntLit: {
            Token t = consume();
            e->kind = ExprKind::LitInt;
            e->int_val = t.int_val;
            e->int_suffix = t.int_suffix;
            e->span = t.span;
            return e;
        }
        case Tok::FloatLit: {
            Token t = consume();
            e->kind = ExprKind::LitFloat;
            e->float_val = t.float_val;
            e->float_suffix = t.float_suffix;
            e->span = t.span;
            return e;
        }
        case Tok::KwTrue:  consume(); e->kind = ExprKind::LitBool; e->bool_val = true;  e->span = lo; return e;
        case Tok::KwFalse: consume(); e->kind = ExprKind::LitBool; e->bool_val = false; e->span = lo; return e;
        case Tok::StrLit: case Tok::RawStrLit: {
            Token t = consume();
            e->kind = ExprKind::LitStr;
            e->str_val = std::move(t.str_val);
            e->span = t.span;
            return e;
        }
        case Tok::CharLit: {
            Token t = consume();
            e->kind = ExprKind::LitChar;
            e->str_val = std::move(t.str_val);
            e->span = t.span;
            return e;
        }
        case Tok::LParen: {
            consume();
            if (eat(Tok::RParen)) {
                e->kind = ExprKind::LitUnit;
                e->span = Span::join(lo, cur().span);
                return e;
            }
            auto first = parse_expr();
            if (eat(Tok::Comma)) {
                e->kind = ExprKind::Tuple;
                if (first) e->elems.push_back(std::move(first));
                while (!at(Tok::RParen) && !at(Tok::Eof)) {
                    e->elems.push_back(parse_expr());
                    if (!eat(Tok::Comma)) break;
                }
                expect(Tok::RParen, "`)`");
                e->span = Span::join(lo, cur().span);
                return e;
            }
            expect(Tok::RParen, "`)`");
            return first; // parenthesised expression
        }
        case Tok::LBracket: {
            consume();
            if (eat(Tok::RBracket)) {
                e->kind = ExprKind::Array;
                e->span = Span::join(lo, cur().span);
                return e;
            }
            auto first = parse_expr();
            if (eat(Tok::Semi)) {
                e->kind = ExprKind::Repeat;
                e->repeat_elem = std::move(first);
                e->repeat_count = parse_expr();
                expect(Tok::RBracket, "`]`");
            } else {
                e->kind = ExprKind::Array;
                if (first) e->elems.push_back(std::move(first));
                while (eat(Tok::Comma)) {
                    if (at(Tok::RBracket)) break;
                    e->elems.push_back(parse_expr());
                }
                expect(Tok::RBracket, "`]`");
            }
            e->span = Span::join(lo, cur().span);
            return e;
        }
        case Tok::LBrace: return parse_block_expr();
        case Tok::KwIf:    return parse_if();
        case Tok::KwWhile: return parse_while();
        case Tok::KwLoop:  return parse_loop();
        case Tok::KwFor:   return parse_for();
        case Tok::KwMatch: return parse_match();
        case Tok::KwReturn: return parse_return();
        case Tok::KwBreak: {
            consume();
            e->kind = ExprKind::Break;
            if (at(Tok::Lifetime)) e->break_label = consume().ident;
            if (!at(Tok::Semi) && !at(Tok::Comma) && !at(Tok::RParen) &&
                !at(Tok::RBrace) && !at(Tok::RBracket)) {
                e->value = parse_expr();
            }
            e->span = Span::join(lo, cur().span);
            return e;
        }
        case Tok::KwContinue: {
            consume();
            e->kind = ExprKind::Continue;
            if (at(Tok::Lifetime)) e->break_label = consume().ident;
            e->span = Span::join(lo, cur().span);
            return e;
        }
        case Tok::Ident: case Tok::KwSelf: case Tok::KwSelfTy:
        case Tok::ColonColon: case Tok::KwCrate: case Tok::KwSuper: {
            e->kind = ExprKind::Path;
            e->path = parse_path(false);
            e->span = Span::join(lo, cur().span);
            return e;
        }
        case Tok::KwUnsafe: {
            consume();
            return parse_block_expr();
        }
        case Tok::KwMove: {
            // closure with explicit `move`
            consume();
            // Expect `|` for closure parameters.
            // We don't model `|` as a delimiter token — fall through to error.
            error_here("closures (`|...|`) are not supported in this compiler");
            e->kind = ExprKind::LitUnit;
            return e;
        }
        case Tok::Pipe: case Tok::PipePipe: {
            error_here("closures (`|...|`) are not supported in this compiler");
            consume();
            e->kind = ExprKind::LitUnit;
            return e;
        }
        default:
            error_here("expected an expression");
            e->kind = ExprKind::LitUnit;
            e->span = lo;
            return e;
    }
}

ast::ExprPtr Parser::parse_block_expr() {
    auto e = std::make_unique<Expr>();
    e->id = fresh();
    e->kind = ExprKind::Block;
    e->block = parse_block();
    e->span = e->block->span;
    return e;
}

ast::ExprPtr Parser::parse_if() {
    Span lo = cur().span;
    expect(Tok::KwIf, "`if`");
    auto e = std::make_unique<Expr>();
    e->id = fresh();
    e->kind = ExprKind::If;
    e->cond = parse_expr_bp(1); // forbid `=` in cond — assignment is bp 1, so 1+ excludes it? actually min_bp=1 still allows; rustc forbids by syntactic special-case. Good enough for us.
    e->then_branch = parse_block_expr();
    if (eat(Tok::KwElse)) {
        if (at(Tok::KwIf)) {
            e->else_branch = parse_if();
        } else {
            e->else_branch = parse_block_expr();
        }
    }
    e->span = Span::join(lo, cur().span);
    return e;
}

ast::ExprPtr Parser::parse_while() {
    Span lo = cur().span;
    expect(Tok::KwWhile, "`while`");
    auto e = std::make_unique<Expr>();
    e->id = fresh();
    e->kind = ExprKind::While;
    e->cond = parse_expr_bp(1);
    e->then_branch = parse_block_expr();
    e->span = Span::join(lo, cur().span);
    return e;
}

ast::ExprPtr Parser::parse_loop() {
    Span lo = cur().span;
    expect(Tok::KwLoop, "`loop`");
    auto e = std::make_unique<Expr>();
    e->id = fresh();
    e->kind = ExprKind::Loop;
    e->then_branch = parse_block_expr();
    e->span = Span::join(lo, cur().span);
    return e;
}

ast::ExprPtr Parser::parse_for() {
    Span lo = cur().span;
    expect(Tok::KwFor, "`for`");
    auto e = std::make_unique<Expr>();
    e->id = fresh();
    e->kind = ExprKind::For;
    e->for_pat = parse_pat();
    expect(Tok::KwIn, "`in`");
    e->for_iter = parse_expr_bp(1);
    e->then_branch = parse_block_expr();
    e->span = Span::join(lo, cur().span);
    return e;
}

ast::ExprPtr Parser::parse_match() {
    Span lo = cur().span;
    expect(Tok::KwMatch, "`match`");
    auto e = std::make_unique<Expr>();
    e->id = fresh();
    e->kind = ExprKind::Match;
    e->cond = parse_expr_bp(1);
    expect(Tok::LBrace, "`{`");
    while (!at(Tok::RBrace) && !at(Tok::Eof)) {
        MatchArm arm;
        arm.pat = parse_pat();
        // | alt patterns — discarded; first only.
        while (eat(Tok::Pipe)) parse_pat();
        if (eat(Tok::KwIf)) arm.guard = parse_expr();
        expect(Tok::FatArrow, "`=>`");
        arm.body = parse_expr();
        e->arms.push_back(std::move(arm));
        // arms separated by , (optional after a block expr)
        eat(Tok::Comma);
    }
    expect(Tok::RBrace, "`}`");
    e->span = Span::join(lo, cur().span);
    return e;
}

ast::ExprPtr Parser::parse_return() {
    Span lo = cur().span;
    expect(Tok::KwReturn, "`return`");
    auto e = std::make_unique<Expr>();
    e->id = fresh();
    e->kind = ExprKind::Return;
    if (!at(Tok::Semi) && !at(Tok::Comma) && !at(Tok::RParen) &&
        !at(Tok::RBrace) && !at(Tok::RBracket) && !at(Tok::Eof)) {
        e->value = parse_expr();
    }
    e->span = Span::join(lo, cur().span);
    return e;
}

} // namespace rc
