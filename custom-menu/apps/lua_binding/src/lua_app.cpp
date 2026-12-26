#include "lua_app.hpp"

#include <algorithm>
#include <cstring>

#include "ui/actions/label.hpp"
#include "ui/screens/loading_screen.hpp"
#include "ui/screens/menu_screen.hpp"

/**
 * A screen that is entirely drawn by the script.
 */
class canvas_screen final : public ui::screens::iscreen {
public:
  lua_app *app = nullptr;
  int fps = 0;
  bool awake = false;
  lua_app::function_t on_draw;
  lua_app::function_t on_tick;
  lua_app::function_t on_key;

  void render(display_controller_api &controller_api) override {
    app->commands.clear();
    app->strings.clear();
    app->images.clear();
    app->drawing = true;
    app->call(on_draw);
    app->drawing = false;
    if (!app->lua)
      return; // the script failed or left the app
    const auto size = static_cast<int32_t>(app->commands.size());
    controller_api.clay_render(Clay_RenderCommandArray{ size, size, app->commands.data() });
  }

  void handle_keypress(display_controller_api &, const int button) override {
    if (!on_key)
      return app->get_ui_session().pop_screen();
    app->call(on_key, [button](lua_State *L) { return lua_pushstring(L, button == BUTTON_POWER ? "power" : "menu"), 1; }, nullptr);
  }

  [[nodiscard]] int needs_ticks_per_second() const override { return fps; }

  void tick(display_controller_api &controller_api, std::chrono::steady_clock::time_point) override {
    bool redraw = true;
    if (on_tick)
      app->call(on_tick, &redraw);
    if (redraw && app->lua)
      render(controller_api);
  }
};

void lua_app::on_enter(app_api_t) {
  if (!lua)
    start();
  if (lua)
    get_ui_session().on_enter();
}

void lua_app::on_leave(app_api_t) {
  get_ui_session().on_leave();
  stop();
}

wake_state_t lua_app::get_minimum_wake_state(app_api_t) {
  const auto screen = get_ui_session().get_top_screen();
  const auto *canvas = screen.has_value() ? dynamic_cast<canvas_screen *>(&screen->get()) : nullptr;
  return canvas && canvas->awake ? WAKE_STATE_DIM : WAKE_STATE_SLEEP;
}

void lua_app::start() {
  lua = std::shared_ptr<lua_State>(luaL_newstate(), lua_close);
  lua_State *L = lua.get();
  *static_cast<lua_app **>(lua_getextraspace(L)) = this;
  luaL_openlibs(L);

  static constexpr luaL_Reg ui_functions[] = {
    { "menu", ui_menu },       { "canvas", ui_canvas }, { "loading", ui_loading },
    { "back", ui_back },       { "exit", ui_exit },     { "refresh", ui_refresh },
    { "timer", ui_timer },     { "cancel", ui_cancel }, { "exec", ui_exec },
    { nullptr, nullptr },
  };
  luaL_newlib(L, ui_functions);
  lua_setglobal(L, "ui");

  static constexpr luaL_Reg gfx_functions[] = {
    { "clear", gfx_clear },         { "rect", gfx_rect },   { "text", gfx_text },
    { "text_size", gfx_text_size }, { "image", gfx_image }, { nullptr, nullptr },
  };
  luaL_newlib(L, gfx_functions);
  lua_pushinteger(L, static_cast<lua_Integer>(controller_api->get_screen_width()));
  lua_setfield(L, -2, "width");
  lua_pushinteger(L, static_cast<lua_Integer>(controller_api->get_screen_height()));
  lua_setfield(L, -2, "height");
  lua_setglobal(L, "gfx");

  // The standard one would terminate the whole oled process
  lua_getglobal(L, "os");
  lua_pushcfunction(L, ui_exit);
  lua_setfield(L, -2, "exit");
  lua_pop(L, 1);

  const auto keep_alive = lua;
  if (luaL_loadfile(L, path.c_str()) != LUA_OK)
    return report_error(L);
  if (protected_call(L, 0, 0) && lua && !get_ui_session().get_top_screen().has_value())
    controller_api->fatal_error("The script didn't open any screen");
}

