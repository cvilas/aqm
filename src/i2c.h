#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <system_error>

#include "unique_fd.h"

namespace aqm {

/// A device on an I2C bus
class I2CDevice {
public:
  enum class Address : std::uint8_t {};

  [[nodiscard]] static auto open(const char* bus, Address address)
      -> std::expected<I2CDevice, std::error_code>;

  [[nodiscard]] auto write(std::span<const std::uint8_t> data) const
      -> std::expected<void, std::error_code>;
  [[nodiscard]] auto read(std::span<std::uint8_t> data) const
      -> std::expected<void, std::error_code>;

  /// Writes, then reads in the same bus transaction
  [[nodiscard]] auto writeRead(std::span<const std::uint8_t> out, std::span<std::uint8_t> in) const
      -> std::expected<void, std::error_code>;

  /// @return false if moved from
  explicit operator bool() const {
    return static_cast<bool>(fd_);
  }

private:
  I2CDevice(UniqueFd fd, Address address) : fd_(std::move(fd)), address_(address) {
  }
  UniqueFd fd_;
  Address address_;
};

}  // namespace aqm
