#pragma once

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

#include "hooked_functions.h"
#include "hooks.h"
#include "timer.h"

static constexpr size_t FRAMEBUFFER_COUNT = 2;

class Display {
  SDL_Window *window;
  SDL_Renderer *renderer;
  SDL_Texture *texture;
  TTF_Font *font;

  void timer_thread_loop();
  std::atomic_bool running = true;
  mutable std::mutex timers_mutex;
  std::vector<timer> timers;
  std::thread timer_thread; // must be initialized after the fields that it uses

  uint8_t brightness = 255;
  mutable std::mutex fb_mutex;
  std::array<std::vector<uint32_t>, FRAMEBUFFER_COUNT> framebuffers;
  size_t current_framebuffer = 0;
  std::atomic_bool repaint_pending = false;

  SDL_Keycode button_down = SDLK_UNKNOWN;
  std::chrono::steady_clock::time_point button_down_time;

  int lcd_height = LCD_HEIGHT;

  void handle_keyevent(const SDL_Event &event);
  void repaint_if_pending() const;
  void on_quit();

public:
  Display();
  ~Display();

  void reset_display();
  void set_brightness(uint8_t value);
  void paint_bw1bit(const std::span<uint16_t> &buf);
  void paint_bgr565(const std::span<uint16_t> &buf);
  void paint_rgb888(const std::span<uint32_t> &buf);

  void set_short_screen_mode(const bool enabled);
  bool is_short_screen_mode() const { return lcd_height == LCD_HEIGHT / 2; }

  uint32_t schedule(timer::callback_t &&callback, uint32_t interval_ms, bool repeat, void *userptr = nullptr);
  bool cancel(uint32_t timer_id);
  bool cancel_all();

  void dispatch_button(int button_id);

  void loop();
  void run_forever();
};