void lua_app::stop() {
  for (const uint32_t timer : timers)
    controller_api->cancel_timer(timer);
  timers.clear();
  if (jobs_timer != 0)
    controller_api->cancel_timer(std::exchange(jobs_timer, 0));
  jobs.clear();
  while (get_ui_session().get_top_screen().has_value())
    get_ui_session().pop_screen_norender();
  // The interpreter is closed when the last function is released
  lua.reset();
}

bool lua_app::protected_call(lua_State *L, const int args, const int results) {
  lua_sethook(
    L,
    [](lua_State *L, lua_Debug *) { luaL_error(L, "the script is taking too long"); },
    LUA_MASKCOUNT,
    MAX_INSTRUCTIONS);
  if (lua_pcall(L, args, results, 0) == LUA_OK)
    return true;
  report_error(L);
  return false;
}

void lua_app::report_error(lua_State *L) {
  const char *message = lua_tostring(L, -1);
  std::string error = message ? message : "Unknown script error";
  if (error.starts_with(path))
    error.erase(0, path.find_last_of('/') + 1); // the screen is tiny
  lua_pop(L, 1);
  // Errors raised after leaving the app aren't interesting
  if (lua)
    controller_api->fatal_error(error);
}

template<typename Push>
void lua_app::call(const function_t &fn, Push &&push_args, bool *result) {
  if (!lua || !fn)
    return;
  // The function may close the screen that owns it
  const function_t keep_alive = fn;
  lua_State *L = keep_alive->lua.get();
  lua_rawgeti(L, LUA_REGISTRYINDEX, keep_alive->ref);
  const int args = push_args(L);
  if (!protected_call(L, args, result ? 1 : 0))
    return;
  if (result) {
    *result = lua_toboolean(L, -1);
    lua_pop(L, 1);
  }
}

void lua_app::call(const function_t &fn, bool *result) {
  call(fn, [](lua_State *) { return 0; }, result);
}

void lua_app::poll_jobs() {
  const auto current = lua;
  for (auto it = jobs.begin(); it != jobs.end();) {
    const bool alive = it->process.is_alive();
    it->pending_output += it->process.take_stdout();

    size_t start = 0;
    for (size_t end; (end = it->pending_output.find('\n', start)) != std::string::npos; start = end + 1) {
      const std::string line = it->pending_output.substr(start, end - start);
      call(it->on_line, [&](lua_State *L) { return lua_pushlstring(L, line.data(), line.size()), 1; }, nullptr);
      if (lua != current)
        return; // the script is gone, along with its jobs
    }
    it->pending_output.erase(0, start);

    if (alive) {
      ++it;
      continue;
    }
    const std::string last_line = std::move(it->pending_output);
    const function_t on_line = it->on_line, on_exit = it->on_exit;
    const int exit_code = it->process.get_exit_code().value_or(-1);
    it = jobs.erase(it);
    if (!last_line.empty())
      call(on_line, [&](lua_State *L) { return lua_pushlstring(L, last_line.data(), last_line.size()), 1; }, nullptr);
    call(on_exit, [&](lua_State *L) { return lua_pushinteger(L, exit_code), 1; }, nullptr);
    if (lua != current)
      return;
  }
  if (jobs.empty())
    controller_api->cancel_timer(std::exchange(jobs_timer, 0));
}

// ------------------------------------------------------------
// Lua API
// ------------------------------------------------------------

lua_app &lua_app::self(lua_State *L) {
  lua_app &app = **static_cast<lua_app **>(lua_getextraspace(L));
  // Finalizers run while the interpreter is closing, and functions keep running after they leave the app
  if (!app.lua)
    luaL_error(L, "the app was closed");
  return app;
}

lua_app::function_t lua_app::get_function(lua_State *L, const int index) {
  luaL_checktype(L, index, LUA_TFUNCTION);
  lua_pushvalue(L, index);
  return std::make_shared<function>(lua, luaL_ref(L, LUA_REGISTRYINDEX));
}

lua_app::function_t lua_app::get_optional_function(lua_State *L, const int index) {
  return lua_isnoneornil(L, index) ? nullptr : get_function(L, index);
}

