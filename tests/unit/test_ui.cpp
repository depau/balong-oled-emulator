// The UI library: menu geometry, sessions, renderer
#include "unit.hpp"

#include <atomic>
#include <unistd.h>

#include "symbols.h"
#include "ui/actions/button.hpp"
#include "ui/actions/label.hpp"
#include "ui/actions/page_break.hpp"
#include "ui/actions/radio.hpp"
#include "ui/actions/toggle.hpp"
#include "ui/background_tasks.hpp"
#include "ui/screens/loading_screen.hpp"
#include "ui/screens/menu_screen.hpp"
#include "ui/ui_session.hpp"

using namespace ui::actions;
using ui::screens::menu_screen;

namespace {
/** A menu that is always on the screen, without any app */
struct menu_fixture {
  fake_controller controller;
  menu_screen::actions_vector_t actions;
  std::unique_ptr<menu_screen> menu;

  explicit menu_fixture(const bool small = false) : controller(small) {
    controller.descriptor.on_keypress = [](void *userptr, const app_api_t api, const int button) {
      static_cast<menu_fixture *>(userptr)->menu->handle_keypress(*api, button);
    };
    controller.app = this;
    controller.active = true;
  }

  template<typename Action, typename... Args>
  Action &add(Args &&...args) {
    auto action = std::make_unique<Action>(std::forward<Args>(args)...);
    Action &result = *action;
    actions.push_back(std::move(action));
    return result;
  }

  void show(const std::string &title = "Title") {
    menu = std::make_unique<menu_screen>(actions, title);
    menu->render(controller);
  }
};
} // namespace

TEST(ui, menu_wraps_around_and_selects) {
  menu_fixture f;
  int selected = 0;
  f.add<button>("One", [&] { selected = 1; });
  f.add<button>("Two", [&] { selected = 2; });
  f.show("The title");
  check(f.controller.screen.contains("The title"), "the title is missing");
  check_equal(f.controller.walk(), std::vector<std::string>{ "One", "Two" }, "entries");
  f.controller.select("Two");
  check_equal(selected, 2, "selected entry");
}

TEST(ui, disabled_entries_cannot_be_selected) {
  menu_fixture f;
  bool selected = false;
  f.add<button>("Disabled", [&] { selected = true; }, false);
  f.add<label>("Label");
  f.show();
  check(f.controller.screen.selected_is_gray, "disabled entries need a gray border");
  f.controller.select("Disabled");
  f.controller.select("Label");
  check(!selected, "a disabled entry was selected");
}

TEST(ui, toggles_and_radio_buttons) {
  menu_fixture f;
  std::string key;
  std::vector<int> states;
  radio::group group{ 0, [&](const std::string &selected) { key = selected; } };
  const auto &check_box = f.add<toggle>("Check", [&](const bool on) { states.push_back(on); }, false);
  const auto &first = f.add<radio>("A", "a", group);
  const auto &second = f.add<radio>("B", "b", group);
  f.show();
  check(f.controller.screen.raw.find(GLYPH_CHECKBOX_UNCHECKED) != std::string::npos, "the empty box is missing");
  f.controller.select("Check");
  check(check_box.is_checked(), "it's not checked");
  f.controller.select("Check");
  check(states == std::vector{ 1, 0 }, "wrong states");
  f.controller.select("A");
  check_equal(key, "", "callback of a button that was already active");
  f.controller.select("B");
  check_equal(key, "b", "key of the radio button");
  check(second.is_checked() && !first.is_checked(), "exactly one must be active");
}

TEST(ui, issue6_labels_are_hoverable_unless_told_otherwise) {
  check(label("text").is_hoverable(), "labels must be hoverable by default, to scroll to them");
  check(!label("text", false).is_hoverable(), "hoverable = false is ignored");

  menu_fixture f;
  f.add<label>("Fixed", false);
  f.add<button>("One", [] {});
  f.add<label>("Hoverable");
  f.show();
  check(f.controller.screen.contains("Fixed"), "it must still be shown");
  check_equal(f.controller.walk(), std::vector<std::string>{ "One", "Hoverable" }, "entries");
}

TEST(ui, only_fixed_labels_do_not_hang) {
  menu_fixture f;
  f.add<label>("One", false);
  f.add<label>("Two", false);
  f.show();
  f.controller.press(BUTTON_MENU);
  f.controller.press(BUTTON_POWER);
  check_equal(f.controller.screen.selected, "", "active entry");
}

