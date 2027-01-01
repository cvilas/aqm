#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <system_error>

#include "frame.h"
#include "i2c.h"

namespace aqm {

/// Sensirion CRC-8: polynomial 0x31, initial value 0xFF
[[nodiscard]] constexpr auto crc8(std::span<const std::uint8_t> data) -> std::uint8_t {
  static constexpr auto TABLE = [] consteval {
    auto table = std::array<std::uint8_t, 256>{};
    for (auto i = 0U; i < table.size(); ++i) {
      auto crc = i;
      for (auto bit = 0; bit < 8; ++bit) {
        crc = (crc << 1U) ^ ((crc & 0x80U) != 0 ? 0x31U : 0U);
      }
      table[i] = static_cast<std::uint8_t>(crc);
    }
    return table;
  }();
  auto crc = std::uint8_t{ 0xFF };
  for (const auto byte : data) {
    crc = TABLE[crc ^ byte];
  }
  return crc;
}

/// Each 16-bit word on the wire is followed by its CRC
inline constexpr auto WIRE_WORD_SIZE = 3UZ;
using AirQualityWire = std::array<std::uint8_t, MEMBERS<AirQuality>.size() * WIRE_WORD_SIZE>;

/// @return Measurements, or std::errc::bad_message on CRC mismatch
[[nodiscard]] constexpr auto decode(const AirQualityWire& wire)
    -> std::expected<AirQuality, std::errc> {
  auto air = AirQuality{};
  auto word = std::span<const std::uint8_t>{ wire };
  template for (constexpr auto MEMBER : MEMBERS<AirQuality>) {
    if (crc8(word.first<2>()) != word[2]) {
      return std::unexpected(std::errc::bad_message);
    }
    using Value = [:std::meta::type_of(MEMBER):];
    static_assert(sizeof(Value) == 2);
    air.[:MEMBER:] = static_cast<Value>((word[0] << 8U) | word[1]);
    word = word.subspan(WIRE_WORD_SIZE);
  }
  return air;
}

/// Driver for the Sensirion SEN66 air quality sensor
/// @see docs/sen66/PS_DS_SEN6x.pdf
class SEN66 {
public:
  static constexpr auto MIN_PRESSURE_HPA = 700;
  static constexpr auto MAX_PRESSURE_HPA = 1200;

  [[nodiscard]] static auto open(const char* bus) -> std::expected<SEN66, std::error_code>;

  ~SEN66();  // Stops measuring, to save power
  SEN66(SEN66&&) = default;
  SEN66(const SEN66&) = delete;
  auto operator=(const SEN66&) -> SEN66& = delete;
  auto operator=(SEN66&&) -> SEN66& = delete;

  /// Resets the sensor and starts measuring. Clears the ambient pressure. Blocks for 2.3 s
  [[nodiscard]] auto start() -> std::expected<void, std::error_code>;

  /// @return true if there is a measurement that has not been read. Blocks for 20 ms
  [[nodiscard]] auto isDataReady() -> std::expected<bool, std::error_code>;

  /// @return Latest measurements. Blocks for 20 ms
  [[nodiscard]] auto read() -> std::expected<AirQuality, std::error_code>;

  /// Sets ambient pressure for CO2 compensation. Blocks for 20 ms
  [[nodiscard]] auto setAmbientPressure(std::uint16_t hpa)
      -> std::expected<void, std::error_code> pre(hpa >= MIN_PRESSURE_HPA and
                                                  hpa <= MAX_PRESSURE_HPA);

private:
  explicit SEN66(I2CDevice device) : device_(std::move(device)) {
  }
  I2CDevice device_;
};

}  // namespace aqm
