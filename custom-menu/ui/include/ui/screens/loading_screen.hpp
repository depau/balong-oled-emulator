#pragma once

#include <chrono>
#include <functional>
#include <string>

#include "iscreen.hpp"
#include "ui/image.hpp"
#include "ui/utils.hpp"

namespace ui::screens {

class loading_screen final : public iscreen {
  std::function<void(int)> on_keypress;
  std::string text;
  size_t current_frame = 0;

  const image_descriptor_t &get_current_frame() const;

public:
  static constexpr int FRAMES = 18;
  static constexpr int FPS = FRAMES * 2;

  loading_screen() = default;

  /**
   * @param on_keypress Called with the pressed button, i.e. to cancel the operation. Without it, keys are ignored.
   * @param text The text shown next to the spinner
   */
  explicit loading_screen(std::function<void(int)> &&on_keypress, const std::string &text = "") :
    on_keypress(std::move(on_keypress)), text(text) {}

  /**
   * Set the text shown next to the spinner, effective at the next frame.
   */
  void set_text(const std::string &new_text) { text = new_text; }

  void render(display_controller_api &controller_api) override {
    auto text_config = ui_text_config(
      controller_api, theme::FONT_SIZE_TEXT, theme::COLOR_TEXT, CLAY_TEXT_ALIGN_CENTER);

    Clay_BeginLayout();
    CLAY(CLAY_ID("Root"), {
      .layout = {
        .sizing = ROOT_ELEMENT_SIZING(&controller_api),
        .padding = CLAY_PADDING_ALL(ROOT_PADDING),
        .childGap = ROOT_PADDING,
        .childAlignment = {
          .x = CLAY_ALIGN_X_CENTER,
          .y = CLAY_ALIGN_Y_CENTER,
        },
        // Small displays aren't tall enough for the text to be below the spinner
        .layoutDirection = controller_api.get_screen_height() > 64 ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT,
      },
      .backgroundColor = ui::theme::COLOR_SURFACE,
    }) {
      const image_descriptor_t &frame = get_current_frame();
      CLAY(CLAY_ID("LoadingSpinner"), {
        .layout = {
          .sizing = UI_CLAY_IMAGE_SIZING(frame),
        },
        .image = {
          .imageData = UI_CLAY_IMAGE_DATA(frame),
        }
      });
      if (!text.empty())
        CLAY_TEXT(to_clay_string(text), &text_config);
    }
    controller_api.clay_render(Clay_EndLayout());
  }

  [[nodiscard]] int needs_ticks_per_second() const override { return FPS; }

  void tick(display_controller_api &controller_api, std::chrono::steady_clock::time_point) override {
    current_frame = (current_frame + 1) % FRAMES;
    render(controller_api);
  }

  void handle_keypress(display_controller_api &, const int button) override {
    if (on_keypress) {
      on_keypress(button);
    }
  }
};
} // namespace ui::screens
