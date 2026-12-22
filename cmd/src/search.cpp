#include "search.hpp"

#include "util.hpp"

#include <algorithm>
#include <cctype>

namespace wave {
namespace {

constexpr size_t kMaxResults = 5000;

bool same_lower(char a, char b) {
    return std::tolower(static_cast<unsigned char>(a)) == static_cast<unsigned char>(b);
}

bool icontains(std::string_view text, std::string_view lowered) {
    return lowered.empty() ||
           std::search(text.begin(), text.end(), lowered.begin(), lowered.end(), same_lower) != text.end();
}

bool istarts_with(std::string_view text, std::string_view lowered) {
    return text.size() >= lowered.size() &&
           std::equal(lowered.begin(), lowered.end(), text.begin(), [](char l, char t) { return same_lower(t, l); });
}

bool ends_with(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

class Searcher {
  public:
    Searcher(const Waveform &wf, std::string_view query)
        : wf_(wf), h_(wf.h), q_(lower(query)), path_query_(q_.find('.') != std::string::npos) {
        name_hit_.resize(h_.strings.size());
        for (size_t i = 0; i < name_hit_.size(); i++)
            name_hit_[i] = icontains(h_.strings.get(static_cast<uint32_t>(i)), q_);
        for (size_t k = q_.find('.'); k != std::string::npos; k = q_.find('.', k + 1))
            dots_.push_back(k);
    }

    SearchResult run(std::optional<uint32_t> scope) {
        if (wf_.fsdb_search)
            run_fsdb(scope);
        else
            run_wellen(scope);
        return std::move(result_);
    }

  private:
    const Waveform &wf_;
    const Hierarchy &h_;
    std::string q_;
    bool path_query_;
    std::vector<char> name_hit_;
    std::vector<size_t> dots_, splits_;
    bool whole_scope_ = false;
    std::string lpath_;
    SearchResult result_;

    template <class F> void add(F &&make) {
        if (result_.total++ < kMaxResults) result_.hits.push_back(make());
    }

    void add_scope(uint32_t id) {
        add([&] {
            Hit hit;
            hit.path = h_.scope_path(id);
            hit.type = scope_type_name(h_.scope(id).type);
            return hit;
        });
    }

    void prepare_path_match() {
        whole_scope_ = false;
        splits_.clear();
        if (!path_query_ || lpath_.empty()) return;
        whole_scope_ = lpath_.find(q_) != std::string::npos;
        if (whole_scope_) return;
        for (size_t k : dots_)
            if (ends_with(lpath_, std::string_view(q_).substr(0, k))) splits_.push_back(k);
    }

    bool path_match(std::string_view name) const {
        if (whole_scope_) return true;
        return std::any_of(splits_.begin(), splits_.end(),
                           [&](size_t k) { return istarts_with(name, std::string_view(q_).substr(k + 1)); });
    }

    void vars(uint32_t scope) {
        prepare_path_match();
        for (uint32_t id = h_.scope(scope).first_var; id != NONE; id = h_.vars[id].next_var) {
            const Var &v = h_.vars[id];
            bool match = name_hit_[v.name] || path_match(h_.name(v.name));
            if (!match) continue;
            add([&] {
                Hit hit;
                hit.path = h_.var_path(v);
                hit.type = var_type_name(v.type);
                hit.is_var = true;
                auto it = wf_.params.find(v.signal);
                if (it != wf_.params.end()) hit.param = it->second;
                hit.msb = v.msb;
                hit.lsb = v.lsb;
                hit.netlist_id = id;
                hit.signal_id = v.signal - wf_.id_bias;
                hit.width = wf_.fsdb_search || v.enc == Enc::BitVec ? v.width : 1;
                return hit;
            });
        }
    }

    void descend(uint32_t id) {
        const Scope &s = h_.scopes[id];
        size_t mark = lpath_.size();
        if (path_query_) {
            if (mark) lpath_ += '.';
            for (char c : h_.name(s.name))
                lpath_ += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (wf_.fsdb_search && name_hit_[s.name]) add_scope(id);
        vars(id);
        for (uint32_t c = s.first_child; c != NONE; c = h_.scopes[c].next_sibling)
            descend(c);
        lpath_.resize(mark);
    }

    void descend_top_scopes() {
        for (uint32_t c = h_.root.first_child; c != NONE; c = h_.scopes[c].next_sibling)
            descend(c);
    }

    void descend_from(uint32_t id) {
        uint32_t parent = h_.scopes[id].parent;
        lpath_ = path_query_ && parent != NONE ? lower(h_.scope_path(parent)) : std::string();
        descend(id);
    }

    void run_fsdb(std::optional<uint32_t> scope) {
        if (scope && *scope != NONE) {
            descend_from(*scope);
            return;
        }
        descend_top_scopes();
        vars(NONE);
    }

    void run_wellen(std::optional<uint32_t> scope) {
        std::vector<uint32_t> scopes{scope ? *scope : NONE};
        if (scope) {
            for (uint32_t c = h_.scope(*scope).first_child; c != NONE; c = h_.scopes[c].next_sibling)
                scopes.push_back(c);
        } else {
            for (uint32_t i = 0; i < h_.scope_count(); i++)
                scopes.push_back(i);
        }
        for (uint32_t s : scopes)
            if (name_hit_[h_.scope(s).name]) add_scope(s);

        if (!scope) {
            descend_top_scopes();
        } else if (*scope == NONE) {
            vars(NONE);
            descend_top_scopes();
        } else {
            descend_from(*scope);
        }
    }
};

}  // namespace

SearchResult search(const Waveform &wf, std::string_view query, std::optional<uint32_t> scope) {
    return Searcher(wf, query).run(scope);
}

void put_search_result(mp::Packer &p, const SearchResult &r) {
    p.map(2);
    p.field("total_results", r.total);
    p.key("search_results");
    p.array(r.hits.size());
    for (const Hit &hit : r.hits) {
        p.map(9);
        p.field("instance_path", hit.path);
        p.field("item_type", hit.type);
        p.field("is_var", hit.is_var);
        p.field("param_value", hit.param);
        p.field("msb", hit.msb);
        p.field("lsb", hit.lsb);
        p.field("netlist_id", hit.netlist_id);
        p.field("signal_id", hit.signal_id);
        p.field("width", hit.width);
    }
}

}
