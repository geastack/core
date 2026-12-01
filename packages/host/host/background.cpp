// SPDX-License-Identifier: Apache-2.0
// Fallbacks for hosts with no background session; a platform that has one
// (the watchOS target) defines these strongly.
#include "host/background.h"

namespace gea::platform::background {

__attribute__((weak)) bool start(const char *) { return false; }
__attribute__((weak)) void stop() {}
__attribute__((weak)) const char *state() { return "unsupported"; }

}  // namespace gea::platform::background
