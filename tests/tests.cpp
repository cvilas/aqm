// Compile-time tests are static_asserts. The rest report failures at runtime.

#include <array>
#include <cstdio>
#include <source_location>
#include <string>

#include <arpa/inet.h>
#include <sys/socket.h>

#include "pressure.h"
#include "sampler.h"
#include "sen66.h"
#include "ups.h"
#include "web_server.h"

namespace {

using namespace std::chrono_literals;

// --- Frame ---
static_assert(aqm::SCHEMA_JSON.starts_with(R"([["time",1],["pm1_0",10],["pm2_5",10],)"));
static_assert(aqm::SCHEMA_JSON.ends_with(R"(["battery_percent",1],["pressure_hpa",1]])"));
static_assert([] {
  auto json = std::string{};
  aqm::appendJson(json, { .time = 7, .air = { .pm1_0 = 12, .temperature = -1000 } });
  return json == "[7,12,null,null,null,null,-1000,null,null,null,null,null,null,null]";
}());
static_assert([] {  // Widest possible values fit
  auto json = std::string{};
  aqm::appendJson(json,
                  { .time = 4'000'000'000,
                    .air = { 65534, 65534, 65534, 65534, -32768, -32768, -32768, -32768, 65534 },
                    .battery = { 65534, -32768, 65534 },
                    .pressure_hpa = 65534 });
  return json.size() <= aqm::MAX_FRAME_JSON_SIZE;
}());

// --- SEN66 ---
static_assert(aqm::crc8(std::array<std::uint8_t, 2>{ 0xBE, 0xEF }) == 0x92);  // from datasheet

constexpr auto toWire(std::array<std::uint16_t, 9> words) -> aqm::AirQualityWire {
  auto wire = aqm::AirQualityWire{};
  for (auto i = 0UZ; i < words.size(); ++i) {
    const auto word = std::array{ static_cast<std::uint8_t>(words[i] >> 8U),
                                  static_cast<std::uint8_t>(words[i]) };
    wire[3 * i] = word[0];
    wire[(3 * i) + 1] = word[1];
    wire[(3 * i) + 2] = aqm::crc8(word);
  }
  return wire;
}
constexpr auto WIRE = toWire({ 12, 34, 56, 0xFFFF, 4567, 0xFC18, 1000, 0x7FFF, 650 });
static_assert(aqm::decode(WIRE) == aqm::AirQuality{ .pm1_0 = 12,
                                                    .pm2_5 = 34,
                                                    .pm4_0 = 56,
                                                    .humidity = 4567,
                                                    .temperature = -1000,
                                                    .voc_index = 1000,
                                                    .co2 = 650 });
static_assert([] {
  auto corrupt = WIRE;
  corrupt[4] ^= 1U;
  return aqm::decode(corrupt).error() == std::errc::bad_message;
}());

// --- UPS ---
static_assert(aqm::chargePercent(2900) == 0);
static_assert(aqm::chargePercent(3600) == 50);
static_assert(aqm::chargePercent(4300) == 100);

// --- Pressure ---
static_assert(aqm::parsePressure(R"({"current_units":{"surface_pressure":"hPa"},)"
                                 R"("current":{"interval":900,"surface_pressure":1002.7}})") ==
              1002);
static_assert(not aqm::parsePressure(R"({"current":{"surface_pressure":null}})"));
static_assert(not aqm::parsePressure(R"({"current":{"surface_pressure":5}})"));
static_assert(not aqm::parsePressure(""));

auto failures = 0;

void expect(bool ok, std::source_location where = std::source_location::current()) {
  if (not ok) {
    ++failures;
    std::fprintf(stderr, "FAILED: %s:%u\n", where.file_name(), where.line());
  }
}

struct SensorState {
  int starts{ 0 };
  bool ready{ true };
  bool failing{ false };
  int pressure_hpa{ 0 };
};

class FakeSensor {
public:
  explicit FakeSensor(SensorState& state) : state_(&state) {
  }
  auto start() -> std::expected<void, std::error_code> {
    ++state_->starts;
    state_->pressure_hpa = 0;
    return {};
  }
  auto isDataReady() -> std::expected<bool, std::error_code> {
    return state_->ready;
  }
  auto read() -> std::expected<aqm::AirQuality, std::error_code> {
    return aqm::AirQuality{ .co2 = 500 };
  }
  auto setAmbientPressure(std::uint16_t hpa) -> std::expected<void, std::error_code> {
    if (state_->failing) {
      return std::unexpected(std::make_error_code(std::errc::io_error));
    }
    state_->pressure_hpa = hpa;
    return {};
  }

private:
  SensorState* state_;
};

void testSampler() {
  auto state = SensorState{};
  auto sampler = aqm::Sampler{ FakeSensor{ state } };
  auto now = std::chrono::steady_clock::now();
  expect(sampler.poll(now, 1013).co2 == 500);

  // Survives an error, and retries setting the pressure
  state.failing = true;
  expect(sampler.poll(now, 990).co2 == 500);
  state.failing = false;
  expect(sampler.poll(now, 990).co2 == 500);
  expect(state.pressure_hpa == 990);

  // Holds the last measurement during a brief silence
  state.ready = false;
  now += 9s;
  expect(sampler.poll(now, 990).co2 == 500);
  expect(state.starts == 1);

  // Restarts the sensor after a prolonged silence, and restores the pressure
  now += 1s;
  expect(sampler.poll(now, 990) == aqm::AirQuality{});
  expect(state.starts == 2);
  expect(state.pressure_hpa == 990);
}

auto loopback(std::uint16_t port) -> sockaddr_in {
  return { .sin_family = AF_INET,
           .sin_port = htons(port),
           .sin_addr = { .s_addr = htonl(INADDR_LOOPBACK) },
           .sin_zero = {} };
}

auto request(std::uint16_t port, std::string_view text) -> aqm::UniqueFd {
  auto fd = aqm::UniqueFd{ ::socket(AF_INET, SOCK_STREAM, 0) };
  const auto small = 4096;
  ::setsockopt(fd.get(), SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
  const auto address = loopback(port);
  expect(::connect(fd.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0);
  expect(::send(fd.get(), text.data(), text.size(), 0) == std::ssize(text));
  return fd;
}

/// Services the server while reading what it has sent so far
auto receive(aqm::WebServer& server, const aqm::UniqueFd& fd) -> std::string {
  auto text = std::string{};
  auto buffer = std::array<char, 65536>{};
  for (auto idle = 0; idle < 20;) {
    server.service();
    const auto count = ::recv(fd.get(), buffer.data(), buffer.size(), MSG_DONTWAIT);
    if (count == 0) {
      break;
    }
    if (count > 0) {
      text.append(buffer.data(), static_cast<std::size_t>(count));
      idle = 0;
    } else {
      ++idle;
      ::usleep(1000);
    }
  }
  return text;
}

void testWebServer() {
  static constexpr auto PORT = std::uint16_t{ 18091 };
  static constexpr auto EVENTS = std::string_view{ "GET /events HTTP/1.1\r\n\r\n" };
  auto server = aqm::WebServer::create(loopback(PORT), aqm::Location{ 51.5, -0.1 });
  expect(server.has_value());
  if (not server) {
    return;
  }

  expect(receive(*server, request(PORT, "GET / HTTP/1.1\r\n\r\n")).ends_with("</html>\n"));
  expect(receive(*server, request(PORT, "GET /x HTTP/1.1\r\n\r\n")).contains(" 404 "));
  expect(server->clientCount() == 0);

  // Overfill history, so that it wraps around. Oldest must be first and newest last
  for (auto i = 0U; i < aqm::WebServer::HISTORY_SIZE + 5; ++i) {
    server->push({ .time = i });
  }
  const auto good = request(PORT, EVENTS);
  const auto backlog = receive(*server, good);
  expect(backlog.contains(R"("location":[51.5000,-0.1000]})"));
  expect(backlog.contains("event:history\ndata:[[5,"));
  expect(backlog.contains(",[3604,"));
  expect(backlog.ends_with("]]\n\n"));

  // A client that stops reading gets dropped, without holding up another
  const auto stalled = request(PORT, EVENTS);
  auto pushes = 0U;
  for (server->service(); server->clientCount() == 2 and pushes < 100'000; ++pushes) {
    server->push({ .time = pushes });
    if (pushes % 1000 == 0) {
      expect(receive(*server, good).contains("data:[" + std::to_string(pushes) + ","));
    }
  }
  expect(pushes < 100'000);
  expect(server->clientCount() == 1);

  // A client that makes no request gets dropped
  const auto silent = request(PORT, "GET");
  server->service();
  expect(server->clientCount() == 2);
  for (auto i = 0; i <= aqm::WebServer::CLIENT_TIMEOUT_S; ++i) {
    server->push({});
  }
  expect(server->clientCount() == 1);
}

}  // namespace

auto main() -> int {
  testSampler();
  testWebServer();
  std::fputs(failures == 0 ? "All tests passed\n" : "Some tests failed\n", stderr);
  return failures == 0 ? 0 : 1;
}
