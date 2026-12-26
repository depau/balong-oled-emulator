#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <mutex>
#include <pthread.h>
#include <span>
#include <sstream>
#include <vector>

#include "debug.h"
#include "display.h"
#include "hooked_functions.h"
#include "hooks.h"
#include "sdl_utils.h"

using namespace std::chrono;
using namespace std::chrono_literals;

constexpr int FPS = 60;
constexpr int FRAME_TIME_MS = 1000 / FPS;

constexpr auto HOLD_TIME = 500ms;
constexpr auto LONG_HOLD_TIME = 1s;

constexpr SDL_Keycode KEY_POWER = SDLK_RETURN;
constexpr SDL_Keycode KEY_MENU = SDLK_SPACE;

Display::Display(const bool headless) : timer_thread([&] { timer_thread_loop(); }) {
  if (headless) {
    reset_display();
    return;
  }

  window = SDL_CreateWindow("Balong OLED Emulator",
                            SDL_WINDOWPOS_UNDEFINED,
                            SDL_WINDOWPOS_UNDEFINED,
                            LCD_WIDTH * 2,
                            LCD_HEIGHT * 2,
                            SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);

  if (!window) {
    std::cerr << "Could not create window: " << SDL_GetError() << '\n';
    abort();
  }

  renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
  if (!renderer) {
    std::cerr << "Could not create renderer: " << SDL_GetError() << '\n';
    abort();
  }

  texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_STREAMING, LCD_WIDTH, LCD_HEIGHT);
  if (!texture) {
    std::cerr << "Could not create texture: " << SDL_GetError() << '\n';
    abort();
  }

  const std::string font_path = find_sans_serif_font_path();
  font = TTF_OpenFont(font_path.c_str(), 18);
  if (!font) {
    std::cerr << "Could not load font: " << TTF_GetError() << '\n';
    abort();
  }

  reset_display();
}

Display::~Display() {
  on_quit();
  if (!window)
    return;
  TTF_CloseFont(font);
  SDL_DestroyTexture(texture);
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
}

void Display::reset_display() {
  std::vector<uint32_t> rgb888_buffer(LCD_WIDTH * LCD_HEIGHT);

  fill_gradient(rgb888_buffer, LCD_WIDTH, LCD_HEIGHT);
  draw_text(rgb888_buffer, LCD_WIDTH, LCD_HEIGHT, is_short_screen_mode() ? "128x64 OLED" : "128x128 LCD", font);

  paint_rgb888(std::move(rgb888_buffer));
}

void Display::paint_bw1bit(const std::span<uint16_t> &buf) {
  // Center the drawn image into the larger buffer
  std::vector<uint32_t> rgb888_buffer(LCD_WIDTH * LCD_HEIGHT);
  fill_gradient(rgb888_buffer, LCD_WIDTH, LCD_HEIGHT);
  const std::vector<uint32_t> image = convert_bw1bit_to_rgb888(buf);
  std::copy(image.begin(), image.end(), rgb888_buffer.begin() + (LCD_HEIGHT - lcd_height) / 2 * LCD_WIDTH);
  paint_rgb888(std::move(rgb888_buffer));
}

void Display::paint_bgr565(const std::span<uint16_t> &buf) {
  paint_rgb888(convert_bgr565_to_rgb888(buf));
}

void Display::paint_rgb888(std::vector<uint32_t> &&buf) {
  std::scoped_lock lock(fb_mutex);
  framebuffer = std::move(buf);
  repaint_pending = true;
}

void Display::set_short_screen_mode(const bool enabled) {
  if (enabled)
    lcd_height = LCD_HEIGHT / 2;
  else
    lcd_height = LCD_HEIGHT;

  // Call lcd_refresh_screen() (hooked) to notify the hijack lib
  size_t fb_size = LCD_WIDTH * lcd_height;
  if (enabled)
    fb_size /= 8;
  else
    fb_size *= sizeof(uint16_t);

  std::vector<uint16_t> fb(fb_size / sizeof(uint16_t));

  const lcd_screen notification_screen{
    .sx = 0,
    .height = static_cast<uint32_t>(lcd_height),
    .sy = 0,
    .width = LCD_WIDTH,
    .buf_len = static_cast<uint32_t>(fb_size),
    .buf = fb.data(),
  };

  lcd_refresh_screen(&notification_screen);

  // Schedule reset to clear out the black screen
  schedule([this] { reset_display(); }, FRAME_TIME_MS, false);
}

void Display::set_brightness(const uint8_t value) {
  if (brightness != value) {
    brightness = value;
    repaint_pending = true;
  }
}

