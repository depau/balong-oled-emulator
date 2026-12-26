#pragma once

#include "apps/app_api.hpp"
#include "ui/ui_session.hpp"

extern "C" app_descriptor_t *register_main_menu_app(app_api_t controller_api, void **userptr);

class display_controller;

class main_menu_app {
  ui::ui_session session;
  ui::screens::menu_screen::actions_vector_t actions;
  bool showing_error = false;
  ui::screens::menu_screen *menu_screen;

  void load_app_actions(display_controller &controller);

public:
  explicit main_menu_app(app_api_t controller_api);

  void on_enter(app_api_t);

  void on_leave(app_api_t);

  void on_keypress(app_api_t, int button);
};
