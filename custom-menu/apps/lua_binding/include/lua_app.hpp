#pragma once

#include <deque>
#include <list>
#include <memory>
#include <set>
#include <string>
#include <vector>

// Not lua.hpp, since Lua is built as C++
#include <lua.h>

#include <lauxlib.h>
#include <lualib.h>

#include "apps/app_api.hpp"
#include "clay.hpp"
#include "ui/image.hpp"
#include "ui/subprocess.hpp"
#include "ui/ui_session_app.hpp"

/**
 * A Lua script running as an app. The script runs every time the app is entered, and it's destroyed on leave.
 *
 * Lua is built as C++, so errors are exceptions, and it's safe to raise them from functions that own C++ objects.
 */
class lua_app : public ui::ui_session_app<lua_app> {
  friend class canvas_screen;

  // Interrupt functions that run for more than about 1 second, since they block the whole UI
  static constexpr int MAX_INSTRUCTIONS = 20'000'000;

  /** Reference to a Lua function that keeps the interpreter alive */
  struct function {
    std::shared_ptr<lua_State> lua;
    int ref;

    function(std::shared_ptr<lua_State> lua, const int ref) : lua(std::move(lua)), ref(ref) {}
    ~function() { luaL_unref(lua.get(), LUA_REGISTRYINDEX, ref); }
    function(const function &) = delete;
    function &operator=(const function &) = delete;
  };
  using function_t = std::shared_ptr<function>;

  struct job {
    subprocess::process process;
    std::string pending_output;
    function_t on_line;
    function_t on_exit;
  };

  app_api_t controller_api = nullptr;
  std::string name;
  std::string path;

  std::shared_ptr<lua_State> lua;
  std::set<uint32_t> timers;
  std::list<job> jobs;
  uint32_t jobs_timer = 0;

  // Contents of the frame that is being drawn by the script
  bool drawing = false;
  std::vector<Clay_RenderCommand> commands;
  std::deque<std::string> strings;
  std::deque<ui::image_with_data> images;

  void start();
  void stop();

  /** Pop the error message from the stack, and show it after leaving the app. */
  void report_error(lua_State *L);

  /** Call the function at the given stack position (below its arguments), reporting errors. */
  bool protected_call(lua_State *L, int args, int results);

  /** Call a function with the given arguments. If `result` is provided, it's set to the returned boolean. */
  void call(const function_t &fn, bool *result = nullptr);
  template<typename Push>
  void call(const function_t &fn, Push &&push_args, bool *result);

  void poll_jobs();

  // Lua API. The current instance is stored in the interpreter's extra space.
  static lua_app &self(lua_State *L);
  function_t get_function(lua_State *L, int index);
  function_t get_optional_function(lua_State *L, int index);
  Clay_RenderCommand &add_command(lua_State *L, Clay_RenderCommandType type, float x, float y, float w, float h);
  uint16_t get_font(int size) const;

  static int ui_menu(lua_State *L);
  static int ui_canvas(lua_State *L);
  static int ui_loading(lua_State *L);
  static int ui_back(lua_State *L);
  static int ui_exit(lua_State *L);
  static int ui_refresh(lua_State *L);
  static int ui_timer(lua_State *L);
  static int ui_cancel(lua_State *L);
  static int ui_exec(lua_State *L);

  static int gfx_clear(lua_State *L);
  static int gfx_rect(lua_State *L);
  static int gfx_text(lua_State *L);
  static int gfx_text_size(lua_State *L);
  static int gfx_image(lua_State *L);

public:
  lua_app() = default;
  explicit lua_app(const app_api_t controller_api, const std::string &name, const std::string &path) :
    ui_session_app(controller_api), controller_api(controller_api), name(name), path(path) {}

  void on_enter(app_api_t);
  void on_leave(app_api_t);
  wake_state_t get_minimum_wake_state(app_api_t);
};
