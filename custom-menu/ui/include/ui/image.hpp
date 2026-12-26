#pragma once

#include <cassert>
#include <cstdint>
#include <memory>

#include "image_descriptor.h"

#define UI_CLAY_IMAGE_DATA(_desc) ((void *) (&(_desc)))
#define UI_CLAY_IMAGE_SIZING(_desc) \
  { .width = CLAY_SIZING_FIXED((float) (_desc).width), .height = CLAY_SIZING_FIXED((float) (_desc).height) }

namespace ui {

struct rgba_pixel {
  uint8_t r;
  uint8_t g;
  uint8_t b;
  uint8_t a;
};

/**
 * An image descriptor that owns its pixels, initially transparent. It can be moved, but not copied.
 */
class image_with_data : public image_descriptor_t {
  std::unique_ptr<rgba_pixel[]> owned_data;

public:
  image_with_data(const int width,
                  const int height,
                  const image_format_t image_format = IMAGE_FORMAT_RAW,
                  const pixel_format_t pixel_format = PIXEL_FORMAT_RGBA8888) :
    image_descriptor_t{ .data_size = static_cast<size_t>(width * height) * sizeof(rgba_pixel),
                        .width = width,
                        .height = height,
                        .image_format = image_format,
                        .pixel_format = pixel_format,
                        .data = nullptr },
    owned_data(std::make_unique<rgba_pixel[]>(static_cast<size_t>(width * height))) {
    assert(image_format == IMAGE_FORMAT_RAW);
    assert(pixel_format == PIXEL_FORMAT_RGBA8888);
    data = reinterpret_cast<const uint8_t *>(owned_data.get());
  }

  rgba_pixel *get_data() const { return owned_data.get(); }

  rgba_pixel &operator[](const size_t index) const { return owned_data[index]; }
};

/**
 * Rotate an image around its center, keeping its size: the corners that fall outside are clipped.
 *
 * @param src Source image descriptor
 * @param angle_deg Rotation angle in degrees (positive values rotate clockwise)
 */
image_with_data rotate_image(const image_descriptor_t &src, int angle_deg);

} // namespace ui
