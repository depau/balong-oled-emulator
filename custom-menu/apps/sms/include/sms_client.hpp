#pragma once

#include <stdexcept>
#include <string>
#include <vector>

/**
 * Access to the messages stored by the router, not to those on the SIM card.
 *
 * It goes through the web interface's API, by running a command line client. All the functions block, and throw
 * sms::error when they fail.
 */
namespace sms {

struct error : std::runtime_error {
  using runtime_error::runtime_error;
};

struct message {
  std::string index; // identifies the message, it isn't a position
  std::string phone;
  std::string date;
  std::string text;
  bool unread = false;
};

/** A page of the received messages, newest first */
struct inbox_page {
  int number = 1;
  std::vector<message> messages;
  bool has_more = false;
  int unread = 0; // in the whole inbox
};

/**
 * Read a page of the inbox, or the last one that isn't empty if there are fewer pages than that.
 *
 * @param number The number of the page, starting from 1
 */
inbox_page read_inbox(int number);

void set_read(const std::string &index);

void delete_message(const std::string &index);

} // namespace sms
