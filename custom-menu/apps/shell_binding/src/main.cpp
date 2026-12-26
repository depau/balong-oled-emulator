#include <cassert>
#include <iostream>
#include <unistd.h>

#include "adapter.hpp"
#include "apps/app_api.h"
#include "apps/app_api.hpp"
#include "debug.h"

class shell_script_binding_app : public binding_app<shell_script_binding_app, shell_script_adapter, ".sh"> {
public:
  shell_script_binding_app() {}

  explicit shell_script_binding_app(app_api_t controller_api) : binding_app(controller_api) {}

  app_descriptor *load_app(const app_api_t controller_api, const char *app_path, void **app_userptr) {
    if (access(app_path, X_OK) != 0) {
      std::cerr << "warning: Shell script app is not executable: " << app_path << std::endl;
      return nullptr;
    }

    const std::string script_name = app_name_from_path(app_path);
    auto *adapter = new adapter_t(controller_api, script_name, app_path);
    *app_userptr = static_cast<void *>(adapter);

    debugf("shell_script_binding: loaded script app: %s (%s)\n", script_name.c_str(), app_path);

    return build_descriptor(script_name);
  }
};

DECLARE_CPP_APP("Shell Script App", shell_script_binding_app);
