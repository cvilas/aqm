#include "sen66.h"

#include <chrono>

#include <time.h>

namespace aqm {
namespace {

using namespace std::chrono_literals;

constexpr auto ADDRESS = I2CDevice::Address{ 0x6B };
constexpr auto COMMAND_DELAY = 20ms;
constexpr auto RESET_DELAY = 1200ms;
constexpr auto START_DELAY = 1100ms;  // until the first measurement is ready

enum class Command : std::uint16_t {
  StartMeasurement = 0x0021,
  StopMeasurement = 0x0104,
  GetDataReady = 0x0202,
  ReadValues = 0x0300,
  SetAmbientPressure = 0x6720,
  DeviceReset = 0xD304,
};

constexpr auto toBytes(std::uint16_t value) -> std::array<std::uint8_t, 2> {
  return { static_cast<std::uint8_t>(value >> 8U), static_cast<std::uint8_t>(value) };
}

void sleepFor(std::chrono::milliseconds duration) {
  const auto seconds = std::chrono::floor<std::chrono::seconds>(duration);
  const auto remaining = std::chrono::nanoseconds{ duration - seconds };
  const auto spec = timespec{ .tv_sec = static_cast<time_t>(seconds.count()),
                              .tv_nsec = static_cast<long>(remaining.count()) };
  ::nanosleep(&spec, nullptr);
}

auto send(const I2CDevice& device, Command command, std::chrono::milliseconds delay = COMMAND_DELAY)
    -> std::expected<void, std::error_code> {
  return device.write(toBytes(std::to_underlying(command))).transform([delay] { sleepFor(delay); });
}

template <std::size_t N>
auto query(const I2CDevice& device, Command command)
    -> std::expected<std::array<std::uint8_t, N>, std::error_code> {
  auto response = std::array<std::uint8_t, N>{};
  return send(device, command).and_then([&] { return device.read(response); }).transform([&] {
    return response;
  });
}

}  // namespace

auto SEN66::open(const char* bus) -> std::expected<SEN66, std::error_code> {
  return I2CDevice::open(bus, ADDRESS).transform([](I2CDevice&& device) {
    return SEN66{ std::move(device) };
  });
}

SEN66::~SEN66() {
  if (device_) {
    // Nothing useful can be done on failure
    std::ignore = device_.write(toBytes(std::to_underlying(Command::StopMeasurement)));
  }
}

auto SEN66::start() -> std::expected<void, std::error_code> {
  return send(device_, Command::DeviceReset, RESET_DELAY).and_then([this] {
    return send(device_, Command::StartMeasurement, START_DELAY);
  });
}

auto SEN66::isDataReady() -> std::expected<bool, std::error_code> {
  return query<WIRE_WORD_SIZE>(device_, Command::GetDataReady)
      .and_then([](const auto& word) -> std::expected<bool, std::error_code> {
        if (crc8(std::span{ word }.template first<2>()) != word[2]) {
          return std::unexpected(std::make_error_code(std::errc::bad_message));
        }
        return word[1] != 0;
      });
}

auto SEN66::read() -> std::expected<AirQuality, std::error_code> {
  return query<std::tuple_size_v<AirQualityWire>>(device_, Command::ReadValues)
      .and_then([](const auto& wire) {
        return decode(wire).transform_error([](std::errc e) { return std::make_error_code(e); });
      });
}

auto SEN66::setAmbientPressure(std::uint16_t hpa) -> std::expected<void, std::error_code> {
  const auto command = toBytes(std::to_underlying(Command::SetAmbientPressure));
  const auto value = toBytes(hpa);
  const auto message = std::array{ command[0], command[1], value[0], value[1], crc8(value) };
  return device_.write(message).transform([] { sleepFor(COMMAND_DELAY); });
}

}  // namespace aqm
