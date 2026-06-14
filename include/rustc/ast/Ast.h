// Abstract syntax tree.
//
// Style note: every Expr/Stmt/Item is held by std::unique_ptr and tagged with a
// `kind` enum + a union-of-structs. We don't use std::variant so that adding a
// new kind is just one line in the enum and one struct, and so we can carry a
// shared NodeId/Span on every node uniformly.
//
// Many constructs (struct/enum/trait/impl/generics/match/ref-types/...) are
// represented faithfully so the parser is realistic, even though only a subset
// is lowered to MIR. Anything past parsing reports an "unsupported" error.
#pragma once

#include "rustc/common/Span.h"
#include "rustc/common/Symbol.h"
#include <memory>
#include <string>
#include <vector>

namespace rc::ast {

struct Expr;  using ExprPtr = std::unique_ptr<Expr>;
struct Stmt;  using StmtPtr = std::unique_ptr<Stmt>;
struct Type;  using TypePtr = std::unique_ptr<Type>;
struct Pat;   using PatPtr  = std::unique_ptr<Pat>;
struct Item;  using ItemPtr = std::unique_ptr<Item>;

// ---- Types ---------------------------------------------------------------

enum class TypeKind {
    Path,        // i64, MyStruct, std::vec::Vec<T>
    Ref,         // &T, &mut T, &'a T
    Tuple,       // (T, U)
    Array,       // [T; N]
    Slice,       // [T]
    Fn,          // fn(T) -> U
    Infer,       // _
    Unit,        // ()
    Never,       // !
};

struct PathSeg {
    Symbol name;
    std::vector<TypePtr> generic_args;
};

struct Type {
    NodeId id = 0;
    Span span;
    TypeKind kind;

    // Path
    std::vector<PathSeg> path;
    // Ref
    bool ref_mut = false;
    Symbol ref_lifetime; // 0 if none
    TypePtr inner;       // for Ref / Array / Slice
    // Array
    ExprPtr array_len;
    // Tuple / Fn
    std::vector<TypePtr> elems;
    // Fn return
    TypePtr ret;
};

// ---- Patterns (used by `let`, fn params, match arms) ---------------------

enum class PatKind {
    Wild,        // _
    Binding,     // (mut)? name (@ subpat)?
    Lit,         // 1, true, "x"
    Tuple,       // (a, b)
    TupleStruct, // Foo(a, b)
    Struct,      // Foo { a, b }
    Path,        // Foo::Bar
    Ref,         // &p, &mut p
    Range,       // a..=b
};

struct Pat {
    NodeId id = 0;
    Span span;
    PatKind kind;

    // Binding
    bool bind_mut = false;
    bool bind_ref = false;
    Symbol bind_name;
    PatPtr sub;          // @-binding, or inner of Ref
    // Tuple / TupleStruct / Struct
    std::vector<PatPtr> fields;
    std::vector<Symbol> field_names; // for Struct
    std::vector<PathSeg> path;       // for TupleStruct / Struct / Path
    // Lit / Range
    ExprPtr lit;
    ExprPtr range_hi;
    bool range_inclusive = false;
};

// ---- Expressions ---------------------------------------------------------

enum class BinOp {
    Add, Sub, Mul, Div, Rem,
    And, Or,                   // &&  ||
    BitAnd, BitOr, BitXor, Shl, Shr,
    Eq, Ne, Lt, Le, Gt, Ge,
};
enum class UnOp { Neg, Not, Deref, Ref, RefMut };

enum class ExprKind {
    LitInt, LitBool, LitFloat, LitStr, LitChar, LitUnit,
    Path,
    Binary, Unary, Assign, AssignOp,
    Call, MethodCall, Field, Index,
    Block, If, While, Loop, For, Match,
    Return, Break, Continue,
    Tuple, Array, Repeat,
    Cast, // expr as Type
    Range,
    Ref,  // &expr / &mut expr  (subset of Unary; kept distinct for clarity)
    Closure,
};

struct MatchArm {
    PatPtr pat;
    ExprPtr guard; // optional
    ExprPtr body;
};

struct Block {
    NodeId id = 0;
    Span span;
    std::vector<StmtPtr> stmts;
    ExprPtr trailing; // the trailing expression-without-semicolon, if any
};

struct Expr {
    NodeId id = 0;
    Span span;
    ExprKind kind;

