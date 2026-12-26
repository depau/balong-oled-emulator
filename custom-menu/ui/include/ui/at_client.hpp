#pragma once

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ui {

/**
 * A client for the modem's AT command ports, i.e. /dev/appvcom1.
 *
 * Only one thread at a time may use it. Commands that run for a long time should be issued from a
 * `ui::background_tasks` worker, and their results posted back to the UI thread.
 *
 * The port doesn't tell spontaneous lines (such as ^STIN and the periodic status reports) apart from the reply to a
 * command. The lines that arrive while a command is waiting for its final result are part of its response, and those
 * that start with ^ or + are also passed to `on_unsolicited`.
 */
class at_client {
  std::string device;
  int fd = -1;
  std::string buffer;
  std::string error_line;
  std::function<void(const std::string &)> on_unsolicited;

public:
  /**
   * Take the next line from the buffer, reading from the port if needed.
   *
   * @param timeout_ms Total time to wait for a line, -1 to wait forever
   * @return The line, or nullopt on timeout or when the port is closed
   */
  std::optional<std::string> read_line(int timeout_ms);

  explicit at_client(std::string device = "/dev/appvcom1") : device(std::move(device)) {}
  ~at_client() { disconnect(); }

  at_client(const at_client &) = delete;
  at_client &operator=(const at_client &) = delete;

  /**
   * Set the function that receives the lines that may be spontaneous.
   */
  void set_unsolicited_handler(std::function<void(const std::string &)> &&handler) {
    on_unsolicited = std::move(handler);
  }

  [[nodiscard]] bool is_connected() const { return fd >= 0; }

  /**
   * Open the port and quiet the periodic status reports. Idempotent.
   *
   * @return true on success
   */
  bool connect();

  /**
   * Restore the periodic status reports, if the port is open, and close it.
   */
  void disconnect();

  /**
   * Run a command and wait for its final result (OK, ERROR, +CME ERROR or +CMS ERROR).
   *
   * @param command The command, without the trailing carriage return
   * @param timeout_ms Time to wait for the final result, -1 to wait forever
   * @return The lines between the command and the final result, or nullopt on failure or timeout
   */
  std::optional<std::vector<std::string>> command(const std::string &command, int timeout_ms = 10000);

  /**
   * The error line that ended the last command, i.e. "+CME ERROR: 100". Empty if it succeeded, or if no final result
   * was received.
   */
  [[nodiscard]] const std::string &last_error() const { return error_line; }

  /**
   * Write a raw line, without waiting for a response.
   *
   * @return true on success
   */
  bool write_line(const std::string &line);
};

} // namespace ui
