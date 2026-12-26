#include <cassert>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <string>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "ui/subprocess.hpp"

using subprocess::process;

std::optional<int> process::run(const std::vector<std::string> &argv, const bool capture_stdout) {
  assert(!argv.empty() && !argv[0].empty());
  assert(pid <= 0 && "Process is already running");

  captured_stdout.clear();
  exit_code = std::nullopt;

  // Build argv for execvp. Allocating memory after the fork is not safe in a multi-threaded process.
  std::vector<char *> cargv;
  cargv.reserve(argv.size() + 1);
  for (const std::string &arg : argv)
    cargv.push_back(const_cast<char *>(arg.c_str()));
  cargv.push_back(nullptr);

  const int devnull = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
  if (devnull < 0)
    return errno;
  int stdout_pipe[2] = { -1, -1 };
  if (capture_stdout && ::pipe2(stdout_pipe, O_CLOEXEC) != 0) {
    const int error = errno;
    ::close(devnull);
    return error;
  }

  const pid_t child = ::fork();
  if (child == 0) {
    // Have a separate process group, so that we can also kill the children of shell scripts
    (void) ::setpgid(0, 0);

    if (::dup2(devnull, STDIN_FILENO) < 0 || (capture_stdout && ::dup2(stdout_pipe[1], STDOUT_FILENO) < 0))
      _exit(127);

    // The oled process runs as an unprivileged user, but the custom menu makes sure that it can get root back.
    // Scripts expect to be root. This has no effect in the emulator.
    (void) !::setgid(0);
    (void) !::setuid(0);

    ::execvp(cargv[0], cargv.data());
    _exit(127);
  }
  const int fork_error = errno;

  ::close(devnull);
  if (capture_stdout)
    ::close(stdout_pipe[1]);
  if (child < 0) {
    if (capture_stdout)
      ::close(stdout_pipe[0]);
    return fork_error;
  }

  (void) ::setpgid(child, child); // also here, whoever comes first
  if (capture_stdout)
    (void) ::fcntl(stdout_pipe[0], F_SETFL, O_NONBLOCK);
  stdout_fd = stdout_pipe[0];
  pid = child;
  return std::nullopt;
}

void process::read_stdout() {
  // Enough to empty a full pipe (64 kB), without getting stuck on a process that never stops writing
  char buf[4096];
  for (int i = 0; i < 16; ++i) {
    const ssize_t n = ::read(stdout_fd, buf, sizeof(buf));
    if (n <= 0)
      return;
    captured_stdout.append(buf, static_cast<size_t>(n));
  }
}

bool process::is_alive() {
  if (pid <= 0)
    return false;

  int status = 0;
  pid_t result;
  do {
    result = ::waitpid(pid, &status, WNOHANG);
  } while (result < 0 && errno == EINTR);

  // Don't wait for EOF after the exit: background children may keep the pipe open for much longer
  if (stdout_fd >= 0)
    read_stdout();
  if (result == 0)
    return true;

  if (result < 0)
    exit_code = 255; // something else in the process has already reaped it
  else
    exit_code = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
  pid = -1;
  if (stdout_fd >= 0)
    ::close(std::exchange(stdout_fd, -1));
  return false;
}

bool process::send_signal(const int signal) const {
  if (::kill(-pid, signal) == 0)
    return true;
  if (errno != EPERM)
    return false;

  // The process is root, but we aren't. The raw system call only affects the current thread: use a temporary one, since
  // going back to the unprivileged user would drop its capabilities.
  bool sent = false;
  std::thread([&] {
#ifdef __NR_setresuid32
    syscall(__NR_setresuid32, 0, 0, 0);
#else
    syscall(__NR_setresuid, 0, 0, 0);
#endif
    sent = ::kill(-pid, signal) == 0;
  }).join();
  return sent;
}

void process::terminate() {
  if (is_alive())
    (void) send_signal(SIGTERM);
}

void process::kill() {
  if (!is_alive() || !send_signal(SIGKILL))
    return;
  while (is_alive())
    ::usleep(10 * 1000);
}
