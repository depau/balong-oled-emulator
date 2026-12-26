#pragma once

#include <optional>
#include <string>
#include <vector>

namespace stk {

/** One line of a ^STGI menu reply */
struct item {
  int index = 0;
  /** Info lines are displayed as plain text, not as buttons */
  bool is_label = false;
  std::string text;
};

/** A parsed ^STGI reply */
struct menu {
  std::string title;
  std::vector<item> items;
  /** The AT type number of the command the SIM last delivered */
  int type = 0;
};

/** A parsed ^STIN line */
struct notification {
  int type = 0;
  std::vector<int> args;

  /**
   * Parse a ^STIN line, i.e. "^STIN: 0, 0, 0".
   */
  static std::optional<notification> parse(const std::string &line);
};

/** The eSTKme applet uses item 255 as its own back entry (">X<"); selecting it lets the card navigate back. */
constexpr int ITEM_SIM_BACK = 255;

/**
 * Decode the text of a ^STGI item, which is a hex string. It may be plain bytes or UTF-16.
 */
std::string decode_text(const std::string &hex);

/**
 * Parse the lines of a ^STGI=0,0 reply into a menu.
 */
std::optional<menu> parse_menu(const std::vector<std::string> &lines);

/**
 * Convert a menu item number to the value the modem expects for the terminal response.
 */
std::string encode_text(const std::string &text);

} // namespace stk
