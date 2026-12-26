#pragma once

#include <functional>
#include <string>

#include "iaction.hpp"
#include "symbols.h"

namespace ui::actions {

/**
 * A radio button action that is part of a group of mutually exclusive options.
 */
class radio final : public iaction {
public:
  /**
   * Callback type for when a different radio button is selected. It receives the key of the radio button.
   */
  using on_select_fn_t = std::function<void(const std::string &key)>;

  /**
   * The state shared by a group of radio buttons. It must remain in place while they are in use.
   */
  class group {
    friend class radio;
    size_t selected_index;
    size_t size = 0;
    on_select_fn_t on_select;

  public:
    /**
     * @param initial_index The index of the selected radio button, in creation order
     * @param on_select Called after another radio button is selected
     */
    explicit group(const size_t initial_index, on_select_fn_t &&on_select) :
      selected_index(initial_index), on_select(std::move(on_select)) {}

    group(const group &) = delete;
    group &operator=(const group &) = delete;
  };

private:
  std::string text;
  mutable std::string cached_text;
  std::string key;
  bool enabled;
  group &radio_group;
  size_t index;

public:
  explicit radio(const std::string &text, const std::string &key, group &radio_group, const bool enabled = true) :
    text(text), key(key), enabled(enabled), radio_group(radio_group), index(radio_group.size++) {}

  const std::string &get_text() const override {
    cached_text = (is_checked() ? GLYPH_RADIO_BUTTON_CHECKED " " : GLYPH_RADIO_BUTTON_UNCHECKED " ") + text;
    return cached_text;
  }

  bool is_selectable() const override { return true; }

  bool is_enabled() const override { return enabled; }

  bool is_checked() const { return radio_group.selected_index == index; }

  void select() override {
    if (is_checked())
      return;
    radio_group.selected_index = index;
    if (radio_group.on_select)
      radio_group.on_select(key);
  }
};

} // namespace ui::actions
