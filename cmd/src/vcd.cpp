#include "util.hpp"
#include "waveform.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace wave {
namespace {

struct VcdError {
    std::string msg;
};

bool is_ws(char c) {
    return c == ' ' || c == '\n' || c == '\r' || c == '\t';
}

bool is_body_ws(char c) {
    return is_ws(c) || c == '\f';
}

class MappedFile {
  public:
    explicit MappedFile(const std::string &path) {
        fd_ = ::open(path.c_str(), O_RDONLY);
        if (fd_ < 0) return;
        struct stat st;
        if (fstat(fd_, &st) != 0) return;
        size_ = static_cast<size_t>(st.st_size);
        if (size_ == 0) {
            ok_ = true;
            return;
        }
        void *m = mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd_, 0);
        if (m == MAP_FAILED) return;
        data_ = static_cast<const char *>(m);
        madvise(m, size_, MADV_SEQUENTIAL);
        ok_ = true;
    }
    ~MappedFile() {
        if (data_) munmap(const_cast<char *>(data_), size_);
        if (fd_ >= 0) ::close(fd_);
    }
    MappedFile(const MappedFile &) = delete;
    MappedFile &operator=(const MappedFile &) = delete;
    bool ok() const { return ok_; }
    const char *data() const { return data_; }
    size_t size() const { return size_; }

  private:
    int fd_ = -1;
    const char *data_ = nullptr;
    size_t size_ = 0;
    bool ok_ = false;
};

bool scope_type_from(std::string_view t, ScopeType &out) {
    static const struct {
        const char *n;
        ScopeType v;
    } tbl[] = {
        {"module", ScopeType::Module},
        {"task", ScopeType::Task},
        {"function", ScopeType::Function},
        {"begin", ScopeType::Begin},
        {"fork", ScopeType::Fork},
        {"generate", ScopeType::Generate},
        {"struct", ScopeType::Struct},
        {"union", ScopeType::Union},
        {"class", ScopeType::Class},
        {"interface", ScopeType::Interface},
        {"package", ScopeType::Package},
        {"program", ScopeType::Program},
        {"vhdl_architecture", ScopeType::VhdlArchitecture},
        {"vhdl_procedure", ScopeType::VhdlProcedure},
        {"vhdl_function", ScopeType::VhdlFunction},
        {"vhdl_record", ScopeType::VhdlRecord},
        {"vhdl_process", ScopeType::VhdlProcess},
        {"vhdl_block", ScopeType::VhdlBlock},
        {"vhdl_for_generate", ScopeType::VhdlForGenerate},
        {"vhdl_if_generate", ScopeType::VhdlIfGenerate},
        {"vhdl_generate", ScopeType::VhdlGenerate},
        {"vhdl_package", ScopeType::VhdlPackage},
        {"unknown", ScopeType::Unknown},
        {"clocking", ScopeType::Clocking},
        {"sv_array", ScopeType::SvArray},
    };
    for (auto &e : tbl)
        if (t == e.n) {
            out = e.v;
            return true;
        }
    return false;
}

bool var_type_from(std::string_view t, VarType &out) {
    static const struct {
        const char *n;
        VarType v;
    } tbl[] = {
        {"wire", VarType::Wire},
        {"reg", VarType::Reg},
        {"parameter", VarType::Parameter},
        {"integer", VarType::Integer},
        {"string", VarType::String},
        {"event", VarType::Event},
        {"real", VarType::Real},
        {"real_parameter", VarType::RealParameter},
        {"supply0", VarType::Supply0},
        {"supply1", VarType::Supply1},
        {"time", VarType::Time},
        {"tri", VarType::Tri},
        {"triand", VarType::TriAnd},
        {"trior", VarType::TriOr},
        {"trireg", VarType::TriReg},
        {"tri0", VarType::Tri0},
        {"tri1", VarType::Tri1},
        {"wand", VarType::WAnd},
        {"wor", VarType::WOr},
        {"logic", VarType::Logic},
        {"port", VarType::Port},
        {"sparray", VarType::SparseArray},
        {"realtime", VarType::RealTime},
        {"bit", VarType::Bit},
        {"int", VarType::Int},
        {"shortint", VarType::ShortInt},
        {"longint", VarType::LongInt},
        {"byte", VarType::Byte},
        {"enum", VarType::Enum},
        {"shortreal", VarType::ShortReal},
    };
    for (auto &e : tbl)
        if (t == e.n) {
            out = e.v;
            return true;
        }
    return false;
}

