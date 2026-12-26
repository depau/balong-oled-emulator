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

// BGR565: 5 bits B, 6 bits G, 5 bits R
constexpr std::uint16_t pack_bgr565(const Clay_Color &color) {
  const std::uint8_t r = clamp_channel(color.r);
  const std::uint8_t g = clamp_channel(color.g);
  const std::uint8_t b = clamp_channel(color.b);

  const std::uint16_t b5 = static_cast<std::uint16_t>(b >> 3);
  const std::uint16_t g6 = static_cast<std::uint16_t>(g >> 2);
  const std::uint16_t r5 = static_cast<std::uint16_t>(r >> 3);

  return static_cast<std::uint16_t>((r5 << 11) | (g6 << 5) | (b5));
}

// ------------------------------------------------------------
// CRTP base renderer
// ------------------------------------------------------------

template<typename Derived>
class ClayRendererBase {
protected:
  std::uint16_t *fb;
  const font_registry_t &fonts;

  Derived &self() noexcept { return static_cast<Derived &>(*this); }
  const Derived &self() const noexcept { return static_cast<const Derived &>(*this); }

public:
  static constexpr int width = Derived::kWidth;
  static constexpr int height = Derived::kHeight;

  ClayRendererBase(std::uint16_t *fb, const font_registry_t &fonts) noexcept : fb(fb), fonts(fonts) {}

  [[nodiscard]] const BitmapFont *getFont(const std::uint16_t fontId, std::uint16_t /*size*/) const noexcept {
    if (fontId >= fonts.size()) {
      debugf("warning: requested fontId %u out of range (max %zu)\n", fontId, fonts.size() - 1);
      return nullptr;
    }
    return fonts[fontId];
  }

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

  void clearBgr565(const std::uint16_t colorBgr565) {
    static_assert(Derived::kWidth > 0 && Derived::kHeight > 0);
    const std::size_t n = static_cast<std::size_t>(Derived::kWidth) * static_cast<std::size_t>(Derived::kHeight);
    const std::uint16_t v = bswap16(colorBgr565);
    for (std::size_t i = 0; i < n; ++i) {
      fb[i] = v;
    }
  }

  void clearMono(const bool on) {
    static_assert(Derived::kWidth > 0 && Derived::kHeight > 0);
    const std::size_t bitCount = static_cast<std::size_t>(Derived::kWidth) * static_cast<std::size_t>(Derived::kHeight);
    const std::size_t wordCount = (bitCount + 15) / 16;
    const std::uint16_t v = bswap16(on ? 0xFFFFu : 0x0000u);
    for (std::size_t i = 0; i < wordCount; ++i) {
      fb[i] = v;
    }
  }

protected:
  void fillRect(const IntRect &r, const IntRect *clip, std::uint16_t colorBgr565, bool monoOn) {
    const IntRect bounds{ 0, 0, Derived::kWidth, Derived::kHeight };
    IntRect tmp;
    if (!intersect(bounds, r, tmp))
      return;
    if (clip) {
      if (!intersect(tmp, *clip, tmp))
        return;
    }

    for (int y = tmp.y; y < tmp.y + tmp.h; ++y) {
      for (int x = tmp.x; x < tmp.x + tmp.w; ++x) {
        self().putPixel(x, y, colorBgr565);
      }
    }
  }

  void strokeBorder(const IntRect &r, const IntRect *clip, const Clay_BorderRenderData &brd) {
    const std::uint16_t color = pack_bgr565(brd.color);
    const auto &w = brd.width;

    if (w.top > 0) {
      const IntRect top{ r.x, r.y, r.w, static_cast<int>(w.top) };
      fillRect(top, clip, color, true);
    }
    if (w.bottom > 0) {
      const IntRect bottom{ r.x, r.y + r.h - static_cast<int>(w.bottom), r.w, static_cast<int>(w.bottom) };
      fillRect(bottom, clip, color, true);
    }
    if (w.left > 0) {
      const IntRect left{ r.x, r.y, static_cast<int>(w.left), r.h };
      fillRect(left, clip, color, true);
    }
    if (w.right > 0) {
      const IntRect right{ r.x + r.w - static_cast<int>(w.right), r.y, static_cast<int>(w.right), r.h };
      fillRect(right, clip, color, true);
    }
  }

