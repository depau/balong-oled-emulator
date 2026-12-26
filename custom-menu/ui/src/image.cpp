#include <algorithm>
#include <cassert>
#include <cmath>

#include "ui/image.hpp"

ui::image_with_data ui::rotate_image(const image_descriptor_t &src, const int angle_deg) {
  assert(src.image_format == IMAGE_FORMAT_RAW && src.pixel_format == PIXEL_FORMAT_RGBA8888);
  image_with_data dst(src.width, src.height, src.image_format, src.pixel_format);

  const double radians = angle_deg * M_PI / 180.0;
  const double cos_angle = std::cos(radians);
  const double sin_angle = std::sin(radians);
  const double cx = (src.width - 1) / 2.0;
  const double cy = (src.height - 1) / 2.0;

  for (int y = 0; y < src.height; ++y) {
    for (int x = 0; x < src.width; ++x) {
      const double dx = x - cx;
      const double dy = y - cy;
      const double src_x_f = cos_angle * dx + sin_angle * dy + cx;
      const double src_y_f = -sin_angle * dx + cos_angle * dy + cy;
      const int src_x0 = static_cast<int>(std::floor(src_x_f));
      const int src_y0 = static_cast<int>(std::floor(src_y_f));

      // Bilinear interpolation. Colors are weighted by alpha, so that transparent pixels don't bleed into the edges.
      double r = 0, g = 0, b = 0, a = 0;
      for (int src_y = std::max(src_y0, 0); src_y <= std::min(src_y0 + 1, src.height - 1); ++src_y) {
        for (int src_x = std::max(src_x0, 0); src_x <= std::min(src_x0 + 1, src.width - 1); ++src_x) {
          const uint8_t *pixel = src.data + static_cast<size_t>(src_y * src.width + src_x) * 4;
          const double weight = (1.0 - std::abs(src_x_f - src_x)) * (1.0 - std::abs(src_y_f - src_y)) * pixel[3];
          r += weight * pixel[0];
          g += weight * pixel[1];
          b += weight * pixel[2];
          a += weight;
        }
      }
      if (a > 0) {
        dst[static_cast<size_t>(y * src.width + x)] = { static_cast<uint8_t>(std::lround(r / a)),
                                                        static_cast<uint8_t>(std::lround(g / a)),
                                                        static_cast<uint8_t>(std::lround(b / a)),
                                                        static_cast<uint8_t>(std::lround(a)) };
      }
    }
  }
  return dst;
}
