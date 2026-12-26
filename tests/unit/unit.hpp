#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "apps/app_api.hpp"
#include "clay_fb_renderer.hpp"
#include "fakes.hpp"
#include "frame.hpp"
#include "hooked_functions.h"
#include "modems.hpp"

// ------------------------------------------------------------
// Tests
// ------------------------------------------------------------

struct test_registration {
  test_registration(const char *name, void (*function)());
};

/**
 * Define a test. Those named issue<N>_* are regression tests, see README.md.
 *
 * The classes of the tests must be in an anonymous namespace. Otherwise, they may replace those with the same name in
 * the apps, that are loaded in the same process.
 */
#define TEST(group, name)                                                             \
  static void group##_##name();                                                       \
  static const test_registration group##_##name##_registration{ #group "/" #name, group##_##name }; \
  static void group##_##name()

/** Fail the test, unless the condition is true */
void check(bool condition, const std::string &message);

std::string to_text(const std::string &value);
std::string to_text(const std::vector<std::string> &values);
template<typename T>
  requires std::is_arithmetic_v<T>
std::string to_text(const T value) {
  return std::to_string(value);
}

template<typename Actual, typename Expected>
void check_equal(const Actual &actual, const Expected &expected, const std::string &what) {
  const Actual converted(expected);
  check(actual == converted, what + ": expected " + to_text(converted) + ", got " + to_text(actual));
}

/** Wait for something that happens on another thread, or in another process */
void wait_until(const std::function<bool()> &condition, const std::string &what);

/** Write a file in the working directory of the test, returning its path */
std::string write_file(const std::string &name, const std::string &content, bool executable = true);
std::string read_file(const std::string &path);

/** Whether a process that isn't our child has ended */
bool is_gone(int pid);

/**
 * Check that the processes that wrote their PIDs to a file have ended, or that they do so soon. They are killed anyway.
 */
void check_killed(const std::string &pid_file, size_t count, const std::function<void()> &while_waiting = {});

template<typename Modem>
std::shared_ptr<Modem> use_modem() {
  auto modem = std::make_shared<Modem>();
  fakes::current_modem = modem;
  return modem;
}

// ------------------------------------------------------------
// Display controller
// ------------------------------------------------------------

/**
 * Stands for the display controller: runs a single app, or no app at all to test the UI library.
 *
 * The timers use a virtual clock, that only moves in advance() and wait().
 */
class fake_controller : public display_controller_api {
  struct timer {
    uint32_t id;
    std::function<void()> callback;
    uint32_t interval;
    bool repeat;
    uint64_t due;
    bool cancelled = false;
  };

  std::list<timer> timers;
  uint32_t next_timer_id = 1;
  uint64_t now = 0;

  std::map<std::string, std::pair<app_loader_callback_fn_t, void *>> loaders;
  std::unique_ptr<uint8_t[]> clay_memory;

public:
  const bool small;
  const font_registry_t fonts;
  std::array<uint16_t, 128 * 128> framebuffer{};

  /** What's on the screen. It isn't cleared when the app is closed. */
  frame screen;
  size_t frames = 0;

  app_descriptor descriptor{};
  void *app = nullptr;
  bool active = false;
  std::string fatal_message;

  explicit fake_controller(bool small = false);
  ~fake_controller();

  // Apps

  /** Load a native app, i.e. "hello_world" */
  void load(const std::string &name);
  /** Load a script, through the native app that supports it. Returns false if it's refused. */
  bool load_script(const std::string &binding,
                   const std::string &file_name,
                   const std::string &content,
                   bool executable = true);
  void enter();
  void leave();

  // Time and input

  void advance(uint32_t ms);
  size_t active_timers() const;
  /** Let the time pass until the condition is met */
  void wait(const std::function<bool()> &condition, const std::string &what);
  void wait_text(const std::string &text);
  void wait_selected(const std::string &text);
  void wait_closed();
  void press(int button);
  /** Press Menu until the given entry is active, then press Power */
  void select(const std::string &entry);
  /** Go through the whole menu, returning the entries that can be active */
  std::vector<std::string> walk();
  /** Go through the whole menu, returning all the text that was visible at some point */
  std::string read_all();

  // Implementation of the API

  void render(const Clay_RenderCommandArray &commands);
  void close_with_error(const std::string &message);
  uint32_t schedule(uint32_t time, bool repeat, std::function<void()> &&callback);
  uint32_t cancel(uint32_t id);
  void register_loader(const std::string &extension, app_loader_callback_fn_t loader, void *userptr) {
    loaders[extension] = { loader, userptr };
  }
};
