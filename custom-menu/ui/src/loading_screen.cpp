#include <vector>

#include "assets/loading_spinner.h"
#include "ui/image.hpp"
#include "ui/screens/loading_screen.hpp"

using namespace ui::screens;

const image_descriptor_t &loading_screen::get_current_frame() const {
  static const std::vector<ui::image_with_data> frames = [] {
    std::vector<ui::image_with_data> result;
    result.reserve(FRAMES);
    for (int i = 0; i < FRAMES; ++i)
      result.push_back(ui::rotate_image(loading_spinner_image, i * 360 / FRAMES));
    return result;
  }();
  return frames[current_frame];
}
