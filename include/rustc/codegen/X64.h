// x86-64 code generator.
//
// Strategy: assign every MIR local a stack slot at fn entry, then emit
// straight-line code per basic block. Operands are loaded into rax/rcx,
// the operation is performed, and the result is written back to its slot.
// No register allocator. Calls follow the Windows x64 ABI: rcx,rdx,r8,r9
// for the first four integer args, then stack with 32 bytes of shadow space.
#pragma once
#include "rustc/common/Diag.h"
#include "rustc/common/Symbol.h"
#include "rustc/mir/Mir.h"
#include "rustc/types/Ty.h"
#include <ostream>

namespace rc::codegen {

struct Options {
    enum class Abi { WindowsX64, SysV } abi = Abi::WindowsX64;
};

class X64 {
public:
    X64(Interner& interner, DiagSink& sink, const ty::TyCtx& tcx, Options opts);
    void emit(const mir::Program& p, std::ostream& os);

private:
    Interner& interner_;
    DiagSink& sink_;
    const ty::TyCtx& tcx_;
    Options opts_;
    std::ostream* os_ = nullptr;

    // Per-function lowering state.
    const mir::Function* fn_ = nullptr;
    std::vector<int> slot_off_;   // local id → rbp-relative offset
    int frame_size_ = 0;
    std::vector<std::string> bb_label_;

    void emit_fn(const mir::Function& f);
    void emit_block(mir::BBId id);
    void emit_stmt(const mir::Stmt& s);
    void emit_term(const mir::Terminator& t);

    void load_operand_to_rax(const mir::Operand& op);
    void load_operand_to_rcx(const mir::Operand& op);
    void store_rax_to_local(mir::LocalId l);
    int  size_of(ty::Ty t) const;
    int  slot_of(mir::LocalId l) const { return slot_off_[l]; }
    std::string mangle(const mir::Function& f) const;
};

} // namespace rc::codegen

namespace rc::codegen {
// Populate the DefId → assembler-symbol table the X64 backend uses for
// `call` instructions. Driver calls this immediately before emit().
void register_callee_names(const mir::Program& p, const Interner& interner);

// Add an external/forward-declared function (body-less Rust `fn name(...);`)
// so calls to it resolve to the linker symbol with that name.
void register_extern_fn(DefId def, const std::string& name);
} // namespace rc::codegen
