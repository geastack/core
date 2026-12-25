#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace gea::framework::network {

struct WifiNetwork {
  std::string ssid;
  int rssi = 0;
  bool secured = false;
};

class WifiDriver {
public:
  virtual ~WifiDriver() = default;

  virtual bool init() = 0;
  virtual bool enabled() const = 0;
  virtual void setEnabled(bool enabled) = 0;
  virtual bool connected() const = 0;
  virtual int rssi() = 0;
  virtual std::string ssid() = 0;
  virtual std::string ip() const = 0;
  virtual std::string mac() = 0;
  virtual void configure(const std::string &ssid,
                         const std::string &password) = 0;
  // A join with new credentials whose outcome the app waits for. Unlike
  // configure(), which retries for as long as the radio is on, the first join
  // gives up after `timeoutMs` (or sooner, when the access point keeps
  // refusing the password or cannot be found) and reports why in lastError().
  // Once it has connected, the network is established and later drops
  // reconnect as usual, one by the access point included (only a disconnect
  // the driver asked for itself does not). `store`: on success the driver
  // keeps the network for the next start, in place of the build-time one. A
  // driver without runtime credentials treats it as configure().
  virtual void join(const std::string &ssid, const std::string &password,
                    bool store, double timeoutMs) {
    (void)store;
    (void)timeoutMs;
    configure(ssid, password);
  }
  // Drops the stored network and disconnects.
  virtual void forget() {}
  virtual bool hasStoredNetwork() { return false; }
  // "off", "connecting", "connected" or "failed".
  virtual std::string status() { return connected() ? "connected" : "off"; }
  // Why the last join() failed ("wrong-password", "no-ap-found", "timeout",
  // "no-ip", "unavailable"), "" while it is under way or after it succeeded.
  // Kept until the next join(), configure(), forget() or setEnabled(false).
  virtual std::string lastError() { return {}; }
  virtual bool startAccessPoint(const std::string &, const std::string &) {
    return false;
  }
  virtual void stopAccessPoint() {}
  virtual std::string accessPointMac() { return {}; }
  virtual bool startCaptivePortal() { return false; }
  virtual void stopCaptivePortal() {}
  virtual void scan() = 0;
  virtual bool scanning() const = 0;
  virtual int scanCount() const = 0;
  virtual WifiNetwork networkAt(int index) const = 0;
  virtual std::vector<WifiNetwork> scanResults() const = 0;
  virtual void setWebState(bool connected, const char *ssid, const char *ip,
                           int rssi);
  virtual void setWebScanCount(int count);
  virtual void setWebScanEntry(int index, const char *ssid, int rssi,
                               bool secured);
};

class WifiAdapter {
public:
  static void setDriver(WifiDriver *driver);
  static WifiDriver *driver();

  bool init() const;
  bool enabled() const;
  void setEnabled(bool enabled) const;
  bool connected() const;
  int rssi() const;
  std::string ssid() const;
  std::string ip() const;
  std::string mac() const;
  void configure(const std::string &ssid, const std::string &password) const;
  void join(const std::string &ssid, const std::string &password, bool store,
            double timeoutMs) const;
  void forget() const;
  bool hasStoredNetwork() const;
  std::string status() const;
  std::string lastError() const;
  bool startAccessPoint(const std::string &ssid,
                        const std::string &password) const;
  void stopAccessPoint() const;
  std::string accessPointMac() const;
  bool startCaptivePortal() const;
  void stopCaptivePortal() const;
  void scan() const;
  bool scanning() const;
  int scanCount() const;
  WifiNetwork networkAt(int index) const;
  std::vector<WifiNetwork> scanResults() const;
  void setWebState(bool connected, const char *ssid, const char *ip,
                   int rssi) const;
  void setWebScanCount(int count) const;
  void setWebScanEntry(int index, const char *ssid, int rssi,
                       bool secured) const;
};

inline WifiAdapter wifi() { return WifiAdapter{}; }

} // namespace gea::framework::network
