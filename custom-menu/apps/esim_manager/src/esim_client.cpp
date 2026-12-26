#include "esim_client.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <span>

namespace esim {

using bytes = std::vector<uint8_t>;
using bytes_view = std::span<const uint8_t>;

static constexpr auto ISD_R_AID = "A0000005591010FFFFFFFF8900000100";
static constexpr int APDU_TIMEOUT_MS = 30000;
static constexpr size_t MAX_RESPONSE_SIZE = 256 * 1024;
/** While the modem is searching for a network it often uses the card, making it drop the responses */
static constexpr int READ_ATTEMPTS = 5;

static std::string to_hex(const bytes_view data) {
  std::string hex;
  char buf[3];
  for (const uint8_t byte : data) {
    snprintf(buf, sizeof(buf), "%02X", byte);
    hex += buf;
  }
  return hex;
}

static int from_hex(const char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

/** Take the next TLV from the front of `data`. Returns false at the end, or if the data is malformed. */
static bool next_tlv(bytes_view &data, unsigned &tag, bytes_view &value) {
  size_t pos = 0;
  if (data.empty())
    return false;
  tag = data[pos++];
  if ((tag & 0x1F) == 0x1F) {
    // ES10 only uses tags of up to two bytes
    if (pos >= data.size())
      return false;
    tag = tag << 8 | data[pos++];
  }

  if (pos >= data.size())
    return false;
  size_t length = data[pos++];
  if (length & 0x80) {
    size_t count = length & 0x7F;
    if (count == 0 || count > 3 || count > data.size() - pos)
      return false;
    for (length = 0; count > 0; count--)
      length = length << 8 | data[pos++];
  }
  if (length > data.size() - pos)
    return false;

  value = data.subspan(pos, length);
  data = data.subspan(pos + length);
  return true;
}

static std::optional<bytes_view> find_tlv(bytes_view data, const unsigned wanted_tag) {
  unsigned tag;
  bytes_view value;
  while (next_tlv(data, tag, value)) {
    if (tag == wanted_tag)
      return value;
  }
  return std::nullopt;
}

static bytes_view expect_tlv(const bytes_view data, const unsigned tag) {
  if (const auto value = find_tlv(data, tag))
    return *value;
  throw no_response("Unexpected response from the eSIM");
}

static int64_t to_integer(const bytes_view value) {
  int64_t result = 0;
  for (const uint8_t byte : value.first(std::min<size_t>(value.size(), 7)))
    result = result << 8 | byte;
  return result;
}

static std::string to_text(const bytes_view value) {
  std::string text(value.begin(), value.end());
  // The font uses the control characters for the icons
  std::replace_if(text.begin(), text.end(), [](const unsigned char c) { return c < ' ' || c == 0x7F; }, ' ');
  text.erase(text.find_last_not_of(' ') + 1);
  return text;
}

static std::string describe_modem_error(const std::string &line) {
  // The code follows "+CME ERROR:", but it may also be a verbose message
  const size_t colon = line.find(':');
  const int code = colon == std::string::npos ? -1 : atoi(line.c_str() + colon + 1);
  switch (code) {
  case 3:
    return "The modem does not allow this operation (CME 3)";
  case 10:
    return "No SIM card inserted (CME 10)";
  case 14:
    return "The SIM card is busy, try again (CME 14)";
  case 50:
    return "The modem rejected a malformed command (CME 50)";
  case 100:
    return "The eSIM session is not available (CME 100)";
  case 716:
  case 717:
    // The modem can't open a channel to any application of the card. It also happens while the SIM is reloading.
    return "The card is refusing eSIM commands. Restart the router and try again (CME " + std::to_string(code) + ")";
  default:
    return "Modem error: " + line;
  }
}

static std::string describe_status_word(const unsigned status_word) {
  char code[16];
  snprintf(code, sizeof(code), " (%04X)", status_word);
  switch (status_word) {
  case 0x6A88:
    return std::string("The eSIM did not find the requested data") + code;
  default:
    return std::string("The eSIM returned an error") + code;
  }
}

static std::string describe_enable_result(const int64_t result) {
  switch (result) {
  case 1:
    return "The eSIM did not find the profile";
  case 2:
    return "The profile is already enabled";
  case 3:
    return "The profile policy does not allow switching";
  case 4:
    return "The eSIM does not allow enabling this profile again";
  case 5:
    return "The SIM toolkit is busy, try again later";
  default:
    return "The eSIM could not enable the profile (" + std::to_string(result) + ")";
  }
}

/** Get what follows the given prefix in the response of an AT command, skipping any spontaneous lines */
static std::optional<std::string> find_reply(const std::vector<std::string> &lines, const std::string &prefix) {
  for (const std::string &line : lines) {
    if (line.starts_with(prefix))
      return line.substr(prefix.size());
  }
  return std::nullopt;
}

card::card() {
  if (!port.connect())
    throw error("Cannot open the AT port");

  const auto lines = port.command(std::string("AT+CCHO=\"") + ISD_R_AID + "\"", APDU_TIMEOUT_MS);
  if (!lines.has_value()) {
    const std::string reason = port.last_error().empty() ? "No response" : describe_modem_error(port.last_error());
    throw error("Cannot open the eSIM. " + reason);
  }

  // The ID doesn't fit in an integer on every platform, and it's only ever sent back
  const std::string reply = find_reply(*lines, "+CCHO:").value_or("");
  const size_t start = std::min(reply.find_first_of("0123456789"), reply.size());
  session_id = reply.substr(start, reply.find_first_not_of("0123456789", start) - start);
  if (session_id.empty())
    throw error("Cannot open the eSIM. This SIM card may not be an eSIM");
}

card::~card() {
  // The card only has a few channels, and the modem doesn't close them by itself
  port.command("AT+CCHC=" + session_id);
}

unsigned card::transmit(const bytes &apdu, bytes &response) {
  const std::string hex = to_hex(apdu);
  const auto lines =
    port.command("AT+CGLA=" + session_id + "," + std::to_string(hex.size()) + ",\"" + hex + "\"", APDU_TIMEOUT_MS);
  if (!lines.has_value()) {
    const std::string &line = port.last_error();
    if (line.empty())
      throw no_response("The eSIM did not respond");
    const std::string message = describe_modem_error(line);
    // These mean that the command was refused before reaching the card
    if (line == "+CME ERROR: 3" || line == "+CME ERROR: 50")
      throw error(message);
    throw no_response(message);
  }

  // <length>,"<hex>"
  const auto reply = find_reply(*lines, "+CGLA:");
  const size_t comma = reply.has_value() ? reply->find(',') : std::string::npos;
  if (comma == std::string::npos)
    throw no_response("Unexpected response from the modem");

  const size_t start = response.size();
  for (size_t i = reply->find_first_not_of(" \"", comma + 1); i < reply->size() - 1; i += 2) {
    const int high = from_hex((*reply)[i]), low = from_hex((*reply)[i + 1]);
    if (high < 0 || low < 0)
      break;
    response.push_back(static_cast<uint8_t>(high << 4 | low));
  }
  if (response.size() - start < 2)
    throw no_response("Unexpected response from the modem");

  const unsigned status_word = response[response.size() - 2] << 8 | response.back();
  response.resize(response.size() - 2);
  return status_word;
}

bytes card::request(const bytes &data) {
  bytes response;
  uint8_t block = 0;
  for (size_t offset = 0; offset < data.size(); offset += BLOCK_SIZE, block++) {
    const size_t length = std::min(BLOCK_SIZE, data.size() - offset);
    const bool is_last = offset + length == data.size();
    bytes apdu{ CLA, 0xE2, is_last ? P1_LAST_BLOCK : P1_MORE_BLOCKS, block, static_cast<uint8_t>(length) };
    const auto begin = data.begin() + static_cast<ptrdiff_t>(offset);
    apdu.insert(apdu.end(), begin, begin + static_cast<ptrdiff_t>(length));

    unsigned status_word = transmit(apdu, response);
    // 61xx: more data available, read it with GET RESPONSE
    while (status_word >> 8 == 0x61 && response.size() < MAX_RESPONSE_SIZE) {
      const size_t received = response.size();
      status_word = transmit({ CLA, 0xC0, 0x00, 0x00, static_cast<uint8_t>(status_word) }, response);
      // The card forgets the rest of the response if the modem sends it something else in the meantime
      if (response.size() == received && status_word == 0x9000)
        throw incomplete_response("The card stopped sending its data. Try again");
    }

    if (status_word == 0x6B00 || status_word == 0x6881) {
      char message[128];
      snprintf(message,
               sizeof(message),
               "The card is refusing eSIM commands (%04X). Restart the router and try again",
               status_word);
      throw not_responding(message);
    }
    // 91xx: success, and the card also has a proactive command for the modem (such as REFRESH)
    if (status_word != 0x9000 && status_word >> 8 != 0x91)
      throw error(describe_status_word(status_word));
  }
  return response;
}

bytes card::read(const bytes &data) {
  for (int attempt = 1;; attempt++) {
    try {
      return request(data);
    } catch (const incomplete_response &) {
      if (attempt == READ_ATTEMPTS)
        throw;
    }
  }
}

static profile parse_profile(bytes_view data) {
  profile result;
  std::string nickname, profile_name;
  unsigned tag;
  bytes_view value;
  while (next_tlv(data, tag, value)) {
    switch (tag) {
    case 0x5A: // ICCID, as swapped BCD digits
      result.iccid = to_hex(value);
      for (size_t i = 0; i + 1 < result.iccid.size(); i += 2)
        std::swap(result.iccid[i], result.iccid[i + 1]);
      result.iccid.erase(result.iccid.find_last_not_of('F') + 1);
      [[fallthrough]];
    case 0x4F: // AID
      if (value.size() <= 16 && (tag == 0x5A || result.id.empty())) {
        result.id = { static_cast<uint8_t>(tag), static_cast<uint8_t>(value.size()) };
        result.id.insert(result.id.end(), value.begin(), value.end());
      }
      break;
    case 0x9F70:
      result.enabled = to_integer(value) == 1;
      break;
    case 0x90:
      // The ESTKme cards keep their own binary data here, that isn't meant to be displayed
      if (std::none_of(value.begin(), value.end(), [](const uint8_t c) { return c < ' '; }))
        nickname = to_text(value);
      break;
    case 0x91:
      result.provider = to_text(value);
      break;
    case 0x92:
      profile_name = to_text(value);
      break;
    default: // icons, owner, policies...
      break;
    }
  }

  for (const std::string &name : { nickname, profile_name, result.provider, result.iccid, std::string("Unnamed") }) {
    if (!name.empty()) {
      result.name = name;
      break;
    }
  }
  return result;
}

std::vector<profile> card::get_profiles() {
  // Only ask for the tags read by parse_profile: the icons would make the response several times longer
  const bytes response = read({ 0xBF, 0x2D, 0x09, 0x5C, 0x07, 0x5A, 0x4F, 0x9F, 0x70, 0x90, 0x91, 0x92 });
  const bytes_view body = expect_tlv(response, 0xBF2D);
  if (const auto code = find_tlv(body, 0x81))
    throw error("The eSIM could not list the profiles (" + std::to_string(to_integer(*code)) + ")");

  std::vector<profile> profiles;
  bytes_view list = expect_tlv(body, 0xA0);
  unsigned tag;
  bytes_view value;
  while (next_tlv(list, tag, value)) {
    if (tag == 0xE3)
      profiles.push_back(parse_profile(value));
  }

  // Tell apart the profiles with the same name
  std::map<std::string, int> names;
  for (const profile &profile : profiles)
    names[profile.name]++;
  for (profile &profile : profiles) {
    if (names[profile.name] > 1 && profile.iccid.size() > 4)
      profile.name += " " + profile.iccid.substr(profile.iccid.size() - 4);
  }
  return profiles;
}

void card::close_toolkit_screen() {
  const auto lines = port.command("AT^STGI?");
  if (!lines.has_value())
    return;
  // The reply is the type of the pending command: 1 is a text, 6 a submenu. Result 0 closes them.
  const int type = atoi(find_reply(*lines, "^STGI:").value_or("").c_str());
  if (type == 1 || type == 6)
    port.command("AT^STGR=" + std::to_string(type) + ",1,0,0");
}

std::string card::get_active_iccid() {
  const auto lines = port.command("AT^ICCID?");
  const std::string iccid = lines.has_value() ? find_reply(*lines, "^ICCID:").value_or("") : "";
  const size_t start = std::min(iccid.find_first_not_of(' '), iccid.size());
  return iccid.substr(start, iccid.find_first_not_of("0123456789", start) - start);
}

void card::enable_profile(const profile &profile) {
  // EnableProfileRequest { profileIdentifier [0] { ICCID or AID }, refreshFlag [1] }
  const auto id_size = static_cast<uint8_t>(profile.id.size());
  bytes data{ 0xBF, 0x31, static_cast<uint8_t>(id_size + 5), 0xA0, id_size };
  data.insert(data.end(), profile.id.begin(), profile.id.end());
  data.insert(data.end(), { 0x81, 0x01, REFRESH_AFTER_ENABLE ? 0xFF : 0x00 });

  const bytes response = request(data);
  const int64_t result = to_integer(expect_tlv(expect_tlv(response, 0xBF31), 0x80));
  if (result != 0)
    throw error(describe_enable_result(result));
}

card_info card::get_info() {
  card_info info;
  const bytes eid = read({ 0xBF, 0x3E, 0x03, 0x5C, 0x01, 0x5A });
  info.eid = to_hex(expect_tlv(expect_tlv(eid, 0xBF3E), 0x5A));

  const bytes response = read({ 0xBF, 0x22, 0x00 });
  const bytes_view info2 = expect_tlv(response, 0xBF22);
  if (const auto version = find_tlv(info2, 0x83); version.has_value() && version->size() == 3) {
    info.firmware =
      std::to_string((*version)[0]) + "." + std::to_string((*version)[1]) + "." + std::to_string((*version)[2]);
  }
  if (const auto resources = find_tlv(info2, 0x84)) {
    if (const auto free_memory = find_tlv(*resources, 0x82))
      info.free_memory = to_integer(*free_memory);
  }
  return info;
}

} // namespace esim
