#pragma once
#include <cstddef>
#include <cstdint>

namespace gea::host {
#ifdef ESP_PLATFORM
namespace device_io {
int open(int address, int data, int clock, int hz);
void close(int handle);
bool transfer(int handle, const uint8_t *tx, size_t n, uint8_t *rx, size_t m);
}
#else
namespace device_io {
inline int open(int, int, int, int) { return 0; }
inline void close(int) {}
inline bool transfer(int, const uint8_t *, size_t, uint8_t *, size_t) { return false; }
}
#endif

struct I2CFacade {
  double open(double address, double data, double clock, double hz) const {
    if (data > 255 || clock > 255) return 0;
    return device_io::open(address, data, clock, hz);
  }
  void close(double handle) const { device_io::close(handle); }
  template<class Tx, class Rx>
  bool transfer(double handle, const Tx &tx, const Rx &rx) const {
    (void)rx.data(); // Check for a detached view before taking the writable address.
    auto *out = rx.size() ? rx.buffer()->data() + static_cast<size_t>(rx.byteOffset()) : nullptr;
    return device_io::transfer(handle, tx.data(), tx.size(), out, rx.size());
  }
};
inline constexpr I2CFacade I2C{};
}
