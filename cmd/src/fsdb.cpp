#ifdef WAVE_FSDB

#ifdef NOVAS_FSDB
#undef NOVAS_FSDB
#endif
#include "ffrAPI.h"
#include "util.hpp"
#include "waveform.hpp"

#include <algorithm>
#include <cstring>
#include <fcntl.h>
#include <set>
#include <unistd.h>

namespace wave {
namespace {

using QuietStderr = NullRedirect;

#define QUIET_STDERR NullRedirect quiet(2)

ScopeType map_scope(int t) {
    switch (t) {
    case FSDB_ST_VCD_MODULE:
    case FSDB_ST_SV_MODULE: return ScopeType::Module;
    case FSDB_ST_VCD_TASK: return ScopeType::Task;
    case FSDB_ST_VCD_FUNCTION:
    case FSDB_ST_VHDL_FUNCTION: return ScopeType::Function;
    case FSDB_ST_VCD_BEGIN: return ScopeType::Begin;
    case FSDB_ST_VCD_FORK: return ScopeType::Fork;
    case FSDB_ST_VCD_ARRAY_ELEM: return ScopeType::ArrayElement;
    case FSDB_ST_VCD_GENERATE:
    case FSDB_ST_VHDL_FOR_GENERATE:
    case FSDB_ST_VHDL_IF_GENERATE:
    case FSDB_ST_VHDL_GENERATE: return ScopeType::Generate;
    case FSDB_ST_VHDL_ARCHITECTURE: return ScopeType::VhdlArchitecture;
    case FSDB_ST_VHDL_PROCEDURE: return ScopeType::VhdlProcedure;
    case FSDB_ST_VHDL_RECORD: return ScopeType::VhdlRecord;
    case FSDB_ST_VHDL_PROCESS: return ScopeType::VhdlProcess;
    case FSDB_ST_VHDL_BLOCK: return ScopeType::VhdlBlock;
    case FSDB_ST_SV_INTERFACE:
    case FSDB_ST_SV_INTERFACE_PORT: return ScopeType::Interface;
    case FSDB_ST_SV_MODPORT:
    case FSDB_ST_SV_MODPORT_PORT: return ScopeType::Modport;
    case FSDB_ST_SV_PACKAGE: return ScopeType::Package;
    case FSDB_ST_SV_PROGRAM: return ScopeType::Program;
    case FSDB_ST_SV_CLASS: return ScopeType::Class;
    default: return ScopeType::Unknown;
    }
}

VarType map_var(int t) {
    switch (t) {
    case FSDB_VT_VCD_EVENT: return VarType::Event;
    case FSDB_VT_VCD_INTEGER: return VarType::Integer;
    case FSDB_VT_VCD_PARAMETER: return VarType::Parameter;
    case FSDB_VT_VCD_REAL: return VarType::Real;
    case FSDB_VT_VCD_REG:
    case FSDB_VT_VCD_REG2: return VarType::Reg;
    case FSDB_VT_VCD_SUPPLY0: return VarType::Supply0;
    case FSDB_VT_VCD_SUPPLY1: return VarType::Supply1;
    case FSDB_VT_VCD_TIME: return VarType::Time;
    case FSDB_VT_VCD_TRI: return VarType::Tri;
    case FSDB_VT_VCD_TRIAND: return VarType::TriAnd;
    case FSDB_VT_VCD_TRIOR: return VarType::TriOr;
    case FSDB_VT_VCD_TRIREG: return VarType::TriReg;
    case FSDB_VT_VCD_TRI0: return VarType::Tri0;
    case FSDB_VT_VCD_TRI1: return VarType::Tri1;
    case FSDB_VT_VCD_WAND: return VarType::WAnd;
    case FSDB_VT_VCD_WIRE: return VarType::Wire;
    case FSDB_VT_VCD_WOR: return VarType::WOr;
    case FSDB_VT_VCD_MEMORY:
    case FSDB_VT_VHDL_MEMORY: return VarType::Memory;
    case FSDB_VT_VCD_PORT: return VarType::Port;
    case FSDB_VT_VCD_PACKED:
    case FSDB_VT_VCD_PACKED_ENUM:
    case FSDB_VT_SV_VARIABLE:
    case FSDB_VT_SV_VARIABLE_THIS: return VarType::Logic;
    case FSDB_VT_VHDL_SIGNAL: return VarType::VhdlSignal;
    case FSDB_VT_VHDL_VARIABLE: return VarType::VhdlVariable;
    case FSDB_VT_VHDL_CONSTANT: return VarType::VhdlConstant;
    case FSDB_VT_STRING: return VarType::String;
    default: return VarType::Unknown;
    }
}

std::string_view trim(std::string_view s) {
    size_t a = s.find_first_not_of(" \t");
    if (a == std::string_view::npos) return {};
    return s.substr(a, s.find_last_not_of(" \t") - a + 1);
}

void parse_scale_unit(std::string_view s, uint64_t &factor, std::string &unit) {
    s = trim(s);
    size_t digits = 0;
    while (digits < s.size() && s[digits] >= '0' && s[digits] <= '9')
        digits++;
    factor = digits ? std::strtoull(std::string(s.substr(0, digits)).c_str(), nullptr, 10) : 1;
    if (factor < 1) factor = 1;
    std::string u = lower(trim(s.substr(digits)));
    unit = "ns";
    for (const char *k : {"s", "ms", "us", "ns", "ps", "fs"})
        if (u == k) unit = u;
}

std::string_view strip_range(std::string_view name, int lbit, int rbit, std::string &scratch) {
    scratch = "[" + std::to_string(lbit) + ":" + std::to_string(rbit) + "]";
    if (name.size() > scratch.size() && name.compare(name.size() - scratch.size(), scratch.size(), scratch) == 0)
        return name.substr(0, name.size() - scratch.size());
    return name;
}

uint64_t tag_to_u64(const fsdbTag64 &t) {
    return (static_cast<uint64_t>(t.H) << 32) | t.L;
}

struct TreeCtx {
    HierarchyBuilder *hb;
    std::string scratch;
};

bool_T tree_cb(fsdbTreeCBType type, void *client, void *data) {
    auto *t = static_cast<TreeCtx *>(client);
    switch (type) {
    case FSDB_TREE_CBT_SCOPE: {
        auto *s = static_cast<fsdbTreeCBDataScope *>(data);
        t->hb->scope(s->name ? s->name : "", map_scope(s->type));
        break;
    }
    case FSDB_TREE_CBT_UPSCOPE: t->hb->upscope(); break;
    case FSDB_TREE_CBT_VAR: {
        auto *v = static_cast<fsdbTreeCBDataVar *>(data);
        int64_t idcode = static_cast<int64_t>(v->u.idcode);
        if (idcode <= 0 || idcode > 0xffffffffLL) break;
        int bpb = static_cast<int>(v->bytes_per_bit);
        int l = v->lbitnum, r = v->rbitnum;
        std::string_view name = strip_range(v->name ? v->name : "", l, r, t->scratch);

        Var var;
        var.type = map_var(v->type);
        var.signal = static_cast<uint32_t>(idcode);
        if (bpb == FSDB_BYTES_PER_BIT_1B) {
            var.enc = Enc::BitVec;
            var.width = static_cast<uint32_t>(std::abs(l - r)) + 1;
            var.has_index = !(l == 0 && r == 0);
        } else {
            var.enc = Enc::Real;
            var.width = bpb == FSDB_BYTES_PER_BIT_4B ? 32 : 64;
        }
        if (var.has_index) {
            var.msb = l;
            var.lsb = r;
        }
        t->hb->var(name, var);
        break;
    }
    default: break;
    }
    return 1;
}

class FsdbWaveform final : public Waveform {
  public:
    ffrObject *obj = nullptr;
    uint32_t max_idcode = 0;
    uint64_t time_factor = 1;

