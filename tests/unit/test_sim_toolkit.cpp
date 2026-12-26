#include "unit.hpp"

#include "stk_client.hpp"

using commands_t = std::vector<std::string>;
using selections_t = std::vector<std::pair<int, int>>;

// ------------------------------------------------------------
// Parsing
// ------------------------------------------------------------

TEST(sim_toolkit, texts_are_decoded) {
  const std::vector<std::pair<std::string, std::string>> cases{
    { "4553544B6D65", "ESTKme" },
    { "4553544B6D65\",0,", "ESTKme" }, // the rest of the line
    { "00480069", "Hi" },
    { "0400480069", "Hi" }, // after the coding scheme
    { "80003C0020003E0020004600690072007300740079", "< > Firsty" },
    { "00E8006C", "\u00E8l" },
    { "4E6577732020", "News" }, // padding
    { "", "" },
    { "ZZ", "" },
    { "414", "A" }, // incomplete
  };
  for (const auto &[hex, text] : cases)
    check_equal(stk::decode_text(hex), text, "text of " + hex);
}

TEST(sim_toolkit, texts_survive_a_round_trip) {
  check_equal(stk::encode_text("Hi!"), "486921", "encoded text");
  check_equal(stk::decode_text(stk::encode_text("Hello there")), "Hello there", "decoded text");
}

TEST(sim_toolkit, menus_are_parsed) {
  const auto menu = stk::parse_menu(stk_modem::SUBMENU);
  check(menu.has_value(), "the menu was not recognized");
  check_equal(menu->type, 9, "type");
  check_equal(menu->title, "Profiles", "title");
  std::vector<std::string> buttons;
  std::vector<int> indices;
  for (const stk::item &item : menu->items) {
    check(item.index != 242, "the page number must be skipped");
    if (item.is_label)
      continue;
    buttons.push_back(item.text);
    indices.push_back(item.index);
  }
  check_equal(buttons,
              std::vector<std::string>{ ">X<", "<#> Bootstrap", "< > Firsty", "< > Speedtest Trave",
                                        "< > BetterRoaming", "< > BetterRoaming", "Next page" },
              "items");
  check(indices == std::vector{ 255, 1, 2, 3, 4, 5, 241 }, "wrong indices");
}

TEST(sim_toolkit, the_cards_own_back_entry_stays_selectable) {
  const auto menu = stk::parse_menu(stk_modem::SUBMENU);
  const auto back = std::find_if(menu->items.begin(), menu->items.end(),
                                 [](const stk::item &item) { return item.index == stk::ITEM_SIM_BACK; });
  check(back != menu->items.end(), "no back entry in the menu");
  check(!back->is_label, "the card's back entry must not be an info line");
}

TEST(sim_toolkit, previous_page_is_not_an_info_line) {
  const auto menu = stk::parse_menu(stk_modem::SUBMENU_PAGE_2);
  check(menu.has_value(), "the menu was not recognized");
  const stk::item &last = menu->items.back(); // it has the same index as the info lines
  check_equal(last.text, "Previous page", "last item");
  check_equal(last.index, 240, "its index");
  check(!last.is_label, "it must be selectable");
}

TEST(sim_toolkit, malformed_menus_are_refused) {
  check(!stk::parse_menu({}).has_value(), "no lines");
  check(!stk::parse_menu({ "^STIN: 0, 0, 0", "^STGI: 1,6" }).has_value(), "no texts");
  check(!stk::parse_menu({ "^STGI:0,6,\"4553544B6D65\"" }).has_value(), "only a title");
  (void) stk::parse_menu({ "^STGI: ", "^STGI: 0,\"", "^STGI: 99999999999999,9,\"0", "^STGI:1,6,\"ZZ\"" });
}

