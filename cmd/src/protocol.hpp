#pragma once

#include "msgpack.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace wave {

struct Request {
    std::string cmd;
    uint64_t request_id = 0;
    std::optional<std::string> file, search_query;
    std::optional<uint64_t> id, scope_id, start_index, time_start, time_end, max_points;
    std::vector<uint32_t> signal_ids;
};

void set_output_fd(int fd);

bool next_request(Request &req);

bool write_frame(const std::string &payload);

template <class F> bool send_data(uint64_t id, bool chunk, F &&fill) {
    mp::Packer p;
    p.map(5);
    p.field("request_id", id);
    p.field("success", true);
    p.key("data");
    fill(p);
    p.field("error", nullptr);
    p.field("chunk", chunk);
    return write_frame(p.buf);
}

template <class F> bool send_final(uint64_t id, F &&fill) {
    return send_data(id, false, fill);
}
template <class F> bool send_chunk(uint64_t id, F &&fill) {
    return send_data(id, true, fill);
}

inline bool send_final(uint64_t id) {
    return send_data(id, false, [](mp::Packer &p) { p.nil(); });
}

bool send_error(uint64_t id, const std::string &msg);

}
