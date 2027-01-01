#pragma once

#include <algorithm>
#include <expected>
#include <system_error>

#include "frame.h"
#include "i2c.h"

namespace aqm {

/// State of charge, approximated as linear in voltage: 3.0 V is empty and 4.2 V is full
[[nodiscard]] constexpr auto chargePercent(int millivolts) -> std::uint16_t {
  return static_cast<std::uint16_t>(std::clamp((millivolts - 3000) / 12, 0, 100));
}

/// Driver for the INA219 battery monitor on the Waveshare UPS HAT (C)
class UPS {
public:
  [[nodiscard]] static auto open(const char* bus) -> std::expected<UPS, std::error_code>;
  [[nodiscard]] auto read() -> std::expected<Battery, std::error_code>;

private:
  explicit UPS(I2CDevice device) : device_(std::move(device)) {
  }
  I2CDevice device_;
};

}  // namespace aqm