TEST(sim_toolkit, issue5_info_lines_are_labels) {
  const auto menu = stk::parse_menu(stk_modem::INFO);
  check(menu.has_value(), "the menu was not recognized");
  std::vector<std::string> labels;
  for (const stk::item &item : menu->items) {
    if (item.index == 240) {
      check(item.is_label, "\"" + item.text + "\" is not a label");
      labels.push_back(item.text);
    } else if (item.index < 240) {
      check(!item.is_label, "\"" + item.text + "\" must be selectable");
    }
  }
  check_equal(labels, std::vector<std::string>{ "ICCID: 8948010000067595942", "SPN: Bootstrap", "Name:" }, "labels");
}

// ------------------------------------------------------------
// App
// ------------------------------------------------------------

namespace {
struct stk_app : fake_controller {
  std::shared_ptr<stk_modem> modem = use_modem<stk_modem>();

  stk_app() { load("sim_toolkit"); }

  /**
   * Wait for the menu with the given title. If the card pushed a text, it doesn't matter whether it's in the menu or on
   * its own screen.
   */
  void wait_menu(const std::string &title) {
    const auto is_menu = [&] { return screen.text.starts_with(title + " Back"); };
    wait([&] { return active && (is_menu() || screen.selected == "OK"); }, "the menu " + title);
    if (screen.selected == "OK") {
      press(BUTTON_POWER);
      wait([&] { return active && is_menu(); }, "the menu " + title);
    }
  }

  void open() {
    enter();
    wait_menu("ESTKme");
  }

  void open_submenu() {
    select("Profiles");
    wait_menu("Profiles");
  }

  void open_info() {
    select("<#> Bootstrap");
    wait_menu("Profiles");
    check(read_all().find("Rename") != std::string::npos, "this isn't the info screen: " + screen.text);
  }

  void wait_selections(const selections_t &expected) {
    wait([&] { return modem->locked([&] { return modem->selections == expected; }); }, "the card to get the selection");
  }

  bool is_text_pending() {
    return modem->locked([&] { return !modem->pending.empty(); });
  }

  bool has_received(const std::string &command) const {
    const commands_t commands = modem->commands();
    return std::find(commands.begin(), commands.end(), command) != commands.end();
  }

  void wait_port_closed() {
    wait([&] { return modem->open_ports() == 0; }, "the AT port to be closed");
  }
};
} // namespace

TEST(sim_toolkit, navigates_the_menus) {
  stk_app app;
  app.open();
  check_equal(app.walk(),
              commands_t{ "Back", "Profiles", "Download", "Privacy", "Tools", "Settings", "About", "Refresh" },
              "main menu");
  app.open_submenu();
  // Two profiles in a row have the same name, so walk() counts them once
  check_equal(app.walk(),
              commands_t{ "Back", ">X<", "<#> Bootstrap", "< > Firsty", "< > Speedtest Trave", "< > BetterRoaming",
                          "Next page", "Refresh" },
              "submenu");
  app.open_info();
  app.wait_selections({ { 0, 1 }, { 1, 1 } });
  check(app.has_received("AT^STGR=0,1,1,1"), "the main menu must be answered as type 0");
  check(app.has_received("AT^STGR=6,1,1,1"), "submenus must be answered as type 6");
}

TEST(sim_toolkit, submenu_pages_can_be_changed) {
  stk_app app;
  app.open();
  app.open_submenu();
  app.select("Next page");
  app.wait_menu("Profiles");
  check_equal(app.walk(),
              commands_t{ "Back", ">X<", "< > Tigo", "< > Iliad Italy", "Previous page", "Refresh" }, "page 2");
  app.select("Previous page");
  app.wait_menu("Profiles");
  app.select("<#> Bootstrap");
  app.wait_selections({ { 0, 1 }, { 1, 241 }, { 1, 240 }, { 1, 1 } });
}

TEST(sim_toolkit, leaving_ends_the_session) {
  stk_app app;
  app.open();
  app.select("Back");
  check(!app.active, "the app did not close");
  app.wait_port_closed();
  check_equal(app.modem->level, 0, "level of the card");
  app.open();
  app.open_submenu();
}

