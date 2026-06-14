// Note: TyCtx and TypeCk live together in this file because they're tightly
// coupled and small. Splitting would just multiply the boilerplate.
#include "rustc/types/TypeCk.h"
#include <sstream>

namespace rc::ty {

std::size_t TyCtx::KeyHash::operator()(const Key& k) const noexcept {
    std::size_t h = std::hash<int>{}((int)k.k);
    auto mix = [&](std::size_t x) { h ^= x + 0x9e3779b97f4a7c15ULL + (h<<6) + (h>>2); };
    mix(std::hash<int>{}(k.bits));
    mix(std::hash<bool>{}(k.mut_));
    mix(std::hash<uint32_t>{}(k.pointee));
    mix(std::hash<uint32_t>{}(k.adt));
    mix(std::hash<uint32_t>{}(k.param));
    mix(std::hash<uint32_t>{}(k.ret));
    for (auto e : k.elems) mix(std::hash<uint32_t>{}(e));
    return h;
}

TyCtx::Key TyCtx::key_of(const TyData& d) const {
    Key k;
    k.k = d.kind;
    k.bits = d.int_bits;
    k.mut_ = d.ref_mut;
    k.pointee = d.pointee.id;
    k.adt = d.adt_def;
    k.param = d.param_name.id;
    k.ret = d.ret.id;
    k.elems.reserve(d.elems.size());
    for (auto e : d.elems) k.elems.push_back(e.id);
    return k;
}

TyCtx::TyCtx() {
    // [0] = error sentinel, [1] = unit, etc. We allocate without intern.
    auto raw = [&](TyData d) {
        Ty t; t.id = (uint32_t)data_.size();
        data_.push_back(std::move(d));
        intern_.emplace(key_of(data_.back()), t.id);
        return t;
    };
    {
        TyData d; d.kind = Kind::Error;
        error = raw(std::move(d));
    }
    { TyData d; d.kind = Kind::Unit;  unit  = raw(std::move(d)); }
    { TyData d; d.kind = Kind::Bool;  bool_ = raw(std::move(d)); }
    { TyData d; d.kind = Kind::Never; never = raw(std::move(d)); }

    auto mk_signed = [&](int bits) {
        TyData d; d.kind = Kind::Int; d.int_bits = bits; return mk(std::move(d));
    };
    auto mk_unsigned = [&](int bits) {
        TyData d; d.kind = Kind::UInt; d.int_bits = bits; return mk(std::move(d));
    };
    i8 = mk_signed(8);   i16 = mk_signed(16);
    i32 = mk_signed(32); i64 = mk_signed(64);
    u8 = mk_unsigned(8); u16 = mk_unsigned(16);
    u32 = mk_unsigned(32); u64 = mk_unsigned(64);
}

Ty TyCtx::mk(TyData d) {
    Key k = key_of(d);
    auto it = intern_.find(k);
    if (it != intern_.end()) return Ty{it->second};
    Ty t; t.id = (uint32_t)data_.size();
    data_.push_back(std::move(d));
    intern_.emplace(std::move(k), t.id);
    return t;
}

Ty TyCtx::mk_int(int bits) {
    TyData d; d.kind = Kind::Int; d.int_bits = bits; return mk(std::move(d));
}
Ty TyCtx::mk_uint(int bits) {
    TyData d; d.kind = Kind::UInt; d.int_bits = bits; return mk(std::move(d));
}
Ty TyCtx::mk_ref(Ty pointee, bool mut) {
    TyData d; d.kind = Kind::Ref; d.pointee = pointee; d.ref_mut = mut;
    return mk(std::move(d));
}
Ty TyCtx::mk_tuple(std::vector<Ty> elems) {
    TyData d; d.kind = Kind::Tuple; d.elems = std::move(elems);
    return mk(std::move(d));
}
Ty TyCtx::mk_fn(std::vector<Ty> params, Ty ret) {
    TyData d; d.kind = Kind::Fn; d.elems = std::move(params); d.ret = ret;
    return mk(std::move(d));
}

std::string TyCtx::to_string(Ty t, const Interner&) const {
    const auto& d = data(t);
    std::ostringstream os;
    switch (d.kind) {
        case Kind::Error: os << "<error>"; break;
        case Kind::Unit:  os << "()"; break;
        case Kind::Bool:  os << "bool"; break;
        case Kind::Never: os << "!"; break;
        case Kind::Int:   os << "i" << d.int_bits; break;
        case Kind::UInt:  os << "u" << d.int_bits; break;
        case Kind::Str:   os << "str"; break;
        case Kind::Tuple: {
            os << "(";
            for (size_t i = 0; i < d.elems.size(); ++i) {
                if (i) os << ", ";
                os << to_string(d.elems[i], Interner{});
            }
            os << (d.elems.size() == 1 ? ",)" : ")");
            break;
        }
        case Kind::Ref:
            os << "&" << (d.ref_mut ? "mut " : "")
               << to_string(d.pointee, Interner{});
            break;
        case Kind::Fn: {
            os << "fn(";
            for (size_t i = 0; i < d.elems.size(); ++i) {
                if (i) os << ", ";
                os << to_string(d.elems[i], Interner{});
            }
            os << ") -> " << to_string(d.ret, Interner{});
            break;
        }
        default: os << "<unsupported>"; break;
    }
    return os.str();
}

} // namespace rc::ty

