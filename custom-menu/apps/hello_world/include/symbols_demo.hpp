#pragma once

#include "ui/ui_session.hpp"
#include "ui/utils.hpp"

/**
 * A custom screen that shows all the available symbols. Any key closes it.
 */
class symbols_demo final : public ui::screens::iscreen {
  ui::ui_session &session;

public:
  explicit symbols_demo(ui::ui_session &session) : session(session) {}

  void render(display_controller_api &controller_api) override {
    auto text_config = ui_text_config(controller_api);

    Clay_BeginLayout();
    ROOT_ELEMENT(&controller_api, CLAY_TOP_TO_BOTTOM) {
      CLAY(CLAY_ID("Symbols"), {
        .layout = {
          .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) },
          .padding = CLAY_PADDING_ALL(2),
        },
        .backgroundColor = { 40, 80, 160, 255 },
        .border = { .color = ui::theme::COLOR_TEXT, .width = CLAY_BORDER_OUTSIDE(1) },
      }) {
        // clang-format off
        CLAY_TEXT(CLAY_STRING(
          "pA" GLYPH_ARROW_BACK GLYPH_POWER_BUTTON GLYPH_MENU GLYPH_CARET_DOWN GLYPH_CARET_UP GLYPH_TOGGLE_ON "Dq "
          "pA" GLYPH_TOGGLE_OFF GLYPH_CHECKBOX_UNCHECKED GLYPH_CHECKBOX_CHECKED GLYPH_RADIO_BUTTON_UNCHECKED GLYPH_RADIO_BUTTON_CHECKED GLYPH_REFRESH "Dq"
        ), &text_config);
        // clang-format on
      }
    }
    controller_api.clay_render(Clay_EndLayout());
  }

  void handle_keypress(display_controller_api &, int) override { session.pop_screen(); }
};
