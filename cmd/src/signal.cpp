#include "signal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>

namespace wave {
uint8_t bit_code(char c) {
    static const auto table = [] {
        std::array<uint8_t, 256> t;
        t.fill(2);
        for (uint8_t i = 0; i < 9; i++) {
            t[static_cast<unsigned char>(kBitChars[i])] = i;
            t[static_cast<unsigned char>(std::toupper(kBitChars[i]))] = i;
        }
        return t;
    }();
    return table[static_cast<unsigned char>(c)];
}

namespace {

void put_varint(std::vector<uint8_t> &out, uint64_t v) {
    while (v >= 0x80) {
        out.push_back(static_cast<uint8_t>(v | 0x80));
        v >>= 7;
    }
    out.push_back(static_cast<uint8_t>(v));
}

uint64_t get_varint(const uint8_t *&p, const uint8_t *end) {
    uint64_t v = 0;
    int shift = 0;
    while (p < end) {
        uint8_t b = *p++;
        v |= static_cast<uint64_t>(b & 0x7f) << shift;
        if (!(b & 0x80)) break;
        shift += 7;
    }
    return v;
}

int bpb_of_class(int cls) {
    return cls == 0 ? 1 : cls == 1 ? 2 : 4;
}

}

void stream_add_event(Stream &s, uint32_t tidx) {
    put_varint(s.data, tidx - s.prev_tidx);
    s.prev_tidx = tidx;
}

void stream_add_bit(Stream &s, uint32_t tidx, uint8_t code) {
    put_varint(s.data, (static_cast<uint64_t>(tidx - s.prev_tidx) << 4) | code);
    s.prev_tidx = tidx;
}

void stream_add_vec(Stream &s, uint32_t tidx, const uint8_t *codes, uint32_t width) {
    uint8_t max = 0;
    for (uint32_t i = 0; i < width; i++)
        max = std::max(max, codes[i]);
    int cls = max <= 1 ? 0 : max <= 3 ? 1 : 2;
    put_varint(s.data, (static_cast<uint64_t>(tidx - s.prev_tidx) << 2) | cls);
    int bpb = bpb_of_class(cls);
    size_t start = s.data.size();
    s.data.resize(start + (static_cast<size_t>(width) * bpb + 7) / 8, 0);
    size_t bit = 0;
    for (uint32_t i = 0; i < width; i++) {
        s.data[start + bit / 8] |= static_cast<uint8_t>(codes[i] << (8 - bpb - (bit % 8)));
        bit += bpb;
    }
    s.prev_tidx = tidx;
}

void stream_add_real(Stream &s, uint32_t tidx, double v) {
    put_varint(s.data, tidx - s.prev_tidx);
    uint8_t raw[8];
    std::memcpy(raw, &v, 8);
    s.data.insert(s.data.end(), raw, raw + 8);
    s.prev_tidx = tidx;
}

void stream_add_string(Stream &s, uint32_t tidx, std::string_view v) {
    put_varint(s.data, tidx - s.prev_tidx);
    put_varint(s.data, v.size());
    s.data.insert(s.data.end(), v.begin(), v.end());
    s.prev_tidx = tidx;
}

Loaded decode_stream(const Stream &s, const SigInfo &info, const std::vector<uint64_t> &time_table) {
    Loaded out;
    out.enc = info.enc;
    out.width = info.width;
    const uint8_t *p = s.data.data();
    const uint8_t *end = p + s.data.size();
    uint32_t tidx = 0;
    auto at = [&](uint32_t i) { return i < time_table.size() ? time_table[i] : time_table.back(); };

    auto push = [&](uint32_t idx, std::string_view v) {
        if (out.size() > 0 && out.value(out.size() - 1) == v) return;
        out.push(at(idx), v);
    };

    std::string scratch;
    while (p < end) {
        if (info.enc == Enc::Real) {
            tidx += static_cast<uint32_t>(get_varint(p, end));
            double d = 0;
            if (end - p >= 8) std::memcpy(&d, p, 8);
            p += 8;
            push(tidx, format_f64(d));
        } else if (info.enc == Enc::String) {
            tidx += static_cast<uint32_t>(get_varint(p, end));
            size_t len = get_varint(p, end);
            len = std::min<size_t>(len, end - p);
            push(tidx, std::string_view(reinterpret_cast<const char *>(p), len));
            p += len;
        } else if (info.width == 0) {
            tidx += static_cast<uint32_t>(get_varint(p, end));
            out.push(at(tidx), "Event");
        } else if (info.width == 1) {
            uint64_t v = get_varint(p, end);
            tidx += static_cast<uint32_t>(v >> 4);
            char c = kBitChars[std::min<uint64_t>(v & 0xf, 8)];
            push(tidx, std::string_view(&c, 1));
        } else {
            uint64_t v = get_varint(p, end);
            tidx += static_cast<uint32_t>(v >> 2);
            int bpb = bpb_of_class(static_cast<int>(v & 3));
            size_t nbytes = (static_cast<size_t>(info.width) * bpb + 7) / 8;
            if (static_cast<size_t>(end - p) < nbytes) break;
            scratch.resize(info.width);
            size_t bit = 0;
            unsigned mask = (1u << bpb) - 1;
            for (uint32_t i = 0; i < info.width; i++) {
                unsigned code = (p[bit / 8] >> (8 - bpb - (bit % 8))) & mask;
                scratch[i] = kBitChars[std::min<unsigned>(code, 8)];
                bit += bpb;
            }
            push(tidx, scratch);
            p += nbytes;
        }
    }
    return out;
}

std::optional<uint64_t> detect_period(const Loaded &sig) {
    size_t n = sig.size();
    if (n < 3) return std::nullopt;

    std::optional<uint64_t> min_period;
    if (sig.enc == Enc::BitVec && sig.width == 1) {
        std::optional<uint64_t> last_edge[2];
        std::optional<unsigned> prev_bit;
        for (size_t i = 0; i < n; i++) {
            char c = sig.value(i)[0];
            unsigned bit = c == '0' ? 0 : c == '1' ? 1 : 2;
            if (bit <= 1 && prev_bit && *prev_bit <= 1 && *prev_bit != bit) {
                uint64_t t = sig.times[i];
                if (last_edge[bit] && t > *last_edge[bit]) {
                    uint64_t d = t - *last_edge[bit];
                    min_period = min_period ? std::min(*min_period, d) : d;
                }
                last_edge[bit] = t;
            }
            prev_bit = bit;
        }
    }
    if (min_period) return min_period;

    std::optional<uint64_t> min_gap;
    for (size_t i = 0; i + 1 < n; i++) {
        uint64_t gap = sig.times[i + 1] - sig.times[i];
        if (gap > 0) min_gap = min_gap ? std::min(*min_gap, gap) : gap;
    }
    if (min_gap) return *min_gap * 2;
    return std::nullopt;
}

std::vector<Change> signal_window(const Loaded &sig, std::optional<uint64_t> time_start,
                                  std::optional<uint64_t> time_end, std::optional<size_t> max_points) {
    const auto &t = sig.times;
    size_t lo = time_start ? std::lower_bound(t.begin(), t.end(), *time_start) - t.begin() : 0;
    size_t hi = time_end ? std::upper_bound(t.begin(), t.end(), *time_end) - t.begin() : t.size();
    hi = std::max(hi, lo);

    std::vector<Change> out;
    if (time_start) {
        if (lo > 0) {
            out.push_back({*time_start, sig.value(lo - 1)});
        } else if (!t.empty() && t[0] > *time_start) {
            out.push_back({*time_start, "x"});
        }
    }

    uint64_t bucket_width = 0;
    if (max_points && *max_points >= 2 && hi - lo > *max_points) {
        uint64_t div = *max_points / 2;
        uint64_t span = t[hi - 1] - t[lo];
        bucket_width = std::max<uint64_t>((span + div - 1) / div, 1);
    }
    auto bucket = [&](size_t i) { return (t[i] - t[lo]) / bucket_width; };

    for (size_t i = lo; i < hi; i++) {
        if (bucket_width) {
            bool first = i == lo || bucket(i - 1) != bucket(i);
            bool last = i + 1 == hi || bucket(i + 1) != bucket(i);
            if (!first && !last) continue;
        }
        std::string_view v = sig.value(i);
        if (out.empty() || out.back().value != v) out.push_back({t[i], v});
    }
    return out;
}

std::string format_f64(double v) {
    if (std::isnan(v)) return "NaN";
    if (std::isinf(v)) return v < 0 ? "-inf" : "inf";
    if (v == 0) return std::signbit(v) ? "-0" : "0";
    char buf[32];
    char *end = std::to_chars(buf, buf + sizeof buf, std::fabs(v), std::chars_format::scientific).ptr;
    char *e = std::find(buf, end, 'e');
    int exp10 = 0;
    std::from_chars(e + 1 + (e[1] == '+'), end, exp10);
    std::string digits(buf, e);
    digits.erase(std::remove(digits.begin(), digits.end(), '.'), digits.end());

    std::string out = v < 0 ? "-" : "";
    size_t int_len = static_cast<size_t>(exp10) + 1;
    if (exp10 < 0)
        out += "0." + std::string(static_cast<size_t>(-exp10 - 1), '0') + digits;
    else if (digits.size() <= int_len)
        out += digits + std::string(int_len - digits.size(), '0');
    else
        out += digits.substr(0, int_len) + "." + digits.substr(int_len);
    return out;
}

}