/**
 * ui.menu(title, items)
 *
 * Open a menu. A "Back" entry is always added on top. Every item is one of:
 * - a string, displayed as is
 * - "-": a page break
 * - { "text", function, checked = nil, radio = false, enabled = true }
 *   If `checked` is set, the item is a check box and the function receives the new state.
 */
int lua_app::ui_menu(lua_State *L) {
  lua_app &app = self(L);
  const std::string title = luaL_checkstring(L, 1);
  luaL_checktype(L, 2, LUA_TTABLE);
  lua_settop(L, 2);

  ui::screens::menu_screen::actions_vector_t actions;
  actions.push_back(
    std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [&app] { app.get_ui_session().pop_screen(); }));

  const lua_Integer count = luaL_len(L, 2);
  for (lua_Integer i = 1; i <= count; i++) {
    lua_geti(L, 2, i);
    if (lua_type(L, 3) == LUA_TSTRING) {
      const std::string text = lua_tostring(L, 3);
      if (text == "-")
        actions.push_back(std::make_unique<ui::actions::page_break>());
      else
        actions.push_back(std::make_unique<ui::actions::label>(text, true));
      lua_settop(L, 2);
      continue;
    }

    luaL_checktype(L, 3, LUA_TTABLE);
    lua_geti(L, 3, 1);                // 4
    lua_geti(L, 3, 2);                // 5
    lua_getfield(L, 3, "checked");    // 6
    lua_getfield(L, 3, "radio");      // 7
    lua_getfield(L, 3, "enabled");    // 8
    const std::string text = luaL_checkstring(L, 4);
    const function_t on_select = app.get_function(L, 5);
    const bool enabled = lua_isnil(L, 8) || lua_toboolean(L, 8);

    if (lua_isnil(L, 6)) {
      actions.push_back(
        std::make_unique<ui::actions::button>(text, [&app, on_select] { app.call(on_select); }, enabled));
    } else {
      using ui::actions::toggle;
      const auto mode = lua_toboolean(L, 7) ? toggle::display_mode::RADIO_BUTTON : toggle::display_mode::CHECKBOX;
      actions.push_back(std::make_unique<toggle>(
        text,
        [&app, on_select](const bool checked) {
          app.call(on_select, [checked](lua_State *L) { return lua_pushboolean(L, checked), 1; }, nullptr);
          if (app.lua)
            app.get_ui_session().render();
        },
        lua_toboolean(L, 6),
        mode,
        enabled));
    }
    lua_settop(L, 2);
  }

  app.get_ui_session().push_screen(std::make_unique<ui::screens::menu_screen>(std::move(actions), title));
  return 0;
}

/**
 * ui.canvas { draw = function() end, key = function(key) end, tick = function() end, fps = 0, awake = false }
 *
 * Open a screen that is drawn by the script, with the functions in `gfx`.
 * - `draw` draws the frame.
 * - `key` receives "menu" or "power". If missing, any key closes the screen.
 * - `tick` is called `fps` times per second. The frame is redrawn if it returns true, or if it's missing.
 * - `awake` prevents the display from turning off.
 */
int lua_app::ui_canvas(lua_State *L) {
  lua_app &app = self(L);
  luaL_checktype(L, 1, LUA_TTABLE);
  lua_settop(L, 1);
  lua_getfield(L, 1, "draw");  // 2
  lua_getfield(L, 1, "tick");  // 3
  lua_getfield(L, 1, "key");   // 4
  lua_getfield(L, 1, "fps");   // 5
  lua_getfield(L, 1, "awake"); // 6

  auto screen = std::make_unique<canvas_screen>();
  screen->app = &app;
  screen->on_draw = app.get_function(L, 2);
  screen->on_tick = app.get_optional_function(L, 3);
  screen->on_key = app.get_optional_function(L, 4);
  screen->fps = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 5, 0), 0, 30));
  screen->awake = lua_toboolean(L, 6);
  app.get_ui_session().push_screen(std::move(screen));
  return 0;
}

/**
 * ui.loading(text)
 *
 * Open a loading screen, or change its text if it's already open. Close it with ui.back().
 */
