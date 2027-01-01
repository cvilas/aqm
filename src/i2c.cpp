#include "i2c.h"

#include <array>

#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <sys/ioctl.h>

namespace aqm {
namespace {

auto transfer(int fd, std::span<i2c_msg> messages) -> std::expected<void, std::error_code> {
  auto request = i2c_rdwr_ioctl_data{ .msgs = messages.data(),
                                      .nmsgs = static_cast<std::uint32_t>(messages.size()) };
  if (::ioctl(fd, I2C_RDWR, &request) < 0) {  // NOLINT(cppcoreguidelines-pro-type-vararg)
    return std::unexpected(lastError());
  }
  return {};
}

auto writeMessage(I2CDevice::Address address, std::span<const std::uint8_t> data) -> i2c_msg {
  return { .addr = std::to_underlying(address),
           .flags = 0,
           .len = static_cast<std::uint16_t>(data.size()),
           // The kernel does not modify the buffer of a write message
           .buf = const_cast<std::uint8_t*>(data.data()) };  // NOLINT(*-const-cast)
}

auto readMessage(I2CDevice::Address address, std::span<std::uint8_t> data) -> i2c_msg {
  return { .addr = std::to_underlying(address),
           .flags = I2C_M_RD,
           .len = static_cast<std::uint16_t>(data.size()),
           .buf = data.data() };
}

}  // namespace

auto I2CDevice::open(const char* bus, Address address)
    -> std::expected<I2CDevice, std::error_code> {
  auto fd = UniqueFd{ ::open(bus, O_RDWR | O_CLOEXEC) };  // NOLINT(*-vararg)
  if (not fd) {
    return std::unexpected(lastError());
  }
  return I2CDevice{ std::move(fd), address };
}

auto I2CDevice::write(std::span<const std::uint8_t> data) const
    -> std::expected<void, std::error_code> {
  auto message = writeMessage(address_, data);
  return transfer(fd_.get(), { &message, 1 });
}

auto I2CDevice::read(std::span<std::uint8_t> data) const -> std::expected<void, std::error_code> {
  auto message = readMessage(address_, data);
  return transfer(fd_.get(), { &message, 1 });
}

auto I2CDevice::writeRead(std::span<const std::uint8_t> out, std::span<std::uint8_t> in) const
    -> std::expected<void, std::error_code> {
  auto messages = std::array{ writeMessage(address_, out), readMessage(address_, in) };
  return transfer(fd_.get(), messages);
}

}  // namespace aqm
