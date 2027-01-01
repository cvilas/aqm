//=================================================================================================
// Air quality monitor: reads the sensors at 1 Hz and serves a live web dashboard.
//
// A single thread sleeps in poll() until the next sample is due or a client needs attention.
//
// Failure modes and recovery:
// - Sensor error or silence: see Sampler
// - Web client failure: see WebServer
// - Pressure fetch failure: the last known pressure stays in use, and the fetch is retried
// - Anything unexpected: the process exits, or stops notifying the systemd watchdog, and systemd
//   restarts it (see aqm.service)
//=================================================================================================

#include <array>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <optional>
#include <span>
#include <string_view>

#include <arpa/inet.h>
#include <poll.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/un.h>

#include "pressure.h"
#include "sampler.h"
#include "sen66.h"
#include "simulated_sensor.h"
#include "ups.h"
#include "web_server.h"

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr auto I2C_BUS = "/dev/i2c-1";
constexpr auto SAMPLE_INTERVAL = 1s;
constexpr auto BATTERY_INTERVAL = 10s;
constexpr auto WATCHDOG_INTERVAL = 20s;  // must be well below WatchdogSec in aqm.service
// Pressure drifts by a few hPa an hour at most, and each alters CO2 by about 0.1%
constexpr auto PRESSURE_INTERVAL = 1h;
constexpr auto PRESSURE_RETRY_INTERVAL = 5min;

constexpr auto USAGE = R"(Air quality monitor

Usage: aqm [options]
  --host <address>  IPv4 address to bind to (default: 0.0.0.0)
  --port <number>   HTTP port (default: 8080)
  --lat <degrees>   Latitude, for CO2 pressure compensation
  --lon <degrees>   Longitude, for CO2 pressure compensation
  --simulate        Simulate the sensor
)";

struct Options {
  sockaddr_in address{ .sin_family = AF_INET,
                       .sin_port = htons(8080),
                       .sin_addr = { .s_addr = htonl(INADDR_ANY) },
                       .sin_zero = {} };
  std::optional<aqm::Location> location;
  bool simulate{ false };
};

template <typename T>
auto parseNumber(std::string_view text, T min, T max) -> std::optional<T> {
  auto value = T{};
  const auto* const end = text.data() + text.size();
  const auto result = std::from_chars(text.data(), end, value);
  if (result.ec != std::errc{} or result.ptr != end or not(value >= min and value <= max)) {
    return std::nullopt;
  }
  return value;
}

/// @return Options, or nullopt if arguments are invalid
auto parseOptions(std::span<const char* const> args) -> std::optional<Options> {
  auto options = Options{};
  auto latitude = std::optional<double>{};
  auto longitude = std::optional<double>{};
  for (auto i = 0UZ; i < args.size(); ++i) {
    const auto name = std::string_view{ args[i] };
    if (name == "--simulate") {
      options.simulate = true;
      continue;
    }
    if (++i == args.size()) {
      return std::nullopt;
    }
    const auto* const value = args[i];
    if (name == "--host") {
      if (::inet_pton(AF_INET, value, &options.address.sin_addr) != 1) {
        return std::nullopt;
      }
    } else if (name == "--port") {
      const auto port = parseNumber<std::uint16_t>(value, 1, 65535);
      if (not port) {
        return std::nullopt;
      }
      options.address.sin_port = htons(*port);
    } else if (name == "--lat") {
      latitude = parseNumber(value, -90., 90.);
      if (not latitude) {
        return std::nullopt;
      }
    } else if (name == "--lon") {
      longitude = parseNumber(value, -180., 180.);
      if (not longitude) {
        return std::nullopt;
      }
    } else {
      return std::nullopt;
    }
  }
  if (latitude.has_value() != longitude.has_value()) {
    return std::nullopt;
  }
  if (latitude) {
    options.location = { .latitude = *latitude, .longitude = *longitude };
  }
  return options;
}

/// Tells systemd that the process is healthy. No-op when not run by systemd
void notifyWatchdog() {
  static const auto* const path = std::getenv("NOTIFY_SOCKET");  // NOLINT(concurrency-mt-unsafe)
  if (path == nullptr) {
    return;
  }
  static constexpr auto MESSAGE = std::string_view{ "WATCHDOG=1" };
  auto address = sockaddr_un{ .sun_family = AF_UNIX, .sun_path = {} };
  std::strncpy(address.sun_path, path, sizeof(address.sun_path) - 1);
  const auto fd = aqm::UniqueFd{ ::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0) };
  ::sendto(fd.get(), MESSAGE.data(), MESSAGE.size(), MSG_NOSIGNAL,
           reinterpret_cast<const sockaddr*>(&address),
           sizeof(address));  // NOLINT(*-reinterpret-cast)
}