int lua_app::ui_loading(lua_State *L) {
  lua_app &app = self(L);
  const std::string text = luaL_optstring(L, 1, "");
  auto &session = app.get_ui_session();
  const auto top = session.get_top_screen();
  if (auto *loading = top.has_value() ? dynamic_cast<ui::screens::loading_screen *>(&top->get()) : nullptr)
    loading->set_text(text);
  else
    session.push_screen(std::make_unique<ui::screens::loading_screen>(nullptr, text));
  return 0;
}

/** ui.back(): close the current screen. Closing the last one leaves the app. */
int lua_app::ui_back(lua_State *L) {
  self(L).get_ui_session().pop_screen();
  return 0;
}

/** ui.exit(): return to the main menu */
int lua_app::ui_exit(lua_State *L) {
  self(L).controller_api->goto_main_menu();
  return 0;
}

/** ui.refresh(): draw the current screen again */
int lua_app::ui_refresh(lua_State *L) {
  self(L).get_ui_session().render();
  return 0;
}

/** ui.timer(ms, function, repeat): call a function later. Returns the timer ID. */
int lua_app::ui_timer(lua_State *L) {
  lua_app &app = self(L);
  const auto interval = static_cast<uint32_t>(std::max<lua_Integer>(luaL_checkinteger(L, 1), 1));
  const function_t fn = app.get_function(L, 2);
  const bool repeat = lua_toboolean(L, 3);
  const uint32_t id = app.controller_api->schedule_timer(interval, repeat, [&app, fn] { app.call(fn); });
  app.timers.insert(id);
  lua_pushinteger(L, id);
  return 1;
}

/** ui.cancel(id): cancel a timer */
int lua_app::ui_cancel(lua_State *L) {
  lua_app &app = self(L);
  const auto id = static_cast<uint32_t>(luaL_checkinteger(L, 1));
  if (app.timers.erase(id) > 0)
    app.controller_api->cancel_timer(id);
  return 0;
}

/**
 * ui.exec(command, on_line, on_exit)
 *
 * Run a shell command in the background, as root. `on_line` receives each line of the output as soon as it's available,
 * `on_exit` receives the exit code. Both are optional. The command is killed when the app is closed.
 * Don't use os.execute or io.popen for slow commands, since they block the UI.
 */
int lua_app::ui_exec(lua_State *L) {
  lua_app &app = self(L);
  const std::string command = luaL_checkstring(L, 1);
  job &job = app.jobs.emplace_back();
  job.on_line = app.get_optional_function(L, 2);
  job.on_exit = app.get_optional_function(L, 3);
  if (const auto error = job.process.run({ "sh", "-c", command })) {
    app.jobs.pop_back();
    return luaL_error(L, "cannot run command: %s", strerror(*error));
  }
  if (app.jobs_timer == 0)
    app.jobs_timer = app.controller_api->schedule_timer(100, true, [&app] { app.poll_jobs(); });
  return 0;
}

static Clay_Color to_color(const lua_Integer rgb) {
  return { static_cast<float>((rgb >> 16) & 0xFF),
           static_cast<float>((rgb >> 8) & 0xFF),
           static_cast<float>(rgb & 0xFF),
           255 };
}

uint16_t lua_app::get_font(const int size) const {
  return controller_api->get_font(ui::theme::FONT_NAME_TEXT, size).value_or(0);
}

Clay_RenderCommand &lua_app::add_command(lua_State *L,
                                         const Clay_RenderCommandType type,
                                         const float x,
                                         const float y,
                                         const float w,
                                         const float h) {
  if (!drawing)
    luaL_error(L, "gfx functions can only be used while drawing a canvas");
  return commands.emplace_back(Clay_RenderCommand{ .boundingBox = { x, y, w, h }, .commandType = type });
}

/** gfx.clear(color): fill the screen. Colors are in the 0xRRGGBB format. */
int lua_app::gfx_clear(lua_State *L) {
  lua_app &app = self(L);
  const auto width = static_cast<float>(app.controller_api->get_screen_width());
  const auto height = static_cast<float>(app.controller_api->get_screen_height());
  auto &command = app.add_command(L, CLAY_RENDER_COMMAND_TYPE_RECTANGLE, 0, 0, width, height);
  command.renderData.rectangle.backgroundColor = to_color(luaL_optinteger(L, 1, 0));
  return 0;
}