  void
  drawTextInternal(const IntRect &bb, const IntRect *clip, const BitmapFont &font, const Clay_TextRenderData &tdata) {
    std::string_view text{ tdata.stringContents.chars, static_cast<std::size_t>(tdata.stringContents.length) };

    const int lineHeight = font.ascent - font.descent + font.lineGap;

    const int x = bb.x;
    const int y = bb.y + font.ascent; // baseline

    std::uint16_t color = pack_bgr565(tdata.textColor);

    const IntRect bounds{ 0, 0, Derived::kWidth, Derived::kHeight };
    IntRect clipped;
    const IntRect *effClip = nullptr;
    if (clip) {
      if (!intersect(bounds, *clip, clipped))
        return;
      effClip = &clipped;
    } else {
      effClip = &bounds;
    }

    int cursorX = x;
    int cursorY = y;

    while (!text.empty()) {
      const std::uint32_t ch = next_codepoint(text);
      if (ch == '\n') {
        cursorX = x;
        cursorY += lineHeight;
        continue;
      }

      const Glyph &g = font.glyph(ch);

      const int gx = cursorX + g.bearingX;
      const int gy = cursorY - g.bearingY;

      if (g.width > 0 && g.height > 0) {
        const std::uint8_t *bmpBase = font.bitmap + g.bitmapOffset;

        for (int yy = 0; yy < g.height; ++yy) {
          int py = gy + yy;
          if (py < effClip->y || py >= effClip->y + effClip->h)
            continue;
          const std::uint8_t *row = bmpBase + static_cast<std::size_t>(yy) * g.width; // g.width is rowBytes for 8bpp

          for (int xx = 0; xx < g.width; ++xx) {
            int px = gx + xx;
            if (px < effClip->x || px >= effClip->x + effClip->w)
              continue;

            std::uint8_t alpha = row[xx];
            if (alpha == 0)
              continue;

            self().putPixel(px, py, color, alpha);
          }
        }
      }

      cursorX += g.advance;
    }
  }

