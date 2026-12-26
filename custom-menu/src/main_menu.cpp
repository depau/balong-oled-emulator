#include <iostream>

#include "apps/app_api.hpp"
#include "display_controller.hpp"
#include "main_menu.hpp"
#include "symbols.h"
#include "ui/actions/button.hpp"
#include "ui/actions/label.hpp"

_DECLARE_CPP_APP_INTERNAL(register_main_menu_app, main_menu_app_descriptor, "Main Menu", main_menu_app);

main_menu_app::main_menu_app(const app_api_t controller_api) : session(*controller_api) {
  menu_screen = &session.push_screen_norender(std::make_unique<ui::screens::menu_screen>(actions, "Main menu"));
}

void main_menu_app::load_app_actions(display_controller &controller) {
  actions.clear();
  actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [&controller, this] {
    controller.set_active(false);
    menu_screen->set_active_entry(0);
  }));

  int index = 0;
  for (const auto &kv : controller.get_apps()) {
    const auto cur_index = index++;
    const auto &[descriptor, _] = kv;
    if (cur_index == 0)
      continue; // skip main menu itself
    if (descriptor.on_enter == nullptr)
      continue; // skip apps without GUI
    actions.emplace_back(std::make_unique<ui::actions::button>(descriptor.name, [&controller, cur_index] {
      controller.set_active_app(cur_index);
    }));
  }
  debugf("registered %zu main menu actions\n", actions.size());
}

void main_menu_app::on_enter(const app_api_t controller_api) {
  assert(controller_api != nullptr);
  auto &controller = static_cast<display_controller &>(*controller_api);

  load_app_actions(controller);

  if (const auto message = std::exchange(controller.app_error_message, std::nullopt); message.has_value()) {
    if (std::exchange(showing_error, true))
      session.pop_screen_norender(); // replace the previous message
    ui::screens::menu_screen::actions_vector_t error_actions;
    error_actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this] {
      showing_error = false;
      session.pop_screen();
    }));
    error_actions.emplace_back(std::make_unique<ui::actions::label>(*message, true));
    session.push_screen_norender(std::make_unique<ui::screens::menu_screen>(std::move(error_actions), "Error"));
  }
  session.on_enter();
}

void main_menu_app::on_leave(const app_api_t) {
  session.on_leave();
}

void main_menu_app::on_keypress(app_api_t, const int button) {
  session.handle_keypress(button);
}
