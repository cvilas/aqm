#pragma once

#include <chrono>
#include <concepts>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <system_error>

#include "frame.h"

namespace aqm {

template <typename T>
concept AirQualitySensor = requires(T sensor, std::uint16_t hpa) {
  { sensor.start() } -> std::same_as<std::expected<void, std::error_code>>;
  { sensor.isDataReady() } -> std::same_as<std::expected<bool, std::error_code>>;
  { sensor.read() } -> std::same_as<std::expected<AirQuality, std::error_code>>;
  { sensor.setAmbientPressure(hpa) } -> std::same_as<std::expected<void, std::error_code>>;
};

/// Keeps a sensor running. If it goes silent or keeps failing, measurements become unavailable and
/// the sensor is restarted every SENSOR_TIMEOUT until it recovers
template <AirQualitySensor Sensor>
class Sampler {
public:
  using TimePoint = std::chrono::steady_clock::time_point;
  static constexpr auto SENSOR_TIMEOUT = std::chrono::seconds{ 10 };
  static constexpr auto DEFAULT_PRESSURE_HPA = std::uint16_t{ 1013 };  // at sensor power-on

  explicit Sampler(Sensor sensor) : sensor_(std::move(sensor)) {
  }

  /// @return Latest measurements
  [[nodiscard]] auto poll(TimePoint now, std::uint16_t pressure_hpa) -> AirQuality {
    if (const auto ok = update(now, pressure_hpa); not ok) {
      std::fprintf(stderr, "Sensor error: %s\n", ok.error().message().c_str());
    }
    return air_;
  }

private:
  auto update(TimePoint now, std::uint16_t pressure_hpa) -> std::expected<void, std::error_code> {
    if (now >= deadline_) {
      std::fputs("Starting sensor\n", stderr);
      air_ = {};
      deadline_ = now + SENSOR_TIMEOUT;
      if (const auto ok = sensor_.start(); not ok) {
        return ok;
      }
      sensor_pressure_hpa_ = DEFAULT_PRESSURE_HPA;
    }
    if (sensor_pressure_hpa_ != pressure_hpa) {
      if (const auto ok = sensor_.setAmbientPressure(pressure_hpa); not ok) {
        return ok;
      }
      sensor_pressure_hpa_ = pressure_hpa;
    }
    const auto ready = sensor_.isDataReady();
    if (not ready) {
      return std::unexpected(ready.error());
    }
    if (*ready) {
      const auto air = sensor_.read();
      if (not air) {
        return std::unexpected(air.error());
      }
      air_ = *air;
      deadline_ = now + SENSOR_TIMEOUT;
    }
    return {};
  }

  Sensor sensor_;
  AirQuality air_;
  TimePoint deadline_{ TimePoint::min() };
  std::uint16_t sensor_pressure_hpa_{ DEFAULT_PRESSURE_HPA };
};

}  // namespace aqm
