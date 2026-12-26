#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

/**
 * Replacements for some libc functions, so that the code under test talks to a fake modem and doesn't waste time
 * sleeping. They are linked into the unit tests, and into the library that is preloaded into the emulator.
 */
namespace fakes {

/** The lines sent by the modem, or nullopt to never answer */
using answer_t = std::optional<std::vector<std::string>>;

/**
 * A modem that answers AT commands. Its state survives closing the port, as in the real one.
 */
class modem {
  mutable std::mutex mutex;
  std::vector<int> ports; // our side of the open connections
  std::vector<std::string> received;
  size_t opened = 0;

  void serve(int fd);

protected:
  virtual answer_t handle(const std::string &command) = 0;

public:
  /** If true, nothing is answered */
  bool muted = false;

  virtual ~modem() = default;

  /** Open the port. The modem must be in a shared_ptr, that is kept until the port is closed. */
  static int open(std::shared_ptr<modem> modem);

  /** Send some lines spontaneously to all the open ports */
  void send(const std::vector<std::string> &lines) const;

  /** Read or change the state of the modem, while it's running */
  template<typename Function>
  auto locked(Function &&function) {
    std::scoped_lock lock(mutex);
    return function();
  }

  /** The received commands, except for AT^CURC, that at_client sends by itself */
  std::vector<std::string> commands() const;
  size_t open_ports() const;
  size_t opened_ports() const;
};

/** Behind /dev/appvcom*, which can't be opened without it */
extern std::shared_ptr<modem> current_modem;

/** Divides the time to wait for the modem */
extern int modem_speedup;

/** Divides sleep() and usleep() */
extern int sleep_speedup;

/** Makes read() slower than any writer, so that a pipe with an endless writer is never empty */
extern bool slow_reads;

/** Behave as on the device, where the child processes are root but this one isn't: kill() fails with EPERM */
extern bool unprivileged;

} // namespace fakes
