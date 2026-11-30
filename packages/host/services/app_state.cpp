// SPDX-License-Identifier: Apache-2.0
#include "services/app_state.h"

#if GEA_GEAOS
#include "geaos.h"
#endif
#include "services/mirror.h"

namespace gea::framework::services {

// Under GeaOS the launcher knows which installed app is running. A single app
// is the only program there is and never changes, so there is nothing to name.
const char *AppState::currentAppId()
{
#if GEA_GEAOS
	return gea::geaos::Launcher::currentId();
#else
	return "";
#endif
}

void AppState::afterAppInit()
{
	MirrorService::clearDirty();
}

}  // namespace gea::framework::services
