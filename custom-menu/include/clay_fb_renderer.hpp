#pragma once
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "clay.hpp"
#include "debug.h"
#include "image_descriptor.h"

#ifdef DEBUG_RENDER_COMMANDS
#define render_debugf(...) debugf(__VA_ARGS__)
#else
#define render_debugf(...) \
  do {                     \
  } while (0)
#endif

#define bswap16(x) __builtin_bswap16(x)

inline constexpr float BW_LUMINANCE_THRESHOLD = 0.4f;

// ------------------------------------------------------------
// Font types
// ------------------------------------------------------------

struct Glyph {
  std::uint16_t width;
  std::uint16_t height;
  std::int16_t bearingX;
  std::int16_t bearingY;
  std::uint16_t advance;
  std::uint32_t bitmapOffset; // offset into Font::bitmap (bytes)
};

/**
 * Pop the next UTF-8 code point from the string. Malformed bytes are returned as U+FFFD, one at a time.
 */
constexpr std::uint32_t next_codepoint(std::string_view &text) {
  const auto lead = static_cast<std::uint8_t>(text.front());
  text.remove_prefix(1);
  if (lead < 0x80)
    return lead;
  const std::size_t extra = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
  if (extra == 0 || text.size() < extra)
    return 0xFFFD;
  std::uint32_t codepoint = lead & (0x3F >> extra);
  for (std::size_t i = 0; i < extra; ++i) {
    const auto byte = static_cast<std::uint8_t>(text[i]);
    if ((byte & 0xC0) != 0x80)
      return 0xFFFD;
    codepoint = (codepoint << 6) | (byte & 0x3F);
  }
  text.remove_prefix(extra);
  return codepoint;
}

/**
 * Map a code point to its position in the glyph table, which follows Windows-1252.
 */
constexpr std::uint8_t glyph_index(const std::uint32_t codepoint) {
  if (codepoint < 0x80 || (codepoint >= 0xA0 && codepoint <= 0xFF))
    return static_cast<std::uint8_t>(codepoint);
  switch (codepoint) {
  case 0x20AC: // euro sign
    return 0x80;
  case 0x2026: // ellipsis
    return 0x85;
  case 0x2018:
    return 0x91;
  case 0x2019:
    return 0x92;
  case 0x201C:
    return 0x93;
  case 0x201D:
    return 0x94;
  case 0x2022: // bullet
    return 0x95;
  case 0x2013:
    return 0x96;
  case 0x2014:
    return 0x97;
  default:
    return '?';
  }
}

struct BitmapFont {
  const char *name;

  std::uint16_t size;
  std::int16_t ascent;
  std::int16_t descent; // negative
  std::int16_t lineGap;

  const Glyph *glyphs; // 256 entries, Windows-1252
  const std::uint8_t *bitmap; // 8bpp alpha

  [[nodiscard]] const Glyph &glyph(const std::uint32_t codepoint) const noexcept {
    return glyphs[glyph_index(codepoint)];
  }

  struct TextMetrics {
    std::int32_t width;
    std::int32_t height;
  };

  [[nodiscard]] TextMetrics measure(std::string_view text) const noexcept {
    std::int32_t lineWidth = 0;
    std::int32_t maxWidth = 0;
    std::int32_t lines = 1;

    const std::int32_t lineHeight = ascent - descent;

    while (!text.empty()) {
      const std::uint32_t ch = next_codepoint(text);
      if (ch == '\n') {
        maxWidth = std::max(maxWidth, lineWidth);
        lineWidth = 0;
        ++lines;
        continue;
      }
      const Glyph &g = glyph(ch);
      lineWidth += g.advance;
    }

    maxWidth = std::max(maxWidth, lineWidth);
    return TextMetrics{ maxWidth, lines * lineHeight + (lines - 1) * lineGap };
  }
};

using font_registry_t = std::vector<const BitmapFont *>;

// ------------------------------------------------------------
// Geometry / clip helpers
// ------------------------------------------------------------

