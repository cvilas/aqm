#include "web_server.h"

#include <algorithm>
#include <array>
#include <ranges>

#include <netinet/tcp.h>
#include <sys/epoll.h>
#include <sys/socket.h>

namespace aqm {
namespace {

constexpr unsigned char INDEX_HTML[] = {
#embed "index.html"
};

constexpr auto INDEX_HEADER = std::string_view{
  "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\n\r\n"
};
constexpr auto EVENTS_HEADER = std::string_view{
  "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\n\r\n"
};
constexpr auto NOT_FOUND =
    std::string_view{ "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n" };

auto watch(int epoll, int fd, std::uint32_t events) -> bool {
  auto event = epoll_event{ .events = events, .data = { .fd = fd } };
  return ::epoll_ctl(epoll, EPOLL_CTL_ADD, fd, &event) == 0;
}

/// @return Path in a GET request, without the query. Empty for any other request
constexpr auto requestPath(std::string_view request) -> std::string_view {
  static constexpr auto METHOD = std::string_view{ "GET " };
  if (not request.starts_with(METHOD)) {
    return {};
  }
  request.remove_prefix(METHOD.size());
  return request.substr(0, request.find_first_of(" ?\r"));
}
static_assert(requestPath("GET /events?x=1 HTTP/1.1\r\n") == "/events");
static_assert(requestPath("POST / HTTP/1.1\r\n").empty());

}  // namespace

auto WebServer::create(const sockaddr_in& address, const std::optional<Location>& location)
    -> std::expected<WebServer, std::error_code> {
  auto epoll = UniqueFd{ ::epoll_create1(EPOLL_CLOEXEC) };
  auto listener = UniqueFd{ ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0) };
  const auto on = 1;
  if (not epoll or not listener or
      ::setsockopt(listener.get(), SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) < 0 or
      ::bind(listener.get(),
             reinterpret_cast<const sockaddr*>(&address),  // NOLINT(*-reinterpret-cast)
             sizeof(address)) < 0 or
      ::listen(listener.get(), SOMAXCONN) < 0 or not watch(epoll.get(), listener.get(), EPOLLIN)) {
    return std::unexpected(lastError());
  }

  auto hello = std::string{ "event:hello\ndata:{\"fields\":" };
  hello += SCHEMA_JSON;
  hello += ",\"location\":";
  if (location) {
    auto text = std::array<char, 64>{};
    std::snprintf(text.data(), text.size(), "[%.4f,%.4f]", location->latitude, location->longitude);
    hello += text.data();
  } else {
    hello += "null";
  }
  hello += "}\n\n";
  return WebServer{ std::move(epoll), std::move(listener), std::move(hello) };
}

WebServer::WebServer(UniqueFd epoll, UniqueFd listener, std::string hello)
  : epoll_(std::move(epoll)), listener_(std::move(listener)), hello_(std::move(hello)) {
  history_.reserve(HISTORY_SIZE);
}

void WebServer::service() {
  auto events = std::array<epoll_event, MAX_CLIENTS + 1>{};
  const auto count = ::epoll_wait(epoll_.get(), events.data(), static_cast<int>(events.size()), 0);
  for (const auto& event : events | std::views::take(std::max(count, 0))) {
    if (event.data.fd == listener_.get()) {
      acceptClients();
      continue;
    }
    const auto client =
        std::ranges::find(clients_, event.data.fd, [](const Client& c) { return c.fd.get(); });
    if (client != clients_.end()) {
      receive(*client);
      flush(*client);
    }
  }
  removeClosed();
}

void WebServer::push(const Frame& frame) {
  if (history_.size() < HISTORY_SIZE) {
    history_.push_back(frame);
  } else {
    history_[oldest_] = frame;
    oldest_ = (oldest_ + 1) % HISTORY_SIZE;
  }
  if (clients_.empty()) {
    return;
  }

  auto message = std::string{ "data:" };
  appendJson(message, frame);
  message += "\n\n";
  for (auto& client : clients_) {
    if (client.state == Client::State::Streaming) {
      client.pending += message;
      flush(client);
    } else if (++client.age_s > CLIENT_TIMEOUT_S) {
      client.state = Client::State::Closed;
    }
  }
  removeClosed();
}

void WebServer::acceptClients() {
  while (true) {
    auto fd =
        UniqueFd{ ::accept4(listener_.get(), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC) };
    if (not fd) {
      return;
    }
    const auto timeout_ms = CLIENT_TIMEOUT_S * 1000U;
    ::setsockopt(fd.get(), IPPROTO_TCP, TCP_USER_TIMEOUT, &timeout_ms, sizeof(timeout_ms));
    // Edge-triggered, hence receive() and flush() continue until the socket would block
    if (clients_.size() < MAX_CLIENTS and
        watch(epoll_.get(), fd.get(), EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLET)) {
      clients_.push_back(Client{ .fd = std::move(fd) });
    }
  }
}

void WebServer::removeClosed() {
  std::erase_if(clients_, [](const Client& c) { return c.state == Client::State::Closed; });
}

void WebServer::receive(Client& client) const {
  auto buffer = std::array<char, 2048>{};
  while (true) {
    const auto count = ::recv(client.fd.get(), buffer.data(), buffer.size(), 0);
    if (count < 0 and errno == EAGAIN) {
      return;
    }
    if (count <= 0) {
      client.state = Client::State::Closed;
      return;
    }
    if (client.state != Client::State::Requesting) {
      continue;  // Nothing more is expected
    }
    client.request.append(buffer.data(), static_cast<std::size_t>(count));
    if (client.request.contains("\r\n\r\n")) {
      respond(client);
    } else if (client.request.size() > MAX_REQUEST_SIZE) {
      client.state = Client::State::Closed;
      return;
    }
  }
}

void WebServer::respond(Client& client) const {
  const auto path = requestPath(client.request);
  client.state = Client::State::Responding;
  if (path == "/events") {
    client.state = Client::State::Streaming;
    client.pending = EVENTS_HEADER;
    client.pending += hello_;
    appendHistory(client.pending);
  } else if (path == "/") {
    client.pending = INDEX_HEADER;
    client.pending.append_range(INDEX_HTML);
  } else {
    client.pending = NOT_FOUND;
  }
  client.request = {};
}

void WebServer::appendHistory(std::string& out) const {
  out.reserve(out.size() + (history_.size() * MAX_FRAME_JSON_SIZE));
  out += "event:history\ndata:[";
  for (auto i = 0UZ; i < history_.size(); ++i) {
    if (i > 0) {
      out += ',';
    }
    appendJson(out, history_[(oldest_ + i) % history_.size()]);
  }
  out += "]\n\n";
}

void WebServer::flush(Client& client) {
  if (client.state == Client::State::Closed) {
    return;
  }
  while (client.sent < client.pending.size()) {
    const auto unsent = std::string_view{ client.pending }.substr(client.sent);
    const auto count = ::send(client.fd.get(), unsent.data(), unsent.size(), MSG_NOSIGNAL);
    if (count < 0) {
      if (errno != EAGAIN or client.pending.size() > MAX_PENDING_SIZE) {
        client.state = Client::State::Closed;
      }
      return;
    }
    client.sent += static_cast<std::size_t>(count);
  }
  client.sent = 0;
  if (client.pending.capacity() > MAX_REQUEST_SIZE) {
    client.pending = {};  // Release the memory used for history
  } else {
    client.pending.clear();
  }
  if (client.state == Client::State::Responding) {
    client.state = Client::State::Closed;
  }
}

}  // namespace aqm
