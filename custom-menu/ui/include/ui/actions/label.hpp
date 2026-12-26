#pragma once

#include <string>

#include "iaction.hpp"

namespace ui::actions {

/**
 * A label that displays non-interactive text.
 */
class label final : public iaction {
  std::string text = "Button";
  bool hoverable = true;

public:
  label() = default;
  explicit label(const std::string &text, const bool hoverable = true) : text(text), hoverable(hoverable) {}

  const std::string &get_text() const override { return text; }

  bool is_selectable() const override { return false; }

  bool is_hoverable() const override { return hoverable; }

  bool is_enabled() const override { return true; }
};

} // namespace ui::actions