TEST(ui, issue7_full_pages_do_not_shift_the_next_ones) {
  // Three lines of text fill exactly one page of the small display
  menu_fixture f(true);
  for (const std::string page : { "A", "B", "C", "D" }) {
    if (page != "A")
      f.add<page_break>();
    f.add<label>(page + "1\n" + page + "2\n" + page + "3");
  }
  f.show();
  const float top = f.controller.screen.selected_y;
  for (const std::string page : { "A", "B", "C", "D" }) {
    const frame &screen = f.controller.screen;
    check_equal(screen.selected, page + "1 " + page + "2 " + page + "3", "active entry");
    check_equal(screen.selected_y - top, 0, "shift of page " + page);
    check_equal(screen.text, screen.selected, "text of the page");
    f.controller.press(BUTTON_MENU);
  }
}

TEST(ui, issue7_partial_pages_start_from_the_top) {
  menu_fixture f;
  for (const std::string page : { "A", "B", "C" }) {
    f.add<button>(page + " first", [] {});
    f.add<button>(page + " second", [] {});
    f.add<page_break>();
  }
  f.show();
  const float top = f.controller.screen.selected_y;
  for (const std::string page : { "A", "B", "C" }) {
    check_equal(f.controller.screen.selected, page + " first", "active entry");
    check_equal(f.controller.screen.selected_y - top, 0, "shift of page " + page);
    f.controller.press(BUTTON_MENU);
    check_equal(f.controller.screen.selected, page + " second", "active entry");
    f.controller.press(BUTTON_MENU);
  }
}

TEST(ui, long_entries_are_scrolled_to_the_end) {
  menu_fixture f(true);
  std::string text;
  for (int i = 0; i < 20; i++)
    text += (i ? "\n" : "") + std::string("line") + std::to_string(i);
  f.add<label>(text);
  f.add<button>("Next", [] {});
  f.show();
  const std::string seen = f.controller.read_all();
  for (int i = 0; i < 20; i++)
    check(seen.find("line" + std::to_string(i)) != std::string::npos, "line " + std::to_string(i) + " is never visible");
  check(seen.find("Next") != std::string::npos, "the next entry is never reached");
}

TEST(ui, issue11_last_screen_is_kept) {
  fake_controller controller;
  ui::ui_session session(controller);
  int left = 0;
  controller.descriptor.on_leave = [](void *userptr, app_api_t) { ++*static_cast<int *>(userptr); };
  controller.app = &left;

  const auto make_screen = [&](const std::string &name) {
    menu_screen::actions_vector_t actions;
    actions.push_back(std::make_unique<button>(name, [&session] { session.pop_screen(); }));
    return std::make_unique<menu_screen>(std::move(actions), "Title");
  };
  session.push_screen_norender(make_screen("First"));
  session.push_screen_norender(make_screen("Second"));
  controller.active = true;
  session.on_enter();
  session.handle_keypress(BUTTON_POWER);
  check_equal(controller.screen.selected, "First", "screen after closing the second one");
  check(controller.active, "it must not leave while there are other screens");

  for (int i = 1; i <= 2; i++) {
    session.handle_keypress(BUTTON_POWER);
    check_equal(left, i, "times that the app was left");
    session.on_leave();
    check(session.get_top_screen().has_value(), "the last screen was removed, so the app can't be opened again");
    controller.screen = {};
    controller.active = true;
    session.on_enter();
    check(controller.active, "the app closed itself on entry");
    check_equal(controller.screen.selected, "First", "screen after opening the app again");
  }
}

TEST(ui, session_only_ticks_while_needed) {
  fake_controller controller;
  ui::ui_session session(controller);
  controller.active = true;
  session.on_enter();
  auto &loading = session.push_screen(std::make_unique<ui::screens::loading_screen>(
    [&](int) { session.pop_screen(); }, "Please wait"));
  check(controller.screen.contains("Please wait"), "the text is missing");
  check_equal(controller.active_timers(), 1u, "timers while loading");
  size_t frames = controller.frames;
  controller.advance(1000);
  check(controller.frames > frames + 10, "it's not animated");
  loading.set_text("Almost");
  controller.advance(100);
  check(controller.screen.contains("Almost"), "the text did not change");

  session.on_leave();
  frames = controller.frames;
  controller.advance(1000);
  check_equal(controller.frames, frames, "frames drawn after leaving");
  check_equal(controller.active_timers(), 0u, "timers after leaving");
}

TEST(ui, background_tasks_are_discarded_after_stopping) {
  fake_controller controller;
  ui::background_tasks tasks(&controller);
  bool delivered = false;
  tasks.run([&](const auto &context) { context.post([&] { delivered = true; }); });
  controller.wait([&] { return delivered; }, "the result");

  std::atomic<int> state = 0;
  bool late = false;
  tasks.run([&](const auto &context) {
    state = 1;
    while (!context.stopped())
      usleep(1000);
    context.post([&] { late = true; });
    state = 2;
  });
  wait_until([&] { return state == 1; }, "the task to start");
  tasks.stop();
  wait_until([&] { return state == 2; }, "the task to notice that it was stopped");
  controller.advance(1000);
  check(!late, "a result was delivered after stopping");
  check_equal(controller.active_timers(), 0u, "timers after stopping");
}

