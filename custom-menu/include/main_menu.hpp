#pragma once

#include "apps/app_api.hpp"
#include "ui/ui_session.hpp"

extern "C" app_descriptor_t *register_main_menu_app(app_api_t controller_api, void **userptr);

/** Build the menu of a folder of apps. Like any app, the returned descriptor must be used to destroy it. */
app_descriptor create_folder_menu(app_api_t controller_api, const std::string &name, void **userptr);

class display_controller;

/** Lists the apps of the folder that it was opened as. The main menu is the root one. */
class main_menu_app {
  friend app_descriptor create_folder_menu(app_api_t controller_api, const std::string &name, void **userptr);

  const std::string title;
  ui::ui_session session;
  ui::screens::menu_screen::actions_vector_t actions;
  bool showing_error = false;
  ui::screens::menu_screen *menu_screen;

  void load_app_actions(display_controller &controller);

public:
  explicit main_menu_app(app_api_t controller_api, const std::string &title = "Main menu");

  void on_enter(app_api_t);

  void on_leave(app_api_t);

  void on_keypress(app_api_t, int button);
};
