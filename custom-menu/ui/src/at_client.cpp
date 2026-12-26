#include "ui/at_client.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

// Set AT_DEBUG=1 to log the exchanged lines on stderr
#include <poll.h>

namespace ui {

std::optional<std::string> at_client::read_line(const int timeout_ms) {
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
    const int remaining = timeout_ms < 0 ? -1 : timeout_ms;
    const int ready = ::poll(&pfd, 1, remaining);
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

  fd = ::open(device.c_str(), OPEN_FLAGS);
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
  if (fd < 0 || !write_line(command))
    return std::nullopt;
  if (getenv("AT_DEBUG"))
    fprintf(stderr, ">> %s\n", command.c_str());

  std::vector<std::string> response;
  while (const auto line = read_line(timeout_ms)) {
    if (getenv("AT_DEBUG"))
      fprintf(stderr, "at(%d): %s\n", timeout_ms, line->c_str());
    if (*line == "OK")
      return response;
    if (*line == "ERROR" || line->starts_with("+CME ERROR"))
      return std::nullopt;
    if (on_unsolicited && (line->starts_with('^') || line->starts_with('+')))
      on_unsolicited(*line);
    response.push_back(*line);
  }
  return std::nullopt;
}

} // namespace ui
