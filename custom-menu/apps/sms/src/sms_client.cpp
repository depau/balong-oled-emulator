#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>

#include "sms_client.hpp"
#include "ui/subprocess.hpp"

namespace {

constexpr const char *DEFAULT_CLIENT = "/app/hijack/bin/sms_webhook_client";
constexpr std::chrono::seconds TIMEOUT{ 5 };
constexpr int MESSAGES_PER_PAGE = 15;

/**
 * Send a request to the API, returning the XML of the response.
 *
 * @param method "1" for GET, "2" for POST
 */
std::string call(const std::string &function, const std::string &method, const std::string &request) {
  const char *client = getenv("SMS_WEBHOOK_CLIENT"); // for the tests
  subprocess::process process;
  if (process.run({ client != nullptr ? client : DEFAULT_CLIENT, "sms", function, method, request }))
    throw sms::error("Cannot run the SMS client");

  const auto deadline = std::chrono::steady_clock::now() + TIMEOUT;
  while (process.is_alive()) {
    if (std::chrono::steady_clock::now() > deadline)
      throw sms::error("The SMS service is not responding");
    usleep(10000);
  }

  const int exit_code = process.get_exit_code().value_or(-1);
  if (exit_code == 127)
    throw sms::error("The SMS client is not installed");
  if (exit_code != 0)
    throw sms::error("The SMS client failed with code " + std::to_string(exit_code));
  return process.take_stdout();
}

/** Get the raw text of the first element with this name, that has no children. Empty if there isn't any. */
std::string_view get_text(const std::string_view xml, const std::string &name) {
  const std::string tag = "<" + name + ">";
  const size_t start = xml.find(tag);
  if (start == std::string_view::npos)
    return {};
  const std::string_view rest = xml.substr(start + tag.size());
  return rest.substr(0, rest.find('<')); // the closing tag may be missing, see read_messages()
}

int get_number(const std::string_view xml, const std::string &name) {
  return atoi(std::string(get_text(xml, name)).c_str());
}

void check_response(const std::string &xml) {
  if (xml.find("<error>") != std::string::npos)
    throw sms::error("The SMS service returned error " + std::string(get_text(xml, "code")));
  if (xml.find("<response>") == std::string::npos)
    throw sms::error("Invalid response from the SMS service");
}

void append_codepoint(std::string &text, const uint32_t codepoint) {
  if (codepoint < 0x80) {
    // The fonts have icons in place of the control characters
    if (codepoint == '\n' || (codepoint >= ' ' && codepoint != 0x7F))
      text += static_cast<char>(codepoint);
    else if (codepoint != '\r')
      text += ' ';
  } else if (codepoint < 0x800) {
    text += static_cast<char>(0xC0 | (codepoint >> 6));
    text += static_cast<char>(0x80 | (codepoint & 0x3F));
  } else if (codepoint < 0x10000) {
    text += static_cast<char>(0xE0 | (codepoint >> 12));
    text += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
    text += static_cast<char>(0x80 | (codepoint & 0x3F));
  } else {
    text += '?'; // that's how the fonts show it anyway
  }
}

/** The code point of an entity, without the delimiters. 0 if it's unknown. */
uint32_t parse_entity(const std::string &entity) {
  if (entity.starts_with("#x"))
    return static_cast<uint32_t>(strtoul(entity.c_str() + 2, nullptr, 16));
  if (entity.starts_with("#"))
    return static_cast<uint32_t>(strtoul(entity.c_str() + 1, nullptr, 10));
  for (const auto &[name, character] : { std::pair("amp", '&'),
                                         std::pair("lt", '<'),
                                         std::pair("gt", '>'),
                                         std::pair("quot", '"'),
                                         std::pair("apos", '\'') }) {
    if (entity == name)
      return static_cast<uint32_t>(character);
  }
  return 0;
}

/** Resolve the entities, and remove the spaces at both ends */
std::string decode(const std::string_view raw) {
  constexpr size_t MAX_ENTITY_LENGTH = 10;
  std::string text;
  for (size_t i = 0; i < raw.size(); i++) {
    if (raw[i] == '&') {
      const size_t length = raw.substr(i + 1, MAX_ENTITY_LENGTH).find(';');
      if (length != std::string_view::npos) {
        if (const uint32_t codepoint = parse_entity(std::string(raw.substr(i + 1, length)))) {
          append_codepoint(text, codepoint);
          i += length + 1;
          continue;
        }
      }
    }
    if (static_cast<unsigned char>(raw[i]) < 0x80)
      append_codepoint(text, static_cast<uint32_t>(raw[i]));
    else
      text += raw[i]; // it's already UTF-8
  }
  text.erase(text.find_last_not_of(" \n") + 1);
  text.erase(0, text.find_first_not_of(" \n"));
  return text;
}

void read_messages(std::vector<sms::message> &messages, const int page, const int count) {
  const std::string xml = call("sms-list",
                               "2",
                               "<request><PageIndex>" + std::to_string(page) + "</PageIndex><ReadCount>" +
                                 std::to_string(count) +
                                 "</ReadCount><BoxType>1</BoxType><SortType>0</SortType><Ascending>0</Ascending>"
                                 "<UnreadPreferred>0</UnreadPreferred></request>");
  check_response(xml);

  // The client cuts the responses at 8190 bytes, that aren't enough for a page of long messages: read it in smaller
  // parts. A single message that is still too long is shown up to there.
  if (count > 1 && xml.find("</response>") == std::string::npos) {
    const int part_size = count > 5 ? 5 : 1;
    const int parts = count / part_size;
    for (int i = 1; i <= parts; i++)
      read_messages(messages, (page - 1) * parts + i, part_size);
    return;
  }

  constexpr std::string_view TAG = "<Message>";
  for (size_t start = xml.find(TAG); start != std::string::npos;) {
    const size_t end = xml.find(TAG, start + 1);
    const std::string_view item = std::string_view(xml).substr(start, end - start);
    messages.push_back({ .index = std::string(get_text(item, "Index")),
                         .phone = decode(get_text(item, "Phone")),
                         .date = decode(get_text(item, "Date")),
                         .text = decode(get_text(item, "Content")),
                         .unread = get_text(item, "Smstat") == "0" });
    start = end;
  }
}

} // namespace

sms::inbox_page sms::read_inbox(const int number) {
  const std::string counts = call("sms-count", "1", "0");
  check_response(counts);

  inbox_page page{ .number = number, .unread = get_number(counts, "LocalUnread") };
  read_messages(page.messages, page.number, MESSAGES_PER_PAGE);
  while (page.messages.empty() && page.number > 1)
    read_messages(page.messages, --page.number, MESSAGES_PER_PAGE);
  page.has_more = page.number * MESSAGES_PER_PAGE < get_number(counts, "LocalInbox");
  return page;
}

void sms::set_read(const std::string &index) {
  check_response(call("set-read", "2", "<request><Index>" + index + "</Index></request>"));
}

void sms::delete_message(const std::string &index) {
  check_response(call("delete-sms", "2", "<request><Index>" + index + "</Index></request>"));
}
