#pragma once

// A wired network link beside the radio. A board with an Ethernet port
// registers a driver at boot; everywhere else the adapter reports no link.
// `online()` is what a network client asks before opening a socket: either
// interface holding an address means the TCP/IP stack is up and routable.

#include "wifi.h"

#include <string>

// Set by a target whose board has a wired port. Everywhere else the adapter
// below is a constant: no driver slot, and every question about the link is
// answered at compile time, so the callers' wired branches are not built.
#ifndef GEA_EMBEDDED_ETHERNET
#define GEA_EMBEDDED_ETHERNET 0
#endif

namespace gea::framework::network {

class EthernetDriver {
public:
  virtual ~EthernetDriver() = default;

  // Brings the MAC and PHY up; negotiation and DHCP carry on in the background.
  virtual bool start() = 0;
  // A cable with a link partner on the other end.
  virtual bool linkUp() const = 0;
  // The link holds an address.
  virtual bool connected() const = 0;
  virtual std::string ip() const = 0;
  virtual std::string mac() = 0;
};

#if GEA_EMBEDDED_ETHERNET
class EthernetAdapter {
public:
  static void setDriver(EthernetDriver *driver) { slot() = driver; }
  static EthernetDriver *driver() { return slot(); }

  bool present() const { return slot() != nullptr; }
  bool start() const { return slot() ? slot()->start() : false; }
  bool linkUp() const { return slot() ? slot()->linkUp() : false; }
  bool connected() const { return slot() ? slot()->connected() : false; }
  std::string ip() const { return slot() ? slot()->ip() : std::string("0.0.0.0"); }
  std::string mac() const { return slot() ? slot()->mac() : std::string(); }

private:
  static EthernetDriver *&slot() {
    static EthernetDriver *driver = nullptr;
    return driver;
  }
};

#else
class EthernetAdapter {
public:
  static void setDriver(EthernetDriver *) {}
  static EthernetDriver *driver() { return nullptr; }

  constexpr bool present() const { return false; }
  constexpr bool start() const { return false; }
  constexpr bool linkUp() const { return false; }
  constexpr bool connected() const { return false; }
  std::string ip() const { return "0.0.0.0"; }
  std::string mac() const { return {}; }
};
#endif

inline EthernetAdapter ethernet() { return EthernetAdapter{}; }

inline bool online() { return ethernet().connected() || wifi().connected(); }

} // namespace gea::framework::network