static float check_float(lua_State *L, const int index) {
  return static_cast<float>(luaL_checknumber(L, index));
}

/** gfx.rect(x, y, width, height, color, border): draw a filled rectangle, or an outline of the given thickness */
int lua_app::gfx_rect(lua_State *L) {
  lua_app &app = self(L);
  const auto border = static_cast<uint16_t>(luaL_optinteger(L, 6, 0));
  auto &command = app.add_command(L,
                                  border ? CLAY_RENDER_COMMAND_TYPE_BORDER : CLAY_RENDER_COMMAND_TYPE_RECTANGLE,
                                  check_float(L, 1),
                                  check_float(L, 2),
                                  check_float(L, 3),
                                  check_float(L, 4));
  const Clay_Color color = to_color(luaL_optinteger(L, 5, 0xFFFFFF));
  if (border) {
    command.renderData.border.color = color;
    command.renderData.border.width = { border, border, border, border, 0 };
  } else {
    command.renderData.rectangle.backgroundColor = color;
  }
  return 0;
}

/** gfx.text(x, y, text, color, size): draw text. The available sizes are 8 and 12 (default). */
int lua_app::gfx_text(lua_State *L) {
  lua_app &app = self(L);
  const float x = check_float(L, 1), y = check_float(L, 2);
  const std::string text = luaL_checkstring(L, 3);
  const Clay_Color color = to_color(luaL_optinteger(L, 4, 0xFFFFFF));
  const auto size = static_cast<int>(luaL_optinteger(L, 5, ui::theme::FONT_SIZE_TEXT));

  auto &command = app.add_command(L, CLAY_RENDER_COMMAND_TYPE_TEXT, x, y, 0, 0);
  const std::string &stored = app.strings.emplace_back(text);
  command.renderData.text = {
    .stringContents = { static_cast<int32_t>(stored.size()), stored.data(), stored.data() },
    .textColor = color,
    .fontId = app.get_font(size),
    .fontSize = static_cast<uint16_t>(size),
  };
  return 0;
}

/** gfx.text_size(text, size): returns the width and height of the text, in pixels */
int lua_app::gfx_text_size(lua_State *L) {
  lua_app &app = self(L);
  const std::string text = luaL_checkstring(L, 1);
  const auto size = static_cast<int>(luaL_optinteger(L, 2, ui::theme::FONT_SIZE_TEXT));
  Clay_TextElementConfig config{ .fontId = app.get_font(size), .fontSize = static_cast<uint16_t>(size) };
  const auto [width, height] = app.controller_api->clay_measure_text(text, &config);
  lua_pushinteger(L, static_cast<lua_Integer>(width));
  lua_pushinteger(L, static_cast<lua_Integer>(height));
  return 2;
}

/** gfx.image(x, y, width, height, data): draw raw pixels, given as a string with 4 bytes (RGBA) per pixel */
int lua_app::gfx_image(lua_State *L) {
  lua_app &app = self(L);
  const lua_Integer width = luaL_checkinteger(L, 3), height = luaL_checkinteger(L, 4);
  size_t size = 0;
  const char *data = luaL_checklstring(L, 5, &size);
  luaL_argcheck(L, width > 0 && width <= 1024, 3, "invalid width");
  luaL_argcheck(L, height > 0 && height <= 1024, 4, "invalid height");
  luaL_argcheck(L, size == static_cast<size_t>(width * height * 4), 5, "wrong data size");

  auto &command = app.add_command(L,
                                  CLAY_RENDER_COMMAND_TYPE_IMAGE,
                                  check_float(L, 1),
                                  check_float(L, 2),
                                  static_cast<float>(width),
                                  static_cast<float>(height));
  const auto &image = app.images.emplace_back(static_cast<int>(width),
                                              static_cast<int>(height),
                                              IMAGE_FORMAT_RAW,
                                              PIXEL_FORMAT_RGBA8888);
  std::copy_n(reinterpret_cast<const ui::rgba_pixel *>(data), width * height, image.get_data());
  command.renderData.image.imageData = const_cast<image_descriptor_t *>(static_cast<const image_descriptor_t *>(&image));
  return 0;
}
