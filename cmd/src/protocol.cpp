#include "protocol.hpp"

#include <cerrno>
#include <unistd.h>

namespace wave {
namespace {

constexpr size_t kMaxFrame = 512u * 1024 * 1024;

int g_out = 1;

bool read_exact(int fd, void *buf, size_t n) {
    auto *p = static_cast<uint8_t *>(buf);
    while (n) {
        ssize_t r = ::read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        p += r;
        n -= static_cast<size_t>(r);
    }
    return true;
}

bool write_all(int fd, const void *buf, size_t n) {
    auto *p = static_cast<const uint8_t *>(buf);
    while (n) {
        ssize_t r = ::write(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return false;
        p += r;
        n -= static_cast<size_t>(r);
    }
    return true;
}

}

bool write_frame(const std::string &payload) {
    uint32_t len = static_cast<uint32_t>(payload.size());
    uint8_t hdr[4] = {static_cast<uint8_t>(len), static_cast<uint8_t>(len >> 8), static_cast<uint8_t>(len >> 16),
                      static_cast<uint8_t>(len >> 24)};
    return write_all(g_out, hdr, 4) && write_all(g_out, payload.data(), payload.size());
}

namespace {

bool parse_request(const mp::Value &v, Request &r, std::string &err) {
    if (v.type != mp::Value::Map) {
        err = "request is not a map";
        return false;
    }
    const mp::Value *cmd = v.get("cmd");
    if (!cmd || cmd->type != mp::Value::Str) {
        err = "missing field `cmd`";
        return false;
    }
    r.cmd = cmd->s;

    auto num = [&](const char *k, std::optional<uint64_t> &out) {
        const mp::Value *f = v.get(k);
        uint64_t x;
        if (f && f->as_u64(x)) out = x;
    };
    std::optional<uint64_t> rid;
    num("request_id", rid);
    r.request_id = rid.value_or(0);
    num("id", r.id);
    num("scope_id", r.scope_id);
    num("start_index", r.start_index);
    num("time_start", r.time_start);
    num("time_end", r.time_end);
    num("max_points", r.max_points);

    auto str = [&](const char *k, std::optional<std::string> &out) {
        const mp::Value *f = v.get(k);
        if (f && f->type == mp::Value::Str) out = f->s;
    };
    str("file", r.file);
    str("search_query", r.search_query);

    if (const mp::Value *s = v.get("signal_ids"); s && s->type == mp::Value::Arr) {
        for (auto &e : s->arr) {
            uint64_t x;
            if (e.as_u64(x) && x <= 0xffffffffULL) r.signal_ids.push_back(static_cast<uint32_t>(x));
        }
    }
    return true;
}

}

void set_output_fd(int fd) {
    g_out = fd;
}

bool next_request(Request &req) {
    for (;;) {
        uint8_t hdr[4];
        if (!read_exact(0, hdr, 4)) return false;
        size_t len = hdr[0] | (hdr[1] << 8) | (hdr[2] << 16) | (static_cast<size_t>(hdr[3]) << 24);
        if (len > kMaxFrame) {
            send_error(0,
                       "Read error: frame length " + std::to_string(len) + " exceeds max " + std::to_string(kMaxFrame));
            return false;
        }
        std::vector<uint8_t> buf(len);
        if (len && !read_exact(0, buf.data(), len)) return false;

        req = Request{};
        std::string err;
        try {
            mp::Decoder dec(buf.data(), buf.size());
            if (parse_request(dec.read(), req, err)) return true;
        } catch (const mp::DecodeError &e) {
            err = e.what();
        }
        if (!send_error(0, "Parse error: " + err)) return false;
    }
}

bool send_error(uint64_t id, const std::string &msg) {
    mp::Packer p;
    p.map(5);
    p.field("request_id", id);
    p.field("success", false);
    p.field("data", nullptr);
    p.field("error", msg);
    p.field("chunk", false);
    return write_frame(p.buf);
}

}
