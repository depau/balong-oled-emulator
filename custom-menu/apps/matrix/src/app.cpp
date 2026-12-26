#include <array>
#include <cstdlib>
#include <cstring>
#include <optional>

#include "apps/app_api.hpp"
#include "clay.hpp"
#include "ui/utils.hpp"

struct matrix_text_entry {
  int x;
  int y;
  char str[16 + 1];
  int speed; // pixels per tick
  Clay_TextElementConfig textConfig = {
    .textColor = { 0, 0, 0, 255 },
  };
};

class matrix_app {
  app_api_t controller_api;
  std::array<matrix_text_entry, 20> matrix_seq{};
  std::optional<uint32_t> tick_timer_id = std::nullopt;

  void tick() {
    const int lcd_height = static_cast<int>(controller_api->get_screen_height());
    const int lcd_width = static_cast<int>(controller_api->get_screen_width());

    for (matrix_text_entry &entry : matrix_seq) {
      entry.y = (entry.y + entry.speed) % 256;
      if (entry.y > lcd_height && entry.y < lcd_height + 15)
        entry.x = std::rand() % lcd_width;
    }

    Clay_BeginLayout();
    ROOT_ELEMENT(controller_api, CLAY_TOP_TO_BOTTOM) {
      for (matrix_text_entry &entry : matrix_seq) {

        for (const int y : { entry.y, entry.y - 256 }) {
          CLAY_AUTO_ID({
            .floating = (Clay_FloatingElementConfig) {
              .offset = {
                .x = static_cast<float>(entry.x),
                .y = static_cast<float>(y),
              },
              .attachTo = CLAY_ATTACH_TO_PARENT
            }
          }) {
            const Clay_String text = {
              .isStaticallyAllocated = false,
              .length = static_cast<int32_t>(std::strlen(entry.str)),
              .chars = entry.str,
            };
            CLAY_TEXT(text, &entry.textConfig);
          }
        }
      }
    }
    controller_api->clay_render(Clay_EndLayout());
  }

public:
  explicit matrix_app(const app_api_t controller_api) : controller_api(controller_api) {
    for (matrix_text_entry &entry : matrix_seq) {
      entry.x = std::rand() % 128;
      entry.y = std::rand() % 128;
      const int len = 8 + std::rand() % 8;
      for (int j = 0; j < 16; j += 2) {
        entry.str[j] = static_cast<char>(j < len ? ' ' + std::rand() % 15 : ' ');
        entry.str[j + 1] = '\n';
      }
      entry.textConfig.textColor.g = static_cast<float>(std::rand() % 256);
      entry.speed = 2 + std::rand() % 8;
    }
  }

  void on_enter(app_api_t) {
    if (tick_timer_id.has_value())
      return;

    tick();
    tick_timer_id = controller_api->schedule_timer(30, true, [this] { tick(); });
  }

  void on_leave(app_api_t) {
    if (tick_timer_id.has_value()) {
      controller_api->cancel_timer(tick_timer_id.value());
      tick_timer_id = std::nullopt;
    }
  }

  static void on_keypress(const app_api_t controller_api, int /*button*/) { controller_api->goto_main_menu(); }
};

DECLARE_CPP_APP("Matrix", matrix_app);