    ~FsdbWaveform() override {
        if (obj) {
            NullRedirect quiet(2);
            obj->ffrClose();
        }
    }

    bool has_signal(uint32_t id) const override { return id >= 1 && id <= max_idcode; }

    std::vector<std::pair<uint32_t, Loaded>> load(const std::vector<uint32_t> &ids) override {
        std::vector<std::pair<uint32_t, Loaded>> out;
        if (ids.empty()) return out;
        NullRedirect quiet(2);
        for (uint32_t id : ids)
            obj->ffrAddToSignalList(static_cast<fsdbVarIdcode>(id));
        obj->ffrLoadSignals();
        for (uint32_t id : ids) {
            Loaded l;
            if (read_loaded(id, l)) out.emplace_back(id, std::move(l));
        }
        std::vector<fsdbVarIdcode> v(ids.begin(), ids.end());
        obj->ffrUnloadSignals(v.data(), static_cast<fsdbVarCount>(v.size()));
        obj->ffrResetSignalList();
        return out;
    }

    void ensure_params(const std::vector<uint32_t> &var_ids) override {
        std::set<uint32_t> want;
        for (uint32_t v : var_ids) {
            const Var &var = h.vars[v];
            if (var.type == VarType::Parameter && !params.count(var.signal)) want.insert(var.signal);
        }
        if (want.empty()) return;
        std::vector<uint32_t> ids(want.begin(), want.end());
        for (auto &kv : load(ids))
            if (kv.second.size() > 0) params[kv.first] = std::string(kv.second.value(0));
    }

