#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>

namespace gea::host {
#ifdef ESP_PLATFORM
namespace device_io {
using Completion = std::function<void(bool, const uint8_t *)>;
bool submit(int handle, const uint8_t *tx, size_t n, size_t m, bool stop, int operation, Completion done);
int open(int address, int data, int clock, int hz, int port);
void close(int handle);
bool transfer(int handle, const uint8_t *tx, size_t n, uint8_t *rx, size_t m, bool stop, int operation);
bool sleep(double seconds, int pin, bool high);
int reason();
bool external(bool on);
bool radioSleep();
}
#else
namespace device_io {
inline int open(int, int, int, int, int) { return 0; }
inline void close(int) {}
inline bool transfer(int, const uint8_t *, size_t, uint8_t *, size_t, bool, int) { return false; }
inline bool sleep(double, int, bool) { return false; }
inline int reason() { return 0; }
inline bool external(bool) { return false; }
inline bool radioSleep() { return false; }
}
#endif

struct I2CFacade {
  double open(double address, double data, double clock, double hz, double port = -1) const {
    if (data > 255 || clock > 255) return 0;
    return device_io::open(address, data, clock, hz, port);
  }
  void close(double handle) const { device_io::close(handle); }
  template<class Tx, class Rx>
  bool submit(double handle, const Tx &tx, const Rx &rx, std::function<void(double)> done, bool stop = true, int operation = 0) const {
#ifdef ESP_PLATFORM
    (void)rx.data();
    return device_io::submit(handle, tx.data(), tx.size(), rx.size(), stop, operation,
      [buffer = rx.buffer(), offset = size_t(rx.byteOffset()), length = rx.size(), done = std::move(done)]
      (bool ok, const uint8_t *bytes) {
        if (buffer->detached() || offset > buffer->size() || length > buffer->size() - offset) ok = false;
        if (ok && length) std::memcpy(buffer->data() + offset, bytes, length);
        done(ok ? 0 : -1);
      });
#else
    return false;
#endif
  }
  template<class Tx, class Rx>
  bool transfer(double handle, const Tx &tx, const Rx &rx, bool stop = true, int operation = 0) const {
    (void)rx.data(); // Check for a detached view before taking the writable address.
    auto *out = rx.size() ? rx.buffer()->data() + static_cast<size_t>(rx.byteOffset()) : nullptr;
    return device_io::transfer(handle, tx.data(), tx.size(), out, rx.size(), stop, operation);
  }
};
inline constexpr I2CFacade I2C{};
struct DevicePowerFacade {
  bool sleep(double seconds, double pin, bool high) const { return device_io::sleep(seconds, pin, high); }
  double reason() const { return device_io::reason(); }
  bool external(bool on) const { return device_io::external(on); }
  bool radioSleep() const { return device_io::radioSleep(); }
};
inline constexpr DevicePowerFacade DevicePower{};
}
