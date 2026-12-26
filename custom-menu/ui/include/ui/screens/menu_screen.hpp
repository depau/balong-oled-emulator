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

/**
 * A scrollable list of actions. There must be at least one, since the "Back" button is a regular action.
 */
class menu_screen final : public iscreen {
public:
  using actions_vector_t = std::vector<std::unique_ptr<actions::iaction>>;

private:
  actions_vector_t owned_actions;
  const actions_vector_t *actions;
  size_t active_entry = 0;
  const std::string title;

  // Results of the measuring pass
  std::vector<float> entry_heights;
  float viewport_height = 0;
  float content_height = 0;

  // Scroll position within the active entry, for entries that are taller than the screen
  float entry_scroll = 0;
  bool entry_has_more = false;

  void next_entry() {
    entry_scroll = 0;
    const size_t original_entry = active_entry;
    do {
      active_entry = (active_entry + 1) % actions->size();
    } while (!(*actions)[active_entry]->is_hoverable() && active_entry != original_entry);
  }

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
    content_height = std::max(y, scroll + viewport_height);
    return scroll;
  }

  /**
   * Displays without room for the header show the scroll position in the right margin.
   */
  void add_scroll_bar(const float scroll) const {
    const float bar_height = std::max(4.0f, viewport_height * viewport_height / content_height);
    const float position = scroll / (content_height - viewport_height);
    CLAY(CLAY_ID("ScrollBar"), {
      .layout = { .sizing = { CLAY_SIZING_FIXED(2), CLAY_SIZING_FIXED(bar_height) } },
      .backgroundColor = theme::COLOR_TEXT,
      .floating = {
        .offset = { .x = -1, .y = ROOT_PADDING_VERTICAL + position * (viewport_height - bar_height) },
        .attachPoints = { .element = CLAY_ATTACH_POINT_RIGHT_TOP, .parent = CLAY_ATTACH_POINT_RIGHT_TOP },
        .attachTo = CLAY_ATTACH_TO_PARENT,
      },
    }) {}
  }

public:
  /**
   * Construct a new menu screen with the given list of options
   *
   * @param actions The menu entries to display. They must outlive the screen.
   * @param title The title of the menu, only shown on displays with enough room
   */
  explicit menu_screen(const actions_vector_t &actions, const std::string &title = "Menu") :
    actions(&actions), title(title) {}

  /**
   * Construct a new menu screen that owns its options
   *
   * @param actions The menu entries to display
   * @param title The title of the menu, only shown on displays with enough room
   */
  explicit menu_screen(actions_vector_t &&actions, const std::string &title = "Menu") :
    owned_actions(std::move(actions)), actions(&owned_actions), title(title) {}

  // The object may point to itself
  menu_screen(const menu_screen &) = delete;
  menu_screen &operator=(const menu_screen &) = delete;

  void render(display_controller_api &controller_api) override {
    // The owner of the actions may have removed some of them
    if (active_entry >= actions->size())
      set_active_entry(0);
    if (!(*actions)[active_entry]->is_hoverable())
      next_entry();

    const bool has_header = controller_api.get_screen_height() > 64;
    auto text_config = ui_text_config(controller_api);
    auto disabled_text_config = ui_text_config(controller_api, theme::FONT_SIZE_TEXT, theme::COLOR_DISABLED_TEXT);
    auto title_text_config = ui_text_config(
      controller_api, theme::FONT_SIZE_TEXT_SMALL, theme::COLOR_TEXT, CLAY_TEXT_ALIGN_CENTER);

    const auto layout = [&](const float scroll) {
      const bool can_scroll_down = scroll + viewport_height < content_height;

      Clay_BeginLayout();
      ROOT_ELEMENT(&controller_api, CLAY_TOP_TO_BOTTOM) {
        if (has_header)
          ui_add_header(&controller_api, title, &title_text_config, scroll > 0, can_scroll_down);
        else if (scroll > 0 || can_scroll_down)
          add_scroll_bar(scroll);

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
          for (size_t i = 0; i < actions->size(); i++) {
            const actions::iaction &action = *(*actions)[i];
            Clay_ElementDeclaration element_config = {
              .layout = {
                .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) },
                .padding = CLAY_PADDING_ALL(MENUENTRY_PADDING),
              },
            };
            if (i == active_entry && action.is_hoverable()) {
              element_config.border = {
                .color = action.is_enabled() && action.is_selectable() ? theme::COLOR_ACTIVE_BORDER
                                                                       : theme::COLOR_DISABLED_ACTIVE_BORDER,
                .width = CLAY_BORDER_OUTSIDE(1),
              };
            }
            if (is_a<actions::page_break>(&action)) {
              element_config.layout.sizing.height = CLAY_SIZING_FIXED(i < entry_heights.size() ? entry_heights[i] : 0);
              element_config.layout.padding = {}; // it would be the minimum height
            }

            CLAY(CLAY_IDI("MenuEntry", static_cast<uint32_t>(i)), element_config) {
              CLAY_TEXT(to_clay_string(action.get_text()), action.is_enabled() ? &text_config : &disabled_text_config);
            }
          }
        }

        if (has_header) {
          const actions::iaction &action = *(*actions)[active_entry];
          ui_add_footer(&title_text_config,
                        actions->size() > 1 || entry_has_more,
                        action.is_selectable() && action.is_enabled());
        }
      }
      return Clay_EndLayout();
    };

    // Lay out once to measure the entries. The measures are only available after the layout is complete.
    entry_heights.clear();
    layout(0);
    viewport_height = Clay_GetElementData(CLAY_ID("ScrollLayout")).boundingBox.height;
    for (size_t i = 0; i < actions->size(); i++)
      entry_heights.push_back(
        Clay_GetElementData(CLAY_IDI("MenuEntry", static_cast<uint32_t>(i))).boundingBox.height);

    // Now lay out again with the correct scroll position
    controller_api.clay_render(layout(update_scroll()));
  }

  void handle_keypress(display_controller_api &controller_api, const int button) override {
    if (button == BUTTON_MENU) {
      // Page through the long entries before moving on, keeping some overlap
      if (entry_has_more)
        entry_scroll += viewport_height * 0.75f;
      else
        next_entry();
      render(controller_api);
    } else if (button == BUTTON_POWER) {
      const auto &action = actions->at(active_entry);
      if (action->is_selectable() && action->is_enabled())
        action->select();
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
