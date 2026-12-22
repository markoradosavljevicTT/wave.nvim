#pragma once

#include "hierarchy.hpp"
#include "signal.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wave {

class Waveform {
  public:
    virtual ~Waveform() = default;

    std::string format;
    std::string time_unit = "ns";
    uint64_t time_end = 0;
    Hierarchy h;
    uint32_t id_bias = 0;
    bool fsdb_search = false;
    std::unordered_map<uint32_t, std::string> params;

    virtual bool has_signal(uint32_t id) const = 0;
    virtual std::vector<std::pair<uint32_t, Loaded>> load(const std::vector<uint32_t> &ids) = 0;
    virtual void ensure_params(const std::vector<uint32_t> &) {}
};

std::unique_ptr<Waveform> open_vcd(const std::string &path, std::string &err);
std::unique_ptr<Waveform> open_fst(const std::string &path, std::string &err);

bool looks_like_vcd(const std::string &path);
bool looks_like_fst(const std::string &path);

#ifdef WAVE_FSDB
bool fsdb_is_fsdb(const std::string &path);
std::unique_ptr<Waveform> open_fsdb(const std::string &path, std::string &err);
#endif

}
