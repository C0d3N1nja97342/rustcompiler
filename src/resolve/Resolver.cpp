#include "rustc/resolve/Resolver.h"

namespace rc::resolve {
using namespace ast;

Resolver::Resolver(Interner& it, DiagSink& s) : interner_(it), sink_(s) {
    // Reserve def id 0 as the DEF_NONE sentinel so a real def never has id 0.
    res_.defs.push_back({DEF_NONE, DefKind::BuiltinTy, Symbol{}, NODE_NONE, Span{}});
    register_builtins();
}

void Resolver::register_builtins() {
    auto add = [&](Symbol name) {
        DefId d = res_.fresh(DefKind::BuiltinTy, name, NODE_NONE, Span{});
        builtins_[name] = d;
    };
    add(interner_.kw_i64);
    add(interner_.kw_i32);
    add(interner_.kw_u64);
    add(interner_.kw_u32);
    add(interner_.kw_isize);
    add(interner_.kw_usize);
    add(interner_.kw_bool);
    add(interner_.intern("i8"));
    add(interner_.intern("i16"));
    add(interner_.intern("u8"));
    add(interner_.intern("u16"));
    add(interner_.intern("char"));
    add(interner_.intern("str"));
}

Resolutions Resolver::resolve(ast::Crate& crate) {
    collect_items(crate);
    for (auto& it : crate.items) resolve_item(*it);
    return std::move(res_);
}

void Resolver::collect_items(ast::Crate& crate) {
    for (auto& it : crate.items) {
        if (it->name.id == 0) continue;
        DefKind k;
        switch (it->kind) {
            case ItemKind::Fn:        k = DefKind::Fn; break;
            case ItemKind::Struct:    k = DefKind::Struct; break;
            case ItemKind::Enum:      k = DefKind::Enum; break;
            case ItemKind::Trait:     k = DefKind::Trait; break;
            case ItemKind::Const:     k = DefKind::Const; break;
            case ItemKind::Static:    k = DefKind::Static; break;
            case ItemKind::TypeAlias: k = DefKind::TypeAlias; break;
            default: continue;        // impl/use/mod don't bind a name here
        }
        if (top_.count(it->name)) {
            sink_.error(it->span, "duplicate top-level item `" +
                                  interner_.str(it->name) + "`");
            continue;
        }
        DefId d = res_.fresh(k, it->name, it->id, it->span);
        top_[it->name] = d;
    }
}

void Resolver::introduce(Symbol name, DefId def) {
    if (scopes_.empty()) scopes_.emplace_back();
    scopes_.back().bindings[name] = def;
}

DefId Resolver::lookup_value(Symbol name) const {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
        auto f = it->bindings.find(name);
        if (f != it->bindings.end()) return f->second;
    }
    auto f = top_.find(name);
    if (f != top_.end()) return f->second;
    return DEF_NONE;
}

DefId Resolver::lookup_type(Symbol name) const {
    auto f = top_.find(name);
    if (f != top_.end()) return f->second;
    auto b = builtins_.find(name);
    if (b != builtins_.end()) return b->second;
    return DEF_NONE;
}

void Resolver::resolve_item(ast::Item& it) {
    switch (it.kind) {
        case ItemKind::Fn:        resolve_fn(it); break;
        case ItemKind::Struct:
            for (auto& f : it.fields) if (f.ty) resolve_type(*f.ty);
            break;
        case ItemKind::Enum:
            for (auto& v : it.variants)
                for (auto& f : v.fields) if (f.ty) resolve_type(*f.ty);
            break;
        case ItemKind::Const: case ItemKind::Static:
            if (it.ty) resolve_type(*it.ty);
            // We don't resolve the initializer here — would need const-eval scaffolding.
            break;
        case ItemKind::TypeAlias:
            if (it.ty) resolve_type(*it.ty);
            break;
        case ItemKind::Trait:
            for (auto& inner : it.trait_items) resolve_item(*inner);
            break;
        case ItemKind::Impl:
            if (it.impl_self_ty) resolve_type(*it.impl_self_ty);
            for (auto& inner : it.impl_items) resolve_item(*inner);
            break;
        default: break;
    }
}

void Resolver::resolve_type(ast::Type& t) {
    switch (t.kind) {
        case TypeKind::Path: {
            if (t.path.empty()) return;
            DefId d = lookup_type(t.path.front().name);
            if (d == DEF_NONE) {
                sink_.error(t.span, "cannot find type `" +
                                    interner_.str(t.path.front().name) + "`");
            } else {
                res_.ty_res[t.id] = d;
            }
            for (auto& seg : t.path)
                for (auto& a : seg.generic_args) resolve_type(*a);
            break;
        }
        case TypeKind::Ref:
        case TypeKind::Array:
        case TypeKind::Slice:
            if (t.inner) resolve_type(*t.inner);
            break;
        case TypeKind::Tuple:
            for (auto& e : t.elems) resolve_type(*e);
            break;
        case TypeKind::Fn:
            for (auto& e : t.elems) resolve_type(*e);
            if (t.ret) resolve_type(*t.ret);
            break;
        default: break;
    }
}

