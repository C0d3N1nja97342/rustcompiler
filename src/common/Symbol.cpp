#include "rustc/common/Symbol.h"

namespace rc {

Interner::Interner() {
    intern("");                // Symbol{0} == empty
    kw_i64   = intern("i64");
    kw_i32   = intern("i32");
    kw_u64   = intern("u64");
    kw_u32   = intern("u32");
    kw_isize = intern("isize");
    kw_usize = intern("usize");
    kw_bool  = intern("bool");
    kw_unit  = intern("()");
    kw_str   = intern("str");
    kw_self  = intern("self");
}

Symbol Interner::intern(const std::string& s) {
    auto it = table_.find(s);
    if (it != table_.end()) return Symbol{it->second};
    uint32_t id = static_cast<uint32_t>(strings_.size());
    strings_.push_back(s);
    table_.emplace(s, id);
    return Symbol{id};
}

} // namespace rc
