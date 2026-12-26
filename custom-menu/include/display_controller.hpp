#pragma once
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "apps/app_api.hpp"
#include "clay_fb_renderer.hpp"
#include "fonts/poppins_12.hpp"
#include "fonts/poppins_8.hpp"
#include "hooked_functions.h"

class display_controller : public display_controller_api {
  friend class main_menu_app;

  using app_loader_desc_t = std::pair<app_loader_callback_fn_t, void *>;

  struct loaded_app {
    app_descriptor descriptor;
    void *userptr;
    size_t folder = 0; // index of the menu that lists it
  };

  struct timer {
    uint32_t id;
    std::function<void()> callback;
    std::chrono::milliseconds interval;
    bool repeat;
    std::chrono::steady_clock::time_point due;
    bool cancelled = false; // removed at the next heartbeat, since it may be running
  };

  static constexpr std::chrono::milliseconds WAKE_STATE_TIMEOUTS[] = {
    std::chrono::milliseconds(0'000), // WAKE_STATE_SLEEP
    std::chrono::milliseconds(6'000), // WAKE_STATE_DIMMED
    std::chrono::milliseconds(12'000) // WAKE_STATE_FULL
  };

  uint32_t (*timer_create_ex)(uint32_t, uint32_t, void (*)(void *), void *);
  static inline uint32_t (*timer_delete_ex)(uint32_t) = nullptr;
  uint32_t (*get_msgQ_id)(uint32_t);
  uint32_t (*msgQex_send)(uint32_t, uint32_t *, uint32_t, uint32_t);

  uint16_t secret_screen_buf[LCD_WIDTH * LCD_HEIGHT]{};
  lcd_screen secret_screen{ .sx = 1,
                            .height = 128,
                            .sy = 1,
                            .width = 128,
                            .buf_len = LCD_WIDTH * LCD_HEIGHT * sizeof(uint16_t),
                            .buf = secret_screen_buf };
  font_registry_t font_registry{ &fonts::Poppins_12, &fonts::Poppins_8 };

  std::size_t clay_arena_size = Clay_MinMemorySize();
  std::unique_ptr<void, decltype(&std::free)> clay_arena_memory{ std::malloc(clay_arena_size), std::free };
  Clay_Arena arena = Clay_CreateArenaWithCapacityAndMemory(clay_arena_size, clay_arena_memory.get());

  // ReSharper disable once CppPassValueParameterByConstReference
  Clay_ErrorHandler errHandler = { [](const Clay_ErrorData error_data) {
                                    fprintf(stderr, "clay error: ");
                                    fwrite(error_data.errorText.chars, 1, error_data.errorText.length, stderr);
                                    fputc('\n', stderr);
                                  },
                                   nullptr };

  // The first one is the main menu
  std::vector<loaded_app> apps{};
  std::map<std::string, app_loader_desc_t> app_loaders{};
  std::optional<size_t> active_app_index = std::nullopt;

  std::optional<std::string> app_error_message = std::nullopt;

  static constexpr uint32_t FRAME_FPS = 30;
  static constexpr uint32_t FRAME_INTERVAL_MS = 1000 / FRAME_FPS;

  // Serializes everything that touches apps, Clay or the timers. Key presses arrive on the notify thread, while the
  // heartbeat runs on the OSA timer thread.
  std::recursive_mutex ui_mutex;
  std::list<timer> active_timers{};
  uint32_t next_timer_id = 1;
  std::optional<uint32_t> heartbeat_timer_id;

  bool is_small_screen_mode = false;
  bool is_active = false;

  wake_state_t current_wake_state = WAKE_STATE_FULL;
  std::chrono::steady_clock::time_point next_wake_state_due{};

  // Private methods
  static std::vector<std::string> get_app_lookup_paths();

  void load_apps();

  void set_active_app(std::optional<size_t> app_index);

  [[nodiscard]] bool is_menu_active() const;

  void redraw_active_app();

  void on_heartbeat_timer();

  void send_msg(uint32_t msg_type) const;

  void bump_wake_state();

  static void heartbeat_timer_callback(void *userptr);

  static void cancel_heartbeat_timer_callback(void *userptr);

  void manage_heartbeat_timer(bool enable);

public:
  display_controller();
  ~display_controller();

  // Forbid copying
  display_controller &operator=(const display_controller &) = delete;
  display_controller(const display_controller &) = delete;

  // Forbid moving
  display_controller &operator=(display_controller &&) = delete;
  display_controller(display_controller &&) = delete;

  // ReSharper disable once CppMemberFunctionMayBeStatic
  // NOLINTNEXTLINE(*-convert-member-functions-to-static)
  [[nodiscard]] uint8_t width() const { return LCD_WIDTH; }
  [[nodiscard]] uint8_t height() const { return is_small_screen_mode ? LCD_HEIGHT / 2 : LCD_HEIGHT; }
  [[nodiscard]] bool active() const { return is_active; }
  [[nodiscard]] bool is_own_screen(const lcd_screen *screen) const { return screen == &secret_screen; }
  [[nodiscard]] bool is_small_screen() const { return is_small_screen_mode; }

  [[nodiscard]] Clay_Dimensions measure_text(const Clay_StringSlice &text, const Clay_TextElementConfig &config) const;

  void clay_render(const Clay_RenderCommandArray &cmds);

  void draw_frame(const std::span<const uint16_t> buf) {
    const size_t max_size = secret_screen.buf_len / sizeof(uint16_t);
    std::copy_n(buf.begin(), std::min(buf.size(), max_size), secret_screen_buf);
    lcd_refresh_screen(&secret_screen);
  }

  [[nodiscard]] std::optional<uint16_t> get_font(const std::string &fontName, int fontSize) const;

  void set_active(bool active);

  void switch_to_small_screen_mode();

  void on_keypress(int button);

  void
  register_app_loader(const std::string &file_extension, app_loader_callback_fn_t loader_fn, void *userptr = nullptr) {
    app_loaders[file_extension] = { loader_fn, userptr };
  }

  void goto_main_menu();

  void fatal_error(const char *message, bool unload_app);

  uint32_t schedule_timer(std::function<void()> &&callback, uint32_t interval_ms, bool repeat = false);

  uint32_t cancel_timer(uint32_t timer_id);
};
