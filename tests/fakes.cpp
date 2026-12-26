#include "fakes.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <thread>
#include <unistd.h>

namespace fakes {

std::shared_ptr<modem> current_modem;
int modem_speedup = 1;
int sleep_speedup = 10;
bool slow_reads = false;
bool unprivileged = false;

static void write_lines(const int fd, const std::vector<std::string> &lines) {
  std::string data;
  for (const std::string &line : lines)
    data += line + "\r\n";
  (void) ::send(fd, data.data(), data.size(), MSG_NOSIGNAL); // the client may be gone
}

int modem::open(std::shared_ptr<modem> modem) {
  int fds[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0)
    return -1;
  {
    std::scoped_lock lock(modem->mutex);
    modem->ports.push_back(fds[1]);
    modem->opened++;
  }
  std::thread([modem = std::move(modem), fd = fds[1]] { modem->serve(fd); }).detach();
  return fds[0];
}

void modem::serve(const int fd) {
  std::string buffer;
  char chunk[512];
  for (ssize_t n; (n = ::recv(fd, chunk, sizeof(chunk), 0)) > 0;) {
    buffer.append(chunk, static_cast<size_t>(n));
    for (size_t end; (end = buffer.find('\r')) != std::string::npos; buffer.erase(0, end + 1)) {
      const std::string command = buffer.substr(0, end);
      std::scoped_lock lock(mutex);
      answer_t answer{ { "OK" } };
      if (!command.starts_with("AT^CURC=")) {
        received.push_back(command);
        answer = muted ? std::nullopt : handle(command);
        // The end-to-end tests read this
        fprintf(stderr, "[modem] %s\t%s\n", command.c_str(), answer && !answer->empty() ? answer->back().c_str() : "");
      } else if (muted) {
        answer = std::nullopt;
      }
      if (answer)
        write_lines(fd, *answer);
    }
  }
  std::scoped_lock lock(mutex);
  std::erase(ports, fd);
  ::close(fd);
}

void modem::send(const std::vector<std::string> &lines) const {
  std::scoped_lock lock(mutex);
  for (const int fd : ports)
    write_lines(fd, lines);
}

std::vector<std::string> modem::commands() const {
  std::scoped_lock lock(mutex);
  return received;
}

size_t modem::open_ports() const {
  std::scoped_lock lock(mutex);
  return ports.size();
}

size_t modem::opened_ports() const {
  std::scoped_lock lock(mutex);
  return opened;
}

} // namespace fakes

// ------------------------------------------------------------
// libc functions
// ------------------------------------------------------------

#define FAKE extern "C" __attribute__((visibility("default")))
#define REAL(fn) reinterpret_cast<decltype(&fn)>(dlsym(RTLD_NEXT, #fn))

#define OPEN_WRAPPER(name)                                             \
  FAKE int name(const char *path, int flags, ...) {                    \
    va_list args;                                                      \
    va_start(args, flags);                                             \
    const mode_t mode = va_arg(args, mode_t);                          \
    va_end(args);                                                      \
    if (strncmp(path, "/dev/appvcom", 12) == 0) {                      \
      if (fakes::current_modem)                                        \
        return fakes::modem::open(fakes::current_modem);               \
      errno = ENOENT;                                                  \
      return -1;                                                       \
    }                                                                  \
    static const auto real = REAL(name);                               \
    return real(path, flags, mode);                                    \
  }
OPEN_WRAPPER(open)
OPEN_WRAPPER(open64)

FAKE int poll(pollfd *fds, const nfds_t count, int timeout) {
  static const auto real = REAL(poll);
  // Only the AT client polls a single Unix socket for a limited time
  int domain = 0;
  socklen_t size = sizeof(domain);
  if (fakes::modem_speedup > 1 && count == 1 && timeout > 0 &&
      getsockopt(fds[0].fd, SOL_SOCKET, SO_DOMAIN, &domain, &size) == 0 && domain == AF_UNIX)
    timeout = std::max(timeout / fakes::modem_speedup, 1);
  return real(fds, count, timeout);
}

FAKE ssize_t read(const int fd, void *buffer, const size_t size) {
  static const auto real = REAL(read);
  if (fakes::slow_reads) {
    constexpr timespec DELAY{ 0, 500000 };
    nanosleep(&DELAY, nullptr);
  }
  return real(fd, buffer, size);
}

FAKE int usleep(const useconds_t us) {
  static const auto real = REAL(usleep);
  return real(us / static_cast<useconds_t>(fakes::sleep_speedup));
}

FAKE unsigned sleep(const unsigned seconds) {
  usleep(seconds * 1000000);
  return 0;
}

static thread_local bool thread_is_root = false;

FAKE int kill(const pid_t pid, const int signal) noexcept {
  static const auto real = REAL(kill);
  if (fakes::unprivileged && !thread_is_root) {
    errno = EPERM;
    return -1;
  }
  return real(pid, signal);
}

FAKE long syscall(const long number, ...) noexcept {
  static const auto real = REAL(syscall);
  va_list list;
  va_start(list, number);
  long args[6];
  for (long &arg : args)
    arg = va_arg(list, long);
  va_end(list);
  // The raw system call only affects the calling thread
  if (number == SYS_setresuid && fakes::unprivileged) {
    thread_is_root = args[1] == 0;
    return 0;
  }
  return real(number, args[0], args[1], args[2], args[3], args[4], args[5]);
}
