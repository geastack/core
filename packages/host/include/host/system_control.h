// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

// Set for the whole build by `gea build --release-image` (and by any build
// that passes GEA_EMBEDDED_RELEASE=1 in gea.defines).
#ifndef GEA_EMBEDDED_RELEASE
#define GEA_EMBEDDED_RELEASE 0
#endif

namespace gea::host {

// Identity and lifecycle of the device an app runs on (TS `System`, core
// runtime/system.ts). On ESP32 the target supplies system_control (targets
// esp32/system_control.cpp); elsewhere there is no firmware version or device
// id, and restart and factory reset are unsupported.
namespace system_control {
#ifdef ESP_PLATFORM
// The app's package.json version, as the build passed it ("" without one).
std::string firmwareVersion();
// The factory MAC address in eFuse as 12 lower-case hex digits. It does not
// depend on Wi-Fi being on.
std::string deviceId();
// Persists what is pending (localStorage) and restarts. Does not return.
bool restart();
// Erases what the device keeps about its user (StorageService::factoryReset),
// then restarts, also when an erase failed. Does not return.
bool factoryReset(bool formatStorage);
#else
inline std::string firmwareVersion() { return {}; }
inline std::string deviceId() { return {}; }
inline bool restart() { return false; }
inline bool factoryReset(bool) { return false; }
#endif
}  // namespace system_control

struct SystemControlFacade {
  std::string firmwareVersion() const { return system_control::firmwareVersion(); }
  std::string deviceId() const { return system_control::deviceId(); }
  // A compile-time constant, so `if (System.isReleaseBuild())` compiles out
  // the branch the build does not take.
  bool isReleaseBuild() const { return GEA_EMBEDDED_RELEASE != 0; }
  bool restart() const { return system_control::restart(); }
  bool factoryReset(bool formatStorage) const { return system_control::factoryReset(formatStorage); }
};

inline constexpr SystemControlFacade SystemControl{};

}  // namespace gea::host