struct IntRect {
  int x;
  int y;
  int w;
  int h;
};

constexpr IntRect bbox_to_int(const Clay_BoundingBox &bb) {
  const int x0 = static_cast<int>(bb.x + 0.5f);
  const int y0 = static_cast<int>(bb.y + 0.5f);
  const int w = static_cast<int>(bb.width + 0.5f);
  const int h = static_cast<int>(bb.height + 0.5f);
  return { x0, y0, w, h };
}

constexpr bool intersect(const IntRect &a, const IntRect &b, IntRect &out) {
  const int x0 = std::max(a.x, b.x);
  const int y0 = std::max(a.y, b.y);
  const int x1 = std::min(a.x + a.w, b.x + b.w);
  const int y1 = std::min(a.y + a.h, b.y + b.h);
  if (x0 >= x1 || y0 >= y1)
    return false;
  out = { x0, y0, x1 - x0, y1 - y0 };
  return true;
}

// ------------------------------------------------------------
// Color helpers (Clay_Color -> BGR565)
// ------------------------------------------------------------

constexpr std::uint8_t clamp_channel(const float c) {
  int v = static_cast<int>(c + 0.5f);
  v = std::clamp(v, 0, 255);
  return static_cast<std::uint8_t>(v);
}

// Despite the name, red is in the most significant bits
constexpr std::uint16_t pack_bgr565(const std::uint8_t r, const std::uint8_t g, const std::uint8_t b) {
  return static_cast<std::uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

constexpr std::uint16_t pack_bgr565(const Clay_Color &color) {
  return pack_bgr565(clamp_channel(color.r), clamp_channel(color.g), clamp_channel(color.b));
}

struct Rgb8 {
  std::uint8_t r;
  std::uint8_t g;
  std::uint8_t b;
};

constexpr Rgb8 unpack_bgr565(const std::uint16_t color) {
  const int r = color >> 11, g = (color >> 5) & 0x3F, b = color & 0x1F;
  return { static_cast<std::uint8_t>((r << 3) | (r >> 2)),
           static_cast<std::uint8_t>((g << 2) | (g >> 4)),
           static_cast<std::uint8_t>((b << 3) | (b >> 2)) };
}

// ------------------------------------------------------------
// CRTP base renderer. The derived classes provide kWidth, kHeight, getPixel, putPixel and fillPixel.
// ------------------------------------------------------------

template<typename Derived>
class ClayRendererBase {
protected:
  std::uint16_t *fb;
  const font_registry_t &fonts;

  Derived &self() noexcept { return static_cast<Derived &>(*this); }

public:
  ClayRendererBase(std::uint16_t *fb, const font_registry_t &fonts) noexcept : fb(fb), fonts(fonts) {}

  static constexpr uint8_t div255_round(const uint16_t x) {
    // x is in [0, 255*255]
    // Exact rounding division by 255:
    // (x + 128 + ((x + 128) >> 8)) >> 8
    const auto v = static_cast<uint16_t>(x + 128);
    return static_cast<uint8_t>((v + (v >> 8)) >> 8);
  }

  static constexpr uint8_t alphaBlend(const uint8_t src, const uint8_t dst, const uint8_t a) {
    const uint16_t x = static_cast<uint16_t>(src) * a + static_cast<uint16_t>(dst) * (255 - a);
    return div255_round(x);
  }

protected:
  void blendPixel(const int x, const int y, const std::uint16_t color, const std::uint8_t alpha) {
    if (alpha == 0)
      return;
    if (alpha == 255)
      return self().putPixel(x, y, color);

    const Rgb8 fg = unpack_bgr565(color);
    const Rgb8 bg = unpack_bgr565(self().getPixel(x, y));
    self().putPixel(
      x, y, pack_bgr565(alphaBlend(fg.r, bg.r, alpha), alphaBlend(fg.g, bg.g, alpha), alphaBlend(fg.b, bg.b, alpha)));
  }

  void fillRect(const IntRect &r, const IntRect &clip, const std::uint16_t color) {
    IntRect tmp;
    if (!intersect(r, clip, tmp))
      return;
    for (int y = tmp.y; y < tmp.y + tmp.h; ++y) {
      for (int x = tmp.x; x < tmp.x + tmp.w; ++x)
        self().fillPixel(x, y, color);
    }
  }

  void strokeBorder(const IntRect &r, const IntRect &clip, const Clay_BorderRenderData &border) {
    const std::uint16_t color = pack_bgr565(border.color);
    const int top = border.width.top, bottom = border.width.bottom, left = border.width.left, right = border.width.right;
    fillRect({ r.x, r.y, r.w, top }, clip, color);
    fillRect({ r.x, r.y + r.h - bottom, r.w, bottom }, clip, color);
    fillRect({ r.x, r.y, left, r.h }, clip, color);
    fillRect({ r.x + r.w - right, r.y, right, r.h }, clip, color);
  }

  void drawText(const IntRect &bb, const IntRect &clip, const Clay_TextRenderData &tdata) {
    if (tdata.fontId >= fonts.size()) {
      debugf("warning: requested fontId %u out of range (max %zu)\n", tdata.fontId, fonts.size() - 1);
      return;
    }
    const BitmapFont &font = *fonts[tdata.fontId];
    const std::uint16_t color = pack_bgr565(tdata.textColor);
    std::string_view text{ tdata.stringContents.chars, static_cast<std::size_t>(tdata.stringContents.length) };

    int cursorX = bb.x;
    int cursorY = bb.y + font.ascent; // baseline

    while (!text.empty()) {
      const std::uint32_t ch = next_codepoint(text);
      if (ch == '\n') {
        cursorX = bb.x;
        cursorY += font.ascent - font.descent + font.lineGap;
        continue;
      }

      const Glyph &g = font.glyph(ch);
      const IntRect glyphRect{ cursorX + g.bearingX, cursorY - g.bearingY, g.width, g.height };
      const std::uint8_t *alpha = font.bitmap + g.bitmapOffset;
      if (IntRect visible; intersect(glyphRect, clip, visible)) {
        for (int y = visible.y; y < visible.y + visible.h; ++y) {
          for (int x = visible.x; x < visible.x + visible.w; ++x)
            blendPixel(x, y, color, alpha[(y - glyphRect.y) * g.width + (x - glyphRect.x)]);
        }
      }
      cursorX += g.advance;
    }
  }

  void drawImage(const IntRect &bb, const IntRect &clip, const Clay_ImageRenderData &idata) {
    const auto *img = static_cast<const image_descriptor_t *>(idata.imageData);
    if (!img)
      return;
    assert(img->image_format == IMAGE_FORMAT_RAW);
    assert(img->pixel_format == PIXEL_FORMAT_RGBA8888);

    IntRect visible;
    if (!intersect({ bb.x, bb.y, std::min(bb.w, img->width), std::min(bb.h, img->height) }, clip, visible))
      return;
    for (int y = visible.y; y < visible.y + visible.h; ++y) {
      for (int x = visible.x; x < visible.x + visible.w; ++x) {
        const std::uint8_t *pixel = img->data + static_cast<std::size_t>((y - bb.y) * img->width + (x - bb.x)) * 4;
        blendPixel(x, y, pack_bgr565(pixel[0], pixel[1], pixel[2]), pixel[3]);
      }
    }
  }

public:
  void render(const Clay_RenderCommandArray &cmdArray) {
    // The clip areas are always within the screen
    std::vector<IntRect> clips{ { 0, 0, Derived::kWidth, Derived::kHeight } };

    for (int32_t i = 0; i < cmdArray.length; ++i) {
      const Clay_RenderCommand &cmd = cmdArray.internalArray[i];
      const IntRect bb = bbox_to_int(cmd.boundingBox);
      const IntRect clip = clips.back();
      render_debugf("render command: %*s type %d [%d, %d, %d, %d]\n",
                    static_cast<int>(clips.size()) * 2 - 2,
                    "",
                    cmd.commandType,
                    bb.x,
                    bb.y,
                    bb.w,
                    bb.h);

      switch (cmd.commandType) {
      case CLAY_RENDER_COMMAND_TYPE_RECTANGLE:
        fillRect(bb, clip, pack_bgr565(cmd.renderData.rectangle.backgroundColor));
        break;
      case CLAY_RENDER_COMMAND_TYPE_BORDER:
        strokeBorder(bb, clip, cmd.renderData.border);
        break;
      case CLAY_RENDER_COMMAND_TYPE_TEXT:
        render_debugf("  text: \"%.*s\"\n",
                      static_cast<int>(cmd.renderData.text.stringContents.length),
                      cmd.renderData.text.stringContents.chars);
        drawText(bb, clip, cmd.renderData.text);
        break;
      case CLAY_RENDER_COMMAND_TYPE_IMAGE:
        drawImage(bb, clip, cmd.renderData.image);
        break;
      case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START: {
        IntRect merged{ 0, 0, 0, 0 };
        intersect(clip, bb, merged);
        clips.push_back(merged);
        break;
      }
      case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END:
        if (clips.size() > 1)
          clips.pop_back();
        break;
      default:
        break;
      }
    }
  }
};

// ------------------------------------------------------------
// Concrete renderer: 128x128 BGR565
// ------------------------------------------------------------

class ClayBGR565Renderer : public ClayRendererBase<ClayBGR565Renderer> {
public:
  static constexpr int kWidth = 128;
  static constexpr int kHeight = 128;

  using ClayRendererBase::ClayRendererBase;

  std::uint16_t getPixel(const int x, const int y) const { return bswap16(fb[y * kWidth + x]); }

  void putPixel(const int x, const int y, const std::uint16_t color) const { fb[y * kWidth + x] = bswap16(color); }

  void fillPixel(const int x, const int y, const std::uint16_t color) const { putPixel(x, y, color); }

  void clear() const { std::fill_n(fb, kWidth * kHeight, 0); }
};

// ------------------------------------------------------------
// Concrete renderer: 128x64 1-bit mono in uint16_t[width*height/16]
// ------------------------------------------------------------

class ClayBW1Renderer : public ClayRendererBase<ClayBW1Renderer> {
  static constexpr float luminance(const std::uint16_t color) {
    const auto [r, g, b] = unpack_bgr565(color);
    return (0.2126f * r + 0.7152f * g + 0.0722f * b) / 255.0f;
  }

  void setPixel(const int x, const int y, const bool on) const {
    std::uint16_t &word = fb[(y * kWidth + x) / 16];
    const std::uint16_t mask = bswap16(static_cast<std::uint16_t>(0x8000u >> (x % 16)));
    if (on)
      word |= mask;
    else
      word &= static_cast<std::uint16_t>(~mask);
  }

public:
  static constexpr int kWidth = 128;
  static constexpr int kHeight = 64;

  using ClayRendererBase::ClayRendererBase;

  std::uint16_t getPixel(const int x, const int y) const {
    return (bswap16(fb[(y * kWidth + x) / 16]) >> (15 - x % 16)) & 1u ? 0xFFFF : 0;
  }

  void putPixel(const int x, const int y, const std::uint16_t color) const {
    setPixel(x, y, luminance(color) > BW_LUMINANCE_THRESHOLD);
  }

  /** Gray areas and borders are dithered, so that they can be told apart from white ones. */
  void fillPixel(const int x, const int y, const std::uint16_t color) const {
    const float value = luminance(color);
    setPixel(x, y, value > 0.75f || (value > 0.25f && (x + y) % 2 == 0));
  }

  void clear() const { std::fill_n(fb, kWidth * kHeight / 16, 0); }
};
