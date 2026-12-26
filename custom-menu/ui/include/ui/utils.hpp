#pragma once

#include <string>

#include "apps/app_api.hpp"
#include "clay.hpp"
#include "symbols.h"
#include "ui/ui_theme.hpp"

#define ROOT_ELEMENT_SIZING(_ctrl)                                      \
  { CLAY_SIZING_FIXED(static_cast<float>((_ctrl)->get_screen_width())), \
    CLAY_SIZING_FIXED(static_cast<float>((_ctrl)->get_screen_height())) }

#define ROOT_ELEMENT(_ctrl, _dir) \
  CLAY(CLAY_ID("Root"), {                          \
      .layout = {                                  \
        .sizing = ROOT_ELEMENT_SIZING(_ctrl),      \
        .padding = { ROOT_PADDING, ROOT_PADDING, ROOT_PADDING_VERTICAL, ROOT_PADDING_VERTICAL }, \
        .childGap = ROOT_PADDING,                  \
        .layoutDirection = _dir,                   \
    },                                             \
    .backgroundColor = ui::theme::COLOR_SURFACE,   \
  })

/**
 * Build the configuration for some text. Clay keeps a pointer to it until the end of the layout.
 */
inline Clay_TextElementConfig ui_text_config(const display_controller_api &controller_api,
                                             const int size = ui::theme::FONT_SIZE_TEXT,
                                             const Clay_Color color = ui::theme::COLOR_TEXT,
                                             const Clay_TextAlignment alignment = CLAY_TEXT_ALIGN_LEFT) {
  return {
    .textColor = color,
    .fontId = controller_api.get_font(ui::theme::FONT_NAME_TEXT, size).value_or(0),
    .fontSize = static_cast<uint16_t>(size),
    .textAlignment = alignment,
  };
}

inline void ui_add_header(app_api_t controller_api,
                          const std::string &title,
                          Clay_TextElementConfig *textCfg,
                          const bool can_scroll_up,
                          const bool can_scroll_down) {
  const float text_height = controller_api->clay_measure_text(title, textCfg).height;
  const auto caret_size = controller_api->clay_measure_text(GLYPH_CARET_UP, textCfg);
  const float caret_width = caret_size.width - 2;

  const auto line = [&](const Clay_ElementId id, const float min_width, const float left, const float right) {
    CLAY(id, {
      .layout = {
        .sizing = { CLAY_SIZING_GROW(min_width), CLAY_SIZING_FIXED(text_height) },
        .padding = { static_cast<uint16_t>(left), static_cast<uint16_t>(right), static_cast<uint16_t>(text_height / 2), 0 },
      },
    }) {
      CLAY_AUTO_ID({
        .layout = { .sizing = { CLAY_SIZING_GROW(), CLAY_SIZING_FIXED(1) } },
        .backgroundColor = ui::theme::COLOR_TEXT,
      }) {}
    }
  };
  const auto caret = [&](const Clay_ElementId id, const Clay_String glyph, const float y) {
    CLAY(id, {
      .layout = { .sizing = { CLAY_SIZING_FIXED(caret_width), CLAY_SIZING_FIXED(caret_size.height) } },
      .floating = {
        .offset = { .x = 0, .y = y },
        .attachPoints = { .element = CLAY_ATTACH_POINT_RIGHT_TOP, .parent = CLAY_ATTACH_POINT_RIGHT_TOP },
        .attachTo = CLAY_ATTACH_TO_PARENT,
      },
    }) {
      CLAY_TEXT(glyph, textCfg);
    }
  };

  // Long titles wrap, but they are cut after a few lines to leave some room for the content
  CLAY(CLAY_ID("Header"), {
    .layout = {
      .sizing = { CLAY_SIZING_GROW(), CLAY_SIZING_FIT(0, text_height * HEADER_MAX_LINES + 2) },
      .padding = { .left = 2, .right = 2, .bottom = 2 },
      .layoutDirection = CLAY_LEFT_TO_RIGHT,
    },
    .clip = { .vertical = true },
  }) {
    line(CLAY_ID("HeaderLeftLine"), 0, 0, 4);
    CLAY_TEXT(to_clay_string(title), textCfg);
    // The room for the carets is always reserved, so that scrolling never changes how the title wraps
    line(CLAY_ID("HeaderRightLine"), 4 + caret_width, 4, can_scroll_up || can_scroll_down ? caret_width : 0);

    if (can_scroll_up)
      caret(CLAY_ID("CaretUp"), CLAY_STRING(GLYPH_CARET_UP), 2 - caret_size.height / 5);
    if (can_scroll_down)
      caret(CLAY_ID("CaretDown"), CLAY_STRING(GLYPH_CARET_DOWN), 2 + caret_size.height / 5);
  }
}

inline void ui_add_footer(Clay_TextElementConfig *textCfg, const bool can_press_menu, const bool can_press_power) {
  CLAY(CLAY_ID("Footer"), {
    .layout = {
      .sizing = { CLAY_SIZING_GROW(), CLAY_SIZING_FIT() },
      .padding = { .top = ROOT_PADDING },
      .childGap = 4,
      .childAlignment = {
        .x = CLAY_ALIGN_X_CENTER,
        .y = CLAY_ALIGN_Y_CENTER,
      },
      .layoutDirection = CLAY_LEFT_TO_RIGHT,
    },
    .border = {
      .color = ui::theme::COLOR_TEXT,
      .width = { .top = 1 },
    }
  }) {
    if (can_press_menu) {
      CLAY_TEXT(CLAY_STRING_CONST(GLYPH_MENU " Next"), textCfg);
    }
    if (can_press_power) {
      CLAY_TEXT(CLAY_STRING_CONST(GLYPH_POWER_BUTTON " Select"), textCfg);
    }
  }
}
