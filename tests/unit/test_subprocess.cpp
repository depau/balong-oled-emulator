#include "unit.hpp"

#include <csignal>
#include <unistd.h>

#include "ui/subprocess.hpp"

using subprocess::process;

static int wait_exit(process &process) {
  wait_until([&] { return !process.is_alive(); }, "the process to end");
  return process.get_exit_code().value_or(-1);
}

static void run(process &process, const std::string &script) {
  check(!process.run({ "sh", "-c", script }).has_value(), "cannot run sh");
}

TEST(subprocess, output_and_exit_code) {
  process process;
  run(process, "echo hello; exit 3");
  check_equal(wait_exit(process), 3, "exit code");
  check_equal(process.take_stdout(), "hello\n", "output");
}

TEST(subprocess, missing_program) {
  process process;
  if (!process.run({ "/does/not/exist" }).has_value())
    check_equal(wait_exit(process), 127, "exit code");
}

TEST(subprocess, background_children_do_not_delay_the_end) {
  process process;
  run(process, "sleep 1000 & echo $! > pids");
  check_equal(wait_exit(process), 0, "exit code");
  kill(std::stoi(read_file("pids")), SIGKILL);
}

TEST(subprocess, issue9_kills_root_children) {
  fakes::unprivileged = true;
  {
    process process;
    // The whole process group must go, even if it ignores the polite request
    run(process, "trap '' TERM; sleep 1000 & echo $$ $! > pids.tmp; mv pids.tmp pids; wait");
    wait_until([] { return access("pids", F_OK) == 0; }, "the script to start");
    process.terminate();
    check(process.is_alive(), "the script should ignore SIGTERM");
  }
  check_killed("pids", 2);
}

TEST(subprocess, issue9_terminates_root_children) {
  fakes::unprivileged = true;
  process process;
  run(process, "echo $$ > pids.tmp; mv pids.tmp pids; exec sleep 1000");
  wait_until([] { return access("pids", F_OK) == 0; }, "the script to start");
  process.terminate();
  check_equal(wait_exit(process), 128 + SIGTERM, "exit code");
}

TEST(subprocess, issue10_endless_output_does_not_block) {
  process process;
  run(process, "exec yes");
  fakes::slow_reads = true;
  alarm(15); // rather than hanging until the runner gives up
  for (int i = 0; i < 20; i++) {
    check(process.is_alive(), "the script ended by itself"); // this must return, even if there is always more to read
    check(process.take_stdout().size() <= 64 * 1024, "too much output at once");
  }
}