void Resolver::resolve_pat_introducing(ast::Pat& p) {
    switch (p.kind) {
        case PatKind::Wild: case PatKind::Lit: case PatKind::Path: break;
        case PatKind::Binding: {
            DefId d = res_.fresh(DefKind::Local, p.bind_name, p.id, p.span);
            res_.pat_local[p.id] = d;
            introduce(p.bind_name, d);
            if (p.sub) resolve_pat_introducing(*p.sub);
            break;
        }
        case PatKind::Tuple: case PatKind::TupleStruct: case PatKind::Struct:
            for (auto& f : p.fields) resolve_pat_introducing(*f);
            break;
        case PatKind::Ref:
            if (p.sub) resolve_pat_introducing(*p.sub);
            break;
        case PatKind::Range: break;
    }
}

void Resolver::resolve_fn(ast::Item& fn) {
    push_scope();
    for (auto& p : fn.params) {
        if (p.is_self) continue;
        if (p.ty) resolve_type(*p.ty);
        if (p.pat) resolve_pat_introducing(*p.pat);
    }
    if (fn.ret_ty) resolve_type(*fn.ret_ty);
    if (fn.body) resolve_block(*fn.body);
    pop_scope();
}

void Resolver::resolve_block(ast::Block& b) {
    push_scope();
    for (auto& s : b.stmts) resolve_stmt(*s);
    if (b.trailing) resolve_expr(*b.trailing);
    pop_scope();
}

void Resolver::resolve_stmt(ast::Stmt& s) {
    switch (s.kind) {
        case StmtKind::Let:
            if (s.let_ty)   resolve_type(*s.let_ty);
            if (s.let_init) resolve_expr(*s.let_init);
            if (s.let_pat)  resolve_pat_introducing(*s.let_pat);
            break;
        case StmtKind::Expr: case StmtKind::ExprSemi:
            if (s.expr) resolve_expr(*s.expr);
            break;
        case StmtKind::Item:
            // Nested items aren't supported; just walk.
            if (s.item) resolve_item(*s.item);
            break;
    }
}

void Resolver::resolve_expr(ast::Expr& e) {
    using K = ExprKind;
    switch (e.kind) {
        case K::LitInt: case K::LitBool: case K::LitFloat:
        case K::LitStr: case K::LitChar: case K::LitUnit: break;
        case K::Path: {
            if (e.path.empty()) break;
            if (e.path.size() == 1) {
                DefId d = lookup_value(e.path[0].name);
                if (d == DEF_NONE) {
                    sink_.error(e.span, "cannot find name `" +
                                        interner_.str(e.path[0].name) + "`");
                } else {
                    res_.expr_res[e.id] = d;
                }
            } else {
                // Multi-segment paths (Foo::bar) resolve to a top-level def by last seg.
                DefId d = lookup_value(e.path.back().name);
                if (d == DEF_NONE) {
                    // Fall back to first seg (e.g. just `Foo`).
                    d = lookup_value(e.path.front().name);
                }
                if (d != DEF_NONE) res_.expr_res[e.id] = d;
            }
            break;
        }
        case K::Binary: case K::Assign: case K::AssignOp:
            if (e.lhs) resolve_expr(*e.lhs);
            if (e.rhs) resolve_expr(*e.rhs);
            break;
        case K::Unary: case K::Ref: case K::Cast:
            if (e.lhs) resolve_expr(*e.lhs);
            if (e.cast_ty) resolve_type(*e.cast_ty);
            break;
        case K::Call:
            if (e.callee) resolve_expr(*e.callee);
            for (auto& a : e.args) resolve_expr(*a);
            break;
        case K::MethodCall:
            if (e.callee) resolve_expr(*e.callee);
            for (auto& a : e.args) resolve_expr(*a);
            break;
        case K::Field: case K::Index:
            if (e.lhs) resolve_expr(*e.lhs);
            if (e.rhs) resolve_expr(*e.rhs);
            break;
        case K::Block:
            if (e.block) resolve_block(*e.block);
            break;
        case K::If:
            if (e.cond) resolve_expr(*e.cond);
            if (e.then_branch) resolve_expr(*e.then_branch);
            if (e.else_branch) resolve_expr(*e.else_branch);
            break;
        case K::While:
            if (e.cond) resolve_expr(*e.cond);
            if (e.then_branch) resolve_expr(*e.then_branch);
            break;
        case K::Loop:
            if (e.then_branch) resolve_expr(*e.then_branch);
            break;
        case K::For:
            if (e.for_iter) resolve_expr(*e.for_iter);
            push_scope();
            if (e.for_pat) resolve_pat_introducing(*e.for_pat);
            if (e.then_branch) resolve_expr(*e.then_branch);
            pop_scope();
            break;
        case K::Match:
            if (e.cond) resolve_expr(*e.cond);
            for (auto& arm : e.arms) {
                push_scope();
                if (arm.pat) resolve_pat_introducing(*arm.pat);
                if (arm.guard) resolve_expr(*arm.guard);
                if (arm.body)  resolve_expr(*arm.body);
                pop_scope();
            }
            break;
        case K::Return: case K::Break:
            if (e.value) resolve_expr(*e.value);
            break;
        case K::Continue: break;
        case K::Tuple: case K::Array:
            for (auto& el : e.elems) resolve_expr(*el);
            break;
        case K::Repeat:
            if (e.repeat_elem) resolve_expr(*e.repeat_elem);
            if (e.repeat_count) resolve_expr(*e.repeat_count);
            break;
        case K::Range:
            if (e.lhs) resolve_expr(*e.lhs);
            if (e.rhs) resolve_expr(*e.rhs);
            break;
        case K::Closure:
            sink_.error(e.span, "closures are not supported in this compiler");
            break;
    }
}

} // namespace rc::resolve
