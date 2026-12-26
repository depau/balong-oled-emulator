#pragma once

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "clay.hpp"
#include "hooked_functions.h"
#include "ui/actions/button.hpp"
#include "ui/actions/iaction.hpp"
#include "ui/actions/page_break.hpp"
#include "ui/actions/radio.hpp"
#include "ui/actions/toggle.hpp"
#include "ui/screens/iscreen.hpp"
#include "ui/ui_theme.hpp"
#include "ui/utils.hpp"

namespace ui::screens {
class menu_screen final : public iscreen {
public:
  using on_navigate_back_fn_t = actions::button::on_select_fn_t;
  using actions_vector_t = std::vector<std::unique_ptr<actions::iaction>>;

private:
  actions_vector_t owned_actions;
  const actions_vector_t *actions;
  size_t active_entry = 0;
  const std::string title = "Menu";

  // Results of the measuring pass
  std::vector<float> entry_heights;
  float viewport_height = 0;

  // Scroll position within the active entry, for entries that are taller than the screen
  float entry_scroll = 0;
  bool entry_has_more = false;

  /**
   * Compute the scroll position that makes the active entry visible, sizing the page breaks so that they fill the
   * remaining part of the page.
   */
  float update_scroll() {
    float y = 0, page_top = 0, scroll = 0;
    for (size_t i = 0; i < entry_heights.size(); i++) {
      float &height = entry_heights[i];
      const bool is_page_break = is_a<actions::page_break>((*actions)[i].get());
      if (is_page_break)
        height = std::max(0.0f, viewport_height - (y - page_top));

      if (i == active_entry) {
        const float overflow = height - viewport_height;
        entry_scroll = std::clamp(entry_scroll, 0.0f, std::max(0.0f, overflow));
        entry_has_more = entry_scroll < overflow;
        if (overflow > 0)
          scroll = y + entry_scroll;
        else
          scroll = std::max(page_top, y + height - viewport_height);
      }

      y += height;
      if (is_page_break)
        page_top = y;
    }
    return scroll;
  }

  void layout(display_controller_api &controller_api,
              Clay_TextElementConfig &textCfg,
              Clay_TextElementConfig &activeTextCfg,
              Clay_TextElementConfig &disabledTextCfg,
              Clay_TextElementConfig &titleTextCfg,
              const Clay_BorderElementConfig &activeBorderCfg,
              const Clay_BorderElementConfig &disabledActiveBorderCfg,
              const float scroll = 0) const {
    ROOT_ELEMENT(&controller_api, CLAY_TOP_TO_BOTTOM) {
      if (controller_api.get_screen_height() > 64) {
        ui_add_header(&controller_api, title, &titleTextCfg, scroll > 0, entry_has_more || active_entry + 1 < actions->size());
      }

      CLAY(CLAY_ID("ScrollLayout"), {
        .layout = {
          .sizing = { CLAY_SIZING_GROW(), CLAY_SIZING_GROW() },
          .layoutDirection = CLAY_TOP_TO_BOTTOM,
        },
        .clip = {
          .horizontal = false,
          .vertical = true,
          .childOffset = { .x = 0, .y = -scroll }
        },
      }) {
        size_t index = 0;
        for (const auto &action : *actions) {
          Clay_ElementDeclaration element_config;
          Clay_TextElementConfig *text_config;

          if (index == active_entry && action->is_hoverable()) {
            element_config = {
              .layout = {
                .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) },
                .padding = CLAY_PADDING_ALL(MENUENTRY_PADDING),
              },
              .backgroundColor = (action->is_enabled() && action->is_selectable()) ? theme::COLOR_ACTIVE_BACKGROUND : theme::COLOR_DISABLED_ACTIVE_BACKGROUND,
              .clip = { .horizontal =  !action->is_multiline(), .vertical = false },
              .border = (action->is_enabled() && action->is_selectable()) ? activeBorderCfg : disabledActiveBorderCfg,
            };
            text_config = action->is_enabled() ? &activeTextCfg : &disabledTextCfg;
          } else {
            element_config ={
              .layout = {
                .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) },
                .padding = CLAY_PADDING_ALL(MENUENTRY_PADDING),
              },
              .backgroundColor = action->is_enabled() ? theme::COLOR_BACKGROUND : theme::COLOR_DISABLED_BACKGROUND,
              .clip = { .horizontal =  !action->is_multiline(), .vertical = false },
            };
            text_config = action->is_enabled() ? &textCfg : &disabledTextCfg;
          }

          if (is_a<actions::page_break>(&*action)) {
            const float height = index < entry_heights.size() ? entry_heights[index] : 0;
            element_config.layout.sizing.height = CLAY_SIZING_FIXED(height);
          }

          CLAY(CLAY_IDI("MenuEntry", static_cast<uint32_t>(index)), element_config) {
            CLAY_TEXT(to_clay_string(action->get_text()), text_config);
          }
          index++;
        }
      }

      if (controller_api.get_screen_height() > 64) {
        const actions::iaction &active_action = *(*actions)[active_entry];
        ui_add_footer(&titleTextCfg, true, active_action.is_selectable() && active_action.is_enabled());
      }
    }
  }

