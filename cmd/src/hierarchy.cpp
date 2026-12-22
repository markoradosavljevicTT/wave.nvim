#include "hierarchy.hpp"

namespace wave {

const char *scope_type_name(ScopeType t) {
    static const char *const names[] = {
#define SCOPE_TYPE(n) #n,
#define VAR_TYPE(n)
#include "types.def"
#undef SCOPE_TYPE
#undef VAR_TYPE
    };
    return names[static_cast<size_t>(t)];
}

const char *var_type_name(VarType t) {
    static const char *const names[] = {
#define SCOPE_TYPE(n)
#define VAR_TYPE(n) #n,
#include "types.def"
#undef SCOPE_TYPE
#undef VAR_TYPE
    };
    return names[static_cast<size_t>(t)];
}

SigInfo var_encoding(VarType type, uint32_t length) {
    switch (type) {
    case VarType::String: return {Enc::String, 0};
    case VarType::Real:
    case VarType::RealTime:
    case VarType::ShortReal:
    case VarType::RealParameter: return {Enc::Real, 0};
    case VarType::Event: return {Enc::BitVec, 0};
    default: return {Enc::BitVec, length};
    }
}

std::string Hierarchy::scope_path(uint32_t id) const {
    std::vector<std::string_view> parts;
    for (uint32_t s = id; s != NONE; s = scopes[s].parent)
        parts.push_back(name(scopes[s].name));
    std::string out;
    for (size_t i = parts.size(); i-- > 0;) {
        out.append(parts[i]);
        if (i) out.push_back('.');
    }
    return out;
}

std::string Hierarchy::var_path(const Var &v) const {
    if (v.parent == NONE) return std::string(name(v.name));
    std::string out = scope_path(v.parent);
    out.push_back('.');
    out.append(name(v.name));
    return out;
}

void HierarchyBuilder::scope(std::string_view name_sv, ScopeType type) {
    uint32_t name = h.strings.intern(name_sv);
    uint32_t parent = current();
    uint64_t key = (static_cast<uint64_t>(parent == NONE ? 0 : parent + 1) << 32) | name;
    if (dedup_) {
        auto it = dedup_map_.find(key);
        if (it != dedup_map_.end()) {
            stack_.push_back(it->second);
            return;
        }
    }
    uint32_t id = static_cast<uint32_t>(h.scopes.size());
    Scope s;
    s.name = name;
    s.parent = parent;
    s.type = type;
    h.scopes.push_back(s);
    Scope &p = h.scope(parent);
    if (p.first_child == NONE)
        p.first_child = id;
    else
        h.scopes[p.last_child].next_sibling = id;
    p.last_child = id;
    if (dedup_) dedup_map_.emplace(key, id);
    stack_.push_back(id);
}

void HierarchyBuilder::upscope() {
    if (!stack_.empty()) stack_.pop_back();
}

void HierarchyBuilder::var(std::string_view name, Var v) {
    uint32_t id = static_cast<uint32_t>(h.vars.size());
    v.name = h.strings.intern(name);
    v.parent = current();
    h.vars.push_back(v);
    Scope &p = h.scope(v.parent);
    if (p.first_var == NONE)
        p.first_var = id;
    else
        h.vars[p.last_var].next_var = id;
    p.last_var = id;
}

namespace {

struct Suffix {
    std::string_view name;
    bool has_index = false;
    VarIndex index;
};

enum class St { SearchClose, ParseLsb, ParseMsb, LookName };

Suffix extract_suffix_index(std::string_view value) {
    St state = St::SearchClose;
    size_t end = 0;
    int64_t lsb = 0, num = 0, factor = 1;
    VarIndex found;

    for (size_t ii = value.size(); ii-- > 0;) {
        char cc = value[ii];
        if (cc == ' ') continue;
        switch (state) {
        case St::SearchClose:
            if (cc == ']') {
                state = St::ParseLsb;
                end = ii;
                num = 0;
                factor = 1;
            } else {
                return {value.substr(0, ii + 1), false, {}};
            }
            break;
        case St::ParseLsb:
            if (cc >= '0' && cc <= '9') {
                num += (cc - '0') * factor;
                factor *= 10;
            } else if (cc == '-') {
                num = -num;
            } else if (cc == ':') {
                lsb = num;
                state = St::ParseMsb;
                num = 0;
                factor = 1;
            } else if (cc == '[') {
                found = {num, num};
                state = St::LookName;
            } else {
                return {value.substr(0, end + 1), false, {}};
            }
            break;
        case St::ParseMsb:
            if (cc >= '0' && cc <= '9') {
                num += (cc - '0') * factor;
                factor *= 10;
            } else if (cc == '-') {
                num = -num;
            } else if (cc == '[') {
                found = {num, lsb};
                state = St::LookName;
            } else {
                return {value.substr(0, end + 1), false, {}};
            }
            break;
        case St::LookName: return {value.substr(0, ii + 1), true, found};
        }
    }
    return {value, false, {}};
}

std::string_view trim_right(std::string_view s) {
    while (!s.empty() && s.back() == ' ')
        s.remove_suffix(1);
    return s;
}
}

ParsedName parse_name(std::string_view raw, uint32_t length) {
    ParsedName out;
    if (raw.empty()) return out;

    Suffix suf = extract_suffix_index(raw);
    std::string_view name = suf.name;
    bool has_index = suf.has_index;
    VarIndex index = suf.index;

    if (has_index && index.width() != length) {
        name = raw;
        has_index = false;
    }

    std::vector<std::string_view> indices;
    while (!name.empty() && name.back() == ']') {
        size_t start = name.rfind('[');
        if (start == std::string_view::npos) break;
        indices.push_back(name.substr(start));
        name = trim_right(name.substr(0, start));
    }

    out.has_index = has_index;
    out.index = index;
    if (indices.empty()) {
        out.name.assign(name);
        return out;
    }

    out.array_scopes.emplace_back(name);
    while (indices.size() > 1) {
        out.array_scopes.emplace_back(indices.back());
        indices.pop_back();
    }
    out.name.assign(indices.back());
    return out;
}

void add_var_raw_name(HierarchyBuilder &b, std::string_view raw_name, uint32_t length, VarType type, SigInfo info,
                      uint32_t signal) {
    ParsedName pn = parse_name(raw_name, length);
    for (auto &s : pn.array_scopes)
        b.scope(s, ScopeType::VhdlArray);

    Var v;
    v.type = type;
    if (info.enc == Enc::BitVec && info.width == 0)
        v.type = type == VarType::Parameter ? VarType::EventParameter : VarType::Event;
    v.enc = info.enc;
    v.width = info.width;
    v.signal = signal;
    v.has_index = pn.has_index;
    if (pn.has_index) {
        v.msb = static_cast<int32_t>(pn.index.msb);
        v.lsb = static_cast<int32_t>(pn.index.lsb);
    }
    b.var(pn.name, v);
    for (size_t i = 0; i < pn.array_scopes.size(); i++)
        b.upscope();
}

}