TEST(sim_toolkit, the_cards_back_entry_climbs_instead_of_leaving) {
  stk_app app;
  app.open();
  app.open_submenu();
  app.select("Back");
  app.wait_menu("ESTKme"); // the main menu of the card, not the menu of the router
  check(app.active, "the app must stay open");
  // The card is back at its main menu, so a further Back still leaves it
  app.wait_selections({ { 0, 1 }, { 1, 255 } });
}

TEST(sim_toolkit, missing_port_is_an_error) {
  stk_app app;
  fakes::current_modem = nullptr;
  app.enter();
  app.wait([&] { return !app.active || app.screen.selected == "Back"; }, "an error");
}

TEST(sim_toolkit, issue1_type7_main_menu_is_answered_as_main) {
  stk_app app;
  app.modem->main_type = 7;
  app.open();
  app.open_submenu();
  app.wait_selections({ { 0, 1 } });
}

TEST(sim_toolkit, issue1_deeper_levels_after_a_type7_main_menu) {
  stk_app app;
  app.modem->main_type = 7;
  app.open();
  app.open_submenu();
  app.open_info();
  app.select("* Enable *");
  app.wait_selections({ { 0, 1 }, { 1, 1 }, { 2, 2 } });
}

TEST(sim_toolkit, issue2_text_is_acknowledged) {
  stk_app app;
  app.open();
  app.select("About");
  app.wait_text(stk_modem::ABOUT_TEXT);
  app.press(BUTTON_POWER);
  app.wait_menu("ESTKme");
  check(app.has_received("AT^STGR=1,4,1,0"), "the text was not acknowledged with its qualifier");
  check(!app.is_text_pending(), "the text is still pending");
}

TEST(sim_toolkit, issue2_text_pushed_along_with_a_menu) {
  stk_app app;
  app.modem->pushes_text = true;
  app.open();
  app.open_submenu();
  app.open_info();
  app.wait_selections({ { 0, 1 }, { 1, 1 } });
  check(!app.is_text_pending(), "the text is still pending");
}

TEST(sim_toolkit, issue2_text_left_by_a_previous_session) {
  stk_app app;
  app.modem->pending = stk_modem::PUSHED_TEXT;
  app.open();
  app.open_submenu();
  app.wait_selections({ { 0, 1 } });
  check(!app.is_text_pending(), "the text is still pending");
}

TEST(sim_toolkit, issue2_leaving_does_not_leave_the_session_busy) {
  stk_app app;
  app.modem->pushes_text = true;
  app.open();
  app.open_submenu();
  app.select("Back"); // back to the main menu of the card, along with the text it pushed
  app.wait_menu("ESTKme");
  app.select("Back"); // that Back has no back entry, so it leaves
  app.wait_port_closed();
  check(!app.is_text_pending(), "the text is still pending");
}

static bool suggests_restart(const std::string &text) {
  return text.find("estart") != std::string::npos || text.find("eboot") != std::string::npos ||
         text.find("off and on") != std::string::npos;
}

TEST(sim_toolkit, issue3_every_screen_has_an_exit) {
  stk_app app;
  for (int depth = 0; depth < 4; depth++) {
    app.open();
    if (depth == 1 || depth == 2)
      app.open_submenu();
    if (depth == 2)
      app.open_info();
    if (depth == 3) {
      app.select("About");
      app.wait_text(stk_modem::ABOUT_TEXT);
      app.press(BUTTON_POWER);
      app.wait_menu("ESTKme");
    }
    // The card's own back entries climb one level at a time, until its main menu, where Back leaves the app
    const int climbs = depth == 3 ? 0 : depth; // the text screen goes back to the main menu on its own
    for (int back = 0; back < climbs; back++) {
      // The loading screen also has a Back button, and pressing it exits the app, so wait for the real menu first
      app.wait([&] {
        return app.screen.selected != "Loading" && (app.screen.selected == "Back" || app.screen.selected == "OK");
      }, "a menu to climb from");
      app.select(app.screen.selected == "OK" ? "OK" : "Back");
      app.wait_text("Loading");
      app.wait([&] { return !app.screen.text.contains("Loading"); }, "the next menu after climbing back");
    }
    if (climbs > 0) {
      app.wait([&] { return app.has_received("AT^STGR=6,1,1,255"); }, "the back entry to be sent to the card");
      check(app.active, "the app did not stay open");
    }
    app.select("Back");
    check(!app.active, "the app did not close");
    app.wait_port_closed();
  }
}

