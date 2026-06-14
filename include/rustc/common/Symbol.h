// String interning + DefId.
//
// Symbol  — interned identifier, cheap to compare/copy (just a u32).
// DefId   — handle for a definition (fn, struct, local…) assigned by the resolver.
// NodeId  — handle for an AST node, assigned during parsing. Lets later phases
//           attach side-tables (types, resolutions) without mutating the AST.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace rc {

struct Symbol {
    uint32_t id = 0;
    Symbol() = default;
    explicit Symbol(uint32_t i) : id(i) {}
    bool operator==(Symbol o) const { return id == o.id; }
    bool operator!=(Symbol o) const { return id != o.id; }
    bool operator<(Symbol o) const { return id < o.id; }
};

class Interner {
public:
    Interner();
    Symbol intern(const std::string& s);
    const std::string& str(Symbol s) const { return strings_[s.id]; }
    std::size_t size() const { return strings_.size(); }

    // Pre-interned keyword-ish symbols, looked up by Resolver/TypeCk.
    Symbol kw_i64;
    Symbol kw_i32;
    Symbol kw_u64;
    Symbol kw_u32;
    Symbol kw_isize;
    Symbol kw_usize;
    Symbol kw_bool;
    Symbol kw_unit;
    Symbol kw_str;
    Symbol kw_self;

private:
    std::vector<std::string> strings_;
    std::unordered_map<std::string, uint32_t> table_;
};

using NodeId = uint32_t;
using DefId  = uint32_t;
constexpr NodeId NODE_NONE = 0;
constexpr DefId  DEF_NONE  = 0;

} // namespace rc

namespace std {
template <> struct hash<rc::Symbol> {
    std::size_t operator()(rc::Symbol s) const noexcept { return s.id; }
};
} // namespace std