// ------------------------------------------------------------
// Renderer
// ------------------------------------------------------------

/** Fill the small display with a color, returning how many of its pixels are on */
static int lit_pixels(const Clay_Color color, const Clay_RenderCommandType type) {
  std::array<uint16_t, 128 * 64 / 16> buffer{};
  const font_registry_t fonts;
  const uint8_t pixel[]{ static_cast<uint8_t>(color.r), static_cast<uint8_t>(color.g), static_cast<uint8_t>(color.b), 255 };
  std::vector<uint8_t> pixels;
  for (int i = 0; i < 128 * 64; i++)
    pixels.insert(pixels.end(), pixel, pixel + 4);
  image_descriptor_t image{ pixels.size(), 128, 64, IMAGE_FORMAT_RAW, PIXEL_FORMAT_RGBA8888, pixels.data() };

  Clay_RenderCommand command{ .boundingBox = { 0, 0, 128, 64 }, .commandType = type };
  if (type == CLAY_RENDER_COMMAND_TYPE_IMAGE)
    command.renderData.image.imageData = &image;
  else
    command.renderData.rectangle.backgroundColor = color;
  ClayBW1Renderer(buffer.data(), fonts).render({ 1, 1, &command });

  int count = 0;
  for (const uint16_t word : buffer)
    count += __builtin_popcount(word);
  return count;
}

TEST(ui, issue12_red_is_brighter_than_blue) {
  constexpr int ALL = 128 * 64;
  // Green alone isn't enough to reach the threshold of the images, 0.4. Red weighs 0.21, blue 0.07.
  check_equal(lit_pixels({ 255, 100, 0, 255 }, CLAY_RENDER_COMMAND_TYPE_IMAGE), ALL, "lit pixels of a red image");
  check_equal(lit_pixels({ 0, 100, 255, 255 }, CLAY_RENDER_COMMAND_TYPE_IMAGE), 0, "lit pixels of a blue image");
  // Rectangles are dithered from 0.25
  check_equal(lit_pixels({ 255, 40, 0, 255 }, CLAY_RENDER_COMMAND_TYPE_RECTANGLE), ALL / 2, "lit pixels of a red area");
  check_equal(lit_pixels({ 0, 40, 255, 255 }, CLAY_RENDER_COMMAND_TYPE_RECTANGLE), 0, "lit pixels of a blue area");
}

TEST(ui, black_and_white_on_the_small_display) {
  check_equal(lit_pixels({ 255, 255, 255, 255 }, CLAY_RENDER_COMMAND_TYPE_RECTANGLE), 128 * 64, "white area");
  check_equal(lit_pixels({ 0, 0, 0, 255 }, CLAY_RENDER_COMMAND_TYPE_RECTANGLE), 0, "black area");
  check_equal(lit_pixels({ 128, 128, 128, 255 }, CLAY_RENDER_COMMAND_TYPE_RECTANGLE), 128 * 64 / 2, "gray area");
}

TEST(ui, malformed_utf8_is_replaced) {
  const auto decode = [](std::string_view text) {
    std::vector<uint32_t> codepoints;
    while (!text.empty())
      codepoints.push_back(next_codepoint(text));
    return codepoints;
  };
  check(decode("a\xE2\x82\xAC") == std::vector<uint32_t>{ 'a', 0x20AC }, "euro sign");
  check(decode("\xF0\x9F\x98\x80") == std::vector<uint32_t>{ 0x1F600 }, "emoji");
  check(decode("\xE2\x82") == std::vector<uint32_t>{ 0xFFFD, 0xFFFD }, "truncated");
  check(decode("\xC3z") == std::vector<uint32_t>{ 0xFFFD, 'z' }, "missing continuation");
}

// ------------------------------------------------------------
// Names of the scripts
// ------------------------------------------------------------

namespace {
struct script_names : binding_app<script_names, int, ".sh"> {
  using binding_app::app_name_from_path;
};
} // namespace

TEST(ui, script_names_come_from_the_files) {
  const auto name = &script_names::app_name_from_path;
  check_equal(name("/apps/10-my_app.sh"), "My app", "name");
  check_equal(name("plain.sh"), "Plain", "name without a prefix");
  check_equal(name("/apps/2fast.sh"), "2fast", "name that starts with a number");
  check_equal(name("/apps/10-.sh"), "[unnamed script]", "name with only the prefix");
  // Also used for the folders
  check_equal(readable_name("990-my_tools"), "My tools", "name of a folder");
  check_equal(readable_name("10-"), "", "name of a folder with only the prefix");
}
