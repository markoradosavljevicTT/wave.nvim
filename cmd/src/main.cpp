#include "protocol.hpp"
#include "search.hpp"
#include "util.hpp"
#include "waveform.hpp"

#include <algorithm>
#include <fcntl.h>
#include <memory>
#include <signal.h>
#include <unistd.h>
#include <unordered_map>

using namespace wave;

namespace {

constexpr size_t kMaxChildren = 65000;
constexpr size_t kSignalCacheMaxBytes = size_t(1) << 30;
constexpr size_t kSignalsPerChunk = 10;

struct App {
    std::unique_ptr<Waveform> wf;
    std::unordered_map<uint32_t, std::unique_ptr<Loaded>> cache;

    void reset() {
        wf.reset();
        cache.clear();
    }
};

uint32_t internal_scope(uint64_t pub) {
    return pub == 0 ? NONE : static_cast<uint32_t>(pub - 1);
}
uint64_t public_scope_count(const Waveform &w) {
    return w.h.scope_count() + 1;
}

std::string encoding_name(const Var &v) {
    switch (v.enc) {
    case Enc::BitVec: return "BitVector(" + std::to_string(v.width) + ")";
    case Enc::Real: return "Real";
    default: return "String";
    }
}

void put_scope_info(mp::Packer &p, const Waveform &w, uint32_t id) {
    const Scope &s = w.h.scopes[id];
    p.map(3);
    p.field("name", w.h.name(s.name));
    p.field("id", id + 1);
    p.field("scope_type", scope_type_name(s.type));
}

void put_var_info(mp::Packer &p, const Waveform &w, uint32_t id) {
    const Var &v = w.h.vars[id];
    p.map(10);
    p.field("name", w.h.name(v.name));
    p.field("instance_path", w.h.var_path(v));
    p.field("netlist_id", id);
    p.field("signal_id", v.signal - w.id_bias);
    p.field("var_type", var_type_name(v.type));
    p.field("encoding", encoding_name(v));
    p.field("width", v.width);
    p.field("msb", v.msb);
    p.field("lsb", v.lsb);
    p.key("param_value");
    auto it = w.params.find(v.signal);
    if (it == w.params.end())
        p.nil();
    else
        p.str(it->second);
}

std::vector<uint32_t> child_scopes(const Hierarchy &h, uint32_t id) {
    std::vector<uint32_t> out;
    for (uint32_t c = h.scope(id).first_child; c != NONE; c = h.scopes[c].next_sibling)
        out.push_back(c);
    return out;
}

std::vector<uint32_t> scope_vars(const Hierarchy &h, uint32_t id) {
    std::vector<uint32_t> out;
    for (uint32_t v = h.scope(id).first_var; v != NONE; v = h.vars[v].next_var)
        out.push_back(v);
    return out;
}

std::unique_ptr<Waveform> open_waveform(const std::string &path, std::string &err) {
    std::unique_ptr<Waveform> w;
#ifdef WAVE_FSDB
    if (fsdb_is_fsdb(path)) return open_fsdb(path, err);
#endif
    if (looks_like_vcd(path)) {
        w = open_vcd(path, err);
        if (!w) err = "Failed to read header: " + err;
    } else if (looks_like_fst(path)) {
        w = open_fst(path, err);
    } else {
        err = "Failed to read header: UnknownFileFormat";
    }
    return w;
}

bool cmd_open(App &app, const Request &req) {
    uint64_t id = req.request_id;
    if (!req.file) return send_error(id, "Missing 'file' argument");
    const std::string &path = *req.file;

    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return send_error(id, errno_message());
    ::close(fd);

    std::string err;
    app.reset();
    app.wf = open_waveform(path, err);
    if (!app.wf) return send_error(id, err);
    Waveform &wf = *app.wf;

    std::vector<uint32_t> top_vars = scope_vars(wf.h, NONE);
    wf.ensure_params(top_vars);
    std::vector<uint32_t> top_scopes = child_scopes(wf.h, NONE);

    return send_final(id, [&](mp::Packer &p) {
        p.map(7);
        p.field("format", wf.format);
        p.field("scope_count", public_scope_count(wf));
        p.field("var_count", wf.h.var_count());
        p.field("time_unit", wf.time_unit);
        p.field("time_end", wf.time_end);
        p.key("top_scopes");
        p.array(top_scopes.size());
        for (uint32_t s : top_scopes)
            put_scope_info(p, wf, s);
        p.key("top_vars");
        p.array(top_vars.size());
        for (uint32_t v : top_vars)
            put_var_info(p, wf, v);
    });
}

bool cmd_children(App &app, const Request &req) {
    uint64_t rid = req.request_id;
    if (!app.wf) return send_error(rid, "No file loaded");
    Waveform &wf = *app.wf;
    uint64_t id = req.id.value_or(0);
    uint64_t start = req.start_index.value_or(0);
    if (id >= public_scope_count(wf)) return send_error(rid, "Invalid scope ID: " + std::to_string(id));
    uint32_t sid = internal_scope(id);

    std::vector<uint32_t> scopes = child_scopes(wf.h, sid), vars = scope_vars(wf.h, sid);
    size_t total = scopes.size() + vars.size();
    size_t begin = std::min<uint64_t>(start, total);
    size_t end = std::min(total, begin + kMaxChildren);
    std::vector<uint32_t> scopes_out, vars_out;
    for (size_t i = begin; i < end; i++) {
        if (i < scopes.size())
            scopes_out.push_back(scopes[i]);
        else
            vars_out.push_back(vars[i - scopes.size()]);
    }
    wf.ensure_params(vars_out);

    int64_t returned = static_cast<int64_t>(end - begin);
    int64_t remaining = static_cast<int64_t>(total) - returned - static_cast<int64_t>(start);

    return send_final(rid, [&](mp::Packer &p) {
        p.map(4);
        p.key("scopes");
        p.array(scopes_out.size());
        for (uint32_t s : scopes_out)
            put_scope_info(p, wf, s);
        p.key("vars");
        p.array(vars_out.size());
        for (uint32_t v : vars_out)
            put_var_info(p, wf, v);
        p.field("total_returned", returned);
        p.field("remaining_items", remaining);
    });
}

void load_cached(App &app, const std::vector<uint32_t> &refs) {
    std::vector<uint32_t> missing;
    for (uint32_t r : refs)
        if (!app.cache.count(r)) missing.push_back(r);
    if (missing.empty()) return;

    size_t cached = 0;
    for (auto &kv : app.cache)
        cached += kv.second->bytes();
    if (cached > kSignalCacheMaxBytes) {
        for (auto it = app.cache.begin(); it != app.cache.end();) {
            if (std::find(refs.begin(), refs.end(), it->first) == refs.end())
                it = app.cache.erase(it);
            else
                ++it;
        }
    }
    for (auto &kv : app.wf->load(missing)) {
        kv.second.period = detect_period(kv.second);
        app.cache[kv.first] = std::make_unique<Loaded>(std::move(kv.second));
    }
}

bool cmd_signal_data(App &app, const Request &req) {
    uint64_t rid = req.request_id;
    if (!app.wf) return send_error(rid, "No file loaded");
    const Waveform &wf = *app.wf;

    std::vector<uint32_t> refs;
    for (uint32_t id : req.signal_ids) {
        uint32_t internal = id + wf.id_bias;
        if (internal >= id && wf.has_signal(internal)) refs.push_back(internal);
    }
    std::sort(refs.begin(), refs.end());
    refs.erase(std::unique(refs.begin(), refs.end()), refs.end());
    load_cached(app, refs);

    std::optional<size_t> max_points;
    if (req.max_points) max_points = static_cast<size_t>(*req.max_points);

    std::vector<std::pair<uint32_t, const Loaded *>> found;
    for (uint32_t r : refs) {
        auto it = app.cache.find(r);
        if (it != app.cache.end()) found.emplace_back(r, it->second.get());
    }
    for (size_t i = 0; i < found.size(); i += kSignalsPerChunk) {
        size_t end = std::min(found.size(), i + kSignalsPerChunk);
        bool ok = send_chunk(rid, [&](mp::Packer &p) {
            p.array(end - i);
            for (size_t k = i; k < end; k++) {
                const Loaded &l = *found[k].second;
                auto changes = signal_window(l, req.time_start, req.time_end, max_points);
                p.map(l.period ? 3 : 2);
                p.field("signal_id", found[k].first - wf.id_bias);
                p.key("value_changes");
                p.array(changes.size());
                for (auto &c : changes) {
                    p.array(2);
                    p.uint(c.time);
                    p.str(c.value);
                }
                if (l.period) p.field("period", *l.period);
            }
        });
        if (!ok) return false;
    }
    return send_final(rid);
}

bool cmd_search(App &app, const Request &req) {
    uint64_t rid = req.request_id;
    if (!app.wf) return send_error(rid, "No file loaded");
    const Waveform &wf = *app.wf;

    std::optional<uint32_t> scope;
    if (req.scope_id && *req.scope_id != 0xFFFFFFFFULL) {
        if (*req.scope_id >= public_scope_count(wf))
            return send_error(rid, "Invalid scope ID: " + std::to_string(*req.scope_id));
        scope = internal_scope(*req.scope_id);
    }
    SearchResult result = search(wf, req.search_query.value_or(""), scope);
    return send_final(rid, [&](mp::Packer &p) { put_search_result(p, result); });
}

bool dispatch(App &app, const Request &req) {
    if (req.cmd == "get_signal_data") return cmd_signal_data(app, req);
    if (req.cmd == "open") return cmd_open(app, req);
    if (req.cmd == "get_children") return cmd_children(app, req);
    if (req.cmd == "search") return cmd_search(app, req);
    if (req.cmd == "close") {
        app.reset();
        return send_final(req.request_id);
    }
    return send_error(req.request_id, "Unknown command: " + req.cmd);
}

}

int main() {
    signal(SIGPIPE, SIG_IGN);
    set_output_fd(take_stdout());
    App app;
    Request req;
    while (next_request(req) && dispatch(app, req)) {
    }
    return 0;
}