uint32_t Display::schedule(timer::callback_t &&callback, const uint32_t interval_ms, const bool repeat) {
  std::scoped_lock lock(timers_mutex);
  const uint32_t timer_id = timers.emplace_back(std::move(callback), interval_ms, repeat).get_id();
  std::push_heap(timers.begin(), timers.end(), timer::compare_deadlines_reverse);
  timer_debugf("emulator: scheduling timer: timer_id=%u, interval_ms=%u, repeat=%d\n",
               timer_id,
               interval_ms,
               repeat);
  timer_debugf("emulator: new front timer: timer_id=%u, size=%zu\n", timers.front().get_id(), timers.size());
  return timer_id;
}

bool Display::cancel(const uint32_t timer_id) {
  std::scoped_lock lock(timers_mutex);
  timer_debugf("emulator: cancelling timer: timer_id=%u, size=%zu\n", timer_id, timers.size());
  for (auto it = timers.begin(); it != timers.end(); ++it) {
    if (it->get_id() == timer_id) {
      timers.erase(it);
      std::make_heap(timers.begin(), timers.end(), timer::compare_deadlines_reverse);
      return true;
    }
  }
  return false;
}

void Display::dispatch_button(const int button_id) {
  std::vector<uint32_t> rgb888_buf(LCD_WIDTH * LCD_HEIGHT);

  std::string text;
  switch (button_id) {
  case BUTTON_POWER:
    text = "POWER";
    break;
  case BUTTON_LONGPOWER:
    text = "POWER HOLD";
    break;
  case BUTTON_LONGLONGPOWER:
    text = "POWER OFF";
    break;
  case BUTTON_MENU:
    text = "MENU";
    break;
  case BUTTON_LONGMENU:
    text = "MENU HOLD";
    break;
  default:
    text = "???";
  }

  set_brightness(255);
  fill_gradient(rgb888_buf, LCD_WIDTH, LCD_HEIGHT);
  draw_text(rgb888_buf, LCD_WIDTH, LCD_HEIGHT, text, font);

  paint_rgb888(std::move(rgb888_buf));
}

void Display::timer_thread_loop() {
  debugf("emulator: timer thread started\n");
  pthread_setname_np(pthread_self(), "oled_timer");
  while (running) {
    {
      std::unique_lock lock(timers_mutex);

      while (!timers.empty() && timers.front().is_expired()) {
        // Copy it, since updating the heap moves the timers around, and the callback may add or remove some
        const timer to_run = timers.front();
        timer_debugf("emulator: timer expired: timer_id=%u, size=%zu\n", to_run.get_id(), timers.size());

        std::pop_heap(timers.begin(), timers.end(), timer::compare_deadlines_reverse);
        if (to_run.should_repeat()) {
          timers.back().reset();
          std::push_heap(timers.begin(), timers.end(), timer::compare_deadlines_reverse);
        } else {
          timers.pop_back();
        }

        lock.unlock();
        to_run.run();
        lock.lock();
      }
    }

    if (!running)
      return;

    std::this_thread::sleep_for(FRAME_TIME_MS / 2 * 1ms);
  }
}

void Display::handle_keyevent(const SDL_Event &event) {
  if (event.type == SDL_KEYDOWN) {
    if (event.key.keysym.sym >= SDLK_1 && event.key.keysym.sym <= SDLK_9) {
      const int num = event.key.keysym.sym - SDLK_0;
      SDL_SetWindowSize(window, LCD_WIDTH * num, LCD_HEIGHT * num);
      return;
    }
  }

  const auto keycode = event.key.keysym.sym;

  if (keycode != KEY_POWER && keycode != KEY_MENU)
    return;

  if (event.type == SDL_KEYDOWN) {
    if (button_down == SDLK_UNKNOWN) {
      std::cout << "Key down: " << SDL_GetKeyName(keycode) << std::endl;
      button_down = event.key.keysym.sym;
      button_down_time = steady_clock::now();
    }

  } else if (event.type == SDL_KEYUP) {
    if (keycode == button_down) {
      std::cout << "Key up: " << SDL_GetKeyName(keycode) << std::endl;
      const auto hold_time = duration_cast<milliseconds>(steady_clock::now() - button_down_time);

      if (hold_time >= LONG_HOLD_TIME && button_down == KEY_POWER) {
        call_notify_handler(SUBSYSTEM_GPIO, BUTTON_LONGLONGPOWER);

      } else if (hold_time >= HOLD_TIME) {
        if (button_down == KEY_POWER) {
          call_notify_handler(SUBSYSTEM_GPIO, BUTTON_LONGPOWER);
        } else {
          call_notify_handler(SUBSYSTEM_GPIO, BUTTON_LONGMENU);
        }

      } else {
        if (button_down == KEY_POWER) {
          call_notify_handler(SUBSYSTEM_GPIO, BUTTON_POWER);
        } else {
          call_notify_handler(SUBSYSTEM_GPIO, BUTTON_MENU);
        }
      }

      button_down = SDLK_UNKNOWN;
    }
  }
}

