#pragma once

#include <cassert>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "apps/app_api.hpp"
#include "screens/menu_screen.hpp"
#include "ui/screens/iscreen.hpp"

namespace ui {
class ui_session {
  display_controller_api *controller_api;
  std::vector<std::unique_ptr<screens::iscreen>> screen_stack;
  // Screens are usually removed by their own callbacks: keep them alive until those return
  std::vector<std::unique_ptr<screens::iscreen>> removed_screens;
  uint32_t tick_timer_id = 0;
  int fps = 0;
  bool entered = false;

  /** Keep the timer running at the rate requested by the top screen. It is only scheduled while fps > 0. */
  void ensure_tick_timer() {
    assert(controller_api != nullptr && "Controller API is null");
    // A key press or a tick may have just left the app: don't keep drawing over the next one
    if (!entered)
      return;
    const int new_fps = needs_ticks_per_second();
    if (new_fps == fps)
      return;

    stop_tick_timer();
    if (new_fps == 0)
      return;

    fps = new_fps;
    tick_timer_id = controller_api->schedule_timer(1000 / fps, true, [this] {
      removed_screens.clear();
      if (!screen_stack.empty())
        screen_stack.back()->tick(*controller_api, std::chrono::steady_clock::now());
      ensure_tick_timer();
    });
  }

  void stop_tick_timer() {
    if (fps > 0)
      controller_api->cancel_timer(tick_timer_id);
    fps = 0;
  }

public:
  ui_session() : controller_api(nullptr) {}
  explicit ui_session(display_controller_api &controller_api) : controller_api(&controller_api) {}

  // Forbid copying
  ui_session &operator=(const ui_session &) = delete;
  ui_session(const ui_session &) = delete;

  // Allow moving
  ui_session &operator=(ui_session &&) = default;
  ui_session(ui_session &&) = default;

  /**
   * Must be called when entering the UI session.
   */
  void on_enter() {
    entered = true;
    render();
    ensure_tick_timer();
  }

  /**
   * Must be called when leaving the UI session.
   */
  void on_leave() {
    assert(controller_api != nullptr && "Controller API is null");
    entered = false;
    stop_tick_timer();
  }

  /**
   * Handle a keypress event by forwarding it to the top screen in the stack.
   *
   * @param button The button that was pressed
   */
  void handle_keypress(const int button) {
    assert(controller_api != nullptr && "Controller API is null");
    removed_screens.clear();
    if (!screen_stack.empty()) {
      screen_stack.back()->handle_keypress(*controller_api, button);
    }
    ensure_tick_timer();
  }

  /**
   * Render the top screen in the stack.
   */
  void render() const {
    assert(controller_api != nullptr && "Controller API is null");
    if (!screen_stack.empty()) {
      screen_stack.back()->render(*controller_api);
    } else {
      controller_api->goto_main_menu();
    }
  }

  /**
   * Push a new screen onto the stack
   *
   * @param screen The pushed screen
   */
  template<typename T>
  T &push_screen_norender(std::unique_ptr<T> screen) {
    static_assert(sdk19compat::derived_from<T, screens::iscreen> == true);
    screen_stack.push_back(std::move(screen));
    return *static_cast<T *>(screen_stack.back().get());
  }

  /**
   * Push a new screen onto the stack and render it.
   *
   * @param screen The pushed screen
   */
  template<typename T>
  T &push_screen(std::unique_ptr<T> screen) {
    T &result = push_screen_norender(std::move(screen));
    render();
    ensure_tick_timer();
    return result;
  }

  /**
   * Replace the top screen in the stack with a new screen
   *
   * @param screen The replaced screen
   */
  template<typename T>
  T &replace_screen_norender(std::unique_ptr<T> screen) {
    static_assert(sdk19compat::derived_from<T, screens::iscreen> == true);
    pop_screen_norender();
    return push_screen_norender(std::move(screen));
  }

  /**
   * Replace the top screen in the stack with a new screen and render it.
   *
   * @param screen The replaced screen
   */
  template<typename T>
  T &replace_screen(std::unique_ptr<T> screen) {
    T &result = replace_screen_norender(std::move(screen));
    render();
    ensure_tick_timer();
    return result;
  }

  /**
   * Pop the top screen from the stack.
   */
  void pop_screen_norender() {
    if (!screen_stack.empty()) {
      removed_screens.push_back(std::move(screen_stack.back()));
      screen_stack.pop_back();
    }
  }

  /**
   * Pop the top screen from the stack and render the new top screen.
   * The last screen is not removed: return to the main menu instead, and show it again the next time.
   */
  void pop_screen() {
    if (screen_stack.size() <= 1)
      return controller_api->goto_main_menu();
    pop_screen_norender();
    render();
    ensure_tick_timer();
  }

  /**
   * Get a reference to the top screen in the stack.
   *
   * @return An optional reference to the top screen. Returns std::nullopt if the stack is empty.
   */
  std::optional<std::reference_wrapper<screens::iscreen>> get_top_screen() const {
    if (!screen_stack.empty()) {
      return *screen_stack.back();
    }
    return std::nullopt;
  }

  /**
   * Get the number of ticks per second needed by the top screen in the stack.
   *
   * @return The number of ticks per second needed. Returns 0 if the stack is empty.
   */
  [[nodiscard]] int needs_ticks_per_second() const {
    if (!screen_stack.empty()) {
      return screen_stack.back()->needs_ticks_per_second();
    }
    return 0;
  }
};
} // namespace ui
