// SPDX-License-Identifier: Apache-2.0
#include <string>

#include "gea/embedded-host.h"
#include "host/system.h"

// Launching another app is the system shell's (host/system.h). Without one
// there is nothing to launch and this answers 0.
double gea::host::Apps::launch(const std::string &app_id) const {
  return gea::host::system::launch(app_id) ? 1.0 : 0.0;
}
