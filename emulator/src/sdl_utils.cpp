#include <byteswap.h>
#include <cstdint>
#include <fontconfig/fontconfig.h>
#include <iostream>
#include <string>
#include <vector>

#include "sdl_utils.h"

std::string find_sans_serif_font_path() {
  if (!FcInit()) {
    return {};
  }

  FcPattern *pat = FcPatternCreate();
  if (!pat) {
    FcFini();
    return {};
  }

  FcPatternAddString(pat, FC_FAMILY, reinterpret_cast<const FcChar8 *>("sans-serif"));
  FcConfigSubstitute(nullptr, pat, FcMatchPattern);
  FcDefaultSubstitute(pat);

  FcResult result;
  FcPattern *font = FcFontMatch(nullptr, pat, &result);
  std::string path;

  if (font && result == FcResultMatch) {
    FcChar8 *file = nullptr;
    if (FcPatternGetString(font, FC_FILE, 0, &file) == FcResultMatch && file) {
      path = reinterpret_cast<char *>(file);
    }
    FcPatternDestroy(font);
  }

  FcPatternDestroy(pat);
  FcFini();

  return path;
}

std::vector<uint32_t> convert_bw1bit_to_rgb888(const std::span<uint16_t> &bw1bit_buf) {
  std::vector<uint32_t> rgb888_buf;
  rgb888_buf.reserve(bw1bit_buf.size() * 16);
  for (auto pixel : bw1bit_buf) {
    pixel = bswap_16(pixel);
    for (int i = 15; i >= 0; --i) {
      rgb888_buf.push_back(pixel & (1 << i) ? 0xFFFFFF : 0x000000);
    }
  }
  return rgb888_buf;
}

std::vector<uint32_t> convert_bgr565_to_rgb888(const std::span<uint16_t> &bgr565_buf) {
  std::vector<uint32_t> rgb888_buf;
  rgb888_buf.reserve(bgr565_buf.size());
  for (uint16_t pixel : bgr565_buf) {
    pixel = bswap_16(pixel);

    const auto b5 = static_cast<uint8_t>(pixel & 0x1F);
    pixel >>= 5;
    const auto g6 = static_cast<uint8_t>(pixel & 0x3F);
    pixel >>= 6;
    const auto r5 = static_cast<uint8_t>(pixel & 0x1F);

    const auto r = static_cast<uint8_t>((r5 * 255) / 31);
    const auto g = static_cast<uint8_t>((g6 * 255) / 63);
    const auto b = static_cast<uint8_t>((b5 * 255) / 31);

    rgb888_buf.push_back((static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b));
  }
  return rgb888_buf;
}

void fill_gradient(std::vector<uint32_t> &rgb888_buf, uint32_t w, uint32_t h) {
  for (uint32_t y = 0; y < h; ++y) {
    for (uint32_t x = 0; x < w; ++x) {
      // Clamp the colors to simulate the limited color depth of the actual display
      const uint8_t r = static_cast<uint8_t>(255 * x / w) & 0b11111000;
      const uint8_t g = static_cast<uint8_t>(255 * y / h) & 0b11111100;
      const uint8_t b = static_cast<uint8_t>(255 * (w - x) / w) & 0b11111000;
      const auto rgb888 = static_cast<uint32_t>((r << 16) | (g << 8) | b);
      rgb888_buf[y * w + x] = rgb888;
    }
  }
}

void draw_text(std::vector<uint32_t> &rgb888_buf,
               const uint32_t w,
               const uint32_t h,
               const std::string &text,
               TTF_Font *font) {
  if (!font) {
    return;
  }

  constexpr SDL_Color white = { 255, 255, 255, 255 };
  SDL_Surface *text_surface = TTF_RenderText_Blended_Wrapped(font, text.c_str(), white, w);
  if (!text_surface) {
    std::cerr << "Could not create text surface: " << TTF_GetError() << '\n';
    return;
  }

  SDL_Surface *target = SDL_CreateRGBSurfaceWithFormatFrom(
    rgb888_buf.data(), static_cast<int>(w), static_cast<int>(h), 32, static_cast<int>(w * 4), SDL_PIXELFORMAT_RGB888);
  SDL_Rect position{ (static_cast<int>(w) - text_surface->w) / 2, (static_cast<int>(h) - text_surface->h) / 2, 0, 0 };
  SDL_BlitSurface(text_surface, nullptr, target, &position);
  SDL_FreeSurface(target);
  SDL_FreeSurface(text_surface);
}

void dim_buffer(std::vector<uint32_t> &rgb888_buf, uint8_t brightness) {
  std::span bytes(reinterpret_cast<uint8_t *>(rgb888_buf.data()), rgb888_buf.size() * sizeof(uint32_t));
  for (auto &b : bytes) {
    b = b * brightness / 255;
  }
}