void Display::repaint_if_pending() {
  if (!repaint_pending.exchange(false))
    return;

  const std::vector<uint32_t> fb = get_visible_framebuffer();
  SDL_UpdateTexture(texture, nullptr, fb.data(), LCD_WIDTH * static_cast<int>(sizeof(uint32_t)));
}

std::vector<uint32_t> Display::get_visible_framebuffer() {
  std::vector<uint32_t> fb;
  {
    std::scoped_lock lock(fb_mutex);
    fb = framebuffer;
  }
  if (brightness < 255) {
    dim_buffer(fb, brightness);
  }
  return fb;
}

bool Display::save_screenshot(const std::string &path) {
  std::ofstream file(path, std::ios::binary);
  file << "P6 " << LCD_WIDTH << ' ' << LCD_HEIGHT << " 255\n";
  for (const uint32_t pixel : get_visible_framebuffer())
    file << static_cast<char>(pixel >> 16) << static_cast<char>(pixel >> 8) << static_cast<char>(pixel);
  return file.good();
}

void Display::on_quit() {
  running = false;
  if (timer_thread.joinable())
    timer_thread.join();
}

void Display::loop() {
  SDL_Event event;
  // Only wait for the first event, so that a stream of them doesn't prevent repainting
  for (int pending = SDL_WaitEventTimeout(&event, FRAME_TIME_MS); pending; pending = SDL_PollEvent(&event)) {
    if (event.type == SDL_QUIT) {
      on_quit();
    } else if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
      handle_keyevent(event);
    }
  }
  repaint_if_pending();

  int window_width = 0;
  int window_height = 0;
  SDL_GetRendererOutputSize(renderer, &window_width, &window_height);

  constexpr float aspect_ratio = static_cast<float>(LCD_WIDTH) / static_cast<float>(LCD_HEIGHT);
  const float window_aspect_ratio = static_cast<float>(window_width) / static_cast<float>(window_height);

  SDL_Rect dest_rect{};
  if (window_aspect_ratio > aspect_ratio) {
    dest_rect.h = window_height;
    dest_rect.w = static_cast<int>(static_cast<float>(window_height) * aspect_ratio);
    dest_rect.y = 0;
    dest_rect.x = (window_width - dest_rect.w) / 2;
  } else {
    dest_rect.w = window_width;
    dest_rect.h = static_cast<int>(static_cast<float>(window_width) / aspect_ratio);
    dest_rect.x = 0;
    dest_rect.y = (window_height - dest_rect.h) / 2;
  }

  SDL_RenderClear(renderer);
  SDL_RenderCopy(renderer, texture, nullptr, &dest_rect);
  SDL_RenderPresent(renderer);
}

void Display::run_forever() {
  pthread_setname_np(pthread_self(), "oled_main");
  while (running) {
    loop();
  }
}

void Display::run_headless() {
  pthread_setname_np(pthread_self(), "oled_main");
  for (std::string line; std::getline(std::cin, line);) {
    std::istringstream stream(line);
    std::string command;
    stream >> command;

    if (command == "menu") {
      call_notify_handler(SUBSYSTEM_GPIO, BUTTON_MENU);
    } else if (command == "power") {
      call_notify_handler(SUBSYSTEM_GPIO, BUTTON_POWER);
    } else if (command == "hold-menu") {
      call_notify_handler(SUBSYSTEM_GPIO, BUTTON_LONGMENU);
    } else if (command == "hold-power") {
      call_notify_handler(SUBSYSTEM_GPIO, BUTTON_LONGPOWER);
    } else if (command == "sleep") {
      int duration_ms = 0;
      stream >> duration_ms;
      std::this_thread::sleep_for(duration_ms * 1ms);
    } else if (command == "screenshot") {
      std::string path;
      std::getline(stream >> std::ws, path);
      if (!save_screenshot(path))
        std::cerr << "Could not write " << path << '\n';
    } else if (command == "quit") {
      break;
    } else {
      std::cerr << "Unknown command: " << line << '\n';
    }

    // Other threads may be printing, too: write the whole line at once
    std::cout.flush();
    std::fputs("[headless] ok\n", stdout);
    std::fflush(stdout);
  }
  on_quit();
}