// ---------------------------------------------------------------------------

namespace rc::types {
using namespace ast;

TypeCk::TypeCk(Interner& it, DiagSink& s, ty::TyCtx& tcx,
               const resolve::Resolutions& res)
    : interner_(it), sink_(s), tcx_(tcx), res_(res), cur_ret_ty_(tcx_.unit) {}

void TypeCk::unsupported(Span sp, const char* what) {
    sink_.error(sp, std::string("`") + what + "` is parsed but not supported "
                                              "by the type checker yet");
}

bool TypeCk::unify(ty::Ty got, ty::Ty expected, Span sp, const char* ctx) {
    if (got.id == tcx_.error.id || expected.id == tcx_.error.id) return true;
    if (got.id == tcx_.never.id) return true; // never unifies with anything
    if (got.id == expected.id) return true;
    sink_.error(sp, std::string("type mismatch in ") + ctx +
                    ": expected `" + tcx_.to_string(expected, interner_) +
                    "`, got `" + tcx_.to_string(got, interner_) + "`");
    return false;
}

ty::Ty TypeCk::lower_path_as_ty(const std::vector<PathSeg>& path, Span sp) {
    if (path.empty()) return tcx_.error;
    Symbol n = path.back().name;
    if (n == interner_.kw_i64 || n == interner_.kw_isize) return tcx_.i64;
    if (n == interner_.kw_i32) return tcx_.i32;
    if (n == interner_.kw_u64 || n == interner_.kw_usize) return tcx_.u64;
    if (n == interner_.kw_u32) return tcx_.u32;
    if (n == interner_.intern("i8"))  return tcx_.i8;
    if (n == interner_.intern("i16")) return tcx_.i16;
    if (n == interner_.intern("u8"))  return tcx_.u8;
    if (n == interner_.intern("u16")) return tcx_.u16;
    if (n == interner_.kw_bool) return tcx_.bool_;
    sink_.error(sp, "type `" + interner_.str(n) +
                    "` is not supported (only i*/u*/bool are lowered)");
    return tcx_.error;
}

ty::Ty TypeCk::lower_ast_type(const ast::Type& t) {
    switch (t.kind) {
        case TypeKind::Unit:  return tcx_.unit;
        case TypeKind::Never: return tcx_.never;
        case TypeKind::Path:  return lower_path_as_ty(t.path, t.span);
        case TypeKind::Tuple: {
            std::vector<ty::Ty> es;
            for (auto& e : t.elems) es.push_back(lower_ast_type(*e));
            return tcx_.mk_tuple(std::move(es));
        }
        case TypeKind::Ref: {
            ty::Ty inner = t.inner ? lower_ast_type(*t.inner) : tcx_.error;
            // Keep type, but reject downstream.
            return tcx_.mk_ref(inner, t.ref_mut);
        }
        case TypeKind::Fn: {
            std::vector<ty::Ty> ps;
            for (auto& e : t.elems) ps.push_back(lower_ast_type(*e));
            ty::Ty r = t.ret ? lower_ast_type(*t.ret) : tcx_.unit;
            return tcx_.mk_fn(std::move(ps), r);
        }
        case TypeKind::Infer:
            sink_.error(t.span, "type inference (`_`) not supported here");
            return tcx_.error;
        default:
            unsupported(t.span, "this type form");
            return tcx_.error;
    }
}

void TypeCk::collect_signatures(ast::Crate& crate) {
    for (auto& it : crate.items) {
        if (it->kind != ItemKind::Fn) continue;
        if (!it->generics.empty()) {
            sink_.error(it->span, "generic functions are not supported");
        }
        TypeInfo::FnSig sig;
        for (auto& p : it->params) {
            if (p.is_self) {
                sink_.error(it->span, "`self` parameters are not supported");
                sig.params.push_back(tcx_.error);
                continue;
            }
            sig.params.push_back(p.ty ? lower_ast_type(*p.ty) : tcx_.error);
        }
        sig.ret = it->ret_ty ? lower_ast_type(*it->ret_ty) : tcx_.unit;
        // We need this fn's DefId. Find it by NodeId in resolutions.
        DefId def = DEF_NONE;
        for (auto& d : res_.defs) {
            if (d.node == it->id) { def = d.id; break; }
        }
        if (def != DEF_NONE) info_.fn_sigs[def] = std::move(sig);
    }
}

TypeInfo TypeCk::check(ast::Crate& crate) {
    collect_signatures(crate);
    for (auto& it : crate.items) check_item(*it);
    return std::move(info_);
}

void TypeCk::check_item(ast::Item& it) {
    if (it.kind == ItemKind::Fn) check_fn(it);
    // struct/enum/trait/impl: parse-only at this stage
}

void TypeCk::check_fn(ast::Item& fn) {
    if (!fn.body) return;
    DefId def = DEF_NONE;
    for (auto& d : res_.defs)
        if (d.node == fn.id) { def = d.id; break; }
    if (def == DEF_NONE) return;
    auto& sig = info_.fn_sigs[def];
    cur_ret_ty_ = sig.ret;

    // Bind param locals to their types.
    size_t i = 0;
    for (auto& p : fn.params) {
        if (p.is_self) { ++i; continue; }
        if (p.pat && p.pat->kind == PatKind::Binding) {
            auto it = res_.pat_local.find(p.pat->id);
            if (it != res_.pat_local.end()) {
                info_.local_ty[it->second] = sig.params[i];
                info_.pat_ty[p.pat->id] = sig.params[i];
            }
        } else if (p.pat) {
            unsupported(p.pat->span, "non-trivial fn parameter pattern");
        }
        ++i;
    }
    check_block(*fn.body, sig.ret);
}

ty::Ty TypeCk::check_block(ast::Block& b, ty::Ty expected) {
    for (auto& s : b.stmts) check_stmt(*s);
    ty::Ty bt = tcx_.unit;
    if (b.trailing) bt = check_expr(*b.trailing, expected);
    else {
        // If the block's last statement diverges (ends in a `return`, `break`,
        // an unconditional loop, etc.) the block has no value — treat its
        // type as `!`, which unifies with anything.
        bool diverges = false;
        if (!b.stmts.empty()) {
            const auto& last = b.stmts.back();
            if (last->kind != ast::StmtKind::Item && last->expr) {
                auto it = info_.expr_ty.find(last->expr->id);
                if (it != info_.expr_ty.end() && it->second.id == tcx_.never.id)
                    diverges = true;
            }
        }
        bt = diverges ? tcx_.never : tcx_.unit;
        unify(bt, expected, b.span, "block result");
    }
    return bt;
}

void TypeCk::check_stmt(ast::Stmt& s) {
    switch (s.kind) {
        case StmtKind::Let: {
            ty::Ty annot = s.let_ty ? lower_ast_type(*s.let_ty) : tcx_.error;
            ty::Ty init = tcx_.unit;
            if (s.let_init) init = check_expr(*s.let_init, annot.id == tcx_.error.id ? tcx_.error : annot);
            ty::Ty final_ty = (annot.id != tcx_.error.id) ? annot : init;
            if (s.let_pat && s.let_pat->kind == PatKind::Binding) {
                auto it = res_.pat_local.find(s.let_pat->id);
                if (it != res_.pat_local.end()) {
                    info_.local_ty[it->second] = final_ty;
                    info_.pat_ty[s.let_pat->id] = final_ty;
                }
            } else if (s.let_pat) {
                unsupported(s.let_pat->span, "non-trivial let pattern");
            }
            break;
        }
        case StmtKind::Expr:
        case StmtKind::ExprSemi:
            if (s.expr) check_expr(*s.expr, tcx_.error /* no expectation */);
            break;
        case StmtKind::Item: break;
    }
}

ty::Ty TypeCk::check_expr(ast::Expr& e, ty::Ty expected) {
    using K = ExprKind;
    auto record = [&](ty::Ty t) {
        info_.expr_ty[e.id] = t;
        return t;
    };
    auto check_int_default = [&](ty::Ty exp) -> ty::Ty {
        if (exp.id == tcx_.error.id) return tcx_.i64;
        const auto& d = tcx_.data(exp);
        if (d.kind == ty::Kind::Int || d.kind == ty::Kind::UInt) return exp;
        return tcx_.i64;
    };

    switch (e.kind) {
        case K::LitInt: {
            ty::Ty t = tcx_.i64;
            if (e.int_suffix.id != 0) {
                Symbol s = e.int_suffix;
                if (s == interner_.kw_i64 || s == interner_.kw_isize) t = tcx_.i64;
                else if (s == interner_.kw_i32) t = tcx_.i32;
                else if (s == interner_.kw_u64 || s == interner_.kw_usize) t = tcx_.u64;
                else if (s == interner_.kw_u32) t = tcx_.u32;
                else if (s == interner_.intern("i8")) t = tcx_.i8;
                else if (s == interner_.intern("i16")) t = tcx_.i16;
                else if (s == interner_.intern("u8")) t = tcx_.u8;
                else if (s == interner_.intern("u16")) t = tcx_.u16;
            } else {
                t = check_int_default(expected);
            }
            return record(t);
        }
        case K::LitBool: return record(tcx_.bool_);
        case K::LitUnit: return record(tcx_.unit);
        case K::LitFloat: case K::LitStr: case K::LitChar:
            unsupported(e.span, "float/str/char literals");
            return record(tcx_.error);
        case K::Path: {
            auto it = res_.expr_res.find(e.id);
            if (it == res_.expr_res.end()) return record(tcx_.error);
            DefId d = it->second;
            // Local?
            auto lt = info_.local_ty.find(d);
            if (lt != info_.local_ty.end()) return record(lt->second);
            // Function?
            auto fs = info_.fn_sigs.find(d);
            if (fs != info_.fn_sigs.end())
                return record(tcx_.mk_fn(fs->second.params, fs->second.ret));
            sink_.error(e.span, "name does not resolve to a value with a known type");
            return record(tcx_.error);
        }
        case K::Binary: {
            // Inherit expectation for arithmetic, force bool for logical/compare.
            bool is_cmp = e.bin_op == BinOp::Eq || e.bin_op == BinOp::Ne ||
                          e.bin_op == BinOp::Lt || e.bin_op == BinOp::Le ||
                          e.bin_op == BinOp::Gt || e.bin_op == BinOp::Ge;
            bool is_log = e.bin_op == BinOp::And || e.bin_op == BinOp::Or;
            ty::Ty lt, rt;
            if (is_log) {
                lt = check_expr(*e.lhs, tcx_.bool_);
                rt = check_expr(*e.rhs, tcx_.bool_);
                unify(lt, tcx_.bool_, e.span, "&& / ||");
                unify(rt, tcx_.bool_, e.span, "&& / ||");
                return record(tcx_.bool_);
            }
            ty::Ty op_exp = is_cmp ? tcx_.error : expected;
            lt = check_expr(*e.lhs, op_exp);
            rt = check_expr(*e.rhs, lt);
            unify(rt, lt, e.span, "binary operator");
            ty::Ty result = is_cmp ? tcx_.bool_ : lt;
            if (!is_cmp) {
                const auto& d = tcx_.data(lt);
                if (d.kind != ty::Kind::Int && d.kind != ty::Kind::UInt) {
                    sink_.error(e.span,
                        "binary arithmetic on non-integer type `" +
                        tcx_.to_string(lt, interner_) + "`");
                }
            }
            return record(result);
        }
        case K::Unary: {
            ty::Ty t = check_expr(*e.lhs, expected);
            if (e.un_op == UnOp::Neg) {
                if (tcx_.data(t).kind != ty::Kind::Int) {
                    sink_.error(e.span, "unary `-` requires a signed integer");
                }
                return record(t);
            }
            if (e.un_op == UnOp::Not) {
                // bool not, or bitwise on int — accept either.
                return record(t);
            }
            unsupported(e.span, "this unary operator");
            return record(tcx_.error);
        }
        case K::Ref:
            unsupported(e.span, "& / &mut references");
            if (e.lhs) check_expr(*e.lhs, tcx_.error);
            return record(tcx_.error);
        case K::Assign: {
            ty::Ty lt = check_expr(*e.lhs, tcx_.error);
            ty::Ty rt = check_expr(*e.rhs, lt);
            unify(rt, lt, e.span, "assignment");
            return record(tcx_.unit);
        }
        case K::AssignOp: {
            ty::Ty lt = check_expr(*e.lhs, tcx_.error);
            ty::Ty rt = check_expr(*e.rhs, lt);
            unify(rt, lt, e.span, "compound assignment");
            return record(tcx_.unit);
        }
        case K::Call: {
            ty::Ty ct = check_expr(*e.callee, tcx_.error);
            const auto& cd = tcx_.data(ct);
            if (cd.kind != ty::Kind::Fn) {
                if (ct.id != tcx_.error.id)
                    sink_.error(e.span, "callee is not a function");
                for (auto& a : e.args) check_expr(*a, tcx_.error);
                return record(tcx_.error);
            }
            if (cd.elems.size() != e.args.size()) {
                sink_.error(e.span, "wrong number of arguments");
            }
            size_t n = std::min(cd.elems.size(), e.args.size());
            for (size_t i = 0; i < n; ++i) {
                ty::Ty at = check_expr(*e.args[i], cd.elems[i]);
                unify(at, cd.elems[i], e.args[i]->span, "function argument");
            }
            return record(cd.ret);
        }
        case K::MethodCall:
            unsupported(e.span, "method calls");
            return record(tcx_.error);
        case K::Field: case K::Index:
            unsupported(e.span, "field / index access");
            return record(tcx_.error);
        case K::Block:
            return record(check_block(*e.block, expected));
        case K::If: {
            ty::Ty ct = check_expr(*e.cond, tcx_.bool_);
            unify(ct, tcx_.bool_, e.cond->span, "if condition");
            ty::Ty tt = check_expr(*e.then_branch, expected);
            if (e.else_branch) {
                ty::Ty et = check_expr(*e.else_branch, tt);
                unify(et, tt, e.span, "if/else arms");
                return record(tt);
            }
            unify(tt, tcx_.unit, e.span, "if without else (must be ())");
            return record(tcx_.unit);
        }
        case K::While: {
            ty::Ty ct = check_expr(*e.cond, tcx_.bool_);
            unify(ct, tcx_.bool_, e.cond->span, "while condition");
            check_expr(*e.then_branch, tcx_.unit);
            return record(tcx_.unit);
        }
        case K::Loop:
            check_expr(*e.then_branch, tcx_.unit);
            return record(tcx_.never);
        case K::Return: {
            ty::Ty rt = e.value ? check_expr(*e.value, cur_ret_ty_) : tcx_.unit;
            unify(rt, cur_ret_ty_, e.span, "return value");
            return record(tcx_.never);
        }
        case K::Break: case K::Continue:
            return record(tcx_.never);
        case K::Cast: {
            ty::Ty src = check_expr(*e.lhs, tcx_.error);
            ty::Ty dst = lower_ast_type(*e.cast_ty);
            const auto& sd = tcx_.data(src);
            const auto& dd = tcx_.data(dst);
            bool ok = (sd.kind == ty::Kind::Int || sd.kind == ty::Kind::UInt ||
                       sd.kind == ty::Kind::Bool) &&
                      (dd.kind == ty::Kind::Int || dd.kind == ty::Kind::UInt);
            if (!ok && src.id != tcx_.error.id && dst.id != tcx_.error.id) {
                sink_.error(e.span, "unsupported cast: `" +
                                    tcx_.to_string(src, interner_) + "` as `" +
                                    tcx_.to_string(dst, interner_) + "`");
            }
            return record(dst);
        }
        case K::For: case K::Match: case K::Tuple: case K::Array:
        case K::Repeat: case K::Range: case K::Closure:
            unsupported(e.span, "this expression form");
            return record(tcx_.error);
    }
    return record(tcx_.error);
}

} // namespace rc::types
