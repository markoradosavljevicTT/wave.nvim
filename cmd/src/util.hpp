#pragma once

#include <string>
#include <string_view>

namespace wave {

std::string errno_message();
std::string lower(std::string_view s);

class NullRedirect {
  public:
    explicit NullRedirect(int fd);
    ~NullRedirect();
    NullRedirect(const NullRedirect &) = delete;
    NullRedirect &operator=(const NullRedirect &) = delete;
    int release();

  private:
    int fd_;
    int saved_;
};

int take_stdout();

}
