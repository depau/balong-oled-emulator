#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "fakes.hpp"

inline const std::vector<std::string> CME_BUSY{ "+CME ERROR: 100" };
inline const std::vector<std::string> CME_MALFORMED{ "+CME ERROR: 50" };
inline const std::vector<std::string> CME_NOT_WAITING{ "+CME ERROR: 13" };
inline const std::vector<std::string> CME_REFUSED{ "+CME ERROR: 16" };
inline const std::vector<std::string> OK{ "OK" };

template<typename Bytes>
std::string to_hex(const Bytes &data) {
  std::string hex;
  char buf[3];
  for (const auto byte : data) {
    snprintf(buf, sizeof(buf), "%02X", static_cast<unsigned>(static_cast<uint8_t>(byte)));
    hex += buf;
  }
  return hex;
}

inline std::vector<uint8_t> from_hex(const std::string &hex) {
  std::vector<uint8_t> data;
  for (size_t i = 0; i + 1 < hex.size(); i += 2)
    data.push_back(static_cast<uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
  return data;
}

/**
 * An ESTKme card. The menus were captured from the real one, and so were the answers, unless noted otherwise.
 *
 * The card is at some level: the main menu, a submenu or an info screen. ^STGR must name the level that it answers,
 * 0 for the main menu and 6 for the others, regardless of the type of the menu.
 */
class stk_modem : public fakes::modem {
public:
  static constexpr auto PUSHED_TEXT = "ESTKme - Professional eUICC technology";
  static constexpr auto ABOUT_TEXT = "ESTKme.ltd";

  static inline const std::vector<std::string> MAIN_ITEMS{ "Profiles", "Download", "Privacy",
                                                           "Tools",    "Settings", "About" };
  static inline const std::vector<std::string> SUBMENU{
    "^STGI:,9,\"50726F66696C6573\"",
    "^STGI:255,9,\"3E583C\",0,",
    "^STGI:1,9,\"80003C0023003E00200042006F006F007400730074007200610070\",0,",
    "^STGI:2,9,\"80003C0020003E0020004600690072007300740079\",0,",
    "^STGI:3,9,\"80003C0020003E0020005300700065006500640074006500730074002000540072006100760065\",0,",
    "^STGI:4,9,\"80003C0020003E00200042006500740074006500720052006F0061006D0069006E0067\",0,",
    "^STGI:5,9,\"80003C0020003E00200042006500740074006500720052006F0061006D0069006E0067\",0,",
    "^STGI:242,9,\"28312F3229\",0,",
    "^STGI:241,9,\"3E3E\",0,",
    "OK",
  };
  static inline const std::vector<std::string> SUBMENU_PAGE_2{
    "^STGI:,9,\"50726F66696C6573\"",
    "^STGI:255,9,\"3E583C\",0,",
    "^STGI:1,9,\"80003C0020003E0020005400690067006F\",0,",
    "^STGI:2,9,\"80003C0020003E00200049006C0069006100640020004900740061006C0079\",0,",
    "^STGI:242,9,\"28322F3229\",0,",
    "^STGI:240,9,\"3C3C\",0,",
    "OK",
  };
  static inline const std::vector<std::string> INFO{
    "^STGI:,7,\"50726F66696C6573\"",
    "^STGI:255,7,\"3E583C\",0,",
    "^STGI:240,7,\"49434349443A2038393438303130303030303637353935393432\",0,",
    "^STGI:240,7,\"8000530050004E003A00200042006F006F007400730074007200610070\",0,",
    "^STGI:240,7,\"80004E0061006D0065003A\",0,",
    "^STGI:1,7,\"2A2052656E616D65202A\",0,",
    "^STGI:2,7,\"2A20456E61626C65202A\",0,",
    "^STGI:4,7,\"2A2044656C657465202A\",0,",
    "OK",
  };

  /** 6, or 7 after switching profile from the card's own menu */
  int main_type = 6;
  /** Whether opening a submenu also makes the card push a text */
  bool pushes_text = false;
  /** The text that is waiting for an acknowledgment. Nothing else can be answered before that. */
  std::string pending;
  /** 0 is the main menu, 1 a submenu, 2 an info screen */
  int level = 0;
  /** Which page of the submenu is open */
  int page = 1;
  /** Everything fails */
  bool locked_up = false;
  /** The main menu can be read, but not used. Seen after switching profile from the card's own menu. */
  bool refuses_selections = false;
  /** The accepted selections, as pairs of level and item */
  std::vector<std::pair<int, int>> selections;

protected:
  fakes::answer_t handle(const std::string &command) override {
    if (locked_up)
      return CME_BUSY;
    if (command == "AT^STGI?")
      return { { pending.empty() ? "^STGI: 0, 0" : "^STGI: 1, 0", "OK" } };

    int type = 0, result = 0, item = 0, end = 0;
    const auto matches = [&] { return end == static_cast<int>(command.size()); };
    if (sscanf(command.c_str(), "AT^STGI=%d,0%n", &type, &end) == 1 && matches())
      return query(type);

    // The app answers a text with the text's own qualifier, with an empty trailing text argument
    end = 0;
    int qualifier = 0, acknowledged = 0, spare = 0;
    if (sscanf(command.c_str(), "AT^STGR=1,%d,%d,%d%n", &qualifier, &acknowledged, &spare, &end) >= 2 &&
        end == static_cast<int>(command.size())) {
      if (pending.empty())
        return CME_NOT_WAITING;
      if (qualifier != 4) {
        // A wrong qualifier ends the session, like a consent text acknowledged as a plain display
        pending.clear();
        level = 0;
        return OK;
      }
      pending.clear();
      return OK;
    }

    // This closes a submenu, returning to the main menu
    if (command == "AT^STGR=6,1,0,0") {
      if (!pending.empty())
        return CME_BUSY;
      if (level == 0)
        return CME_NOT_WAITING;
      level = 0;
      return OK;
    }

    end = 0;
    if (sscanf(command.c_str(), "AT^STGR=%d,1,1,%d%n", &type, &item, &end) == 2 && matches()) {
      if (!pending.empty())
        return CME_BUSY;
      return select(type, item);
    }

    // Any other answer to the main menu has no effect at all
    end = 0;
    if (sscanf(command.c_str(), "AT^STGR=0,1,%d%n", &result, &end) == 1 && matches() && result != 1)
      return OK;
    return CME_MALFORMED;
  }

private:
  fakes::answer_t query(const int type) const {
    if (type == 1 && !pending.empty())
      return { { "^STGI:0,1,\"" + to_hex(pending) + "\",4,0", "OK" } };
    if (type == 6 && level > 0)
      return level == 2 ? INFO : page == 1 ? SUBMENU : SUBMENU_PAGE_2;
    // The main menu can be read at any level
    if (type != 0)
      return CME_BUSY;

    const std::string type_text = std::to_string(main_type);
    std::vector<std::string> lines{ "^STGI:0," + type_text + ",\"" + to_hex(std::string("ESTKme")) + "\"" };
    for (size_t i = 0; i < MAIN_ITEMS.size(); i++)
      lines.push_back("^STGI:" + std::to_string(i + 1) + "," + type_text + ",\"" + to_hex(MAIN_ITEMS[i]) + "\",0,");
    lines.emplace_back("OK");
    return lines;
  }

  fakes::answer_t select(const int answered_level, const int item) {
    if (refuses_selections)
      return answered_level == 0 ? CME_REFUSED : CME_NOT_WAITING;
    // Selecting from the main menu closes the open submenu
    if (answered_level == 0)
      level = 0;
    if (answered_level != (level == 0 ? 0 : 6)) {
      pending = PUSHED_TEXT;
      return CME_BUSY;
    }
    selections.emplace_back(level, item);
    if (level == 1 && (item == 240 || item == 241)) {
      page = item == 241 ? 2 : 1;
      return OK;
    }
    // Selecting the card's own back entry (">X<") leaves the current menu. At the main menu it stays there.
    if (item == 255) {
      level = level == 0 ? 0 : (level == 2 ? 1 : 0);
      page = 1;
      return OK;
    }
    if (level == 0 && item == static_cast<int>(MAIN_ITEMS.size())) {
      pending = ABOUT_TEXT; // it only shows a text
      return OK;
    }
    if (level == 0 && pushes_text)
      pending = PUSHED_TEXT;
    page = 1;
    level = std::min(level + 1, 2);
    return OK;
  }
};

/**
 * An eUICC, behind the commands for the UICC logical channels (3GPP TS 27.007).
 */
class esim_modem : public fakes::modem {
  using bytes = std::vector<uint8_t>;

  std::map<int, bool> channels; // whether they are out of sync
  bytes rest;
  int next_enabled = -1; // the card only switches once the modem has reloaded the SIM
  int reload_at = 0;

public:
  static constexpr auto EID = "89044045930000000000001234567890";

  std::vector<std::string> profiles{ "Iliad", "Bootstrap", "Travel" };
  int enabled = 0;
  /** Number of channels, from now on, that answer 6B00 to everything */
  int out_of_sync_channels = 0;
  /** The card goes out of sync as soon as it's asked to enable a profile */
  bool breaks_on_enable = false;
  /** Maximum size of a response, the rest is read with GET RESPONSE */
  size_t chunk = 256;
  /** Number of long responses that lose everything after the first chunk, as if the modem was too slow to read it */
  int truncated_responses = 0;
  /** If set, every command fails with this */
  std::string error;
  int opened_channels = 0;
  int enable_requests = 0;
  /** SIM toolkit command that is waiting for the user: 1 is a text, 6 a submenu. It delays the reload of the SIM. */
  int toolkit_screen = 0;
  /** The profile used by the modem, that changes when it reloads the SIM */
  int loaded = 0;
  /** What the ESTKme cards store as the nickname of all profiles, if not empty */
  bytes nickname;
  /** Commands with a length that doesn't count the hex digits */
  int wrong_lengths = 0;

  size_t open_channels() const { return channels.size(); }

protected:
  fakes::answer_t handle(const std::string &command) override {
    if (!error.empty())
      return { { error } };
    if (command == "AT+CCHO=\"A0000005591010FFFFFFFF8900000100\"") {
      opened_channels++;
      if (next_enabled >= 0 && opened_channels >= reload_at)
        enabled = std::exchange(next_enabled, -1);
      channels[opened_channels] = out_of_sync_channels > 0;
      out_of_sync_channels = std::max(out_of_sync_channels - 1, 0);
      return { { "+CCHO: " + std::to_string(opened_channels), "OK" } };
    }

    if (command == "AT^STGI?")
      return { { "^STGI: " + std::to_string(toolkit_screen) + ", 0", "OK" } };
    if (toolkit_screen != 0 && command == "AT^STGR=" + std::to_string(toolkit_screen) + ",1,0,0") {
      toolkit_screen = 0;
      return OK;
    }
    if (command == "AT^ICCID?") {
      if (toolkit_screen == 0)
        loaded = enabled;
      return { { "^ICCID: 893901000000000000" + std::to_string(loaded) + "0", "OK" } };
    }

    int channel = 0, end = 0;
    if (sscanf(command.c_str(), "AT+CCHC=%d%n", &channel, &end) == 1 && end == static_cast<int>(command.size())) {
      if (channels.erase(channel) == 0)
        return CME_NOT_WAITING;
      return OK;
    }

    size_t length = 0;
    if (sscanf(command.c_str(), "AT+CGLA=%d,%zu,\"%n", &channel, &length, &end) != 2 || !command.ends_with('"'))
      return CME_MALFORMED;
    const std::string hex = command.substr(static_cast<size_t>(end), command.size() - static_cast<size_t>(end) - 1);
    if (length != hex.size()) { // the digits, not the bytes
      wrong_lengths++;
      return CME_MALFORMED;
    }
    if (!channels.contains(channel))
      return CME_MALFORMED;
    const std::string answer = channels[channel] ? "6B00" : to_hex(transmit(from_hex(hex), channel));
    return { { "+CGLA: " + std::to_string(answer.size()) + ",\"" + answer + "\"", "OK" } };
  }

private:
  bytes transmit(const bytes &apdu, const int channel) {
    if (apdu.size() < 5 || apdu[0] != 0x80)
      return { 0x68, 0x81 };
    if (apdu[1] == 0xE2 && apdu[4] == apdu.size() - 5) {
      // P1 must ask for a response. All the requests fit in one block.
      if (apdu[2] != 0x91)
        return { 0x6B, 0x00 };
      rest = request({ apdu.begin() + 5, apdu.end() }, channel);
    } else if (apdu[1] != 0xC0) {
      return { 0x6D, 0x00 };
    } else if (truncated_responses > 0) {
      truncated_responses--;
      return { 0x90, 0x00 };
    }
    if (rest.empty())
      return { 0x6A, 0x88 };
    if (channels[channel])
      return { 0x6B, 0x00 };

    const auto end = rest.begin() + static_cast<ptrdiff_t>(std::min(chunk, rest.size()));
    bytes answer(rest.begin(), end);
    rest.erase(rest.begin(), end);
    if (rest.empty())
      answer.insert(answer.end(), { 0x90, 0x00 });
    else
      answer.insert(answer.end(), { 0x61, static_cast<uint8_t>(rest.size() > 0xFF ? 0 : rest.size()) });
    return answer;
  }

  static bytes tlv(const std::string &tag, const bytes &value) {
    bytes data = from_hex(tag);
    if (value.size() >= 0x80)
      data.insert(data.end(), { 0x82, static_cast<uint8_t>(value.size() >> 8) });
    data.push_back(static_cast<uint8_t>(value.size()));
    data.insert(data.end(), value.begin(), value.end());
    return data;
  }

  static bytes join(const std::vector<bytes> &parts) {
    bytes data;
    for (const bytes &part : parts)
      data.insert(data.end(), part.begin(), part.end());
    return data;
  }

  bytes request(const bytes &data, const int channel) {
    const std::string tag = to_hex(data).substr(0, 4);
    if (tag == "BF2D") {
      bytes list;
      for (size_t i = 0; i < profiles.size(); i++) {
        const std::string provider = "Provider " + profiles[i];
        list = join({ list,
                      tlv("E3",
                          join({ tlv("5A", { 0x98, 0x93, 0x10, 0, 0, 0, 0, 0, 0, static_cast<uint8_t>(i) }),
                                 tlv("9F70", { static_cast<uint8_t>(static_cast<int>(i) == enabled) }),
                                 nickname.empty() ? bytes{} : tlv("90", nickname),
                                 tlv("91", { provider.begin(), provider.end() }),
                                 tlv("92", { profiles[i].begin(), profiles[i].end() }) })) });
      }
      return tlv("BF2D", tlv("A0", list));
    }
    if (tag == "BF3E")
      return tlv("BF3E", tlv("5A", from_hex(EID)));
    if (tag == "BF22") // firmware 4.2.1, 300 KB free
      return tlv("BF22", join({ tlv("83", { 4, 2, 1 }), tlv("84", tlv("82", { 0x04, 0xB0, 0x00 })) }));
    if (tag == "BF31") {
      // BF31 11 A0 0C 5A 0A <iccid> 81 01 FF: the last byte of the ICCID is the index
      enable_requests++;
      if (breaks_on_enable) {
        out_of_sync_channels = 1000;
        channels[channel] = true;
        return { 0 };
      }
      next_enabled = data.size() == 20 ? data[16] : -1;
      reload_at = opened_channels + 2; // the first check still finds the old profile
      return tlv("BF31", tlv("80", { 0 }));
    }
    return {};
  }
};

/** Answers "AT+ECHO=<text>", fails "AT+FAIL", and leaves everything else to the test */
class echo_modem : public fakes::modem {
protected:
  fakes::answer_t handle(const std::string &command) override {
    if (command == "AT+FAIL")
      return CME_BUSY;
    if (command.starts_with("AT+ECHO="))
      return { { "+ECHO: " + command.substr(8), "OK" } };
    return std::nullopt;
  }
};

/** Answers OK to everything */
class ok_modem : public fakes::modem {
protected:
  fakes::answer_t handle(const std::string &) override { return OK; }
};
