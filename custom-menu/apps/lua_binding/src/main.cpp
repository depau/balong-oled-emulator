#include <unistd.h>

#include "lua_app.hpp"

class lua_binding_app : public binding_app<lua_binding_app, lua_app, ".lua"> {
public:
  lua_binding_app() = default;

  explicit lua_binding_app(const app_api_t controller_api) : binding_app(controller_api) {}

  app_descriptor *load_app(const app_api_t controller_api, const char *app_path, void **app_userptr) {
    const std::string name = app_name_from_path(app_path);
    *app_userptr = new lua_app(controller_api, name, app_path);
    return build_descriptor(name);
  }
};

DECLARE_CPP_APP("Lua", lua_binding_app);
