// SPDX-License-Identifier: Apache-2.0
#pragma once

namespace gea::host {

// Restart and factory reset of the device an app runs on (TS `System`, core
// runtime/system.ts). On ESP32 the target supplies system_control (targets
// esp32/system_control.cpp); elsewhere both are unsupported.
namespace system_control {
#ifdef ESP_PLATFORM
// Persists what is pending (localStorage) and restarts. Does not return.
bool restart();
// Erases what the device keeps about its user (StorageService::factoryReset),
// then restarts and does not return. When an erase failed it returns false
// without restarting, so the app can say that credentials or files may remain.
bool factoryReset(bool formatStorage);
#else
inline bool restart() { return false; }
inline bool factoryReset(bool) { return false; }
#endif
}  // namespace system_control

struct SystemControlFacade {
  bool restart() const { return system_control::restart(); }
  bool factoryReset(bool formatStorage) const { return system_control::factoryReset(formatStorage); }
};

inline constexpr SystemControlFacade SystemControl{};

}  // namespace gea::host
