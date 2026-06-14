// Type representation used by TypeCk and downstream.
// We use structural types here — there's a global table of type "kinds" and
// every Ty is just an interned id. That's like rustc's `Ty<'tcx>` minus the
// arena lifetimes.
#pragma once
#include "rustc/common/Symbol.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace rc::ty {

enum class Kind {
    Error,   // type-error sentinel; propagates without further complaint
    Unit,
    Bool,
    Int,     // signed integers, bit width in `int_bits`
    UInt,
    Never,
    // Coarser placeholders for unsupported features. Type-checking refuses
    // to compute on these but they exist so we can name them in errors.
    Str,
    Tuple,
    Ref,
    Fn,      // function pointer / item
    Adt,     // user struct/enum (unsupported in lowering)
    Param,   // generic param T (unsupported)
    Infer,   // type inference variable
};

struct Ty {
    uint32_t id = 0;
    bool operator==(Ty o) const { return id == o.id; }
    bool operator!=(Ty o) const { return id != o.id; }
};

struct TyData {
    Kind kind = Kind::Error;
    int int_bits = 64;     // 8/16/32/64; isize/usize map to 64 here
    bool ref_mut = false;
    Ty pointee;
    std::vector<Ty> elems; // Tuple / Fn params
    Ty ret;                // Fn
    DefId adt_def = 0;
    Symbol param_name;
};

class TyCtx {
public:
    TyCtx();

    Ty mk(TyData d);
    const TyData& data(Ty t) const { return data_[t.id]; }

    // Pre-built common types.
    Ty error;
    Ty unit;
    Ty bool_;
    Ty never;
    Ty i8, i16, i32, i64;
    Ty u8, u16, u32, u64;

    Ty mk_int(int bits);
    Ty mk_uint(int bits);
    Ty mk_ref(Ty pointee, bool mut);
    Ty mk_tuple(std::vector<Ty> elems);
    Ty mk_fn(std::vector<Ty> params, Ty ret);

    std::string to_string(Ty t, const Interner& interner) const;

private:
    std::vector<TyData> data_;
    // Cheap structural deduplication. Hash key is the kind + a few fields;
    // tuples/fns intern by content, scalars by (kind,bits).
    struct Key {
        Kind k;
        int bits;
        bool mut_;
        uint32_t pointee;
        uint32_t adt;
        uint32_t param;
        std::vector<uint32_t> elems;
        uint32_t ret;
        bool operator==(const Key& o) const {
            return k == o.k && bits == o.bits && mut_ == o.mut_ &&
                   pointee == o.pointee && adt == o.adt && param == o.param &&
                   elems == o.elems && ret == o.ret;
        }
    };
    struct KeyHash {
        std::size_t operator()(const Key& k) const noexcept;
    };
    std::unordered_map<Key, uint32_t, KeyHash> intern_;
    Key key_of(const TyData& d) const;
};

} // namespace rc::ty
