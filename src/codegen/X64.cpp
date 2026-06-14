// x86-64 backend, Windows x64 ABI, GAS Intel syntax (compatible with mingw gcc).
//
// Calling convention reminder (Windows x64):
//   - Integer args in RCX, RDX, R8, R9; the rest on the stack starting at
//     [rsp+32]. The caller reserves 32 bytes of "shadow space" for the first
//     four args on top of any further stack args.
//   - RSP must be 16-byte aligned at the point of a CALL.
//   - Return value in RAX.
//   - Callee-save: RBX, RBP, RDI, RSI, R12-R15. We don't use any of them
//     except RBP (frame pointer), which we always save.
//
// Code shape per function:
//   push rbp
//   mov  rbp, rsp
//   sub  rsp, FRAME       ; FRAME chosen so rsp stays 16-aligned at calls
//   <move incoming args from RCX/RDX/R8/R9 (or [rbp+...]) into local slots>
//   <basic blocks, each labelled .Lfn_bb_N>
//   .Lfn_epilogue:
//   add  rsp, FRAME
//   pop  rbp
//   ret
#include "rustc/codegen/X64.h"
#include <algorithm>

namespace rc::codegen {

// Forward decl for callee-name lookup; defined at the bottom of this file.
static std::string lookup_callee_name(uint32_t def);

X64::X64(Interner& it, DiagSink& s, const ty::TyCtx& tcx, Options opts)
    : interner_(it), sink_(s), tcx_(tcx), opts_(opts) {}

int X64::size_of(ty::Ty) const {
    // Every supported scalar fits in 8 bytes, and we always use a full
    // 64-bit slot. This is wasteful but mechanically simple.
    return 8;
}

std::string X64::mangle(const mir::Function& f) const {
    // No mangling — Rust's `main` becomes assembler `main`, runtime helpers
    // are referenced by their C name.
    return interner_.str(f.name);
}

void X64::emit(const mir::Program& p, std::ostream& os) {
    os_ = &os;
    auto& O = *os_;
    O << ".intel_syntax noprefix\n";
    O << ".text\n";
    for (auto& fp : p.fns) emit_fn(*fp);
    O << "\n";
}

static int round_up(int v, int n) {
    int r = v % n;
    return r == 0 ? v : v + (n - r);
}

void X64::emit_fn(const mir::Function& f) {
    fn_ = &f;
    auto& O = *os_;
    std::string name = mangle(f);

    // Layout: assign each local a slot.
    slot_off_.assign(f.locals.size(), 0);
    int off = 0;
    for (size_t i = 0; i < f.locals.size(); ++i) {
        off += 8;
        slot_off_[i] = -off;
    }
    int locals_size = off;

    // Find max number of arguments we'll pass in any call inside this fn.
    size_t max_args = 0;
    for (auto& b : f.blocks)
        for (auto& s : b.stmts)
            if (s.rv.kind == mir::RvalueKind::Call)
                max_args = std::max(max_args, s.rv.args.size());

    // Outgoing parameter area: at least 32 bytes shadow space if we call.
    int outgoing = 0;
    if (max_args > 0) {
        size_t slots = std::max<size_t>(4, max_args);
        outgoing = static_cast<int>(slots) * 8;
    }

    // Frame: locals + outgoing, 16-aligned. After `call` rsp is 8-misaligned;
    // after `push rbp` rsp is 16-aligned again. So the `sub rsp, FRAME` needs
    // FRAME ≡ 0 (mod 16) to leave rsp 16-aligned at the next `call`.
    int frame = locals_size + outgoing;
    frame = round_up(frame, 16);
    frame_size_ = frame;

    // Adjust slot offsets so they live ABOVE the outgoing arg area:
    //   [rsp + 0..outgoing)        outgoing args
    //   [rsp + outgoing .. frame)  locals (we used negative rbp-rel above)
    // We chose rbp-relative addressing: locals at rbp-8..rbp-N. That's
    // independent of the outgoing area, which is at the bottom of the frame.

    // Pre-compute basic block labels.
    bb_label_.assign(f.blocks.size(), {});
    for (size_t i = 0; i < f.blocks.size(); ++i) {
        bb_label_[i] = ".L" + name + "_bb" + std::to_string(i);
    }

    // Function prologue.
    O << "\n.globl " << name << "\n";
    O << name << ":\n";
    O << "    push rbp\n";
    O << "    mov  rbp, rsp\n";
    if (frame > 0) O << "    sub  rsp, " << frame << "\n";

    // Move incoming args into their local slots (locals 1..N).
    static const char* arg_regs[4] = {"rcx", "rdx", "r8", "r9"};
    for (size_t i = 0; i < f.param_tys.size(); ++i) {
        mir::LocalId lid = static_cast<mir::LocalId>(i + 1);
        int slot = slot_of(lid);
        if (i < 4) {
            O << "    mov  qword ptr [rbp" << slot << "], " << arg_regs[i] << "\n";
        } else {
            // [rbp + 16 + 8*i]: caller's stack args. Skip past saved rbp (8)
            // and return address (8), so first stack arg is at [rbp + 16].
            // On Windows the first stack-passed integer arg is the 5th, which
            // sits at [rbp + 16 + 8*4] = [rbp + 48] (counting shadow space).
            int caller_off = 16 + static_cast<int>(i) * 8;
            O << "    mov  rax, qword ptr [rbp + " << caller_off << "]\n";
            O << "    mov  qword ptr [rbp" << slot << "], rax\n";
        }
    }

    // Always start at bb0.
    O << "    jmp  " << bb_label_[0] << "\n";

    for (size_t i = 0; i < f.blocks.size(); ++i) emit_block(static_cast<mir::BBId>(i));

    // Epilogue label is per-function.
    O << ".L" << name << "_epilogue:\n";
    if (frame > 0) O << "    add  rsp, " << frame << "\n";
    O << "    pop  rbp\n";
    O << "    ret\n";

    fn_ = nullptr;
}

void X64::emit_block(mir::BBId id) {
    auto& O = *os_;
    O << bb_label_[id] << ":\n";
    const auto& b = fn_->blocks[id];
    for (auto& s : b.stmts) emit_stmt(s);
    emit_term(b.term);
}

void X64::load_operand_to_rax(const mir::Operand& op) {
    auto& O = *os_;
    if (op.kind == mir::OperandKind::Copy) {
        int slot = slot_of(op.place.local);
        O << "    mov  rax, qword ptr [rbp" << slot << "]\n";
    } else {
        switch (op.cknd) {
            case mir::Operand::CInt:
                O << "    mov  rax, " << op.c_int.v << "\n"; break;
            case mir::Operand::CBool:
                O << "    mov  rax, " << (op.c_bool.v ? 1 : 0) << "\n"; break;
            case mir::Operand::CUnit:
                O << "    xor  rax, rax\n"; break;
        }
    }
}

void X64::load_operand_to_rcx(const mir::Operand& op) {
    auto& O = *os_;
    if (op.kind == mir::OperandKind::Copy) {
        int slot = slot_of(op.place.local);
        O << "    mov  rcx, qword ptr [rbp" << slot << "]\n";
    } else {
        switch (op.cknd) {
            case mir::Operand::CInt:
                O << "    mov  rcx, " << op.c_int.v << "\n"; break;
            case mir::Operand::CBool:
                O << "    mov  rcx, " << (op.c_bool.v ? 1 : 0) << "\n"; break;
            case mir::Operand::CUnit:
                O << "    xor  rcx, rcx\n"; break;
        }
    }
}

void X64::store_rax_to_local(mir::LocalId l) {
    auto& O = *os_;
    int slot = slot_of(l);
    O << "    mov  qword ptr [rbp" << slot << "], rax\n";
}

void X64::emit_stmt(const mir::Stmt& s) {
    auto& O = *os_;
    using K = mir::RvalueKind;
    if (s.kind == mir::StmtKind::Nop) return;
    const auto& rv = s.rv;
    switch (rv.kind) {
        case K::Use:
            load_operand_to_rax(rv.a);
            store_rax_to_local(s.dst.local);
            break;
        case K::Un:
            load_operand_to_rax(rv.a);
            if (rv.un == mir::UnOp::Neg) O << "    neg  rax\n";
            else                         O << "    xor  rax, 1\n"; // bool not (or low-bit invert)
            store_rax_to_local(s.dst.local);
            break;
        case K::Bin: {
            load_operand_to_rax(rv.a);
            load_operand_to_rcx(rv.b);
            switch (rv.bin) {
                case mir::BinOp::Add: O << "    add  rax, rcx\n"; break;
                case mir::BinOp::Sub: O << "    sub  rax, rcx\n"; break;
                case mir::BinOp::Mul: O << "    imul rax, rcx\n"; break;
                case mir::BinOp::Div:
                    // signed: cqo + idiv
                    O << "    cqo\n";
                    O << "    idiv rcx\n";
                    break;
                case mir::BinOp::Rem:
                    O << "    cqo\n";
                    O << "    idiv rcx\n";
                    O << "    mov  rax, rdx\n";
                    break;
                case mir::BinOp::BitAnd: O << "    and  rax, rcx\n"; break;
                case mir::BinOp::BitOr:  O << "    or   rax, rcx\n"; break;
                case mir::BinOp::BitXor: O << "    xor  rax, rcx\n"; break;
                case mir::BinOp::Shl:    O << "    shl  rax, cl\n";  break;
                case mir::BinOp::Shr:    O << "    sar  rax, cl\n";  break;
                case mir::BinOp::Eq: case mir::BinOp::Ne:
                case mir::BinOp::Lt: case mir::BinOp::Le:
                case mir::BinOp::Gt: case mir::BinOp::Ge: {
                    O << "    cmp  rax, rcx\n";
                    const char* setcc = "sete";
                    switch (rv.bin) {
                        case mir::BinOp::Eq: setcc = "sete"; break;
                        case mir::BinOp::Ne: setcc = "setne"; break;
                        case mir::BinOp::Lt: setcc = "setl"; break;
                        case mir::BinOp::Le: setcc = "setle"; break;
                        case mir::BinOp::Gt: setcc = "setg"; break;
                        case mir::BinOp::Ge: setcc = "setge"; break;
                        default: break;
                    }
                    O << "    " << setcc << " al\n";
                    O << "    movzx rax, al\n";
                    break;
                }
            }
            store_rax_to_local(s.dst.local);
            break;
        }
        case K::Call: {
            // Marshal arguments. First four to registers, rest to stack.
            static const char* areg[4] = {"rcx", "rdx", "r8", "r9"};
            // Stack args first so we can clobber rax freely.
            for (size_t i = rv.args.size(); i-- > 4;) {
                load_operand_to_rax(rv.args[i]);
                int off = static_cast<int>(i) * 8;
                O << "    mov  qword ptr [rsp + " << off << "], rax\n";
            }
            // Register args. Load each into rax then move to its register, in
            // case the operand is a memory load.
            for (size_t i = 0; i < rv.args.size() && i < 4; ++i) {
                load_operand_to_rax(rv.args[i]);
                O << "    mov  " << areg[i] << ", rax\n";
            }
            // Find callee name via the side-table populated by
            // register_callee_names() before this emit() ran.
            std::string callee_name = lookup_callee_name(rv.callee);
            O << "    call " << callee_name << "\n";
            store_rax_to_local(s.dst.local);
            break;
        }
    }
}

void X64::emit_term(const mir::Terminator& t) {
    auto& O = *os_;
    using K = mir::TermKind;
    switch (t.kind) {
        case K::Return:
            // ret value already lives in local 0.
            O << "    mov  rax, qword ptr [rbp" << slot_of(0) << "]\n";
            O << "    jmp  .L" << mangle(*fn_) << "_epilogue\n";
            break;
        case K::Goto:
            O << "    jmp  " << bb_label_[t.target] << "\n";
            break;
        case K::If:
            load_operand_to_rax(t.cond);
            O << "    test rax, rax\n";
            O << "    jne  " << bb_label_[t.then_bb] << "\n";
            O << "    jmp  " << bb_label_[t.else_bb] << "\n";
            break;
        case K::Unreachable:
            O << "    ud2\n";
            break;
    }
}

} // namespace rc::codegen

// ---- Callee name lookup -------------------------------------------------
// We resolve callee DefId → assembler symbol via this side-table, populated
// just before X64::emit() returns. Using a translation-unit-local table keeps
// the codegen header free of program-wide concerns; the alternative was
// threading the Program through every helper, for no real win.
#include <unordered_map>

namespace rc::codegen {

namespace {
std::unordered_map<uint32_t, std::string>& callee_names_table() {
    static std::unordered_map<uint32_t, std::string> t;
    return t;
}
}

static std::string lookup_callee_name(uint32_t def) {
    auto& t = callee_names_table();
    auto it = t.find(def);
    return it == t.end() ? "<unknown>" : it->second;
}

void register_callee_names(const mir::Program& p, const Interner& interner) {
    auto& t = callee_names_table();
    t.clear();
    for (auto& fp : p.fns) {
        t[fp->def_id] = interner.str(fp->name);
    }
}

void register_extern_fn(DefId def, const std::string& name) {
    callee_names_table()[def] = name;
}

} // namespace rc::codegen
