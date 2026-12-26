#include "stk_client.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace stk {

static int from_hex(const char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

/**
 * Convert a hex string to bytes, stopping at the first invalid character or the closing quote.
 */
static std::vector<unsigned char> from_hex_string(const std::string &hex, size_t start = 0) {
  std::vector<unsigned char> bytes;
  for (size_t i = start; i + 1 < hex.size(); i += 2) {
    const int hi = from_hex(hex[i]), lo = from_hex(hex[i + 1]);
    if (hi < 0 || lo < 0)
      break;
    bytes.push_back(static_cast<unsigned char>((hi << 4) | lo));
  }
  return bytes;
}

std::string decode_text(const std::string &hex) {
  auto bytes = from_hex_string(hex);
  if (bytes.empty())
    return "";

  // A text may carry a leading DCS byte: 04 is the SIM UCS-2 coding scheme, 80 is this
  // card's marker. Strip it so the remaining even-length body decodes as UTF-16.
  if (!bytes.empty() && (bytes.front() == 0x04 || bytes.front() == 0x80) && (bytes.size() - 1) % 2 == 0)
    bytes.erase(bytes.begin());

  // SIM text may be 8-bit or UTF-16. Plain ASCII is a valid UTF-16BE string of CJK ideographs, so require the
  // high bytes to be plausible: zero or one of the supplementary planes.
  bool is_utf16 = bytes.size() % 2 == 0;
  for (size_t i = 0; is_utf16 && i < bytes.size(); i += 2) {
    if (bytes[i] > 0x18)
      is_utf16 = false;
  }

  std::string text;
  if (is_utf16) {
    for (size_t i = 0; i + 1 < bytes.size(); i += 2) {
      const unsigned int codepoint = (static_cast<unsigned int>(bytes[i]) << 8) | bytes[i + 1];
      if (codepoint >= 0x80) {
        if (codepoint < 0x800) {
          text += static_cast<char>(0xC0 | (codepoint >> 6));
          text += static_cast<char>(0x80 | (codepoint & 0x3F));
        } else {
          text += static_cast<char>(0xE0 | (codepoint >> 12));
          text += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
          text += static_cast<char>(0x80 | (codepoint & 0x3F));
        }
      } else {
        text += static_cast<char>(codepoint);
      }
    }
  } else {
    text.append(bytes.begin(), bytes.end());
  }

  // Menu items are often padded with spaces
  while (!text.empty() && isspace(static_cast<unsigned char>(text.back())))
    text.pop_back();
  return text;
}

std::string encode_text(const std::string &text) {
  std::string hex;
  char buf[3];
  for (const char c : text) {
    snprintf(buf, sizeof(buf), "%02X", static_cast<unsigned char>(c));
    hex += buf;
  }
  return hex;
}

std::optional<notification> notification::parse(const std::string &line) {
  size_t pos = line.find("^STIN:");
  if (pos == std::string::npos)
    return std::nullopt;
  notification result;
  const char *start = line.c_str() + pos + 6;
  char *end = nullptr;
  for (long value = strtol(start, &end, 10); end != nullptr && end != start; end = nullptr) {
    (result.type == 0 && result.args.empty() ? result.type : result.args.emplace_back()) =
      static_cast<int>(value);
    start = end;
    while (*start == ' ' || *start == ',')
      start++;
    if (*start == '\0')
      break;
    value = strtol(start, &end, 10);
    if (end == start)
      break;
  }
  if (result.args.empty() && result.type == 0)
    return std::nullopt;
  return result;
}

std::optional<menu> parse_menu(const std::vector<std::string> &lines) {
  menu result;
  for (const std::string &line : lines) {
    if (!line.starts_with("^STGI:"))
      continue;

    const size_t colon = line.find(':');
    if (colon == std::string::npos)
      continue;

    const size_t quote1 = line.find('"');
    if (quote1 == std::string::npos)
      continue;

    if (result.type == 0) {
      const size_t comma1 = line.find(',');
      if (comma1 != std::string::npos)
        result.type = atoi(line.c_str() + comma1 + 1);
    }

    item entry;
    entry.index = atoi(line.c_str() + colon + 1);

    // The card uses high item numbers for on-screen chrome. 242 is the page number, i.e. "(1/2)".
    if (entry.index == 242)
      continue;

    entry.text = decode_text(line.substr(quote1 + 1));

    // 241 goes to the next page. 240 goes to the previous one, but it's also used for the read-only info lines
    // (e.g. the ICCID on a profile-info screen), kept as plain labels.
    // 255 is eSTKme's own back entry (">X<"): it stays selectable, so the card can handle its own navigation.
    if (entry.index == 241)
      entry.text = "Next page";
    else if (entry.index == 240 && entry.text == "<<")
      entry.text = "Previous page";
    else if (entry.index != ITEM_SIM_BACK)
      entry.is_label = entry.index >= 240;

    if (entry.index == 0)
      result.title = std::move(entry.text);
    else
      result.items.push_back(std::move(entry));
  }

  if (result.items.empty())
    return std::nullopt;
  return result;
}

} // namespace stk
