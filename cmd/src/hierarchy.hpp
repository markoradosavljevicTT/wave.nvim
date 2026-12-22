#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wave {
constexpr uint32_t NONE = 0xFFFFFFFFu;

enum class ScopeType : uint8_t {
#define SCOPE_TYPE(n) n,
#define VAR_TYPE(n)
#include "types.def"
#undef SCOPE_TYPE
#undef VAR_TYPE
};

enum class VarType : uint8_t {
#define SCOPE_TYPE(n)
#define VAR_TYPE(n) n,
#include "types.def"
#undef SCOPE_TYPE
#undef VAR_TYPE
};

const char *scope_type_name(ScopeType t);
const char *var_type_name(VarType t);

enum class Enc : uint8_t { BitVec, Real, String };

struct SigInfo {
    Enc enc = Enc::BitVec;
    uint32_t width = 0;
};

SigInfo var_encoding(VarType type, uint32_t length);

class StringTable {
  public:
    StringTable() { intern(""); }
    uint32_t intern(std::string_view s) {
        auto it = map_.find(s);
        if (it != map_.end()) return it->second;
        uint32_t id = static_cast<uint32_t>(strings_.size());
        strings_.emplace_back(s);
        map_.emplace(strings_.back(), id);
        return id;
    }
    std::string_view get(uint32_t id) const { return strings_[id]; }
    size_t size() const { return strings_.size(); }

  private:
    std::deque<std::string> strings_;
    std::unordered_map<std::string_view, uint32_t> map_;
};

struct Scope {
    uint32_t name = 0;
    uint32_t parent = NONE;
    uint32_t first_child = NONE, last_child = NONE, next_sibling = NONE;
    uint32_t first_var = NONE, last_var = NONE;
    ScopeType type = ScopeType::Module;
};

struct Var {
    uint32_t name = 0;
    uint32_t parent = NONE;
    uint32_t next_var = NONE;
    uint32_t signal = 0;
    uint32_t width = 0;
    int32_t msb = -1, lsb = -1;
    VarType type = VarType::Wire;
    Enc enc = Enc::BitVec;
    bool has_index = false;
};

struct Hierarchy {
    StringTable strings;
    std::vector<Scope> scopes;
    std::vector<Var> vars;
    Scope root;

    Scope &scope(uint32_t id) { return id == NONE ? root : scopes[id]; }
    const Scope &scope(uint32_t id) const { return id == NONE ? root : scopes[id]; }
    std::string_view name(uint32_t string_id) const { return strings.get(string_id); }

    std::string scope_path(uint32_t id) const;
    std::string var_path(const Var &v) const;
    uint32_t scope_count() const { return static_cast<uint32_t>(scopes.size()); }
    uint32_t var_count() const { return static_cast<uint32_t>(vars.size()); }
};

class HierarchyBuilder {
  public:
    explicit HierarchyBuilder(bool dedup) : dedup_(dedup) {}

    Hierarchy h;

    void scope(std::string_view name, ScopeType type);
    void upscope();
    void var(std::string_view name, Var v);
    uint32_t current() const { return stack_.empty() ? NONE : stack_.back(); }

  private:
    bool dedup_;
    std::vector<uint32_t> stack_;
    std::unordered_map<uint64_t, uint32_t> dedup_map_;
};

struct VarIndex {
    int64_t msb = 0, lsb = 0;
    uint32_t width() const {
        int64_t d = msb - lsb;
        if (d == 0) return 1;
        return static_cast<uint32_t>((d < 0 ? -d : d) + 1);
    }
};

struct ParsedName {
    std::string name;
    bool has_index = false;
    VarIndex index;
    std::vector<std::string> array_scopes;
};

ParsedName parse_name(std::string_view raw, uint32_t length);

void add_var_raw_name(HierarchyBuilder &b, std::string_view raw_name, uint32_t length, VarType type, SigInfo info,
                      uint32_t signal);
}
