#include "ui/at_client.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

// Set AT_DEBUG=1 to log the exchanged lines on stderr

namespace ui {

using std::chrono::steady_clock;

static int remaining_ms(const steady_clock::time_point deadline) {
  const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - steady_clock::now());
  return static_cast<int>(std::max<std::chrono::milliseconds::rep>(left.count(), 0));
}

std::optional<std::string> at_client::read_line(const int timeout_ms) {
  const auto deadline = steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (true) {
    const size_t newline = buffer.find('\n');
    if (newline != std::string::npos) {
      std::string line = buffer.substr(0, newline);
      buffer.erase(0, newline + 1);
      const size_t carriage = line.find('\r');
      if (carriage != std::string::npos)
        line.resize(carriage);
      if (!line.empty())
        return line;
      continue;
    }

    pollfd pfd{ fd, POLLIN, 0 };
    const int ready = ::poll(&pfd, 1, timeout_ms < 0 ? -1 : remaining_ms(deadline));
    if (ready < 0) {
      if (errno == EINTR)
        continue;
      return std::nullopt;
    }
    if (ready == 0)
      return std::nullopt;

    char chunk[512];
    const ssize_t n = ::read(fd, chunk, sizeof(chunk));
    if (n <= 0)
      return std::nullopt;
    buffer.append(chunk, static_cast<size_t>(n));
  }
}

bool at_client::connect() {
  if (fd >= 0)
    return true;

  // O_NONBLOCK breaks poll() on this driver
  fd = ::open(device.c_str(), O_RDWR | O_NOCTTY | O_CLOEXEC);
  if (fd < 0)
    return false;

  // The periodic status reports are noisy, and they are not needed here
  command("AT^CURC=0", 1000);
  return true;
}

void at_client::disconnect() {
  if (fd >= 0) {
    command("AT^CURC=1", 1000);
    ::close(fd);
    fd = -1;
  }
}

bool at_client::write_line(const std::string &line) {
  if (fd < 0)
    return false;
  std::string data = line + "\r";
  size_t written = 0;
  while (written < data.size()) {
    const ssize_t n = ::write(fd, data.data() + written, data.size() - written);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      return false;
    }
    written += static_cast<size_t>(n);
  }
  return true;
}

std::optional<std::vector<std::string>> at_client::command(const std::string &command, const int timeout_ms) {
  error_line.clear();
  if (fd < 0)
    return std::nullopt;

  // The late reply to a command that timed out must not be mistaken for the reply to this one
  while (const auto line = read_line(0)) {
    if (on_unsolicited && (line->starts_with('^') || line->starts_with('+')))
      on_unsolicited(*line);
  }

  const auto deadline = steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  if (!write_line(command))
    return std::nullopt;
  if (getenv("AT_DEBUG"))
    fprintf(stderr, ">> %s\n", command.c_str());

  std::vector<std::string> response;
  while (const auto line = read_line(timeout_ms < 0 ? -1 : remaining_ms(deadline))) {
    if (getenv("AT_DEBUG"))
      fprintf(stderr, "at(%d): %s\n", timeout_ms, line->c_str());
    if (*line == "OK")
      return response;
    if (*line == "ERROR" || line->starts_with("+CME ERROR") || line->starts_with("+CMS ERROR")) {
      error_line = *line;
      return std::nullopt;
    }
    if (on_unsolicited && (line->starts_with('^') || line->starts_with('+')))
      on_unsolicited(*line);
    response.push_back(*line);
  }
  return std::nullopt;
}

} // namespace ui