    // Literals
    long long int_val = 0;
    Symbol int_suffix;
    bool bool_val = false;
    double float_val = 0.0;
    Symbol float_suffix;
    std::string str_val;
    // Path
    std::vector<PathSeg> path;
    // Binary / Unary / AssignOp
    BinOp bin_op = BinOp::Add;
    UnOp un_op = UnOp::Neg;
    ExprPtr lhs;
    ExprPtr rhs;
    // Call / MethodCall
    Symbol method_name;
    std::vector<TypePtr> method_generics;
    std::vector<ExprPtr> args;
    ExprPtr callee;
    // Field / Index
    Symbol field_name;
    unsigned tuple_index = ~0u; // for .0 / .1
    // Block / If / While / Loop / For / Match
    std::unique_ptr<Block> block;
    ExprPtr cond;
    ExprPtr then_branch;
    ExprPtr else_branch;
    PatPtr  for_pat;
    ExprPtr for_iter;
    std::vector<MatchArm> arms;
    // Return / Break (carry an optional value)
    ExprPtr value;
    Symbol  break_label;
    // Tuple / Array
    std::vector<ExprPtr> elems;
    // Repeat
    ExprPtr repeat_elem;
    ExprPtr repeat_count;
    // Cast
    TypePtr cast_ty;
    // Range
    bool range_inclusive = false;
    // Ref
    bool ref_mut = false;
    // Closure
    std::vector<PatPtr> closure_params;
    std::vector<TypePtr> closure_param_tys;
    TypePtr closure_ret;
    ExprPtr closure_body;
    bool closure_move = false;
};

// ---- Statements ----------------------------------------------------------

enum class StmtKind { Let, Expr, ExprSemi, Item };

struct Stmt {
    NodeId id = 0;
    Span span;
    StmtKind kind;
    // Let
    PatPtr  let_pat;
    TypePtr let_ty;       // optional
    ExprPtr let_init;     // optional
    // Expr / ExprSemi
    ExprPtr expr;
    // Item (nested)
    ItemPtr item;
};

// ---- Items ---------------------------------------------------------------

enum class ItemKind {
    Fn, Struct, Enum, Trait, Impl, Use, Mod, Const, Static, TypeAlias,
};

struct Param {
    PatPtr pat;
    TypePtr ty;
    bool is_self = false;
    bool self_ref = false;
    bool self_mut = false;
};

struct GenericParam {
    enum Kind { Type, Lifetime, Const } kind = Type;
    Symbol name;
    std::vector<TypePtr> bounds;     // T: Trait + Trait
    TypePtr const_ty;                // for const generics
};

struct WhereClause {
    TypePtr ty;
    std::vector<TypePtr> bounds;
};

struct StructField {
    Symbol name;            // empty for tuple-struct positional fields
    TypePtr ty;
    bool is_pub = false;
};

struct EnumVariant {
    Symbol name;
    enum { Unit, Tuple, Struct } shape = Unit;
    std::vector<StructField> fields;
    ExprPtr discriminant;   // = N
};

struct Item {
    NodeId id = 0;
    Span span;
    ItemKind kind;
    Symbol name;
    bool is_pub = false;

    std::vector<GenericParam> generics;
    std::vector<WhereClause>  where_clauses;

    // Fn
    std::vector<Param> params;
    TypePtr ret_ty;             // null for ()
    std::unique_ptr<Block> body; // null for trait method without default
    bool is_unsafe = false;

    // Struct / Enum
    enum StructShape { Unit, Tuple, Braced } struct_shape = Unit;
    std::vector<StructField> fields;
    std::vector<EnumVariant> variants;

    // Impl
    TypePtr impl_self_ty;
    std::vector<PathSeg> impl_trait;   // empty for inherent impl
    std::vector<ItemPtr> impl_items;

    // Trait
    std::vector<ItemPtr> trait_items;

    // Use / Mod / Const / Static / TypeAlias
    std::vector<PathSeg> use_path;
    Symbol use_alias;
    bool use_glob = false;
    std::vector<ItemPtr> mod_items;
    bool mod_inline = true;
    TypePtr ty;              // const/static/type-alias type
    ExprPtr value;           // const/static initializer
    bool static_mut = false;
};

// ---- Crate ---------------------------------------------------------------

struct Crate {
    std::vector<ItemPtr> items;
    NodeId next_node_id = 1;
    NodeId fresh_id() { return next_node_id++; }
};

} // namespace rc::ast
