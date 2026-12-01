// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

// Keeping the app running while it is not on screen. On watchOS this is a
// WKExtendedRuntimeSession; elsewhere the weak defaults in host/background.cpp
// report "unsupported" and start() returns false.
namespace gea::platform::background {

// type is the platform's session kind ("physical-therapy", "self-care",
// "mindfulness" or "alarm" on watchOS). Returns false when it cannot start.
bool start(const char *type);
void stop();
// "unsupported", "idle", "starting", "running", "expiring" or "ended".
const char *state();

}  // namespace gea::platform::background

namespace gea::host {

struct BackgroundSessionFacade {
  bool start(const std::string &type) const { return gea::platform::background::start(type.c_str()); }
  void stop() const { gea::platform::background::stop(); }
  std::string state() const { return gea::platform::background::state(); }
  bool active() const {
    const std::string value = gea::platform::background::state();
    return value == "starting" || value == "running" || value == "expiring";
  }
};

inline constexpr BackgroundSessionFacade BackgroundSession{};

}  // namespace gea::host
