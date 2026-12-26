#pragma once

#include "clay.hpp"

namespace ui::theme {

// Colors
constexpr Clay_Color COLOR_SURFACE = { 0, 0, 0, 255 };
constexpr Clay_Color COLOR_TEXT = { 255, 255, 255, 255 };
constexpr Clay_Color COLOR_DISABLED_TEXT = { 128, 128, 128, 255 };

// Border of the active entry. Monochrome displays show the disabled one as a dotted line.
constexpr Clay_Color COLOR_ACTIVE_BORDER = { 255, 255, 255, 255 };
constexpr Clay_Color COLOR_DISABLED_ACTIVE_BORDER = { 128, 128, 128, 255 };

// Dimensions
#define ROOT_PADDING 4
#define ROOT_PADDING_VERTICAL 3 // makes entries with 3 lines of text fit exactly on 128x64 displays
#define MENUENTRY_PADDING 2
#define HEADER_MAX_LINES 3

// Typography
constexpr auto FONT_NAME_TEXT = "Poppins";
constexpr int FONT_SIZE_TEXT = 12;
constexpr int FONT_SIZE_TEXT_SMALL = 8;

} // namespace ui::theme