bool known_command(std::string_view c) {
    static const char *const cmds[] = {"var",     "scope",   "upscope",        "date",      "timescale",
                                       "comment", "version", "enddefinitions", "attrbegin", "attrend"};
    for (auto *k : cmds)
        if (c == k) return true;
    return false;
}

std::vector<std::string_view> split_tokens(std::string_view s) {
    std::vector<std::string_view> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n'))
            i++;
        size_t st = i;
        while (i < s.size() && !(s[i] == ' ' || s[i] == '\t' || s[i] == '\n'))
            i++;
        if (i > st) out.push_back(s.substr(st, i - st));
    }
    return out;
}

bool parse_u32(std::string_view s, uint32_t &out) {
    if (s.empty()) return false;
    uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
        if (v > 0xffffffffULL) return false;
    }
    out = static_cast<uint32_t>(v);
    return true;
}

const char *unit_name(std::string_view u) {
    for (const char *k : {"zs", "as", "fs", "ps", "ns", "us", "ms", "s"})
        if (u == k) return k;
    return "s";
}

std::string unescape(std::string_view v) {
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    auto simple = [](char c) -> int {
        switch (c) {
        case 'a': return 7;
        case 'b': return 8;
        case 'f': return 12;
        case 'n': return '\n';
        case 'r': return '\r';
        case 't': return '\t';
        case 'v': return 11;
        case '"': return '"';
        case '\'': return '\'';
        case '\\': return '\\';
        case '?': return '?';
        default: return -1;
        }
    };
    std::string raw;
    bool changed = false;
    for (size_t i = 0; i < v.size();) {
        if (v[i] == '\\') {
            if (i + 4 <= v.size() && v[i + 1] == 'x' && hex(v[i + 2]) >= 0 && hex(v[i + 3]) >= 0) {
                raw.push_back(static_cast<char>((hex(v[i + 2]) << 4) | hex(v[i + 3])));
                i += 4;
                changed = true;
                continue;
            }
            if (i + 4 <= v.size() && v[i + 1] >= '0' && v[i + 1] <= '7' && v[i + 2] >= '0' && v[i + 2] <= '7' &&
                v[i + 3] >= '0' && v[i + 3] <= '7') {
                raw.push_back(static_cast<char>(((v[i + 1] - '0') << 6) + ((v[i + 2] - '0') << 3) + (v[i + 3] - '0')));
                i += 4;
                changed = true;
                continue;
            }
            if (i + 2 <= v.size() && simple(v[i + 1]) >= 0) {
                raw.push_back(static_cast<char>(simple(v[i + 1])));
                i += 2;
                changed = true;
                continue;
            }
        }
        raw.push_back(v[i++]);
    }
    if (!changed) return std::string(v);

    std::string out;
    for (unsigned char c : raw) {
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back(static_cast<char>(0xc0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
        }
    }
    return out;
}

class StreamWaveform final : public Waveform {
  public:
    std::vector<SigInfo> info{SigInfo{}};
    std::vector<Stream> streams{Stream{}};
    std::vector<uint64_t> times;

    bool has_signal(uint32_t id) const override { return id >= 1 && id < info.size(); }

    std::vector<std::pair<uint32_t, Loaded>> load(const std::vector<uint32_t> &ids) override {
        std::vector<std::pair<uint32_t, Loaded>> out;
        for (uint32_t id : ids) {
            if (!has_signal(id)) continue;
            out.emplace_back(id, decode_stream(streams[id], info[id], times));
        }
        return out;
    }
};

class VcdReader {
  public:
    VcdReader(const char *data, size_t size, StreamWaveform &w)
        : b_(data), e_(data + size), p_(data), w_(w), hb_(true) {}

    void run() {
        parse_header();
        w_.h = std::move(hb_.h);
        parse_body();
        finish();
    }

  private:
    const char *b_, *e_, *p_;
    StreamWaveform &w_;
    HierarchyBuilder hb_;
    std::unordered_map<std::string_view, uint32_t> ids_;
    bool have_timescale_ = false;
    bool skipping_ = false;
    bool found_time_ = false;

    [[noreturn]] void fail(const std::string &m) { throw VcdError{m}; }

    void parse_header() {
        for (;;) {
            while (p_ < e_ && is_ws(*p_))
                p_++;
            if (p_ >= e_) fail("[vcd] unexpected end of file before $enddefinitions");
            if (*p_ != '$') fail(std::string("[vcd] expected command to start with `$`, not `") + *p_ + "`");
            p_++;
            const char *ns = p_;
            while (p_ < e_ && !is_ws(*p_))
                p_++;
            std::string_view cmd(ns, p_ - ns);
            if (!known_command(cmd)) fail("[vcd] unknown or invalid command: `" + std::string(cmd) + "`");

            while (p_ < e_ && is_ws(*p_))
                p_++;
            const char *bs = p_;
            const char *be = nullptr;
            int matched = 0;
            for (; p_ < e_; p_++) {
                char c = *p_;
                matched = (matched == 0 && c == '$')   ? 1
                          : (matched == 1 && c == 'e') ? 2
                          : (matched == 2 && c == 'n') ? 3
                          : (matched == 3 && c == 'd') ? 4
                                                       : 0;
                if (matched == 4) {
                    be = p_ - 3;
                    p_++;
                    break;
                }
            }
            if (!be) fail("[vcd] unexpected end of file inside $" + std::string(cmd));
            while (be > bs && is_ws(be[-1]))
                be--;
            std::string_view body(bs, be - bs);

            if (cmd == "enddefinitions") return;
            command(cmd, body);
        }
    }

    void command(std::string_view cmd, std::string_view body) {
        if (cmd == "scope") {
            auto t = split_tokens(body);
            if (t.empty()) fail("[vcd] unexpected number of tokens for command scope: ");
            ScopeType type;
            if (!scope_type_from(t[0], type)) fail("[vcd] unknown scope type: " + std::string(t[0]));
            hb_.scope(t.size() > 1 ? t[1] : std::string_view(), type);
        } else if (cmd == "upscope") {
            hb_.upscope();
        } else if (cmd == "var") {
            var(body);
        } else if (cmd == "timescale") {
            timescale(body);
        }
    }

    void timescale(std::string_view body) {
        auto t = split_tokens(body);
        std::string_view factor, unit;
        if (t.size() == 1) {
            size_t i = 0;
            while (i < t[0].size() && t[0][i] >= '0' && t[0][i] <= '9')
                i++;
            factor = t[0].substr(0, i);
            unit = t[0].substr(i);
        } else if (t.size() == 2) {
            factor = t[0];
            unit = t[1];
        } else {
            fail("[vcd] unexpected number of tokens for command timescale");
        }
        uint32_t f;
        if (!parse_u32(factor, f)) fail("[vcd] failed to parse an integer");
        w_.time_unit = unit_name(unit);
        have_timescale_ = true;
    }

    uint32_t signal_for(std::string_view id, SigInfo info) {
        auto [it, inserted] = ids_.emplace(id, static_cast<uint32_t>(w_.info.size()));
        if (inserted) {
            w_.info.push_back(info);
            w_.streams.emplace_back();
        }
        return it->second;
    }

    void var(std::string_view body) {
        auto t = split_tokens(body);
        if (t.size() < 4) fail("[vcd] unexpected number of tokens for command variable");
        uint32_t length;
        if (!parse_u32(t[1], length))
            fail("[vcd] failed to parse length: `" + std::string(t[1]) + "` for variable `" + std::string(t[3]) + "`");
        VarType vt;
        if (!var_type_from(t[0], vt)) fail("[vcd] unknown var type: " + std::string(t[0]));

        std::string_view name(t[3].data(), (t.back().data() + t.back().size()) - t[3].data());
        uint32_t sig = signal_for(t[2], var_encoding(vt, length));
        add_var_raw_name(hb_, name, length, vt, w_.info[sig], sig);
    }

    uint32_t numeric_id(std::string_view id) const {
        auto it = ids_.find(id);
        return it == ids_.end() ? 0 : it->second;
    }

    void time_change(uint64_t t) {
        found_time_ = true;
        auto &times = w_.times;
        if (!times.empty()) {
            if (times.back() == t) return;
            if (times.back() > t) {
                skipping_ = true;
                return;
            }
        }
        times.push_back(t);
        skipping_ = false;
    }

    void apply_bits(uint32_t sig, std::string_view value) {
        const SigInfo &si = w_.info[sig];
        Stream &s = w_.streams[sig];
        uint32_t tidx = static_cast<uint32_t>(w_.times.size() - 1);
        if (si.enc != Enc::BitVec) return;
        if (si.width == 0) {
            stream_add_event(s, tidx);
            return;
        }
        if (si.width == 1) {
            char c = value.empty() ? '0' : value.back();
            if (c == 'b' || c == 'B') c = '0';
            stream_add_bit(s, tidx, bit_code(c));
            return;
        }
        if (!value.empty() && (value[0] == 'b' || value[0] == 'B')) value.remove_prefix(1);
        if (value.size() > 2 && value[0] == '0' && value[1] == 'b') value.remove_prefix(2);

        uint8_t buf[512];
        std::vector<uint8_t> big;
        uint8_t *codes = buf;
        if (si.width > sizeof buf) {
            big.resize(si.width);
            codes = big.data();
        }

        size_t n = value.size();
        uint8_t fill = 2;
        if (n > 0) {
            char f = value[0];
            fill = (f == '0' || f == '1') ? 0 : (f == 'z' || f == 'Z') ? 3 : 2;
        }
        for (uint32_t i = 0; i < si.width; i++) {
            ptrdiff_t src = static_cast<ptrdiff_t>(n) - static_cast<ptrdiff_t>(si.width - i);
            if (src < 0) {
                codes[i] = fill;
            } else {
                codes[i] = bit_code(value[src]);
            }
        }
        stream_add_vec(s, tidx, codes, si.width);
    }

    void apply_value(std::string_view id, std::string_view value, bool escaped) {
        if (!found_time_) time_change(0);
        if (skipping_ || w_.times.empty()) return;
        uint32_t sig = numeric_id(id);
        if (sig == 0) return;
        const SigInfo &si = w_.info[sig];
        uint32_t tidx = static_cast<uint32_t>(w_.times.size() - 1);
        char kind = value.empty() ? 0 : value[0];

        if (si.enc == Enc::Real) {
            if (kind != 'r' && kind != 'R') return;
            std::string txt(value.substr(1));
            stream_add_real(w_.streams[sig], tidx, std::strtod(txt.c_str(), nullptr));
        } else if (si.enc == Enc::String) {
            if (kind != 's' && kind != 'S') return;
            std::string_view v = value.substr(1);
            stream_add_string(w_.streams[sig], tidx, escaped ? unescape(v) : std::string(v));
        } else {
            if (kind == 'r' || kind == 'R' || kind == 's' || kind == 'S') return;
            apply_bits(sig, value);
        }
    }

    void parse_body() {
        while (p_ < e_ && *p_ != '\n')
            p_++;
        const char *p = p_;
        const char *e = e_;

        auto next_token = [&](std::string_view &tok) -> bool {
            while (p < e && is_body_ws(*p))
                p++;
            if (p >= e) return false;
            const char *s = p;
            while (p < e && !is_body_ws(*p))
                p++;
            tok = std::string_view(s, p - s);
            return true;
        };

        std::string_view tok;
        while (next_token(tok)) {
            char c = tok[0];
            switch (c) {
            case '#': {
                std::string_view digits = tok.substr(1);
                uint64_t v = 0;
                bool ok = !digits.empty();
                for (char d : digits) {
                    if (d < '0' || d > '9') {
                        ok = false;
                        break;
                    }
                    v = v * 10 + (d - '0');
                }
                if (!ok) {
                    std::string s(digits);
                    char *endp = nullptr;
                    double d = std::strtod(s.c_str(), &endp);
                    if (s.empty() || *endp != '\0' || d < 0 || d != std::floor(d))
                        fail("[vcd] failed to parse an integer");
                    v = static_cast<uint64_t>(d);
                }
                time_change(v);
                break;
            }
            case '0':
            case '1':
            case 'z':
            case 'Z':
            case 'x':
            case 'X':
            case 'h':
            case 'H':
            case 'u':
            case 'U':
            case 'w':
            case 'W':
            case 'l':
            case 'L':
            case '-':
                if (tok.size() > 1) apply_value(tok.substr(1), tok.substr(0, 1), false);
                break;
            case 'b':
            case 'B':
            case 'r':
            case 'R':
            case 's':
            case 'S': {
                std::string_view id;
                if (!next_token(id)) return;
                apply_value(id, tok, tok.find('\\') != std::string_view::npos);
                break;
            }
            case '$':
                if (tok == "$dumpall") {
                    time_change(0);
                } else if (tok == "$comment") {
                    std::string_view t2;
                    while (next_token(t2) && t2 != "$end") {
                    }
                } else if (tok != "$dumpvars" && tok != "$end" && tok != "$dumpoff" && tok != "$dumpon") {
                    fail("[vcd] unexpected token in VCD body: " + std::string(tok));
                }
                break;
            default: fail("[vcd] unexpected token in VCD body: " + std::string(tok));
            }
        }
        p_ = p;
    }

    void finish() {
        w_.format = "Vcd";
        w_.id_bias = 1;
        w_.time_end = w_.times.empty() ? 0 : w_.times.back();
        if (!have_timescale_) w_.time_unit = "ns";

        std::vector<uint32_t> param_sigs;
        for (const Var &v : w_.h.vars)
            if (v.type == VarType::Parameter) param_sigs.push_back(v.signal);
        std::sort(param_sigs.begin(), param_sigs.end());
        param_sigs.erase(std::unique(param_sigs.begin(), param_sigs.end()), param_sigs.end());
        for (uint32_t sig : param_sigs) {
            if (w_.streams[sig].data.empty()) continue;
            Loaded l = decode_stream(w_.streams[sig], w_.info[sig], w_.times);
            if (l.size() > 0) w_.params[sig] = std::string(l.value(0));
        }
    }
};

}

bool looks_like_vcd(const std::string &path) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[64];
    size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    size_t i = 0;
    while (i < n && is_ws(buf[i]))
        i++;
    if (i >= n || buf[i] != '$') return false;
    i++;
    size_t s = i;
    while (i < n && !is_ws(buf[i]))
        i++;
    return known_command(std::string_view(buf + s, i - s));
}

std::unique_ptr<Waveform> open_vcd(const std::string &path, std::string &err) {
    MappedFile f(path);
    if (!f.ok()) {
        err = errno_message();
        return nullptr;
    }
    auto w = std::make_unique<StreamWaveform>();
    try {
        VcdReader r(f.data(), f.size(), *w);
        r.run();
    } catch (const VcdError &e) {
        err = e.msg;
        return nullptr;
    }
    return w;
}

}
