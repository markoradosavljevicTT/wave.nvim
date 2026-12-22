#include "util.hpp"

#include <cctype>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace wave {

std::string errno_message() {
    return std::string(std::strerror(errno)) + " (os error " + std::to_string(errno) + ")";
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (auto &c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

NullRedirect::NullRedirect(int fd) : fd_(fd), saved_(dup(fd)) {
    int null_fd = open("/dev/null", O_WRONLY);
    if (saved_ >= 0 && null_fd >= 0) dup2(null_fd, fd);
    if (null_fd >= 0) close(null_fd);
}

NullRedirect::~NullRedirect() {
    if (saved_ < 0) return;
    dup2(saved_, fd_);
    close(saved_);
}

int NullRedirect::release() {
    int fd = saved_;
    saved_ = -1;
    return fd;
}

int take_stdout() {
    NullRedirect redirect(1);
    int proto = redirect.release();
    return proto < 0 ? 1 : proto;
}

}
