#pragma once

#include "msgpack.hpp"
#include "waveform.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wave {

struct Hit {
    std::string path;
    std::string type;
    std::string param;
    bool is_var = false;
    int32_t msb = -1, lsb = -1;
    uint32_t netlist_id = 0, signal_id = 0, width = 0;
};

struct SearchResult {
    std::vector<Hit> hits;
    size_t total = 0;
};

SearchResult search(const Waveform &wf, std::string_view query, std::optional<uint32_t> scope);

void put_search_result(mp::Packer &p, const SearchResult &r);

}
