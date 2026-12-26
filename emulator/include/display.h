#pragma once

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "hooked_functions.h"
#include "hooks.h"
#include "timer.h"

class Display {
  // All null in headless mode
  SDL_Window *window = nullptr;
  SDL_Renderer *renderer = nullptr;
  SDL_Texture *texture = nullptr;
  TTF_Font *font = nullptr;

  void timer_thread_loop();
  std::atomic_bool running = true;
  std::mutex timers_mutex;
  std::vector<timer> timers;
  std::thread timer_thread; // must be initialized after the fields that it uses

  std::atomic_uint8_t brightness = 255;
  std::mutex fb_mutex;
  std::vector<uint32_t> framebuffer;
  std::atomic_bool repaint_pending = false;

  SDL_Keycode button_down = SDLK_UNKNOWN;
  std::chrono::steady_clock::time_point button_down_time;

  int lcd_height = LCD_HEIGHT;

  void handle_keyevent(const SDL_Event &event);
  void repaint_if_pending();
  void on_quit();
  std::vector<uint32_t> get_visible_framebuffer();
  bool save_screenshot(const std::string &path);

public:
  explicit Display(bool headless = false);
  ~Display();

  void reset_display();
  void set_brightness(uint8_t value);
  void paint_bw1bit(const std::span<uint16_t> &buf);
  void paint_bgr565(const std::span<uint16_t> &buf);
  void paint_rgb888(std::vector<uint32_t> &&buf);

  void set_short_screen_mode(bool enabled);
  bool is_short_screen_mode() const { return lcd_height == LCD_HEIGHT / 2; }

  uint32_t schedule(timer::callback_t &&callback, uint32_t interval_ms, bool repeat);
  bool cancel(uint32_t timer_id);

  void dispatch_button(int button_id);

  void loop();
  void run_forever();

  /**
   * Without a window, run the commands read from stdin, one per line, until it's closed:
   * - menu, power, hold-menu, hold-power: press a button
   * - sleep <ms>
   * - screenshot <path>: save the screen as a PPM image
   * - quit
   *
   * "[headless] ok" is printed after each one is complete.
   */
  void run_headless();
};
