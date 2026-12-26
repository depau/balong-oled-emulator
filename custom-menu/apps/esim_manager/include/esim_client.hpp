#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "ui/at_client.hpp"

/**
 * A minimal ES10c client (GSMA SGP.22), over a logical channel opened through the modem's AT port.
 */
namespace esim {

// The APDU header bytes that depend on what the modem and the card accept
/** Class byte. Set it to 0x81-0x83 if the modem wants the channel number in it, rather than adding it by itself. */
constexpr uint8_t CLA = 0x80;
/** STORE DATA P1 of the last (or only) block. Bit 1 asks for a response: without it the card returns 6B00. */
constexpr uint8_t P1_LAST_BLOCK = 0x91;
/** STORE DATA P1 of the blocks before the last one */
constexpr uint8_t P1_MORE_BLOCKS = 0x11;
/** Maximum amount of data in a STORE DATA block */
constexpr size_t BLOCK_SIZE = 120;
/** Whether the card should ask the modem to reload the SIM after switching profile */
constexpr bool REFRESH_AFTER_ENABLE = true;

/** Any failure, with a message for the user */
struct error : std::runtime_error {
  using runtime_error::runtime_error;
};

/** The modem didn't deliver the card's response, so the command may or may not have been executed */
struct no_response : error {
  using error::error;
};

/** The card is refusing all eUICC commands. A new session may help, or a restart. */
struct not_responding : error {
  using error::error;
};

/** The card dropped the rest of a response, which is common while the modem is reloading the SIM */
struct incomplete_response : not_responding {
  using not_responding::not_responding;
};

struct profile {
  std::string name;
  std::string provider;
  std::string iccid;
  /** The TLV that identifies the profile in the requests, with either its ICCID or its AID */
  std::vector<uint8_t> id;
  bool enabled = false;
};

struct card_info {
  std::string eid;
  std::string firmware;
  /** In bytes, negative if unknown */
  int64_t free_memory = -1;
};

/**
 * A session with the eUICC. All functions block, and throw `esim::error` on failure.
 */
class card {
  ui::at_client port;
  std::string session_id;

  /**
   * Send a command APDU, appending the data in the response to `response`.
   *
   * @return The status word
   */
  unsigned transmit(const std::vector<uint8_t> &apdu, std::vector<uint8_t> &response);

  /**
   * Send an ES10 request, and get its full response.
   */
  std::vector<uint8_t> request(const std::vector<uint8_t> &data);

  /**
   * Like `request`, but try again if the card drops the response. It must only be used for the requests that don't
   * change anything.
   */
  std::vector<uint8_t> read(const std::vector<uint8_t> &data);

public:
  card();
  ~card();

  card(const card &) = delete;
  card &operator=(const card &) = delete;

  std::vector<profile> get_profiles();

  /**
   * Close the SIM toolkit screen that is waiting for the user, if any. Until then, or until it times out, the card
   * doesn't ask the modem to reload the SIM, so the previous profile stays in use after a switch.
   */
  void close_toolkit_screen();

  /** The ICCID of the profile that the modem is using, empty if unknown. After a switch it changes with the reload. */
  std::string get_active_iccid();

  /**
   * Ask the card to enable a profile, disabling the current one. The card may only apply the change later, after the
   * modem has reloaded the SIM.
   */
  void enable_profile(const profile &profile);

  card_info get_info();
};

} // namespace esim
