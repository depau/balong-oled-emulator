#pragma once

#include <string>

#include "iaction.hpp"

namespace ui::actions {

/**
 * A label that displays non-interactive text.
 */
class label final : public iaction {
  std::string text;
  bool hoverable;

public:
  explicit label(const std::string &text, const bool hoverable = true) : text(text), hoverable(hoverable) {}

  const std::string &get_text() const override { return text; }

  bool is_hoverable() const override { return hoverable; }
};

} // namespace ui::actions
