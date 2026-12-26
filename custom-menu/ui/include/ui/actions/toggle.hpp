#pragma once

#include <functional>
#include <string>

#include "iaction.hpp"
#include "symbols.h"

namespace ui::actions {

/**
 * An action with an on/off state, that is flipped when selected.
 */
class toggle final : public iaction {
public:
  using on_select_fn_t = std::function<void(bool)>;

  /**
   * The display mode of the toggle.
   */
  enum class display_mode {
    CHECKBOX,
    SWITCH,

    /** This is purely cosmetic and does not enforce radio button behavior */
    RADIO_BUTTON,
  };

private:
  std::string text;
  mutable std::string cached_text;
  bool enabled;
  bool checked;
  display_mode mode;
  on_select_fn_t on_select;

  const char *get_glyph() const {
    switch (mode) {
    case display_mode::SWITCH:
      return checked ? GLYPH_TOGGLE_ON " " : GLYPH_TOGGLE_OFF " ";
    case display_mode::RADIO_BUTTON:
      return checked ? GLYPH_RADIO_BUTTON_CHECKED " " : GLYPH_RADIO_BUTTON_UNCHECKED " ";
    default:
      return checked ? GLYPH_CHECKBOX_CHECKED " " : GLYPH_CHECKBOX_UNCHECKED " ";
    }
  }

public:
  explicit toggle(const std::string &text,
                  on_select_fn_t &&on_select,
                  const bool checked,
                  const display_mode mode = display_mode::CHECKBOX,
                  const bool enabled = true) :
    text(text), enabled(enabled), checked(checked), mode(mode), on_select(std::move(on_select)) {}

  const std::string &get_text() const override {
    cached_text = get_glyph() + text;
    return cached_text;
  }

  bool is_selectable() const override { return true; }

  bool is_enabled() const override { return enabled; }

  bool is_checked() const { return checked; }

  void select() override {
    checked = !checked;
    if (on_select)
      on_select(checked);
  }
};

} // namespace ui::actions
