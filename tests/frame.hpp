#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "clay.hpp"

/**
 * What can be read on the screen, extracted from the commands that draw a frame.
 */
struct frame {
  struct line {
    std::string text;
    float y;
  };

  /** Without those that are scrolled out of view, even if only in part */
  std::vector<line> lines;
  /** All the visible text, on a single line. The icons are removed, except in `raw`. */
  std::string text;
  std::string raw;
  /** The active menu entry. Empty if there isn't any. */
  std::string selected;
  float selected_y = -1;
  bool selected_is_gray = false;

  frame() = default;

  explicit frame(const Clay_RenderCommandArray &commands) {
    struct text_box {
      Clay_BoundingBox box;
      std::string text;
    };
    std::vector<text_box> texts;
    std::vector<Clay_BoundingBox> clips;
    const Clay_RenderCommand *border = nullptr;

    for (int32_t i = 0; i < commands.length; i++) {
      const Clay_RenderCommand &command = commands.internalArray[i];
      const Clay_BoundingBox &box = command.boundingBox;
      switch (command.commandType) {
      case CLAY_RENDER_COMMAND_TYPE_TEXT: {
        const auto &content = command.renderData.text.stringContents;
        const std::string content_text(content.chars, static_cast<size_t>(content.length));
        texts.push_back({ box, content_text });
        if (std::all_of(clips.begin(), clips.end(), [&](const auto &clip) { return is_inside(box, clip); })) {
          lines.push_back({ clean(content_text), box.y });
          raw += content_text;
          append(text, content_text);
        }
        break;
      }
      case CLAY_RENDER_COMMAND_TYPE_BORDER: {
        // The line above the footer is also a border, but only on one side
        const auto &width = command.renderData.border.width;
        if (width.left && width.right && width.top && width.bottom)
          border = &command;
        break;
      }
      case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START:
        clips.push_back(box);
        break;
      case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END:
        if (!clips.empty())
          clips.pop_back();
        break;
      default:
        break;
      }
    }

    if (border) {
      for (const auto &[box, content] : texts) {
        if (is_inside(box, border->boundingBox))
          append(selected, content);
      }
      selected_y = border->boundingBox.y;
      selected_is_gray = border->renderData.border.color.r < 200;
    }
  }

  bool contains(const std::string &wanted) const { return text.find(wanted) != std::string::npos; }

private:
  static bool is_inside(const Clay_BoundingBox &inner, const Clay_BoundingBox &outer) {
    constexpr float TOLERANCE = 3.5f; // there is that much room above and below the letters
    return inner.y >= outer.y - TOLERANCE && inner.y + inner.height <= outer.y + outer.height + TOLERANCE;
  }

  /** Remove the icons, which are control characters, and the repeated spaces */
  static std::string clean(const std::string &dirty) {
    std::string result;
    for (const char c : dirty) {
      if (static_cast<unsigned char>(c) > ' ' && c != 0x7F)
        result += c;
      else if (!result.empty() && result.back() != ' ')
        result += ' ';
    }
    if (!result.empty() && result.back() == ' ')
      result.pop_back();
    return result;
  }

  static void append(std::string &target, const std::string &more) {
    const std::string cleaned = clean(more);
    if (!target.empty() && !cleaned.empty())
      target += ' ';
    target += cleaned;
  }
};
