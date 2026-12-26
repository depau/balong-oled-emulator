/*
 * Web functions hook for Huawei portable LTE routers.
 * This hook allows to call web interface API functions from "the inside", without
 * authentication.
 * Both GET and POST requests are supported.
 *
 * You can call every /api/ handlers, e.g. for
 * GET http://192.168.8.1/api/wlan/station-information
 * call
 * ./client wlan station-information 1 1
 *
 * Used to get radio mode configuration (./client net net-mode 1 1),
 * toggle Wi-Fi Extender mode (./client wlan handover-setting 1 1) etc.
 */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

// UNIX socket name to listen/connect to
#if !defined(SOCK_NAME)
#error "You should define SOCK_NAME"
#endif

#define BUFSIZE 8192

static int open_socket(char *path) {
  struct sockaddr_un addr;
  int fd;
  if ((fd = socket(AF_UNIX, SOCK_STREAM, 0)) == -1) {
    perror("Can't open socket");
    exit(EXIT_FAILURE);
  }

  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  strcpy(addr.sun_path, path);

  if (connect(fd, (struct sockaddr *) &addr, sizeof(addr)) == -1) {
    perror("Can't connect");
    exit(EXIT_FAILURE);
  }

  return fd;
}

int main(int argc, char *argv[]) {
  int fd;
  ssize_t rsize;
  char buf[BUFSIZE];

  alarm(60);

  if (argc != 5) {
    puts("Need 4 arguments: <subsystemname> <funcname> <1 for get, 2 for post> <data>");
    exit(EXIT_FAILURE);
  }

  fd = open_socket(SOCK_NAME);
  dprintf(fd, "%s|%s|%s|%s\n", argv[1], argv[2], argv[3], argv[4]);
  // Responses are often larger than the buffer
  while ((rsize = read(fd, buf, sizeof(buf))) > 0)
    fwrite(buf, 1, rsize, stdout);
  close(fd);

  return 0;
}
