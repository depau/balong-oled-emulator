#include <cassert>
#include <memory>

#include "debug.h"
#include "ui/image.hpp"

using namespace ui;

std::shared_ptr<image_descriptor_t>
ui::rotate_image(const image_descriptor_t &src, const int angle_deg, const rotation_boundary_mode mode) {
  if (angle_deg % 360 == 0) {
    return std::make_unique<image_descriptor_t>(src);
  }

  if (src.image_format != IMAGE_FORMAT_RAW || src.pixel_format != PIXEL_FORMAT_RGBA8888) {
    debugf("rotate_image: Unsupported image format or pixel format\n");
    return std::make_unique<image_descriptor_t>(src);
  }

  int angle = angle_deg % 360;
  if (angle < 0)
    angle += 360;

  int dest_width = 0;
  int dest_height = 0;

  if (angle == 90 || angle == 270) {
    dest_width = src.height;
    dest_height = src.width;
  } else if (angle == 180) {
    dest_width = src.width;
    dest_height = src.height;
  } else if (mode == rotation_boundary_mode::KEEP_SIZE) {
    dest_width = src.width;
    dest_height = src.height;
  } else {
    const double radians = static_cast<double>(angle) * M_PI / 180.0;
    const double cos_angle = std::abs(std::cos(radians));
    const double sin_angle = std::abs(std::sin(radians));
    dest_width = static_cast<int>(std::ceil(src.width * cos_angle + src.height * sin_angle));
    dest_height = static_cast<int>(std::ceil(src.width * sin_angle + src.height * cos_angle));
  }

  auto dst = std::make_unique<image_with_data>(dest_width, dest_height, src.image_format, src.pixel_format);

  if (angle % 90 == 0) {
    for (int y = 0; y < src.height; ++y) {
      for (int x = 0; x < src.width; ++x) {
        const size_t src_idx = (static_cast<size_t>(y) * static_cast<size_t>(src.width) + static_cast<size_t>(x)) * 4;
        size_t dst_x, dst_y;

        switch (angle) {
        case 90:
          dst_x = src.height - 1 - y;
          dst_y = x;
          break;
        case 180:
          dst_x = src.width - 1 - x;
          dst_y = src.height - 1 - y;
          break;
        case 270:
          dst_x = y;
          dst_y = src.width - 1 - x;
          break;
        default:
          assert(false && "Unhandled angle");
        }

        const size_t dst_idx = dst_y * static_cast<size_t>(dest_width) + dst_x;

        (*dst)[dst_idx].r = src.data[src_idx + 0];
        (*dst)[dst_idx].g = src.data[src_idx + 1];
        (*dst)[dst_idx].b = src.data[src_idx + 2];
        (*dst)[dst_idx].a = src.data[src_idx + 3];
      }
    }
  } else {
    const double radians = static_cast<double>(angle) * M_PI / 180.0;
    const double cos_angle = std::cos(radians);
    const double sin_angle = std::sin(radians);

    const double src_cx = (static_cast<double>(src.width) - 1.0) / 2.0;
    const double src_cy = (static_cast<double>(src.height) - 1.0) / 2.0;
    const double dst_cx = (static_cast<double>(dest_width) - 1.0) / 2.0;
    const double dst_cy = (static_cast<double>(dest_height) - 1.0) / 2.0;

    for (int y = 0; y < dest_height; ++y) {
      for (int x = 0; x < dest_width; ++x) {
        const double dx = static_cast<double>(x) - dst_cx;
        const double dy = static_cast<double>(y) - dst_cy;

        const double src_x_f = cos_angle * dx + sin_angle * dy + src_cx;
        const double src_y_f = -sin_angle * dx + cos_angle * dy + src_cy;

        const int src_x0 = static_cast<int>(std::floor(src_x_f));
        const int src_y0 = static_cast<int>(std::floor(src_y_f));

        // Bilinear interpolation. Colors are weighted by alpha, so that transparent pixels don't bleed into the edges.
        double r = 0, g = 0, b = 0, a = 0;
        for (int src_y = std::max(src_y0, 0); src_y <= std::min(src_y0 + 1, src.height - 1); ++src_y) {
          for (int src_x = std::max(src_x0, 0); src_x <= std::min(src_x0 + 1, src.width - 1); ++src_x) {
            const uint8_t *pixel = src.data + (static_cast<size_t>(src_y) * static_cast<size_t>(src.width) +
                                               static_cast<size_t>(src_x)) *
                                                4;
            const double weight = (1.0 - std::abs(src_x_f - src_x)) * (1.0 - std::abs(src_y_f - src_y)) * pixel[3];
            r += weight * pixel[0];
            g += weight * pixel[1];
            b += weight * pixel[2];
            a += weight;
          }
        }
        if (a > 0) {
          const size_t dst_idx = static_cast<size_t>(y) * static_cast<size_t>(dest_width) + static_cast<size_t>(x);
          (*dst)[dst_idx] = { static_cast<uint8_t>(std::lround(r / a)),
                              static_cast<uint8_t>(std::lround(g / a)),
                              static_cast<uint8_t>(std::lround(b / a)),
                              static_cast<uint8_t>(std::lround(a)) };
        }
      }
    }
  }

  return dst;
}