/// Blocks termination signals, in order to receive them from a file descriptor instead
auto openSignalFd() -> aqm::UniqueFd {
  auto signals = sigset_t{};
  ::sigemptyset(&signals);
  ::sigaddset(&signals, SIGINT);
  ::sigaddset(&signals, SIGTERM);
  ::sigprocmask(SIG_BLOCK, &signals, nullptr);
  ::signal(SIGCHLD, SIG_IGN);  // Reap child processes automatically
  return aqm::UniqueFd{ ::signalfd(-1, &signals, SFD_CLOEXEC) };
}

/// True once per interval
class Every {
public:
  explicit Every(Clock::duration interval) : interval_(interval) {
  }
  [[nodiscard]] auto operator()(Clock::time_point now) -> bool {
    if (now < next_) {
      return false;
    }
    next_ = now + interval_;
    return true;
  }

private:
  Clock::duration interval_;
  Clock::time_point next_{ Clock::time_point::min() };
};

/// Runs until a termination signal arrives
template <aqm::AirQualitySensor Sensor>
void run(Sensor sensor, std::optional<aqm::UPS> ups, aqm::WebServer server,
         const std::optional<aqm::Location>& location, const aqm::UniqueFd& signals) {
  auto sampler = aqm::Sampler{ std::move(sensor) };
  auto frame = aqm::Frame{ .pressure_hpa = decltype(sampler)::DEFAULT_PRESSURE_HPA };
  auto fetch = std::optional<aqm::PressureFetch>{};
  auto battery_due = Every{ BATTERY_INTERVAL };
  auto watchdog_due = Every{ WATCHDOG_INTERVAL };
  auto next_fetch = Clock::now();
  auto next_sample = Clock::now();

  while (true) {
    auto fds = std::array{
      pollfd{ .fd = signals.get(), .events = POLLIN, .revents = 0 },
      pollfd{ .fd = server.fd(), .events = POLLIN, .revents = 0 },
      pollfd{ .fd = fetch ? fetch->fd() : -1, .events = POLLIN, .revents = 0 },
    };
    const auto wait = std::chrono::ceil<std::chrono::milliseconds>(next_sample - Clock::now());
    ::poll(fds.data(), fds.size(), static_cast<int>(std::max(wait, 0ms).count()));

    if (fds[0].revents != 0) {
      return;
    }
    if (fds[1].revents != 0) {
      server.service();
    }
    if (fds[2].revents != 0 and fetch->receive() == aqm::PressureFetch::Status::Done) {
      if (const auto hpa = fetch->result()) {
        frame.pressure_hpa = *hpa;
        std::fprintf(stderr, "Ambient pressure: %d hPa\n", *hpa);
      } else {
        next_fetch = Clock::now() + PRESSURE_RETRY_INTERVAL;
        std::fputs("Pressure fetch failed\n", stderr);
      }
      fetch.reset();
    }

    const auto now = Clock::now();
    if (now < next_sample) {
      continue;
    }
    next_sample += SAMPLE_INTERVAL;
    if (next_sample <= now) {
      next_sample = now + SAMPLE_INTERVAL;  // Skip samples missed during a sensor restart
    }

    if (location and not fetch and now >= next_fetch) {
      next_fetch = now + PRESSURE_INTERVAL;
      if (auto started = aqm::PressureFetch::start(*location)) {
        fetch = std::move(*started);
      } else {
        std::fprintf(stderr, "Cannot run curl: %s\n", started.error().message().c_str());
      }
    }
    if (ups and battery_due(now)) {
      frame.battery = ups->read().value_or(aqm::Battery{});
    }
    frame.air = sampler.poll(now, frame.pressure_hpa);
    frame.time = static_cast<std::uint32_t>(std::time(nullptr));
    server.push(frame);
    if (watchdog_due(now)) {
      notifyWatchdog();
    }
  }
}

auto fail(const char* what, const std::error_code& error) -> int {
  std::fprintf(stderr, "%s: %s\n", what, error.message().c_str());
  return EXIT_FAILURE;
}

}  // namespace

auto main(int argc, const char* argv[]) -> int {
  const auto options = parseOptions(std::span{ argv, static_cast<std::size_t>(argc) }.subspan(1));
  if (not options) {
    std::fputs(USAGE, stderr);
    return EXIT_FAILURE;
  }
  const auto signals = openSignalFd();
  if (not signals) {
    return fail("signalfd", aqm::lastError());
  }
  auto server = aqm::WebServer::create(options->address, options->location);
  if (not server) {
    return fail("Web server", server.error());
  }

  if (options->simulate) {
    run(aqm::SimulatedSensor{}, std::nullopt, std::move(*server), options->location, signals);
    return EXIT_SUCCESS;
  }

  auto sensor = aqm::SEN66::open(I2C_BUS);
  if (not sensor) {
    return fail(I2C_BUS, sensor.error());
  }
  auto ups = std::optional<aqm::UPS>{};
  if (auto opened = aqm::UPS::open(I2C_BUS)) {
    ups = std::move(*opened);
  } else {
    std::fprintf(stderr, "UPS unavailable: %s\n", opened.error().message().c_str());
  }
  run(std::move(*sensor), std::move(ups), std::move(*server), options->location, signals);
  return EXIT_SUCCESS;
}
