#include "display_controller.hpp"
#include "main_menu.hpp"
#include "symbols.h"
#include "ui/actions/button.hpp"
#include "ui/actions/label.hpp"

_DECLARE_CPP_APP_INTERNAL(register_main_menu_app, main_menu_app_descriptor, "Main Menu", main_menu_app);

app_descriptor create_folder_menu(const app_api_t controller_api, const std::string &name, void **userptr) {
  auto *menu = new main_menu_app(controller_api, name);
  *userptr = menu;
  app_descriptor descriptor = main_menu_app_descriptor;
  descriptor.name = menu->title.c_str();
  return descriptor;
}

main_menu_app::main_menu_app(const app_api_t controller_api, const std::string &title) :
  title(title), session(*controller_api) {
  menu_screen = &session.push_screen_norender(std::make_unique<ui::screens::menu_screen>(actions, title));
}

void main_menu_app::load_app_actions(display_controller &controller) {
  const size_t folder = controller.active_app_index.value(); // the entry that is being opened
  actions.clear();
  actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [&controller, this, folder] {
    if (folder == 0)
      controller.set_active(false);
    else
      controller.set_active_app(0);
    menu_screen->set_active_entry(0);
  }));

  for (size_t i = 1; i < controller.apps.size(); i++) {
    const auto &[descriptor, userptr, app_folder] = controller.apps[i];
    if (descriptor.on_enter == nullptr || app_folder != folder)
      continue; // skip apps without GUI, or from other folders
    actions.emplace_back(
      std::make_unique<ui::actions::button>(descriptor.name, [&controller, i] { controller.set_active_app(i); }));
  }
  debugf("registered %zu actions in menu %zu\n", actions.size(), folder);
}

void main_menu_app::on_enter(const app_api_t controller_api) {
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
    error_actions.emplace_back(std::make_unique<ui::actions::label>(*message));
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
