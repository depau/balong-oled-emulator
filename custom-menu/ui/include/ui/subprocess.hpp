#pragma once

#include <optional>
#include <string>
#include <sys/types.h>
#include <utility>
#include <vector>

namespace subprocess {

/**
 * A process that runs in the background, optionally capturing its output. It is killed on destruction.
 */
class process {
  pid_t pid = -1;
  int stdout_fd = -1;
  std::string captured_stdout;
  std::optional<int> exit_code;

  void read_stdout();

  /** Send a signal to the process and to all the processes in its group. */
  bool send_signal(int signal) const;

public:
  process() = default;
  ~process() { kill(); }

  process &operator=(const process &) = delete;
  process(const process &) = delete;

  process &operator=(process &&other) noexcept {
    std::swap(pid, other.pid);
    std::swap(stdout_fd, other.stdout_fd);
    std::swap(captured_stdout, other.captured_stdout);
    std::swap(exit_code, other.exit_code);
    return *this;
  }
  process(process &&other) noexcept { *this = std::move(other); }

  /**
   * Start the process as root, and run it in the background. Its stdin is /dev/null, and its stderr is inherited.
   *
   * @param argv Argument vector for the process (argv[0] is the program name)
   * @param capture_stdout Whether to capture stdout (if false, stdout is inherited from the parent)
   * @return nullopt on success, or the error code on failure
   */
  std::optional<int> run(const std::vector<std::string> &argv, bool capture_stdout = true);

  /**
   * Check if the process is still alive, and collect the output that is available so far.
   *
   * Call this or get_exit_code() periodically, since the process blocks when nobody reads its output.
   *
   * @return true if the process is still running, false if it has exited
   */
  bool is_alive();

  /**
   * Get the exit code of the process if it has exited. This includes calling `is_alive`.
   *
   * @return The exit code if the process has exited (128 + the signal number if it was killed), or nullopt if it is
   * still running
   */
  std::optional<int> get_exit_code() {
    if (!is_alive())
      return exit_code;
    return std::nullopt;
  }

  /**
   * Take the stdout output that was captured since the last call, even if the process is still running.
   */
  std::string take_stdout() { return std::exchange(captured_stdout, {}); }

  /**
   * Ask the process to exit, with SIGTERM.
   */
  void terminate();

  /**
   * Kill the process with SIGKILL, and wait for its end.
   */
  void kill();
};
} // namespace subprocess
