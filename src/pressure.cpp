#include "pressure.h"

#include <array>
#include <csignal>

#include <fcntl.h>
#include <spawn.h>

namespace aqm {

auto PressureFetch::start(const Location& location)
    -> std::expected<PressureFetch, std::error_code> {
  auto fds = std::array<int, 2>{};
  if (::pipe2(fds.data(), O_CLOEXEC | O_NONBLOCK) < 0) {
    return std::unexpected(lastError());
  }
  auto read_end = UniqueFd{ fds[0] };
  const auto write_end = UniqueFd{ fds[1] };

  auto url = std::array<char, 192>{};
  std::snprintf(url.data(), url.size(),
                "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
                "&current=surface_pressure",
                location.latitude, location.longitude);
  auto args = std::to_array<const char*>(
      { "curl", "--silent", "--show-error", "--fail", "--max-time", "20", url.data(), nullptr });

  posix_spawn_file_actions_t actions{};
  ::posix_spawn_file_actions_init(&actions);
  ::posix_spawn_file_actions_adddup2(&actions, write_end.get(), STDOUT_FILENO);
  // Undo the signal mask that main() sets for itself
  posix_spawnattr_t attributes{};
  ::posix_spawnattr_init(&attributes);
  auto no_signals = sigset_t{};
  ::sigemptyset(&no_signals);
  ::posix_spawnattr_setsigmask(&attributes, &no_signals);
  ::posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK);

  auto pid = pid_t{};
  const auto error =
      ::posix_spawnp(&pid, args[0], &actions, &attributes, const_cast<char**>(args.data()),
                     environ);  // NOLINT(*-const-cast)
  ::posix_spawnattr_destroy(&attributes);
  ::posix_spawn_file_actions_destroy(&actions);
  if (error != 0) {
    return std::unexpected(std::error_code{ error, std::system_category() });
  }
  return PressureFetch{ std::move(read_end) };
}

auto PressureFetch::receive() -> Status {
  static constexpr auto MAX_RESPONSE_SIZE = 4096UZ;
  auto buffer = std::array<char, 1024>{};
  while (true) {
    const auto count = ::read(pipe_.get(), buffer.data(), buffer.size());
    if (count < 0 and errno == EAGAIN) {
      return Status::InProgress;
    }
    if (count <= 0 or response_.size() > MAX_RESPONSE_SIZE) {
      return Status::Done;
    }
    response_.append(buffer.data(), static_cast<std::size_t>(count));
  }
}

}  // namespace aqm