TEST(sim_toolkit, issue3_loading_can_be_left_at_any_time) {
  fakes::modem_speedup = 20;
  stk_app app;
  app.modem->muted = true;
  app.enter();
  app.wait_text("Loading");
  app.press(BUTTON_MENU);
  check(!app.active, "the app did not close");
  app.modem->locked([&] { app.modem->muted = false; });
  app.wait_port_closed();
  app.open();
}

TEST(sim_toolkit, issue3_leaving_while_loading_does_not_lock_the_session) {
  stk_app app;
  app.open();
  app.select("Profiles");
  app.wait_text("Loading");
  app.press(BUTTON_MENU);
  check(!app.active, "the app did not close");
  app.wait_port_closed();
  check_equal(app.modem->level, 0, "level of the card");
  app.open();
  app.open_submenu();
}

TEST(sim_toolkit, issue3_unresponsive_modem_leads_to_an_exit) {
  fakes::modem_speedup = 20;
  stk_app app;
  app.open();
  app.modem->locked([&] { app.modem->muted = true; });
  app.select("Profiles");
  app.wait_text("Loading");
  app.wait_selected("Back"); // without pressing any key
  app.modem->locked([&] { app.modem->muted = false; });
  app.press(BUTTON_POWER);
  check(!app.active, "the app did not close");
  app.open();
}

TEST(sim_toolkit, issue3_resets_a_session_left_open) {
  stk_app app;
  app.modem->level = 1; // by somebody else
  app.open();
  app.open_submenu();
}

TEST(sim_toolkit, issue3_refused_selection_suggests_a_restart) {
  stk_app app;
  app.modem->refuses_selections = true;
  app.open();
  app.select("Profiles");
  app.wait([&] { return app.screen.text.starts_with("SIM toolkit Back"); }, "an error");
  check(suggests_restart(app.read_all()), "no suggestion to restart the router");
  app.select("Back");
  check(!app.active, "the app did not close");
}

TEST(sim_toolkit, issue3_locked_up_card_suggests_a_restart) {
  stk_app app;
  app.modem->locked_up = true;
  bool suggested = false;
  for (int i = 0; i < 5 && !suggested; i++) {
    app.enter();
    app.wait([&] { return app.screen.selected == "Back"; }, "an error");
    suggested = suggests_restart(app.read_all());
    app.select("Back");
    check(!app.active, "the app did not close");
    app.wait_port_closed();
    app.screen = {};
  }
  check(suggested, "no suggestion after 5 failures");
  app.modem->locked([&] { app.modem->locked_up = false; });
  app.open();
}

static void check_info_lines(stk_app &app) {
  app.open();
  app.open_submenu();
  app.select("<#> Bootstrap");
  app.wait_menu("Profiles");
  const std::string text = app.read_all();
  for (const std::string line : { "ICCID: 894801000006759", "5942", "SPN: Bootstrap", "Name:" })
    check(text.find(line) != std::string::npos, line + " is missing from " + text);
}

TEST(sim_toolkit, issue5_info_lines_are_shown) {
  stk_app app;
  check_info_lines(app);
}

TEST(sim_toolkit, info_lines_can_be_read_along_with_a_pushed_text) {
  stk_app app;
  app.modem->pushes_text = true;
  check_info_lines(app);
}

TEST(sim_toolkit, issue6_info_lines_are_not_hoverable) {
  stk_app app;
  app.open();
  app.open_submenu();
  app.open_info();
  check_equal(app.walk(),
              commands_t{ "Back", ">X<", "* Rename *", "* Enable *", "* Delete *", "Refresh" }, "entries");
}
