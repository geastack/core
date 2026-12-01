// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <functional>
#include <string>

namespace gea::host {

// Native menus under the TS `Menu` / `MenuItem` classes (core runtime/menu.ts),
// used today as the right-click menu of the macOS menu bar status item
// (`MenuBar.setMenu`). Every menu and item is a double handle; a handle is
// never reused, so a stale one is simply ignored. An item's click is queued by
// the platform and its `onClick` runs on the app thread at the start of the
// next frame (menu::runCallbacks, from Application::frame). macOS only
// (host/menu_apple.mm); elsewhere the calls return dummy handles, store
// nothing and never fire.
//
// Shortcuts arrive pre-parsed: `key` is one lower-case character ("q", ",")
// or a key name ("enter", "tab", "space", "escape", "backspace", "delete",
// "up", "down", "left", "right", "home", "end", "pageup", "pagedown",
// "f1".."f12"); `modifiers` is a mask of the k*Modifier bits below.
struct MenuFacade {
  static constexpr int kCommandModifier = 1;
  static constexpr int kShiftModifier = 2;
  static constexpr int kAltModifier = 4;
  static constexpr int kControlModifier = 8;

  double create() const;
  // `role` is "" or "quit" (NSApp terminate:, ignoring onClick; an empty
  // label becomes "Quit <App>").
  double item(const std::string &label, const std::string &key, double modifiers, const std::string &role,
              std::function<void()> onClick) const;
  double separator() const;
  // An item lives in one menu: appending it elsewhere moves it.
  void append(double menu, double item) const;
  void clear(double menu) const;
  void setLabel(double item, const std::string &label) const;
  void setEnabled(double item, bool enabled) const;
  void setChecked(double item, bool checked) const;
  void setVisible(double item, bool visible) const;
  // An SF Symbol name shown beside the label; "" removes it.
  void setSymbol(double item, const std::string &symbol) const;
  // -1 removes the submenu.
  void setSubmenu(double item, double menu) const;
  // Releases a menu or an item, and with it the item's onClick.
  void release(double handle) const;
};

inline constexpr MenuFacade Menu{};

namespace menu_platform {
// Platform hooks; host/menu.cpp holds the no-op fallbacks.
double create();
double item(const std::string &label, const std::string &key, int modifiers, const std::string &role,
            std::function<void()> onClick);
double separator();
void append(double menu, double item);
void clear(double menu);
void setLabel(double item, const std::string &label);
void setEnabled(double item, bool enabled);
void setChecked(double item, bool checked);
void setVisible(double item, bool visible);
void setSymbol(double item, const std::string &symbol);
void setSubmenu(double item, double menu);
void release(double handle);
// The platform's own menu object for a menu handle (an NSMenu on macOS, for
// host/menu_bar_apple.mm), or null for a released or unknown handle.
void *nativeMenu(double menu);
}  // namespace menu_platform

}  // namespace gea::host

namespace gea::host::menu {

// Set by the platform when it creates its first item, so a program that never
// builds a menu (and a platform without menus) runs nothing per frame.
inline void (*pendingCallbacks)() = nullptr;
// Set alongside it: drops clicks still queued when the app unmounts.
inline void (*discardCallbacks)() = nullptr;

// Application::frame: run the onClick of every item clicked since last frame.
inline void runCallbacks()
{
  if (pendingCallbacks) pendingCallbacks();
}

// Application::unmount.
inline void reset()
{
  if (discardCallbacks) discardCallbacks();
}

}  // namespace gea::host::menu
