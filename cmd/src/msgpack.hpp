#pragma once

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace wave::mp {
class Packer {
  public:
    std::string buf;

    void nil() { buf.push_back('\xc0'); }
    void boolean(bool b) { buf.push_back(b ? '\xc3' : '\xc2'); }

    void uint(uint64_t v) {
        if (v < 128) {
            put8(static_cast<uint8_t>(v));
        } else if (v <= 0xff) {
            put8(0xcc);
            put8(static_cast<uint8_t>(v));
        } else if (v <= 0xffff) {
            put8(0xcd);
            put_be(v, 2);
        } else if (v <= 0xffffffffULL) {
            put8(0xce);
            put_be(v, 4);
        } else {
            put8(0xcf);
            put_be(v, 8);
        }
    }

    void integer(int64_t v) {
        if (v >= 0) {
            uint(static_cast<uint64_t>(v));
        } else if (v >= -32) {
            put8(static_cast<uint8_t>(v));
        } else if (v >= INT8_MIN) {
            put8(0xd0);
            put8(static_cast<uint8_t>(v));
        } else if (v >= INT16_MIN) {
            put8(0xd1);
            put_be(static_cast<uint64_t>(v), 2);
        } else if (v >= INT32_MIN) {
            put8(0xd2);
            put_be(static_cast<uint64_t>(v), 4);
        } else {
            put8(0xd3);
            put_be(static_cast<uint64_t>(v), 8);
        }
    }

    void str(std::string_view s) {
        size_t n = s.size();
        if (n < 32) {
            put8(static_cast<uint8_t>(0xa0 | n));
        } else if (n <= 0xff) {
            put8(0xd9);
            put8(static_cast<uint8_t>(n));
        } else if (n <= 0xffff) {
            put8(0xda);
            put_be(n, 2);
        } else {
            put8(0xdb);
            put_be(n, 4);
        }
        buf.append(s.data(), s.size());
    }

    void array(size_t n) {
        if (n < 16) {
            put8(static_cast<uint8_t>(0x90 | n));
        } else if (n <= 0xffff) {
            put8(0xdc);
            put_be(n, 2);
        } else {
            put8(0xdd);
            put_be(n, 4);
        }
    }

    void map(size_t n) {
        if (n < 16) {
            put8(static_cast<uint8_t>(0x80 | n));
        } else if (n <= 0xffff) {
            put8(0xde);
            put_be(n, 2);
        } else {
            put8(0xdf);
            put_be(n, 4);
        }
    }

    void key(std::string_view k) { str(k); }

    template <class T> void put(const T &v) {
        if constexpr (std::is_null_pointer_v<T>)
            nil();
        else if constexpr (std::is_same_v<T, bool>)
            boolean(v);
        else if constexpr (std::is_floating_point_v<T>)
            f64(v);
        else if constexpr (std::is_unsigned_v<T>)
            uint(v);
        else if constexpr (std::is_integral_v<T>)
            integer(v);
        else
            str(v);
    }

    template <class T> void field(std::string_view k, const T &v) {
        key(k);
        put(v);
    }

  private:
    void put8(uint8_t b) { buf.push_back(static_cast<char>(b)); }
    void put_be(uint64_t v, int bytes) {
        for (int i = bytes - 1; i >= 0; i--)
            put8(static_cast<uint8_t>(v >> (8 * i)));
    }
};

struct Value {
    enum Type { Nil, Bool, Int, UInt, Float, Str, Arr, Map } type = Nil;
    bool b = false;
    int64_t i = 0;
    uint64_t u = 0;
    double f = 0;
    std::string s;
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> map;

    const Value *get(std::string_view k) const {
        for (auto &kv : map)
            if (kv.first == k) return &kv.second;
        return nullptr;
    }

    bool as_u64(uint64_t &out) const {
        switch (type) {
        case UInt: out = u; return true;
        case Int:
            if (i < 0) return false;
            out = static_cast<uint64_t>(i);
            return true;
        case Float:
            if (f < 0 || f != static_cast<double>(static_cast<uint64_t>(f))) return false;
            out = static_cast<uint64_t>(f);
            return true;
        default: return false;
        }
    }
};

class DecodeError : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

class Decoder {
  public:
    Decoder(const uint8_t *p, size_t n) : p_(p), end_(p + n) {}

    Value read(int depth = 0) {
        if (depth > 32) throw DecodeError("nesting too deep");
        uint8_t t = byte();
        Value v;
        if (t < 0x80) return uint_(t);
        if (t >= 0xe0) return int_(static_cast<int8_t>(t));
        if (t >= 0xa0 && t <= 0xbf) return str_(t & 0x1f);
        if (t >= 0x90 && t <= 0x9f) return arr_(t & 0x0f, depth);
        if (t >= 0x80 && t <= 0x8f) return map_(t & 0x0f, depth);
        switch (t) {
        case 0xc0: return v;
        case 0xc2:
            v.type = Value::Bool;
            v.b = false;
            return v;
        case 0xc3:
            v.type = Value::Bool;
            v.b = true;
            return v;
        case 0xcb: {
            uint64_t bits = be(8);
            std::memcpy(&v.f, &bits, 8);
            v.type = Value::Float;
            return v;
        }
        case 0xcc: return uint_(be(1));
        case 0xcd: return uint_(be(2));
        case 0xce: return uint_(be(4));
        case 0xcf: return uint_(be(8));
        case 0xd0: return int_(static_cast<int8_t>(be(1)));
        case 0xd1: return int_(static_cast<int16_t>(be(2)));
        case 0xd2: return int_(static_cast<int32_t>(be(4)));
        case 0xd3: return int_(static_cast<int64_t>(be(8)));
        case 0xd9:
        case 0xc4: return str_(be(1));
        case 0xda:
        case 0xc5: return str_(be(2));
        case 0xdb:
        case 0xc6: return str_(be(4));
        case 0xdc: return arr_(be(2), depth);
        case 0xdd: return arr_(be(4), depth);
        case 0xde: return map_(be(2), depth);
        case 0xdf: return map_(be(4), depth);
        default: throw DecodeError("unsupported msgpack type byte");
        }
    }

  private:
    const uint8_t *p_, *end_;

    uint8_t byte() {
        if (p_ >= end_) throw DecodeError("unexpected end of data");
        return *p_++;
    }
    uint64_t be(int n) {
        if (end_ - p_ < n) throw DecodeError("unexpected end of data");
        uint64_t v = 0;
        for (int i = 0; i < n; i++)
            v = (v << 8) | *p_++;
        return v;
    }
    static Value uint_(uint64_t x) {
        Value v;
        v.type = Value::UInt;
        v.u = x;
        return v;
    }
    static Value int_(int64_t x) {
        Value v;
        v.type = Value::Int;
        v.i = x;
        return v;
    }
    Value str_(size_t n) {
        if (static_cast<size_t>(end_ - p_) < n) throw DecodeError("unexpected end of data");
        Value v;
        v.type = Value::Str;
        v.s.assign(reinterpret_cast<const char *>(p_), n);
        p_ += n;
        return v;
    }
    Value arr_(size_t n, int depth) {
        if (n > static_cast<size_t>(end_ - p_)) throw DecodeError("array longer than data");
        Value v;
        v.type = Value::Arr;
        v.arr.reserve(n);
        for (size_t i = 0; i < n; i++)
            v.arr.push_back(read(depth + 1));
        return v;
    }
    Value map_(size_t n, int depth) {
        if (n > static_cast<size_t>(end_ - p_)) throw DecodeError("map longer than data");
        Value v;
        v.type = Value::Map;
        v.map.reserve(n);
        for (size_t i = 0; i < n; i++) {
            Value k = read(depth + 1);
            Value val = read(depth + 1);
            if (k.type == Value::Str) v.map.emplace_back(std::move(k.s), std::move(val));
        }
        return v;
    }
};
}
