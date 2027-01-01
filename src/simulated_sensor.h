#pragma once

#include <cmath>

#include "sampler.h"

namespace aqm {

/// Stand-in for the SEN66, for development without hardware
class SimulatedSensor {
public:
  auto start() -> std::expected<void, std::error_code> {
    return {};
  }
  auto isDataReady() -> std::expected<bool, std::error_code> {
    return true;
  }
  auto setAmbientPressure(std::uint16_t /*hpa*/) -> std::expected<void, std::error_code> {
    return {};
  }
  auto read() -> std::expected<AirQuality, std::error_code> {
    ++tick_;
    const auto wave = [this](double period, double mean, double amplitude) {
      return mean + (amplitude * std::sin(tick_ / period));
    };
    return AirQuality{ .pm1_0 = static_cast<std::uint16_t>(wave(60, 40, 10)),
                       .pm2_5 = static_cast<std::uint16_t>(wave(60, 65, 15)),
                       .pm4_0 = static_cast<std::uint16_t>(wave(60, 90, 20)),
                       .pm10_0 = static_cast<std::uint16_t>(wave(60, 125, 25)),
                       .humidity = static_cast<std::int16_t>(wave(300, 4500, 1000)),
                       .temperature = static_cast<std::int16_t>(wave(600, 4400, 400)),
                       .voc_index = static_cast<std::int16_t>(wave(90, 1250, 250)),
                       .nox_index = static_cast<std::int16_t>(wave(90, 250, 50)),
                       .co2 = static_cast<std::uint16_t>(wave(120, 600, 200)) };
  }

private:
  double tick_{};
};
static_assert(AirQualitySensor<SimulatedSensor>);

}  // namespace aqm
