// SPDX-License-Identifier: Apache-2.0
#include "host/system.h"

#include <mutex>
#include <vector>

namespace gea::host::system {

namespace {

// Constant-initialized, so a shell installing itself from a static
// initializer in another translation unit never finds it unconstructed.
Shell g_shell{};

std::mutex &volumesMutex()
{
  static std::mutex mutex;
  return mutex;
}

std::vector<Volume> &announced()
{
  static std::vector<Volume> volumes;
  return volumes;
}

}  // namespace

void install(const Shell &shell)
{
  g_shell = shell;
  if (!shell.volumeAdded) return;
  std::vector<Volume> volumes;
  {
    std::lock_guard<std::mutex> lock(volumesMutex());
    volumes = announced();
  }
  for (const Volume &volume : volumes) shell.volumeAdded(volume);
}

const Shell &shell() { return g_shell; }

bool installed()
{
  return g_shell.launch || g_shell.currentAppId || g_shell.start || g_shell.idle || g_shell.wantsQuit ||
         g_shell.systemButton || g_shell.volumeAdded;
}

bool launch(const std::string &id) { return g_shell.launch && g_shell.launch(id); }

const char *currentAppId()
{
  const char *id = g_shell.currentAppId ? g_shell.currentAppId() : nullptr;
  return id ? id : "";
}

void start(const char *appId)
{
  if (g_shell.start) g_shell.start(appId ? appId : "");
}

bool idle(bool frameShown) { return g_shell.idle && g_shell.idle(frameShown); }

bool wantsQuit() { return g_shell.wantsQuit && g_shell.wantsQuit(); }

bool systemButton(bool longPress) { return g_shell.systemButton && g_shell.systemButton(longPress); }

void announceVolume(const Volume &volume)
{
  {
    std::lock_guard<std::mutex> lock(volumesMutex());
    announced().push_back(volume);
  }
  if (g_shell.volumeAdded) g_shell.volumeAdded(volume);
}

}  // namespace gea::host::system
