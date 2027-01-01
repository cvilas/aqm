#pragma once

#include <cstdint>
#include <expected>
#include <inplace_vector>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include <netinet/in.h>

#include "frame.h"
#include "pressure.h"
#include "unique_fd.h"

namespace aqm {

/// Single-threaded, non-blocking HTTP server for the dashboard.
///
///   GET /         Dashboard
///   GET /events   Server-sent events
///   (https://html.spec.whatwg.org/multipage/server-sent-events.html)
///                 - event 'hello': {"fields": SCHEMA_JSON, "location": [lat, lon] or null}
///                 - event 'history': array of frames up to now, oldest first
///                 - unnamed event, for every new frame. See appendJson(Frame)
///
/// Clients vanish without notice (sleeping phones, WiFi dropouts). None can hold up the server or
/// other clients, and a client is disconnected if it
///   - does not acknowledge data for CLIENT_TIMEOUT_S (enforced by the kernel),
///   - does not complete a request in CLIENT_TIMEOUT_S, or
///   - falls behind by MAX_PENDING_SIZE.
class WebServer {
public:
  static constexpr auto HISTORY_SIZE = 3600UZ;  // 1 hour at 1 Hz
  static constexpr auto MAX_CLIENTS = 16UZ;
  static constexpr auto MAX_REQUEST_SIZE = 8192UZ;
  static constexpr auto MAX_PENDING_SIZE = 2 * HISTORY_SIZE * MAX_FRAME_JSON_SIZE;
  static constexpr auto CLIENT_TIMEOUT_S = 30;

  [[nodiscard]] static auto create(const sockaddr_in& address,
                                   const std::optional<Location>& location)
      -> std::expected<WebServer, std::error_code>;

  /// Call service() when this is readable
  [[nodiscard]] auto fd() const -> int {
    return epoll_.get();
  }
  void service();

  /// Records a frame and sends it to clients. Call at 1 Hz; also drives client timeouts
  void push(const Frame& frame);

  [[nodiscard]] auto clientCount() const -> std::size_t {
    return clients_.size();
  }

private:
  struct Client {
    enum class State : std::uint8_t { Requesting, Responding, Streaming, Closed };
    UniqueFd fd;
    State state{ State::Requesting };
    int age_s{};
    std::string request;
    std::string pending;  // data to send
    std::size_t sent{};   // size of the part of `pending` already sent
  };

  WebServer(UniqueFd epoll, UniqueFd listener, std::string hello);
  void acceptClients();
  void removeClosed();
  void receive(Client& client) const;
  void respond(Client& client) const;
  void appendHistory(std::string& out) const;
  static void flush(Client& client);

  UniqueFd epoll_;
  UniqueFd listener_;
  std::string hello_;
  std::vector<Frame> history_;  // ring buffer once full
  std::size_t oldest_{};
  std::inplace_vector<Client, MAX_CLIENTS> clients_;
};

}  // namespace aqm
