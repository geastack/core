#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace gea::platform::ieee802154 {
// A PHY frame is at most 127 bytes, the last two of them the checksum the
// radio adds and verifies itself.
inline constexpr std::size_t kMaximumFrame = 125;
inline constexpr int kNoReading = 127;
struct Options {
  int channel = 11;
  int panId = 0xffff;
  int shortAddress = 0xffff;
  int transmitPower = 10;
  // Every frame on the channel, not only those for this PAN and address.
  bool promiscuous = false;
};
struct Frame {
  std::array<std::uint8_t, kMaximumFrame> bytes{};
  std::uint8_t size = 0;
  std::int8_t rssi = 0;
  std::uint8_t lqi = 0;
  std::uint8_t channel = 0;
};
enum class Sent { None, Pending, Done, Acknowledged, ChannelBusy, NoAcknowledgement, Failed };
struct Statistics {
  std::uint32_t received = 0, dropped = 0;
};
} // namespace gea::platform::ieee802154

// The chip's IEEE 802.15.4 radio (Ieee802154 in @geastack/core), the one Thread
// and Zigbee use. Weak: a chip without it, or an app that never asks, links none.
extern "C" {
bool gea_ieee802154_open(const gea::platform::ieee802154::Options *) __attribute__((weak));
void gea_ieee802154_close() __attribute__((weak));
bool gea_ieee802154_is_open() __attribute__((weak));
bool gea_ieee802154_set_channel(int channel) __attribute__((weak));
void gea_ieee802154_extended_address(std::uint8_t *address) __attribute__((weak));
int gea_ieee802154_send(const std::uint8_t *bytes, std::size_t size) __attribute__((weak));
int gea_ieee802154_sent() __attribute__((weak));
bool gea_ieee802154_receive(gea::platform::ieee802154::Frame *) __attribute__((weak));
bool gea_ieee802154_measure(int milliseconds) __attribute__((weak));
int gea_ieee802154_energy() __attribute__((weak));
void gea_ieee802154_statistics(gea::platform::ieee802154::Statistics *) __attribute__((weak));
}

namespace gea::platform::ieee802154 {
class Radio {
public:
  static bool available() { return gea_ieee802154_open != nullptr; }
  static bool open(const Options &options) {
    return gea_ieee802154_open && gea_ieee802154_open(&options);
  }
  static void close() {
    if (gea_ieee802154_close)
      gea_ieee802154_close();
  }
  static bool isOpen() {
    return gea_ieee802154_is_open && gea_ieee802154_is_open();
  }
  static bool setChannel(int channel) {
    return gea_ieee802154_set_channel && gea_ieee802154_set_channel(channel);
  }
  // Eight bytes, first byte first on the air. False when the radio is closed.
  static bool extendedAddress(std::uint8_t *address) {
    if (!gea_ieee802154_extended_address || !isOpen())
      return false;
    gea_ieee802154_extended_address(address);
    return true;
  }
  // Copies one MAC frame without its checksum; length on admission, zero while
  // the previous one is still going out, -1 on error.
  static int send(const std::uint8_t *bytes, std::size_t size) {
    return gea_ieee802154_send ? gea_ieee802154_send(bytes, size) : -1;
  }
  static Sent sent() {
    return gea_ieee802154_sent ? static_cast<Sent>(gea_ieee802154_sent()) : Sent::None;
  }
  static bool receive(Frame &frame) {
    return gea_ieee802154_receive && gea_ieee802154_receive(&frame);
  }
  static bool measure(int milliseconds) {
    return gea_ieee802154_measure && gea_ieee802154_measure(milliseconds);
  }
  // dBm of the last finished measurement, or kNoReading.
  static int energy() {
    return gea_ieee802154_energy ? gea_ieee802154_energy() : kNoReading;
  }
  static Statistics statistics() {
    Statistics statistics;
    if (gea_ieee802154_statistics)
      gea_ieee802154_statistics(&statistics);
    return statistics;
  }
};
} // namespace gea::platform::ieee802154
