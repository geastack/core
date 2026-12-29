#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <functional>
#include <utility>
#include <string>

namespace gea::host {
// Only the app thread holds or invokes JS callbacks. The worker publishes
// copied bytes and integer results through the driver's synchronized mailbox.
struct RadioEvents {
  static constexpr size_t capacity = 9;
  std::array<std::function<void(double)>, capacity> callbacks{};
  size_t first = 0, count = 0;
  std::function<void()> listener;
  uint32_t generation = 0;
  void complete(std::function<void(double)> cb) {
    // Successful admission reserves a driver slot until takeResult.
    callbacks[(first + count) % capacity] = std::move(cb);
    ++count;
  }
  double listen(std::function<void()> cb) {
    listener = std::move(cb);
    return ++generation;
  }
  void unsubscribe(double id) { if (id == generation) listener = {}; }
  template <class Driver> bool pump(const Driver *driver) {
    if (!driver) return false;
    int status;
    const bool ready = count && driver->takeResult(status);
    if (ready) {
      auto cb = std::exchange(callbacks[first], {});
      first = (first + 1) % capacity;
      --count;
      cb(status);
    }
    if (driver->pending()) {
      auto cb = listener;
      if (cb) cb();
      else driver->receive(nullptr);
    }
    return ready;
  }
};
struct LoRaConfig {
  uint32_t frequency, bandwidth;
  uint8_t spreadingFactor, codingRate;
  int8_t power;
  uint16_t preambleLength;
  uint8_t syncWord;
  bool crc;
};
struct LoRaDriver {
  bool (*open)(const LoRaConfig &);
  bool (*send)(const uint8_t *data, size_t size);
  int (*receive)(uint8_t *data);
  bool (*close)();
  bool (*takeResult)(int &);
  bool (*pending)();
  float (*rssi)();
  float (*snr)();
  bool (*openSecure)(const LoRaConfig &, const char *, const uint8_t *) = nullptr;
  bool (*sendTo)(const char *, const uint8_t *, size_t) = nullptr;
  const char *(*sender)() = nullptr;
};

template <class Bytes> auto *writableRadioBytes(Bytes &&bytes) {
  (void)bytes.data();
  if constexpr (requires { bytes.buffer(); bytes.byteOffset(); })
    return bytes.buffer()->data() + static_cast<size_t>(bytes.byteOffset());
  else
    return bytes.data();
}

struct LoRaFacade : RadioEvents {
  const LoRaDriver *driver = nullptr;
  bool available() const { return driver != nullptr; }
  static bool configure(LoRaConfig &out, double hz, double sf, double bandwidth, double rate,
                        double power, double preamble, double sync, bool crc) {
    auto integer = [](double value, double min, double max) {
      return value >= min && value <= max && std::trunc(value) == value;
    };
    if (!integer(hz, 1, UINT32_MAX) || !integer(sf, 5, 12) || !integer(rate, 5, 8) ||
        !integer(power, -9, 22) || !integer(preamble, sf < 7 ? 12 : 1, 65535) ||
        !integer(sync, 0, 255) || !integer(bandwidth, 7800, 500000)) return false;
    switch (uint32_t(bandwidth)) {
      case 7800: case 10400: case 15600: case 20800: case 31250: case 41700:
      case 62500: case 125000: case 250000: case 500000: break;
      default: return false;
    }
    out = {uint32_t(hz), uint32_t(bandwidth), uint8_t(sf), uint8_t(rate), int8_t(power),
           uint16_t(preamble), uint8_t(sync), crc};
    return true;
  }
  bool open(double hz, double sf = 7, double bandwidth = 125000, double rate = 5,
            double power = 10, double preamble = 8, double sync = 0x12, bool crc = true) const {
    LoRaConfig config;
    return driver && configure(config, hz, sf, bandwidth, rate, power, preamble, sync, crc) &&
           driver->open(config);
  }
  static bool validAddress(const std::string &name) {
    return !name.empty() && name.size() <= 16 &&
           name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos;
  }
  template <class Bytes> bool openSecure(double hz, const std::string &name, const Bytes &key,
            double sf = 7, double bandwidth = 125000, double rate = 5,
            double power = 10, double preamble = 8, double sync = 0x12, bool crc = true) const {
    LoRaConfig config;
    return driver && driver->openSecure && validAddress(name) && key.size() == 32 &&
           configure(config, hz, sf, bandwidth, rate, power, preamble, sync, crc) &&
           driver->openSecure(config, name.c_str(), key.data());
  }
  template <class Bytes> bool sendTo(const std::string &name, const Bytes &bytes) const {
    return driver && driver->sendTo && validAddress(name) && bytes.size() && bytes.size() <= 194 &&
           driver->sendTo(name.c_str(), bytes.data(), bytes.size());
  }
  std::string sender() const { return driver && driver->sender ? driver->sender() : ""; }
  template <class Bytes> bool send(const Bytes &bytes) const {
    return driver && bytes.size() && bytes.size() <= 255
               ? driver->send(bytes.data(), bytes.size())
               : false;
  }
  template <class Bytes> double receive(Bytes &&bytes) const {
    if (!driver || bytes.size() < 255) return -1;
    return driver->receive(writableRadioBytes(bytes));
  }
  double rssi() const { return driver ? driver->rssi() : 0; }
  double snr() const { return driver ? driver->snr() : 0; }
  bool close() {
    if (!driver || !driver->close()) return false;
    // A handler from a secure session must never see unauthenticated raw data.
    listener = {};
    return true;
  }
};
inline LoRaFacade LoRa{};
#define GEA_LORAWAN_REGIONS 1
struct LoRaWANDriver {
  bool (*join)(const uint8_t *, const uint8_t *, const uint8_t *, const uint8_t *);
  bool (*takeResult)(int &);
  bool (*pending)();
  bool (*joined)();
  bool (*send)(uint8_t, const uint8_t *, size_t, bool);
  int (*receive)(uint8_t *);
  int (*downlinkPort)();
  bool (*close)();
  bool (*joinRegion)(const uint8_t *, const uint8_t *, const uint8_t *, const uint8_t *, const std::string &, uint8_t) = nullptr;
};

struct LoRaWANFacade : RadioEvents {
  const LoRaWANDriver *driver = nullptr;
  template <class J, class D, class A, class N>
  bool join(const J &join, const D &dev, const A &app, const N &nwk,
            const std::string &region = "EU868", double subBand = 0) const {
    if (!driver || join.size() != 8 || dev.size() != 8 || app.size() != 16 ||
        (nwk.size() != 0 && nwk.size() != 16) || subBand < 0 || subBand > 8 ||
        std::trunc(subBand) != subBand || (subBand && region != "US915" && region != "AU915")) return false;
    const auto *network = nwk.size() ? nwk.data() : nullptr;
    if (driver->joinRegion)
      return driver->joinRegion(join.data(), dev.data(), app.data(), network, region, uint8_t(subBand));
    return region == "EU868" && driver->join && driver->join(join.data(), dev.data(), app.data(), network);
  }
  bool joined() const { return driver && driver->joined(); }
  template <class Bytes> bool send(double port, const Bytes &bytes, bool confirmed) const {
    return driver && port >= 1 && port <= 223 && std::trunc(port) == port &&
           bytes.size() > 0 && bytes.size() <= 242 &&
           driver->send(static_cast<uint8_t>(port), bytes.data(), bytes.size(), confirmed);
  }
  template <class Bytes> double receive(Bytes &&bytes) const {
    return driver && bytes.size() >= 242 ? driver->receive(writableRadioBytes(bytes)) : -1;
  }
  double downlinkPort() const { return driver ? driver->downlinkPort() : -1; }
  bool close() const { return driver && driver->close(); }
};
inline LoRaWANFacade LoRaWAN{};

// Drivers expose only the oldest result, to its owning protocol. Drain the
// completed prefix in submission order, including mixed close/open batches.
inline void pumpRadioEvents() {
  for (size_t i = 0; i < RadioEvents::capacity; ++i) {
    const bool raw = LoRa.pump(LoRa.driver);
    const bool wan = LoRaWAN.pump(LoRaWAN.driver);
    if (!raw && !wan) break;
  }
}
#define GEA_NATIVE_RADIO_QUEUE 1
} // namespace gea::host
