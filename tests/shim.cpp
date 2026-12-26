// Preloaded into the emulator by the end-to-end tests: provides the fake modem, and prints the contents of the screen.
//
// TEST_MODEM is the name of the modem to use, with optional settings: see make_modem()
#include <cstdlib>
#include <dlfcn.h>
#include <functional>
#include <sstream>
#include <unistd.h>

#include "fakes.hpp"
#include "frame.hpp"
#include "modems.hpp"

static std::shared_ptr<fakes::modem> make_modem(const std::string &name) {
  const auto stk = std::make_shared<stk_modem>();
  const auto esim = std::make_shared<esim_modem>();
  const std::map<std::string, std::function<std::shared_ptr<fakes::modem>()>> modems{
    { "ok", [] { return std::make_shared<ok_modem>(); } },
    { "mute", [] { auto modem = std::make_shared<ok_modem>(); modem->muted = true; return modem; } },
    { "stk", [&] { return stk; } },
    { "stk-type7", [&] { stk->main_type = 7; return stk; } },
    { "stk-pushed-text", [&] { stk->pushes_text = true; return stk; } },
    { "stk-pending-text", [&] { stk->pending = stk_modem::PUSHED_TEXT; return stk; } },
    { "stk-refused", [&] { stk->refuses_selections = true; return stk; } },
    { "stk-locked", [&] { stk->locked_up = true; return stk; } },
    { "esim", [&] { return esim; } },
    { "esim-6b00-once", [&] { esim->out_of_sync_channels = 1; return esim; } },
    { "esim-6b00", [&] { esim->out_of_sync_channels = 1000000; return esim; } },
    { "esim-6b00-on-enable", [&] { esim->breaks_on_enable = true; return esim; } },
  };
  const auto it = modems.find(name);
  if (it == modems.end()) {
    fprintf(stderr, "Unknown TEST_MODEM. The available ones are:");
    for (const auto &[known, factory] : modems)
      fprintf(stderr, " %s", known.c_str());
    fputc('\n', stderr);
    _exit(2);
  }
  return it->second();
}

__attribute__((constructor)) static void setup() {
  if (const char *name = getenv("TEST_MODEM"))
    fakes::current_modem = make_modem(name);
  if (const char *speedup = getenv("TEST_MODEM_SPEEDUP"))
    fakes::modem_speedup = atoi(speedup);
}

struct display_controller_api;

/** Print "[screen] <active entry><tab><all the text>" for every frame, before returning to the key handler */
extern "C" __attribute__((visibility("default"))) void app_api_clay_render(display_controller_api *api,
                                                                          const Clay_RenderCommandArray *commands) {
  using render_t = void (*)(display_controller_api *, const Clay_RenderCommandArray *);
  static const auto render = reinterpret_cast<render_t>(dlsym(RTLD_NEXT, "app_api_clay_render"));
  render(api, commands);

  // A single write, since other threads may also be printing
  const frame frame(*commands);
  const std::string line = "[screen] " + frame.selected + "\t" + frame.text + "\n";
  (void) !write(STDOUT_FILENO, line.data(), line.size());
}