  private:
    bool read_loaded(uint32_t id, Loaded &l) {
        ffrVCTrvsHdl hdl = obj->ffrCreateVCTraverseHandle(static_cast<fsdbVarIdcode>(id));
        if (!hdl) return false;
        uint32_t bit_size = hdl->ffrGetBitSize();
        int bpb = static_cast<int>(hdl->ffrGetBytesPerBit());
        uint32_t bytes = hdl->ffrGetByteCount();

        size_t need;
        if (bpb == FSDB_BYTES_PER_BIT_1B && bit_size > 0)
            need = bit_size;
        else if (bpb == FSDB_BYTES_PER_BIT_4B)
            need = 4;
        else if (bpb == FSDB_BYTES_PER_BIT_8B)
            need = 8;
        else {
            hdl->ffrFree();
            return false;
        }
        l.enc = bpb == FSDB_BYTES_PER_BIT_1B ? Enc::BitVec : Enc::Real;
        l.width = bpb == FSDB_BYTES_PER_BIT_1B ? bit_size : 0;

        if (hdl->ffrHasIncoreVC()) {
            fsdbTag64 time;
            byte_T *vc = nullptr;
            std::string text;
            hdl->ffrGetMinXTag(static_cast<void *>(&time));
            hdl->ffrGotoXTag(static_cast<void *>(&time));
            do {
                hdl->ffrGetXTag(&time);
                if (hdl->ffrGetVC(&vc) != FSDB_RC_SUCCESS || !vc || bytes < need) continue;
                uint64_t t = tag_to_u64(time);
                t = (t > UINT64_MAX / time_factor) ? UINT64_MAX : t * time_factor;
                if (bpb == FSDB_BYTES_PER_BIT_1B) {
                    text.resize(bit_size);
                    for (uint32_t i = 0; i < bit_size; i++) {
                        unsigned code = vc[i] > 3 ? 2 : vc[i];
                        text[i] = kBitChars[code];
                    }
                    l.push(t, text);
                } else if (bpb == FSDB_BYTES_PER_BIT_4B) {
                    float f;
                    std::memcpy(&f, vc, 4);
                    l.push(t, format_f64(static_cast<double>(f)));
                } else {
                    double d;
                    std::memcpy(&d, vc, 8);
                    l.push(t, format_f64(d));
                }
            } while (hdl->ffrGotoNextVC() == FSDB_RC_SUCCESS);
        }
        hdl->ffrFree();
        return true;
    }
};

}

bool fsdb_is_fsdb(const std::string &path) {
    NullRedirect quiet(2);
    return ffrObject::ffrIsFSDB(const_cast<str_T>(path.c_str())) ? true : false;
}

std::unique_ptr<Waveform> open_fsdb(const std::string &path, std::string &err) {
    auto w = std::make_unique<FsdbWaveform>();
    {
        NullRedirect quiet(2);
        w->obj = ffrObject::ffrOpen3(const_cast<str_T>(path.c_str()));
    }
    if (!w->obj) {
        err = "FsdbReader could not open " + path;
        return nullptr;
    }
    HierarchyBuilder hb(false);
    {
        NullRedirect quiet(2);
        TreeCtx ctx{&hb, {}};
        w->obj->ffrReadScopeVarTree2(tree_cb, &ctx);
    }
    w->h = std::move(hb.h);

    const char *su = w->obj->ffrGetScaleUnit();
    std::string unit;
    parse_scale_unit(su ? su : "", w->time_factor, unit);
    w->time_unit = unit;
    fsdbTag64 t = {0, 0};
    w->obj->ffrGetMaxFsdbTag64(&t);
    uint64_t mt = tag_to_u64(t);
    w->time_end = (mt > UINT64_MAX / w->time_factor) ? UINT64_MAX : mt * w->time_factor;
    int64_t mi = static_cast<int64_t>(w->obj->ffrGetMaxVarIdcode());
    w->max_idcode = static_cast<uint32_t>(std::clamp<int64_t>(mi, 0, 0xffffffffLL));
    w->format = "Fsdb";
    w->fsdb_search = true;
    return w;
}

}

#endif
