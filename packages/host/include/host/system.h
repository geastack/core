// SPDX-License-Identifier: Apache-2.0
#pragma once
//
// gea::host::system -- the hooks a system shell fills in.
//
// A system shell is software that runs more than one app on a device: a
// launcher with installed apps, a home button that returns to it. The
// framework and the targets know none in particular. They call these hooks
// at the points a shell needs, and each hook does nothing until a shell
// installs it -- which is exactly how a single-app device behaves. A shell
// installs itself from its own code (a static initializer, or its boot hook);
// nothing here names it.

#include <string>

namespace gea::host::system {

// A storage volume a board mounted, announced so a shell can keep apps on it.
struct Volume {
  std::string id;          // "nand", "sdcard", "internal" ...
  std::string root;        // the mounted directory
  bool removable = false;
  bool installTarget = false;  // where new apps go by default (one per board)
  std::string label;       // what a person calls it ("Internal storage")
};

// Every member is optional; a null one keeps the single-app behaviour.
struct Shell {
  // Starts another app. False if it cannot.
  bool (*launch)(const std::string &id) = nullptr;
  // The running app's id, or nullptr when the shell does not say.
  const char *(*currentAppId)() = nullptr;
  // Desktop process model. start: once the platform knows which app it runs.
  // idle: once a loop iteration; true means this app is not on screen (another
  // app is), so the platform sleeps briefly instead of drawing. frameShown: a
  // frame has been presented since start. wantsQuit: the shell asked this
  // process to leave, which the platform treats like a closed window.
  void (*start)(const char *appId) = nullptr;
  bool (*idle)(bool frameShown) = nullptr;
  bool (*wantsQuit)() = nullptr;
  // The board's system button: a short or a long press. True when the shell
  // handled it; otherwise a short press acts as the back button.
  bool (*systemButton)(bool longPress) = nullptr;
  // A volume the board mounted (see announceVolume).
  void (*volumeAdded)(const Volume &volume) = nullptr;
};

// Installs `shell`, replacing any earlier one. Volumes announced before this
// are handed to shell.volumeAdded at once.
void install(const Shell &shell);
const Shell &shell();
bool installed();

bool launch(const std::string &id);
// "" when no shell names the running app.
const char *currentAppId();
void start(const char *appId);
bool idle(bool frameShown);
bool wantsQuit();
// False when no shell handled the press.
bool systemButton(bool longPress);
// A board mounted a volume. Kept, so a shell installed later still sees it.
void announceVolume(const Volume &volume);

}  // namespace gea::host::system
