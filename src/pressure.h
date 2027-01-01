#pragma once

#include <charconv>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include <sys/types.h>

#include "sen66.h"
#include "unique_fd.h"

namespace aqm {

struct Location {
  double latitude;
  double longitude;
};

/// Extracts surface pressure from an Open-Meteo response
/// @return Pressure in hPa, or nullopt if absent or outside the range that the sensor supports
[[nodiscard]] constexpr auto parsePressure(std::string_view json) -> std::optional<std::uint16_t> {
  // Skips "current_units", which has a key of the same name
  for (const auto key :
       { std::string_view{ "\"current\":" }, std::string_view{ "\"surface_pressure\":" } }) {
    const auto pos = json.find(key);
    if (pos == std::string_view::npos) {
      return std::nullopt;
    }
    json.remove_prefix(pos + key.size());
  }
  auto hpa = 0;  // The fraction is insignificant for compensation
  const auto result = std::from_chars(json.data(), json.data() + json.size(), hpa);
  if (result.ec != std::errc{} or hpa < SEN66::MIN_PRESSURE_HPA or hpa > SEN66::MAX_PRESSURE_HPA) {
    return std::nullopt;
  }
  return static_cast<std::uint16_t>(hpa);
}

/// Fetches ambient pressure from https://open-meteo.com (free, no API key) without blocking.
///
/// Delegates to the `curl` program, so that no TLS library stays resident for the sake of one
/// request an hour.
class PressureFetch {
public:
  [[nodiscard]] static auto start(const Location& location)
      -> std::expected<PressureFetch, std::error_code>;

  /// Call receive() when this is readable
  [[nodiscard]] auto fd() const -> int {
    return pipe_.get();
  }

  enum class Status : std::uint8_t { InProgress, Done };
  [[nodiscard]] auto receive() -> Status;

  /// @return Pressure in hPa, or nullopt if the fetch failed
  [[nodiscard]] auto result() const -> std::optional<std::uint16_t> {
    return parsePressure(response_);
  }

private:
  explicit PressureFetch(UniqueFd pipe) : pipe_(std::move(pipe)) {
  }
  UniqueFd pipe_;
  std::string response_;
};

}  // namespace aqm
