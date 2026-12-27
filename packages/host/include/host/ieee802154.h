#pragma once
#include "host/esp_now.h"
#include "platform/ieee802154.h"
#include <cmath>
#include <cstring>
namespace gea::host {
struct Ieee802154Facade {
  using Radio = gea::platform::ieee802154::Radio;
  bool available() const { return Radio::available(); }
  bool open(double channel, double panId, double address, double power,
            bool promiscuous) const {
    if (!std::isfinite(power))
      return false;
    return Radio::open({.channel = UartFacade::integer(channel),
                        .panId = UartFacade::integer(panId),
                        .shortAddress = UartFacade::integer(address),
                        .transmitPower = static_cast<int>(std::lround(power)),
                        .promiscuous = promiscuous});
  }
  void close() const { Radio::close(); }
  bool isOpen() const { return Radio::isOpen(); }
  bool setChannel(double channel) const {
    return Radio::setChannel(UartFacade::integer(channel));
  }
  template <class Address> bool extendedAddress(Address &&address) const {
    return address.size() == 8 &&
           Radio::extendedAddress(EspNowFacade::writable(address));
  }
  template <class Bytes> double send(const Bytes &bytes) const {
    return Radio::send(bytes.data(), bytes.size());
  }
  double sent() const { return static_cast<int>(Radio::sent()); }
  template <class Bytes> double receive(Bytes &&bytes) const {
    if (!Radio::isOpen() ||
        bytes.size() < gea::platform::ieee802154::kMaximumFrame)
      return -1;
    if (!Radio::receive(last()))
      return 0;
    std::memcpy(EspNowFacade::writable(bytes), last().bytes.data(), last().size);
    return last().size;
  }
  double rssi() const { return last().rssi; }
  double lqi() const { return last().lqi; }
  double dropped() const { return Radio::statistics().dropped; }
  bool measure(double milliseconds) const {
    return Radio::measure(UartFacade::integer(milliseconds));
  }
  // NaN until a measurement has finished.
  double energy() const {
    const int dbm = Radio::energy();
    return dbm == gea::platform::ieee802154::kNoReading ? std::nan("") : dbm;
  }

private:
  // The frame receive() last handed over: rssi() and lqi() describe it.
  static gea::platform::ieee802154::Frame &last() {
    static gea::platform::ieee802154::Frame frame;
    return frame;
  }
};
inline constexpr Ieee802154Facade Ieee802154{};
} // namespace gea::host
