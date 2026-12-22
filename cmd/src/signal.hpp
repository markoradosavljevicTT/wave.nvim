#pragma once

#include "hierarchy.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wave {
constexpr char kBitChars[] = "01xzhuwl-";

uint8_t bit_code(char c);

struct Stream {
    std::vector<uint8_t> data;
    uint32_t prev_tidx = 0;
};

void stream_add_event(Stream &s, uint32_t tidx);
void stream_add_bit(Stream &s, uint32_t tidx, uint8_t code);
void stream_add_vec(Stream &s, uint32_t tidx, const uint8_t *codes, uint32_t width);
void stream_add_real(Stream &s, uint32_t tidx, double v);
void stream_add_string(Stream &s, uint32_t tidx, std::string_view v);

struct Loaded {
    Enc enc = Enc::BitVec;
    uint32_t width = 0;
    std::vector<uint64_t> times;
    std::vector<uint32_t> off{0};
    std::string chars;
    std::optional<uint64_t> period;

    size_t size() const { return times.size(); }
    std::string_view value(size_t i) const { return std::string_view(chars).substr(off[i], off[i + 1] - off[i]); }
    void push(uint64_t time, std::string_view v) {
        times.push_back(time);
        chars.append(v);
        off.push_back(static_cast<uint32_t>(chars.size()));
    }
    size_t bytes() const { return sizeof(*this) + times.capacity() * 8 + off.capacity() * 4 + chars.capacity(); }
};

Loaded decode_stream(const Stream &s, const SigInfo &info, const std::vector<uint64_t> &time_table);

std::optional<uint64_t> detect_period(const Loaded &sig);

struct Change {
    uint64_t time;
    std::string_view value;
};

std::vector<Change> signal_window(const Loaded &sig, std::optional<uint64_t> time_start,
                                  std::optional<uint64_t> time_end, std::optional<size_t> max_points);

std::string format_f64(double v);
}
