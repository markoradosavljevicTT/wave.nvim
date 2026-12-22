#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>

extern "C" {
#include "../third_party/libfst/src/fstapi.h"
}

#include "waveform.hpp"

namespace wave {
namespace {

ScopeType map_scope(unsigned char t) {
    static const ScopeType tbl[] = {
        ScopeType::Module,
        ScopeType::Task,
        ScopeType::Function,
        ScopeType::Begin,
        ScopeType::Fork,
        ScopeType::Generate,
        ScopeType::Struct,
        ScopeType::Union,
        ScopeType::Class,
        ScopeType::Interface,
        ScopeType::Package,
        ScopeType::Program,
        ScopeType::VhdlArchitecture,
        ScopeType::VhdlProcedure,
        ScopeType::VhdlFunction,
        ScopeType::VhdlRecord,
        ScopeType::VhdlProcess,
        ScopeType::VhdlBlock,
        ScopeType::VhdlForGenerate,
        ScopeType::VhdlIfGenerate,
        ScopeType::VhdlGenerate,
        ScopeType::VhdlPackage,
        ScopeType::SvArray,
    };
    return t < std::size(tbl) ? tbl[t] : ScopeType::Unknown;
}

VarType map_var(unsigned char t) {
    static const VarType tbl[] = {
        VarType::Event,    VarType::Integer, VarType::Parameter, VarType::Real,  VarType::RealParameter,
        VarType::Reg,      VarType::Supply0, VarType::Supply1,   VarType::Time,  VarType::Tri,
        VarType::TriAnd,   VarType::TriOr,   VarType::TriReg,    VarType::Tri0,  VarType::Tri1,
        VarType::WAnd,     VarType::Wire,    VarType::WOr,       VarType::Port,  VarType::SparseArray,
        VarType::RealTime, VarType::String,  VarType::Bit,       VarType::Logic, VarType::Int,
        VarType::ShortInt, VarType::LongInt, VarType::Byte,      VarType::Enum,  VarType::ShortReal,
    };
    return t < std::size(tbl) ? tbl[t] : VarType::Wire;
}

const char *unit_for_exponent(int e) {
    if (e >= 0) return "s";
    if (e >= -3) return "ms";
    if (e >= -6) return "us";
    if (e >= -9) return "ns";
    if (e >= -12) return "ps";
    if (e >= -15) return "fs";
    if (e >= -18) return "as";
    return "zs";
}

struct Collect {
    const std::vector<SigInfo> *info;
    std::map<uint32_t, Loaded> out;
};

Loaded &slot(Collect &c, fstHandle h) {
    auto it = c.out.find(h);
    if (it == c.out.end()) {
        Loaded l;
        const SigInfo &si = (*c.info)[h];
        l.enc = si.enc;
        l.width = si.width;
        it = c.out.emplace(h, std::move(l)).first;
    }
    return it->second;
}

void on_value(void *user, uint64_t time, fstHandle h, const unsigned char *value) {
    auto *c = static_cast<Collect *>(user);
    if (h == 0 || h >= c->info->size()) return;
    const SigInfo &si = (*c->info)[h];
    Loaded &l = slot(*c, h);
    if (si.enc == Enc::Real) {
        double d;
        std::memcpy(&d, value, 8);
        l.push(time, format_f64(d));
    } else if (si.enc == Enc::String) {
        l.push(time, reinterpret_cast<const char *>(value));
    } else if (si.width == 0) {
        l.push(time, "Event");
    } else {
        char buf[512];
        std::string big;
        char *dst = buf;
        if (si.width > sizeof buf) {
            big.resize(si.width);
            dst = big.data();
        }
        for (uint32_t i = 0; i < si.width; i++) {
            dst[i] = kBitChars[bit_code(static_cast<char>(value[i]))];
        }
        l.push(time, std::string_view(dst, si.width));
    }
}

void on_value_varlen(void *user, uint64_t time, fstHandle h, const unsigned char *value, uint32_t len) {
    auto *c = static_cast<Collect *>(user);
    if (h == 0 || h >= c->info->size()) return;
    slot(*c, h).push(time, std::string_view(reinterpret_cast<const char *>(value), len));
}

class FstWaveform final : public Waveform {
  public:
    fstReaderContext *ctx = nullptr;
    std::vector<SigInfo> info{SigInfo{}};

    ~FstWaveform() override {
        if (ctx) fstReaderClose(ctx);
    }

    bool has_signal(uint32_t id) const override { return id >= 1 && id < info.size(); }

    std::vector<std::pair<uint32_t, Loaded>> load(const std::vector<uint32_t> &ids) override {
        std::vector<std::pair<uint32_t, Loaded>> out;
        if (ids.empty()) return out;
        Collect c{&info, {}};
        fstReaderClrFacProcessMaskAll(ctx);
        for (uint32_t id : ids)
            fstReaderSetFacProcessMask(ctx, id);
        fstReaderIterBlocksSetNativeDoublesOnCallback(ctx, 1);
        fstReaderIterBlocks2(ctx, on_value, on_value_varlen, &c, nullptr);
        for (uint32_t id : ids) {
            slot(c, id);
        }
        for (auto &kv : c.out)
            out.emplace_back(kv.first, std::move(kv.second));
        return out;
    }

    void read_hierarchy() {
        HierarchyBuilder hb(true);
        std::vector<uint32_t> param_ids;
        fstReaderIterateHierRewind(ctx);
        while (const fstHier *e = fstReaderIterateHier(ctx)) {
            switch (e->htyp) {
            case FST_HT_SCOPE:
                hb.scope(std::string_view(e->u.scope.name, e->u.scope.name_length), map_scope(e->u.scope.typ));
                break;
            case FST_HT_UPSCOPE: hb.upscope(); break;
            case FST_HT_VAR: {
                const auto &v = e->u.var;
                VarType vt = map_var(v.typ);
                uint32_t handle = v.handle;
                if (handle >= info.size()) {
                    info.resize(handle + 1);
                    seen_.resize(handle + 1);
                }
                if (!seen_[handle]) {
                    seen_[handle] = true;
                    info[handle] = var_encoding(vt, v.length);
                }
                add_var_raw_name(hb, std::string_view(v.name, v.name_length), v.length, vt, info[handle], handle);
                if (vt == VarType::Parameter) param_ids.push_back(handle);
                break;
            }
            default: break;
            }
        }
        h = std::move(hb.h);

        std::sort(param_ids.begin(), param_ids.end());
        param_ids.erase(std::unique(param_ids.begin(), param_ids.end()), param_ids.end());
        for (auto &kv : load(param_ids))
            if (kv.second.size() > 0) this->params[kv.first] = std::string(kv.second.value(0));
    }

  private:
    std::vector<bool> seen_;
};

}

bool looks_like_fst(const std::string &path) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    unsigned char b[9];
    size_t n = std::fread(b, 1, sizeof b, f);
    std::fclose(f);
    if (n < 9 || b[0] != 0) return false;
    uint64_t len = 0;
    for (int i = 1; i < 9; i++)
        len = (len << 8) | b[i];
    return len == 329;
}

std::unique_ptr<Waveform> open_fst(const std::string &path, std::string &err) {
    auto w = std::make_unique<FstWaveform>();
    w->ctx = fstReaderOpen(path.c_str());
    if (!w->ctx) {
        err = "Failed to read header: not a valid FST file";
        return nullptr;
    }
    w->format = "Fst";
    w->id_bias = 1;
    w->time_unit = unit_for_exponent(fstReaderGetTimescale(w->ctx));
    w->time_end = fstReaderGetEndTime(w->ctx);
    w->read_hierarchy();
    return w;
}
}
