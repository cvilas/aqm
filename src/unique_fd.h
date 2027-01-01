#pragma once

#include <cerrno>
#include <system_error>
#include <utility>

#include <unistd.h>

namespace aqm {

/// Sole owner of a file descriptor. Closes it on destruction
class UniqueFd {
public:
  UniqueFd() = default;
  explicit UniqueFd(int fd) : fd_(fd) {
  }
  ~UniqueFd() {
    if (fd_ >= 0) {
      ::close(fd_);
    }
  }
  UniqueFd(UniqueFd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {
  }
  auto operator=(UniqueFd&& other) noexcept -> UniqueFd& {
    std::swap(fd_, other.fd_);
    return *this;
  }
  UniqueFd(const UniqueFd&) = delete;
  auto operator=(const UniqueFd&) -> UniqueFd& = delete;

  [[nodiscard]] auto get() const -> int {
    return fd_;
  }
  explicit operator bool() const {
    return fd_ >= 0;
  }

private:
  int fd_{ -1 };
};

/// Error from the last failed system call
[[nodiscard]] inline auto lastError() -> std::error_code {
  return { errno, std::system_category() };
}

}  // namespace aqm
