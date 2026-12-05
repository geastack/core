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

#include <functional>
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


// The system layer: UI the firmware's own program draws above every app it
// runs -- a status bar, a control center -- written as an ordinary component
// (`mountSystem` in @geastack/core). Every program switch clears the document,
// so the runtime mounts the layer again over each program once that program
// has mounted, and drops the callbacks the previous one registered.
namespace layer {
// The layer's mount (mountSystem). Kept across program switches.
void setMount(std::function<void()> mount);
// Before a program mounts: the mounted layer's callbacks go with its tree,
// and the status bar is shown again (each app asks for its own).
void reset();
// After a program mounted: the layer's stylesheet (gea.systemStyles, compiled
// into the firmware as gea_system_register_styles), then the layer itself.
void mount();
// A request to toggle the layer's panel (a control center), from the app
// thread. The layer listens with onToggle.
void toggle();
void onToggle(std::function<void()> callback);
// Whether the running app asked to hide the status bar; the layer listens
// with onStatusBarChange.
bool statusBarHidden();
void setStatusBarHidden(bool hidden);
// The status bar is drawn on black unless the running app opts in to a
// transparent bar over its own content. onStatusBarChange hears this too.
bool statusBarTransparent();
void setStatusBarTransparent(bool transparent);
// The pull-down from the screen's top edge (events.h TouchRuntime top edge):
// the layer listens with onEdgeDrag and reads edgePhase() (0 begin, 1 move,
// 2 end) and edgeX()/edgeY() in the callback. setEdgeGestureEnabled(false)
// lets the running app keep the top edge; every launch starts with it on.
void onEdgeDrag(std::function<void()> callback);
int edgePhase();
int edgeX();
int edgeY();
bool edgeGestureEnabled();
void setEdgeGestureEnabled(bool enabled);
void onStatusBarChange(std::function<void()> callback);
}  // namespace layer

}  // namespace gea::host::system

namespace gea::host {

// `__gea_SystemLayer` in TS (core runtime/system-layer.ts).
struct SystemLayerFacade {
  void setMount(std::function<void()> mount) const { system::layer::setMount(std::move(mount)); }
  void onToggle(std::function<void()> callback) const { system::layer::onToggle(std::move(callback)); }
  void onStatusBarChange(std::function<void()> callback) const { system::layer::onStatusBarChange(std::move(callback)); }
  bool statusBarHidden() const { return system::layer::statusBarHidden(); }
  void setStatusBarHidden(bool hidden) const { system::layer::setStatusBarHidden(hidden); }
  bool statusBarTransparent() const { return system::layer::statusBarTransparent(); }
  void setStatusBarTransparent(bool transparent) const { system::layer::setStatusBarTransparent(transparent); }
  void onEdgeDrag(std::function<void()> callback) const { system::layer::onEdgeDrag(std::move(callback)); }
  double edgePhase() const { return system::layer::edgePhase(); }
  double edgeX() const { return system::layer::edgeX(); }
  double edgeY() const { return system::layer::edgeY(); }
  bool edgeGestureEnabled() const { return system::layer::edgeGestureEnabled(); }
  void setEdgeGestureEnabled(bool enabled) const { system::layer::setEdgeGestureEnabled(enabled); }
};

inline constexpr SystemLayerFacade SystemLayer{};

}  // namespace gea::host