  void drawImageInternal(const IntRect &bb, const IntRect *clip, const Clay_ImageRenderData &idata) {
    const auto *img = static_cast<const image_descriptor_t *>(idata.imageData);
    if (!img)
      return;
    assert(img->image_format == IMAGE_FORMAT_RAW);
    assert(img->pixel_format == PIXEL_FORMAT_RGBA8888);
    const IntRect bounds{ 0, 0, Derived::kWidth, Derived::kHeight };
    IntRect tmp;
    if (!intersect(bounds, bb, tmp))
      return;
    if (clip) {
      if (!intersect(tmp, *clip, tmp))
        return;
    }

    Clay_Color bg_premultiplied{ idata.backgroundColor.r * div255_round(idata.backgroundColor.a),
                                 idata.backgroundColor.g * div255_round(idata.backgroundColor.a),
                                 idata.backgroundColor.b * div255_round(idata.backgroundColor.a),
                                 idata.backgroundColor.a };

    for (int y = tmp.y; y < tmp.y + tmp.h; ++y) {
      for (int x = tmp.x; x < tmp.x + tmp.w; ++x) {
        const int imgX = x - bb.x;
        const int imgY = y - bb.y;
        if (imgX < 0 || imgX >= img->width || imgY < 0 || imgY >= img->height)
          continue;
        const std::size_t pixelIndex = static_cast<std::size_t>(imgY) * static_cast<std::size_t>(img->width) +
                                       static_cast<std::size_t>(imgX);
        const std::size_t byteOffset = pixelIndex * 4;
        std::uint8_t r = img->data[byteOffset + 0];
        std::uint8_t g = img->data[byteOffset + 1];
        std::uint8_t b = img->data[byteOffset + 2];
        std::uint8_t a = img->data[byteOffset + 3];

        if (a == 0)
          continue;

        if (bg_premultiplied.a > 0 && a < 255) {
          // Blend with background color
          r = alphaBlend(r, static_cast<uint8_t>(bg_premultiplied.r), 255 - a);
          g = alphaBlend(g, static_cast<uint8_t>(bg_premultiplied.g), 255 - a);
          b = alphaBlend(b, static_cast<uint8_t>(bg_premultiplied.b), 255 - a);
          a = a + div255_round(static_cast<uint16_t>(bg_premultiplied.a) * (255 - a));
        }

        const Clay_Color color{
          static_cast<float>(r), static_cast<float>(g), static_cast<float>(b), static_cast<float>(a)
        };
        const std::uint16_t colorBgr565 = pack_bgr565(color);
        self().putPixel(x, y, colorBgr565, a);
      }
    }
  }

public:
  void render(const Clay_RenderCommandArray &cmdArray) {
    std::vector<IntRect> scissorStack;
    scissorStack.reserve(8);

    auto currentClip = [&]() -> const IntRect * {
      if (scissorStack.empty())
        return nullptr;
      return &scissorStack.back();
    };

    for (int32_t i = 0; i < cmdArray.length; ++i) {
      const Clay_RenderCommand &cmd = cmdArray.internalArray[i];
      const IntRect bb = bbox_to_int(cmd.boundingBox);

      switch (cmd.commandType) {
      case CLAY_RENDER_COMMAND_TYPE_NONE:
        render_debugf("render command: %*s none\n", static_cast<int>(scissorStack.size()) * 2, "");
        break;

      case CLAY_RENDER_COMMAND_TYPE_RECTANGLE: {
        render_debugf("render command: %*s rectangle[%d, %d, %d, %d] - color: #%02X%02X%02X%02X\n",
                      static_cast<int>(scissorStack.size()) * 2,
                      "",
                      bb.x,
                      bb.y,
                      bb.w,
                      bb.h,
                      static_cast<uint8_t>(cmd.renderData.rectangle.backgroundColor.r),
                      static_cast<uint8_t>(cmd.renderData.rectangle.backgroundColor.g),
                      static_cast<uint8_t>(cmd.renderData.rectangle.backgroundColor.b),
                      static_cast<uint8_t>(cmd.renderData.rectangle.backgroundColor.a));
        std::uint16_t color = pack_bgr565(cmd.renderData.rectangle.backgroundColor);
        fillRect(bb, currentClip(), color, true);
        break;
      }

      case CLAY_RENDER_COMMAND_TYPE_BORDER: {
        render_debugf("render command: %*s border[%d, %d, %d, %d] - color: #%02X%02X%02X%02X\n",
                      static_cast<int>(scissorStack.size()) * 2,
                      "",
                      bb.x,
                      bb.y,
                      bb.w,
                      bb.h,
                      static_cast<uint8_t>(cmd.renderData.border.color.r),
                      static_cast<uint8_t>(cmd.renderData.border.color.g),
                      static_cast<uint8_t>(cmd.renderData.border.color.b),
                      static_cast<uint8_t>(cmd.renderData.border.color.a));
        strokeBorder(bb, currentClip(), cmd.renderData.border);
        break;
      }

      case CLAY_RENDER_COMMAND_TYPE_TEXT: {
        render_debugf("render command: %*s text[%d, %d, %d, %d] - text: \"%.*s\", fontId: %d, fontSize: %d, color: "
                      "#%02X%02X%02X%02X\n",
                      static_cast<int>(scissorStack.size()) * 2,
                      "",
                      bb.x,
                      bb.y,
                      bb.w,
                      bb.h,
                      static_cast<int>(cmd.renderData.text.stringContents.length),
                      cmd.renderData.text.stringContents.chars,
                      cmd.renderData.text.fontId,
                      cmd.renderData.text.fontSize,
                      static_cast<uint8_t>(cmd.renderData.text.textColor.r),
                      static_cast<uint8_t>(cmd.renderData.text.textColor.g),
                      static_cast<uint8_t>(cmd.renderData.text.textColor.b),
                      static_cast<uint8_t>(cmd.renderData.text.textColor.a));
        const auto &t = cmd.renderData.text;
        const BitmapFont *font = getFont(t.fontId, t.fontSize);
        if (!font)
          break;
        drawTextInternal(bb, currentClip(), *font, t);
        break;
      }

      case CLAY_RENDER_COMMAND_TYPE_IMAGE:
        render_debugf("render command: %*s image\n", static_cast<int>(scissorStack.size()) * 2, "");
        drawImageInternal(bb, currentClip(), cmd.renderData.image);
        break;

      case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START: {
        render_debugf("render command: %*s scissorStart[%d, %d, %d, %d]\n",
                      static_cast<int>(scissorStack.size()) * 2,
                      "",
                      bb.x,
                      bb.y,
                      bb.w,
                      bb.h);
        IntRect newClip = bb;
        if (!scissorStack.empty()) {
          IntRect merged;
          if (!intersect(scissorStack.back(), newClip, merged)) {
            scissorStack.push_back(IntRect{ 0, 0, 0, 0 });
          } else {
            scissorStack.push_back(merged);
          }
        } else {
          scissorStack.push_back(newClip);
        }
        break;
      }

      case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END: {
        if (!scissorStack.empty())
          scissorStack.pop_back();
        render_debugf("render command: %*s scissorEnd\n", static_cast<int>(scissorStack.size()) * 2, "");
        break;
      }

      case CLAY_RENDER_COMMAND_TYPE_CUSTOM:
        render_debugf("render command: %*s custom\n", static_cast<int>(scissorStack.size()) * 2, "");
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

  using Base = ClayRendererBase<ClayBGR565Renderer>;

  ClayBGR565Renderer(std::uint16_t *fb, const font_registry_t &fonts) noexcept : Base(fb, fonts) {}

  void putPixel(const int x, const int y, const std::uint16_t colorBgr565) const {
    if (x < 0 || y < 0 || x >= kWidth || y >= kHeight)
      return;
    const int idx = y * kWidth + x;
    fb[idx] = bswap16(colorBgr565);
  }

  void putPixel(const int x, const int y, const std::uint16_t fgColor, std::uint8_t alpha) const {
    if (alpha == 0)
      return;
    if (alpha == 255) {
      putPixel(x, y, fgColor);
      return;
    }

    const std::uint16_t bgColor = getPixel(x, y);

    // Unpack foreground color (BGR565 to 8-bit RGB)
    const std::uint8_t f_r_5 = (fgColor >> 11) & 0x1F;
    const std::uint8_t f_g_6 = (fgColor >> 5) & 0x3F;
    const std::uint8_t f_b_5 = (fgColor >> 0) & 0x1F;

    const std::uint8_t f_r = (f_r_5 << 3) | (f_r_5 >> 2); // 5-bit to 8-bit
    const std::uint8_t f_g = (f_g_6 << 2) | (f_g_6 >> 4); // 6-bit to 8-bit
    const std::uint8_t f_b = (f_b_5 << 3) | (f_b_5 >> 2); // 5-bit to 8-bit

    // Unpack background color (BGR565 to 8-bit RGB)
    const std::uint8_t b_r_5 = (bgColor >> 11) & 0x1F;
    const std::uint8_t b_g_6 = (bgColor >> 5) & 0x3F;
    const std::uint8_t b_b_5 = (bgColor >> 0) & 0x1F;

    const std::uint8_t b_r = (b_r_5 << 3) | (b_r_5 >> 2);
    const std::uint8_t b_g = (b_g_6 << 2) | (b_g_6 >> 4);
    const std::uint8_t b_b = (b_b_5 << 3) | (b_b_5 >> 2);

    // Blend channels
    const std::uint8_t out_r = alphaBlend(f_r, b_r, alpha);
    const std::uint8_t out_g = alphaBlend(f_g, b_g, alpha);
    const std::uint8_t out_b = alphaBlend(f_b, b_b, alpha);

    // Pack back to BGR565
    const std::uint16_t outColor = ((out_r >> 3) << 11) | ((out_g >> 2) << 5) | (out_b >> 3);
    putPixel(x, y, outColor);
  }

  std::uint16_t getPixel(const int x, const int y) const {
    if (x < 0 || y < 0 || x >= kWidth || y >= kHeight)
      return 0; // Or some default transparent color
    const int idx = y * kWidth + x;
    return bswap16(fb[idx]);
  }

  void clear(const Clay_Color &c) { clearBgr565(pack_bgr565(c)); }
};

// ------------------------------------------------------------
// Concrete renderer: 128x64 1-bit mono in uint16_t[width*height/16]
// ------------------------------------------------------------

class ClayBW1Renderer : public ClayRendererBase<ClayBW1Renderer> {
public:
  static constexpr int kWidth = 128;
  static constexpr int kHeight = 64;

  using Base = ClayRendererBase<ClayBW1Renderer>;

  ClayBW1Renderer(std::uint16_t *fb, const font_registry_t &fonts) noexcept : Base(fb, fonts) {}

  bool getPixel(const int x, const int y) const {
    if (x < 0 || y < 0 || x >= kWidth || y >= kHeight)
      return false;

    const int pixelIndex = y * kWidth + x;
    const int wordIndex = pixelIndex / 16;
    const int bitIndex = 15 - (pixelIndex % 16);

    const std::uint16_t word = bswap16(fb[wordIndex]);
    return (word >> bitIndex) & 1u;
  }

  void putPixel(const int x, const int y, const std::uint16_t colorBgr565) const {
    if (x < 0 || y < 0 || x >= kWidth || y >= kHeight)
      return;

    // Convert color to luminance to decide on/off
    const std::uint8_t b5 = static_cast<std::uint8_t>((colorBgr565 >> 11) & 0x1F);
    const std::uint8_t g6 = static_cast<std::uint8_t>((colorBgr565 >> 5) & 0x3F);
    const std::uint8_t r5 = static_cast<std::uint8_t>(colorBgr565 & 0x1F);
    const std::uint8_t br = static_cast<std::uint8_t>(b5 << 3);
    const std::uint8_t gr = static_cast<std::uint8_t>(g6 << 2);
    const std::uint8_t rr = static_cast<std::uint8_t>(r5 << 3);
    const float lum = 0.2126f * rr + 0.7152f * gr + 0.0722f * br;
    const bool on = lum > 255.0f * BW_LUMINANCE_THRESHOLD;

    const int pixelIndex = y * kWidth + x;
    const int wordIndex = pixelIndex / 16;
    const int bitIndex = 15 - (pixelIndex % 16);

    std::uint16_t word = bswap16(fb[wordIndex]);
    const std::uint16_t mask = static_cast<std::uint16_t>(1u << bitIndex);
    if (on)
      word |= mask;
    else
      word &= static_cast<std::uint16_t>(~mask);
    fb[wordIndex] = bswap16(word);
  }

  void putPixel(const int x, const int y, const std::uint16_t fgColor, std::uint8_t alpha) const {
    if (alpha == 0)
      return;
    if (alpha == 255) {
      putPixel(x, y, fgColor);
      return;
    }

    bool bgIsOn = getPixel(x, y);

    // Unpack foreground color (BGR565 to 8-bit RGB)
    const std::uint8_t f_r_5 = (fgColor >> 11) & 0x1F;
    const std::uint8_t f_g_6 = (fgColor >> 5) & 0x3F;
    const std::uint8_t f_b_5 = (fgColor >> 0) & 0x1F;

    const std::uint8_t f_r = (f_r_5 << 3) | (f_r_5 >> 2);
    const std::uint8_t f_g = (f_g_6 << 2) | (f_g_6 >> 4);
    const std::uint8_t f_b = (f_b_5 << 3) | (f_b_5 >> 2);

    // The background is either black (0) or white (255)
    const std::uint8_t b_r = bgIsOn ? 255 : 0;
    const std::uint8_t b_g = bgIsOn ? 255 : 0;
    const std::uint8_t b_b = bgIsOn ? 255 : 0;

    // Blend channels
    const std::uint8_t out_r = alphaBlend(f_r, b_r, alpha);
    const std::uint8_t out_g = alphaBlend(f_g, b_g, alpha);
    const std::uint8_t out_b = alphaBlend(f_b, b_b, alpha);

    // Pack back to BGR565 for luminance calculation
    const std::uint16_t outColor = ((out_r >> 3) << 11) | ((out_g >> 2) << 5) | (out_b >> 3);
    putPixel(x, y, outColor);
  }

  void clear(const bool on = false) { clearMono(on); }
};
