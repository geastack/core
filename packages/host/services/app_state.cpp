// SPDX-License-Identifier: Apache-2.0
#include "services/app_state.h"

#include "host/system.h"
#include "services/mirror.h"

namespace gea::framework::services {

// A system shell that runs more than one app names the running one; a single
// app is the only program there is, and there is nothing to name.
const char *AppState::currentAppId()
{
	return gea::host::system::currentAppId();
}

void AppState::afterAppInit()
{
	MirrorService::clearDirty();
}

}  // namespace gea::framework::services
