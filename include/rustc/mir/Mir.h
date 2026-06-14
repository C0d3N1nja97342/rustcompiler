// Mid-level intermediate representation.
//
// MIR is a control-flow graph of basic blocks per function. Each block ends in
// a Terminator (Goto / If / Return / Call). Inside a block are simple
// Statements that read/write Places. Operands are either constants or copies
// of locals — no nested expressions. This makes codegen mechanical.
//
// Real rustc MIR is much richer (drops, projections, regions, unwinding,
// places with multi-step projections). We implement the slice that an
// expression-language with i64/bool/control-flow needs.
#pragma once
#include "rustc/common/Span.h"
#include "rustc/common/Symbol.h"
#include "rustc/types/Ty.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rc::mir {

using LocalId = uint32_t;
using BBId    = uint32_t;
constexpr BBId BB_INVALID = static_cast<BBId>(-1);

// A Place names a location: a local + (future) projections.
struct Place {
    LocalId local = 0;
};

struct ConstInt   { long long v = 0; ty::Ty ty; };
struct ConstBool  { bool v = false; };
struct ConstUnit  {};

enum class OperandKind { Copy, Const };
struct Operand {
    OperandKind kind = OperandKind::Const;
    Place place;                     // when Copy
    enum CKind { CInt, CBool, CUnit } cknd = CInt;
    ConstInt  c_int;
    ConstBool c_bool;
};

enum class BinOp {
    Add, Sub, Mul, Div, Rem,
    BitAnd, BitOr, BitXor, Shl, Shr,
    Eq, Ne, Lt, Le, Gt, Ge,
};
enum class UnOp { Neg, Not };

enum class RvalueKind { Use, Bin, Un, Call };
struct Rvalue {
    RvalueKind kind = RvalueKind::Use;
    Operand a, b;
    BinOp bin;
    UnOp  un;
    DefId callee = 0;
    std::vector<Operand> args;
    ty::Ty ty;     // result type
};

enum class StmtKind { Assign, Nop };
struct Stmt {
    StmtKind kind = StmtKind::Assign;
    Place dst;
    Rvalue rv;
    Span span;
};

enum class TermKind { Goto, If, Return, Unreachable };
struct Terminator {
    TermKind kind = TermKind::Return;
    BBId target = BB_INVALID;       // Goto
    Operand cond;                   // If
    BBId then_bb = BB_INVALID;
    BBId else_bb = BB_INVALID;
    Span span;
};

struct BasicBlock {
    std::vector<Stmt> stmts;
    Terminator term;
};

struct Local {
    Symbol name;          // empty for compiler-introduced temps
    ty::Ty ty;
    bool is_mut = false;
};

struct Function {
    DefId def_id = 0;
    Symbol name;
    std::vector<ty::Ty> param_tys;
    ty::Ty ret_ty;
    std::vector<Local> locals;       // [0]=return slot, [1..N]=params, then temps
    std::vector<BasicBlock> blocks;

    LocalId new_local(ty::Ty t, Symbol n = Symbol{}, bool mut_ = false) {
        Local l; l.name = n; l.ty = t; l.is_mut = mut_;
        locals.push_back(std::move(l));
        return static_cast<LocalId>(locals.size() - 1);
    }
    BBId new_block() {
        blocks.emplace_back();
        return static_cast<BBId>(blocks.size() - 1);
    }
};

struct Program {
    std::vector<std::unique_ptr<Function>> fns;
    // def_id -> index into fns (so calls resolve)
    std::unordered_map<DefId, size_t> by_def;
};

// Pretty-print MIR for `--emit=mir`.
std::string dump(const Program& p, const Interner& interner, const ty::TyCtx& tcx);

} // namespace rc::mir