public:
  /**
   * Construct a new menu screen with the given list of options
   *
   * @param actions The menu entries to display
   * @param title The title of the menu
   */
  explicit menu_screen(const actions_vector_t &actions, const std::string &title = "Menu") :
    actions(&actions), title(title) {}

  /**
   * Construct a new menu screen that owns its options
   *
   * @param actions The menu entries to display
   * @param title The title of the menu
   */
  explicit menu_screen(actions_vector_t &&actions, const std::string &title = "Menu") :
    owned_actions(std::move(actions)), actions(&owned_actions), title(title) {}

  // The object may point to itself
  menu_screen(const menu_screen &) = delete;
  menu_screen &operator=(const menu_screen &) = delete;

  void render(display_controller_api &controller_api) override {
    auto textCfg = (Clay_TextElementConfig) {
      .textColor = ui::theme::COLOR_TEXT,
      .fontId = controller_api.get_font(theme::FONT_NAME_TEXT, theme::FONT_SIZE_TEXT).value_or(0),
      .fontSize = theme::FONT_SIZE_TEXT,
      .letterSpacing = 0,
      .lineHeight = 0,
      .wrapMode = CLAY_TEXT_WRAP_WORDS,
      .textAlignment = CLAY_TEXT_ALIGN_LEFT,
    };

    auto activeTextCfg = (Clay_TextElementConfig) {
      .textColor = ui::theme::COLOR_ACTIVE_TEXT,
      .fontId = controller_api.get_font(theme::FONT_NAME_TEXT, theme::FONT_SIZE_TEXT).value_or(0),
      .fontSize = theme::FONT_SIZE_TEXT,
      .letterSpacing = 0,
      .lineHeight = 0,
      .wrapMode = CLAY_TEXT_WRAP_WORDS,
      .textAlignment = CLAY_TEXT_ALIGN_LEFT,
    };

    auto disabledTextCfg = (Clay_TextElementConfig) {
      .textColor = ui::theme::COLOR_DISABLED_ACTIVE_TEXT,
      .fontId = controller_api.get_font(theme::FONT_NAME_TEXT, theme::FONT_SIZE_TEXT).value_or(0),
      .fontSize = theme::FONT_SIZE_TEXT,
      .letterSpacing = 0,
      .lineHeight = 0,
      .wrapMode = CLAY_TEXT_WRAP_WORDS,
      .textAlignment = CLAY_TEXT_ALIGN_LEFT,
    };

    auto titleTextCfg = (Clay_TextElementConfig) {
      .textColor = ui::theme::COLOR_TEXT,
      .fontId = controller_api.get_font(ui::theme::FONT_NAME_TEXT, ui::theme::FONT_SIZE_TEXT_SMALL).value_or(0),
      .fontSize = ui::theme::FONT_SIZE_TEXT_SMALL,
      .wrapMode = CLAY_TEXT_WRAP_WORDS,
      .textAlignment = CLAY_TEXT_ALIGN_CENTER,
    };

    auto activeBorderCfg = (Clay_BorderElementConfig) {
      .color = ui::theme::COLOR_ACTIVE_BORDER,
      .width = { theme::BORDER_ACTIVE_PX,
                 theme::BORDER_ACTIVE_PX,
                 theme::BORDER_ACTIVE_PX,
                 theme::BORDER_ACTIVE_PX,
                 0 },
    };

    auto disabledActiveBorderCfg = (Clay_BorderElementConfig) {
      .color = ui::theme::COLOR_DISABLED_ACTIVE_BORDER,
      .width = { theme::BORDER_DISABLED_ACTIVE_PX,
                 theme::BORDER_DISABLED_ACTIVE_PX,
                 theme::BORDER_DISABLED_ACTIVE_PX,
                 theme::BORDER_DISABLED_ACTIVE_PX,
                 0 },
    };

    // Lay out once to measure the entries. The measures are only available after the layout is complete.
    entry_heights.clear();
    Clay_BeginLayout();
    layout(controller_api,
           textCfg,
           activeTextCfg,
           disabledTextCfg,
           titleTextCfg,
           activeBorderCfg,
           disabledActiveBorderCfg);
    Clay_EndLayout();

    viewport_height = Clay_GetElementData(CLAY_ID("ScrollLayout")).boundingBox.height;
    for (size_t i = 0; i < actions->size(); i++)
      entry_heights.push_back(
        Clay_GetElementData(CLAY_IDI("MenuEntry", static_cast<uint32_t>(i))).boundingBox.height);
    const float scroll = update_scroll();

    // Now lay out again with the correct scroll position
    Clay_BeginLayout();
    layout(controller_api,
           textCfg,
           activeTextCfg,
           disabledTextCfg,
           titleTextCfg,
           activeBorderCfg,
           disabledActiveBorderCfg,
           scroll);
    controller_api.clay_render(Clay_EndLayout());
  }

  void handle_keypress(display_controller_api &controller_api, int button) override {
    switch (button) {
    case BUTTON_MENU: {
      if (entry_has_more) {
        // Page through the long entry before moving on, keeping some overlap
        entry_scroll += viewport_height * 0.75f;
        render(controller_api);
        break;
      }
      entry_scroll = 0;
      const auto original_entry = active_entry;
      do {
        active_entry = (active_entry + 1) % actions->size();
      } while (!actions->at(active_entry)->is_hoverable() && active_entry != original_entry);
      render(controller_api);
      break;
    }
    case BUTTON_POWER: {
      const auto &action = actions->at(active_entry);
      if (action->is_selectable() && action->is_enabled())
        action->select();
      break;
    }
    default:
      break;
    }
  }

  size_t get_active_entry() const { return active_entry; }

  void set_active_entry(const size_t entry_index) {
    assert(entry_index < actions->size());
    active_entry = entry_index;
    entry_scroll = 0;
  }
};
} // namespace ui::screens
