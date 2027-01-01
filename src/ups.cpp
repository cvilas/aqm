#include "ups.h"

#include <array>

namespace aqm {
namespace {

// Register settings are from the vendor demo, docs/ups/demo.py (16 V, 5 A range)
constexpr auto ADDRESS = I2CDevice::Address{ 0x43 };  // not the INA219 default of 0x40
constexpr auto CALIBRATION = std::uint16_t{ 26868 };
constexpr auto CURRENT_LSB_NA = 152'400;
constexpr auto BUS_VOLTAGE_LSB_MV = 4;
constexpr auto CONFIG = std::uint16_t{
  (0x00U << 13U)    // 16 V bus range
  | (0x01U << 11U)  // 80 mV shunt range
  | (0x0DU << 7U)   // bus ADC: 12 bit, 32 samples
  | (0x0DU << 3U)   // shunt ADC: 12 bit, 32 samples
  | 0x07U           // continuous shunt and bus conversion
};

enum class Register : std::uint8_t {
  Config = 0x00,
  BusVoltage = 0x02,
  Current = 0x04,
  Calibration = 0x05,
};

auto writeRegister(const I2CDevice& device, Register reg, std::uint16_t value)
    -> std::expected<void, std::error_code> {
  return device.write(std::array{ std::to_underlying(reg), static_cast<std::uint8_t>(value >> 8U),
                                  static_cast<std::uint8_t>(value) });
}

auto readRegister(const I2CDevice& device, Register reg)
    -> std::expected<std::uint16_t, std::error_code> {
  auto data = std::array<std::uint8_t, 2>{};
  return device.writeRead(std::array{ std::to_underlying(reg) }, data).transform([&] {
    return static_cast<std::uint16_t>((data[0] << 8U) | data[1]);
  });
}

}  // namespace

auto UPS::open(const char* bus) -> std::expected<UPS, std::error_code> {
  return I2CDevice::open(bus, ADDRESS).and_then([](I2CDevice&& device) {
    return writeRegister(device, Register::Calibration, CALIBRATION)
        .and_then([&] { return writeRegister(device, Register::Config, CONFIG); })
        .transform([&] { return UPS{ std::move(device) }; });
  });
}

auto UPS::read() -> std::expected<Battery, std::error_code> {
  // A sharp load can reset the INA219, which zeroes calibration and hence current
  if (const auto ok = writeRegister(device_, Register::Calibration, CALIBRATION); not ok) {
    return std::unexpected(ok.error());
  }
  const auto voltage = readRegister(device_, Register::BusVoltage);
  if (not voltage) {
    return std::unexpected(voltage.error());
  }
  const auto current = readRegister(device_, Register::Current);
  if (not current) {
    return std::unexpected(current.error());
  }
  const auto millivolts = (*voltage >> 3U) * BUS_VOLTAGE_LSB_MV;
  const auto nanoamps = std::int64_t{ static_cast<std::int16_t>(*current) } * CURRENT_LSB_NA;
  return Battery{ .battery_voltage = static_cast<std::uint16_t>(millivolts),
                  .battery_current = static_cast<std::int16_t>(nanoamps / 1'000'000),
                  .battery_percent = chargePercent(millivolts) };
}

}  // namespace aqm
